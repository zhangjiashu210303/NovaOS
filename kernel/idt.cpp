#include "idt.h"
#include "serial.h"
#include "mod.h"
#include "panic.h"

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

alignas(16) static IdtGate g_idt[256];
#pragma pack(push, 1)
struct IdtPointer {
    u16 limit;
    u64 base;
};
#pragma pack(pop)
static IdtPointer g_idtr;
static volatile u64 g_ticks = 0;

static void set_gate(u8 vector, u64 handler)
{
    IdtGate& g = g_idt[vector];
    g.offset_low = (u16)(handler & 0xFFFF);
    g.selector = 0x08;              // ring-0 code
    g.ist = 0;
    g.flags = 0x8E;                 // present, DPL 0, 64-bit interrupt gate
    g.offset_mid = (u16)((handler >> 16) & 0xFFFF);
    g.offset_high = (u32)((handler >> 32) & 0xFFFFFFFF);
    g.reserved = 0;
}

void IdtInit()
{
    memset(g_idt, 0, sizeof(g_idt));
    for (int i = 0; i < 256; ++i)
        set_gate((u8)i, (u64)(usize)&isr_unused);
    for (int i = 0; i < 48; ++i)
        set_gate((u8)i, isr_stub_table[i]);

    g_idtr.limit = (u16)(sizeof(g_idt) - 1);
    g_idtr.base = (u64)(usize)g_idt;
    idt_load(&g_idtr);
    serial_printf("IDT: 256 gates installed\n");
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
    // Dump the bytes at the faulting RIP: 0f 0b means a Rust panic (ud2),
    // anything else near a low address means a null indirect call/jump.
    {
        const unsigned char* ip = (const unsigned char*)regs->rip;
        serial_printf("  rip bytes:");
        for (int i = 0; i < 16; ++i)
            serial_printf(" %02x", ip[i]);
        serial_printf("\n");
    }
    // Dump the top of the stack so a null-call crash can be traced back to
    // its callers (return addresses) with addr2line/objdump on the PE.
    {
        u64* sp = (u64*)regs->rsp;
        serial_printf("  stack:");
        for (int i = 0; i < 40; ++i)
            serial_printf(" %p", (void*)sp[i]);
        serial_printf("\n");
    }
    // Addresses on the stack that fall inside the loaded image, as RVAs: the
    // return addresses of the faulting call chain.
    {
        extern u64 g_peImageBase;
        extern u64 g_peImageSize;
        if (g_peImageSize) {
            u64* sp = (u64*)regs->rsp;
            serial_printf("  app rva:");
            int shown = 0;
            for (int i = 0; i < 256 && shown < 8; ++i) {
                u64 v = sp[i];
                if (v >= g_peImageBase && v < g_peImageBase + g_peImageSize) {
                    serial_printf(" %llx", (unsigned long long)(v - g_peImageBase));
                    ++shown;
                }
            }
            serial_printf("\n");
        }
    }

    // Attribute the fault to a module before deciding recover vs. blue screen.
    const char* faultModule = "kernel core";
    {
        NvaModule* m = NvaModFindAddr(regs->rip);
        if (m) faultModule = m->name;
        else {
            extern u64 g_peImageBase;
            extern u64 g_peImageSize;
            if (g_peImageSize && regs->rip >= g_peImageBase &&
                regs->rip < g_peImageBase + g_peImageSize)
                faultModule = "app";
        }
    }

    // Guest/NOVAOS-class DLL faults are rewritten to a clean shell stack and
    // iretq'd into the recovery entry.  Fatal core faults paint the BSOD.
    if (PanicTryRecover(regs))
        return;
    serial_printf("PANIC: FATAL %s in %s, entering blue screen\n", name, faultModule);
    PanicBlueScreen(regs, faultModule);
    cpu_halt();
}
