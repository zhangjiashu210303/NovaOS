#include "panic.h"
#include "gpu.h"
#include "format.h"
#include "serial.h"
#include "mod.h"
#include "dll.h"
#include "shell.h"

extern u64 g_peImageBase;
extern u64 g_peImageSize;

static u64 g_safeRip = 0;
static u64 g_safeRsp = 0;
static bool g_recovering = false;
static bool g_forceRecover = false;   // set by the `crash app` self test

void PanicSetRecovery(u64 entryRip, u64 cleanRsp)
{
    g_safeRip = entryRip;
    g_safeRsp = cleanRsp;
}

static const char* exc_name(u32 v)
{
    static const char* names[] = {
        "DIV0", "DEBUG", "NMI", "BREAKPOINT", "OVERFLOW", "BOUND", "INVALID_OP",
        "NO_FPU", "DOUBLE_FAULT", "FPU_OVERRUN", "INVALID_TSS", "NO_SEGMENT",
        "STACK_FAULT", "GENERAL_PROTECTION", "PAGE_FAULT", "RESERVED", "FPU_ERROR",
        "ALIGNMENT", "MACHINE_CHECK", "SIMD", "VIRTUALIZATION", "CONTROL_PROTECTION"
    };
    return v < sizeof(names) / sizeof(names[0]) ? names[v] : "UNKNOWN";
}

bool PanicTryRecover(InterruptRegs* regs)
{
    if (!regs) return false;
    if (!g_safeRip || !g_safeRsp) return false;      // no clean continuation yet
    if (g_recovering) return false;                  // fault while recovering: fatal

    // Double fault / machine check are never recoverable: the CPU state is
    // already unreliable, so go straight to the blue screen.
    if (regs->vector == 8 || regs->vector == 18) return false;

    u64 ip = regs->rip;
    NvaModule* mod = NvaModFindAddr(ip);
    bool guest = g_forceRecover ||
                 (g_peImageSize && ip >= g_peImageBase &&
                  ip < g_peImageBase + g_peImageSize) ||
                 mod != nullptr;
    if (!guest) return false;                        // fault in static core

    if (mod) NvaModFault(mod);
    serial_printf("PANIC: recoverable %s at rip=%p module=%s -> shell\n",
                  exc_name((u32)regs->vector), (void*)ip,
                  mod ? mod->name : (g_peImageSize ? "app" : "unknown"));

    // Rewrite the iretq frame.  isr_common restores the GPRs from the same
    // struct, then executes `iretq` using rip/cs/rflags/rsp/ss below.
    regs->rip    = g_safeRip;
    // iretq does not push a return address like `call` does.  The C++ ABI
    // expects rsp % 16 == 8 on function entry, so bias the clean stack top
    // by 8; otherwise fxsave's stack operand is misaligned and faults again.
    regs->rsp    = g_safeRsp - 8;
    regs->cs     = 0x08;                             // ring-0 code
    regs->ss     = 0x10;                             // ring-0 data
    regs->rflags = 0x202;                            // IF=1
    g_recovering = true;
    return true;
}

void PanicBlueScreen(InterruptRegs* regs, const char* module)
{
    u32 w = GpuWidth();
    u32 h = GpuHeight();
    u32 blue  = GpuColor(6, 48, 138);
    u32 bar   = GpuColor(3, 26, 92);
    u32 white = GpuColor(240, 242, 248);
    u32 dim   = GpuColor(150, 190, 235);
    u32 warn  = GpuColor(255, 210, 120);

    if (!w || !h || !GpuNativeWidth()) {
        // No framebuffer yet (fault during early boot): serial only.
        serial_printf("PANIC: fatal %s, no framebuffer for blue screen\n",
                      regs ? exc_name((u32)regs->vector) : "fault");
        return;
    }

    GpuResetClip();
    GpuClear(blue);
    GpuFillRect(0, 0, w, 74, bar);
    GpuFillRect(0, 74, w, 2, white);
    GpuDrawText("NOVAOS", 28, 18, white, 3);
    GpuDrawText("KERNEL FATAL ERROR", 300, 30, dim, 2);

    int y = 104;
    const int lh = 22;
    char line[200];

    if (regs) {
        format(line, sizeof(line), "*** STOP: 0x%08X (%s)",
               (u32)regs->vector, exc_name((u32)regs->vector));
        GpuDrawText(line, 28, y, warn, 2);
        y += lh + 16;

        format(line, sizeof(line), "A fatal exception occurred in %s.",
               module && module[0] ? module : "kernel core");
        GpuDrawText(line, 28, y, white, 1);
        y += lh + 8;

        format(line, sizeof(line), "RIP=%p  CS=%p  RFLAGS=%p  RSP=%p",
               (void*)regs->rip, (void*)regs->cs, (void*)regs->rflags,
               (void*)regs->rsp);
        GpuDrawText(line, 28, y, white, 1);
        y += lh;

        if (regs->vector == 14) {
            format(line, sizeof(line), "CR2=%p  ERROR=%p",
                  (void*)read_cr2(), (void*)regs->error);
            GpuDrawText(line, 28, y, white, 1);
            y += lh;
        }

        format(line, sizeof(line), "RAX=%p RBX=%p RCX=%p RDX=%p",
               (void*)regs->rax, (void*)regs->rbx, (void*)regs->rcx,
               (void*)regs->rdx);
        GpuDrawText(line, 28, y, dim, 1);
        y += lh;
        format(line, sizeof(line), "RSI=%p RDI=%p RBP=%p R8 =%p",
               (void*)regs->rsi, (void*)regs->rdi, (void*)regs->rbp,
               (void*)regs->r8);
        GpuDrawText(line, 28, y, dim, 1);
        y += lh;
        format(line, sizeof(line), "R9 =%p R10=%p R11=%p R12=%p",
               (void*)regs->r9, (void*)regs->r10, (void*)regs->r11,
               (void*)regs->r12);
        GpuDrawText(line, 28, y, dim, 1);
        y += lh;
        format(line, sizeof(line), "R13=%p R14=%p R15=%p",
               (void*)regs->r13, (void*)regs->r14, (void*)regs->r15);
        GpuDrawText(line, 28, y, dim, 1);
        y += lh + 10;

        // Module-tagged stack backtrace: return addresses that land inside a
        // loaded PE image or NOVAOS-class DLL, shown as Module+RVA.
        GpuDrawText("Module stack:", 28, y, white, 1);
        y += lh;
        u64* sp = (u64*)regs->rsp;
        int shown = 0;
        for (int i = 0; i < 96 && shown < 10 && y + lh < (int)h - 60; ++i) {
            u64 v = sp[i];
            NvaModule* m = NvaModFindAddr(v);
            if (m) {
                format(line, sizeof(line), "  %s+0x%llx", m->name,
                       (unsigned long long)(v - m->base));
                GpuDrawText(line, 28, y, dim, 1);
                y += lh;
                ++shown;
            } else if (g_peImageSize && v >= g_peImageBase &&
                       v < g_peImageBase + g_peImageSize) {
                format(line, sizeof(line), "  app+0x%llx",
                       (unsigned long long)(v - g_peImageBase));
                GpuDrawText(line, 28, y, dim, 1);
                y += lh;
                ++shown;
            }
        }
        if (shown == 0)
            GpuDrawText("(no module frames on stack)", 28, y, dim, 1);
    }

    // Classic BSOD footer, centred near the bottom of the screen.
    {
        const char* halt = "The system has been halted. Press RESET to restart.";
        int tw = GpuTextWidth(halt, 1);
        int fx = (int)w > tw ? ((int)w - tw) / 2 : 28;
        GpuDrawText(halt, fx, (int)h - 56, warn, 1);
    }
    GpuPresent();
}

extern "C" void PanicRecoveryEntry()
{
    g_recovering = false;
    g_forceRecover = false;
    // Do not call DllProcessEnd() here: the boot-time NOVAOS-class DLLs are
    // global modules and must stay mapped after a guest recovers.
    ShellPrint("*** Program terminated after a crash. Back at nova> ***\n");
    ShellRun();                         // never returns
    for (;;) cpu_halt();
}

void PanicSelfTest(bool recoverable)
{
    g_forceRecover = recoverable;
    serial_printf("PANIC: self test (%s)\n", recoverable ? "recoverable" : "fatal");
    // ud2 raises INVALID_OP (vector 6) synchronously at this RIP.  When
    // recoverable is set the handler treats it as a guest fault; otherwise
    // this RIP belongs to core code and the blue screen path is taken.
    asm volatile("ud2");
}
