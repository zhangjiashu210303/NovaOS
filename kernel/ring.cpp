#include "ring.h"
#include "gdt.h"
#include "heap.h"
#include "serial.h"

// Slots written from within the outer ring.  Declared extern "C" so the NASM
// payloads can address them by their undecorated win64 COFF symbols.
extern "C" u32 g_ringObservedCpl = 0;
extern "C" u32 g_ringSyscallRet  = 0;

extern "C" void ring_enter(u64 entry, u64 stack, u16 cs, u16 ss);
extern "C" void ring_probe_payload();
extern "C" void ring_fault_payload();
extern "C" u64  ring_current_cpl();

enum RingSyscallNo : u64 {
    SYS_EXIT   = 0,
    SYS_GETCPL = 1,
};

// pe_setjmp buffer: 10 x u64 (rbx,rbp,rdi,rsi,r12,r13,r14,r15,rsp,rip).
alignas(16) static u8 g_ringJmp[80];
static volatile bool g_ringActive = false;
static volatile u32  g_ringFaultVector = 0;
static volatile u32  g_ringFaultCpl = 0;

u32 RingCurrentCpl() { return (u32)(ring_current_cpl() & 3); }

bool RingSyscall(InterruptRegs* regs)
{
    if (regs->vector != 0x80)
        return false;

    // The INT 0x80 gate already switched us to ring 0.  CS in the frame is
    // the caller's code selector, so CS&3 is the true CPL at INT time.
    u32 callerCpl = (u32)(regs->cs & 3);
    u64 syscallNo = regs->rax;   // payload passes the syscall number in RAX

    if (syscallNo == SYS_GETCPL) {
        regs->rax = callerCpl;   // isr_common IRETQ returns this to the payload
        return true;
    }
    if (syscallNo == SYS_EXIT) {
        // Return to the ring-0 probe driver.  The trap gate cleared IF, and
        // pe_longjmp does not restore RFLAGS, so re-enable interrupts first.
        cpu_sti();
        g_ringActive = false;
        pe_longjmp(g_ringJmp, 1);
        return true;             // not reached
    }
    regs->rax = (u64)-1;
    return true;
}

bool RingHandleFault(InterruptRegs* regs)
{
    // Only contain a fault that came from an outer-ring probe payload.
    if (!g_ringActive || (regs->cs & 3) == 0)
        return false;

    g_ringFaultVector = (u32)regs->vector;
    g_ringFaultCpl = (u32)(regs->cs & 3);
    g_ringActive = false;
    serial_printf("RING: fault from CPL%u vector=%u rip=%p\n",
                  g_ringFaultCpl, g_ringFaultVector, (void*)(usize)regs->rip);
    cpu_sti();
    pe_longjmp(g_ringJmp, 1);    // back to the probe driver in ring 0
    return true;                 // not reached
}

void RingProbe(int ring, bool expectFault, RingProbeResult* out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->targetRing = (u32)ring;
    if (ring < 1 || ring > 2) return;

    u64 stack = (u64)(usize)kmalloc_aligned(16 * 1024, 16);
    u64 r0stack = (u64)(usize)kmalloc_aligned(16 * 1024, 16);
    if (!stack || !r0stack) {
        serial_printf("RING: probe stack alloc failed\n");
        if (stack) kfree((void*)(usize)stack);
        if (r0stack) kfree((void*)(usize)r0stack);
        return;
    }
    u64 stackTop = stack + 16 * 1024 - 8;
    u64 r0top = r0stack + 16 * 1024 - 8;

    g_ringObservedCpl = 0;
    g_ringSyscallRet  = 0;
    g_ringFaultVector = 0;
    g_ringFaultCpl    = 0;

    // Keep rsp1/rsp2 valid for architectural completeness (IA-32e actually
    // loads rsp0 for all outer-ring interrupt entries).
    Tss* tss = GdtTss();
    u64 savedRsp0 = tss ? tss->rsp0 : 0;
    if (tss) {
        if (ring == 1) tss->rsp1 = stackTop;
        else           tss->rsp2 = stackTop;
        // INT 0x80 from an outer ring pushes the trap frame onto RSP0.  Point
        // it at a private stack: the task's RSP0 may be the live shell stack,
        // which the hardware frame would otherwise corrupt on delivery.
        tss->rsp0 = r0top;
    }

    serial_printf("RING: probe r%u stack=%p r0=%p cs=%x ss=%x entry=%p\n",
                  ring, (void*)(usize)stackTop, (void*)(usize)r0top,
                  GdtCodeSelector(ring), GdtDataSelector(ring),
                  (void*)(usize)(expectFault ? &ring_fault_payload
                                             : &ring_probe_payload));
    g_ringActive = true;
    if (pe_setjmp(g_ringJmp) == 0) {
        u16 cs = GdtCodeSelector(ring);
        u16 ss = GdtDataSelector(ring);
        u64 entry = (u64)(usize)(expectFault ? &ring_fault_payload
                                             : &ring_probe_payload);
        ring_enter(entry, stackTop, cs, ss);
        // Never returns: IRETQ transferred control to the outer ring.
        cpu_halt();
    }

    // Back in ring 0 (via SYS_EXIT or a contained fault).
    out->observedCpl = g_ringObservedCpl;
    out->syscallCpl  = g_ringSyscallRet;
    out->faultVector = g_ringFaultVector;
    out->faultCpl    = g_ringFaultCpl;
    out->entered     = (g_ringObservedCpl == (u32)ring);
    out->syscallOk   = (g_ringSyscallRet == (u32)ring);
    out->isolationOk = (g_ringFaultVector == 13 && g_ringFaultCpl == (u32)ring);

    if (tss) tss->rsp0 = savedRsp0;   // restore the task's live ring0 stack
    kfree((void*)(usize)stack);
    kfree((void*)(usize)r0stack);
    serial_printf("RING%u: entered=%d cpl=%u syscall=%u fault=%u/%u\n",
                  ring, out->entered ? 1 : 0, out->observedCpl,
                  out->syscallCpl, out->faultVector, out->faultCpl);
}
