#include "idt.h"
#include "gdt.h"
#include "serial.h"
#include "pe.h"
#include "ring.h"
#include "nvp.h"

#pragma pack(push, 1)
struct IdtGate {
    u16 offset_low;
    u16 selector;
    u8  ist;
    u8  flags;
    u16 offset_mid;
    u32 offset_high;
    u32 reserved;
};
#pragma pack(pop)

extern "C" u64 isr_stub_table[];
extern "C" void isr_unused();
extern "C" void isr128();

alignas(16) static IdtGate g_idt[256];
#pragma pack(push, 1)
struct IdtPointer {
    u16 limit;
    u64 base;
};
#pragma pack(pop)
static IdtPointer g_idtr;
static volatile u64 g_ticks = 0;

// Emergency stack for the faults that can be *caused* by a broken stack.
// Without IST a stack overflow faults again while pushing the exception frame,
// escalates to a double fault and resets the machine; with IST2 the page fault
// is delivered on a known-good stack, so the loader can unwind the program.
alignas(16) static u8 g_faultStack[16 * 1024];

static void set_gate(u8 vector, u64 handler, u8 dpl = 0, u8 ist = 0)
{
    IdtGate& g = g_idt[vector];
    g.offset_low = (u16)(handler & 0xFFFF);
    g.selector = 0x08;              // ring-0 code
    g.ist = ist;
    // 0x8E = present, DPL 0, 64-bit interrupt gate.  DPL occupies bits 5-6.
    g.flags = (u8)(0x8E | ((dpl & 3) << 5));
    g.offset_mid = (u16)((handler >> 16) & 0xFFFF);
    g.offset_high = (u32)((handler >> 32) & 0xFFFFFFFF);
    g.reserved = 0;
}

void IdtSetVector(u8 vector, u64 handler)
{
    set_gate(vector, handler);
}

void IdtInit()
{
    memset(g_idt, 0, sizeof(g_idt));
    for (int i = 0; i < 256; ++i)
        set_gate((u8)i, (u64)(usize)&isr_unused);
    for (int i = 0; i < 48; ++i)
        set_gate((u8)i, isr_stub_table[i]);
    // INT 0x80 syscall gate reachable from CPL 1/2/3 (DPL=3).  IST stays 0 so
    // the CPU performs the normal CPL>0 -> 0 stack switch through TSS.RSP0;
    // RingProbe() temporarily points RSP0 at a private stack for the trap
    // frame.  (RSP0 only works because Tss is packed to architectural offsets.)
    set_gate(0x80, (u64)(usize)&isr128, 3, 0);
    // #DF and #PF run on IST2 (see g_faultStack).
    if (Tss* tss = GdtTss())
        tss->ist[1] = (u64)(usize)&g_faultStack[sizeof(g_faultStack) - 16];
    set_gate(8, isr_stub_table[8], 0, 2);
    set_gate(14, isr_stub_table[14], 0, 2);
    serial_printf("IDT: gate80 sel=%x flags=%x off=%p\n",
                  g_idt[0x80].selector, g_idt[0x80].flags,
                  (void*)(usize)((u64)g_idt[0x80].offset_high << 32 |
                                 (u64)g_idt[0x80].offset_mid << 16 |
                                 g_idt[0x80].offset_low));

    g_idtr.limit = (u16)(sizeof(g_idt) - 1);
    g_idtr.base = (u64)(usize)g_idt;
    idt_load(&g_idtr);
    serial_printf("IDT: 256 gates installed\n");
}

// Optionally route INT 0x80 through TSS IST1 with a dedicated ring0 stack.
// Kept as an explicit capability; RingProbe currently uses the RSP0 path.
void IdtSetSyscallStack(u64 ist1Top)
{
    Tss* tss = GdtTss();
    if (tss)
        tss->ist[0] = ist1Top;          // IST1 == tss->ist[0]
    g_idt[0x80].ist = 1;
}

void PicInit()
{
    // Cascade 8259A: master 0x20-0x27, slave 0x28-0x2f.
    outb(0x20, 0x11);
    io_wait();
    outb(0x21, 0x20);
    io_wait();
    outb(0x21, 0x04);
    io_wait();
    outb(0x21, 0x01);
    io_wait();

    outb(0xA0, 0x11);
    io_wait();
    outb(0xA1, 0x28);
    io_wait();
    outb(0xA1, 0x02);
    io_wait();
    outb(0xA1, 0x01);
    io_wait();

    // IRQ0 timer, IRQ1 keyboard, IRQ2 cascade ( slave PIC -> mouse IRQ12 ).
    outb(0x21, 0xF8);
    outb(0xA1, 0xEF);
    serial_printf("PIC: remapped to 0x20/0x28\n");
}

void PicEoi(u8 irq)
{
    if (irq >= 8)
        outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

void PitInit(u32 hz)
{
    u32 divisor = 1193182u / hz;
    if (!divisor) divisor = 1;
    outb(0x43, 0x36);              // ch0, LOB/HIB, rate generator, binary
    outb(0x40, (u8)(divisor & 0xFF));
    outb(0x40, (u8)((divisor >> 8) & 0xFF));
    serial_printf("PIT: %u Hz\n", hz);
}

u64 TimerTicks() { return g_ticks; }
void TimerAdvance() { ++g_ticks; }

void ExceptionHandler(InterruptRegs* regs)
{
    static const char* names[] = {
        "DIV0", "DEBUG", "NMI", "BREAKPOINT", "OVERFLOW", "BOUND", "INVALID_OP",
        "NO_FPU", "DOUBLE_FAULT", "FPU_OVERRUN", "INVALID_TSS", "NO_SEGMENT",
        "STACK_FAULT", "GENERAL_PROTECTION", "PAGE_FAULT", "RESERVED", "FPU_ERROR",
        "ALIGNMENT", "MACHINE_CHECK", "SIMD", "VIRTUALIZATION", "CONTROL_PROTECTION"
    };
    const char* name = regs->vector < 22 ? names[regs->vector] : "UNKNOWN";
    serial_printf("EXCEPTION %s (%u) rip=%p err=%p cs=%p rsp=%p\n", name,
                  (u32)regs->vector, regs->rip, regs->error, regs->cs, regs->rsp);
    serial_printf("  rax=%p rbx=%p rcx=%p rdx=%p rsi=%p rdi=%p rbp=%p\n",
                  (void*)regs->rax, (void*)regs->rbx, (void*)regs->rcx,
                  (void*)regs->rdx, (void*)regs->rsi, (void*)regs->rdi,
                  (void*)regs->rbp);
    serial_printf("  r8=%p r9=%p r10=%p r11=%p r12=%p r13=%p r14=%p r15=%p\n",
                  (void*)regs->r8, (void*)regs->r9, (void*)regs->r10,
                  (void*)regs->r11, (void*)regs->r12, (void*)regs->r13,
                  (void*)regs->r14, (void*)regs->r15);
    if (regs->vector == 14)
        serial_printf("  CR2=%p\n", read_cr2());

    // A fault raised inside an outer-ring probe payload is contained and
    // unwound back to the ring-0 driver; it never halts the kernel.
    if (RingHandleFault(regs))
        return;              // not reached (longjmp)
    // A running native NVP program is unwound back to its loader.
    if (NvpHandleFault(regs))
        return;              // not reached (longjmp)
    // A loaded PE program may be able to recover: unwind it and keep the
    // desktop alive.  Everything else (kernel faults, faults before any
    // program ran) still halts, because there is no safe state to return to.
    if (PeHandleFault(regs))
        return;
    cpu_halt();
}
