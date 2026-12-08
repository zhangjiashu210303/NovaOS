#pragma once

#include "types.h"
#include "idt.h"

// Real IA-32e privilege-ring probe.  Enters CPL 1 or 2 with IRETQ, runs a
// payload there, and returns to ring 0 through the INT 0x80 trap gate.
struct RingProbeResult {
    u32 targetRing;      // requested CPL (1 or 2)
    u32 observedCpl;     // CS&3 captured inside the outer ring
    u32 syscallCpl;      // CPL echoed by the kernel via SYS_GETCPL
    u32 faultVector;     // vector if the payload faulted, else 0
    u32 faultCpl;        // CPL at which the fault occurred
    bool entered;        // IRETQ reached the outer ring
    bool syscallOk;      // INT 0x80 gate worked from the outer ring
    bool isolationOk;    // CPL0-only CLI was rejected with #GP at CPL>0
};

// Dispatcher for INT 0x80 from outer rings.  Returns true if it handled the
// vector (caller must NOT continue normal IRQ processing).
bool RingSyscall(struct InterruptRegs* regs);
// Fault containment: if a low-privilege payload faulted, record it and
// longjmp back to the probe driver.  Returns false for ring-0 faults.
bool RingHandleFault(struct InterruptRegs* regs);
// Run the probe.  `expectFault` runs the CPL0-only CLI payload instead of the
// benign one.  Never halts the kernel on an outer-ring fault.
void RingProbe(int ring, bool expectFault, RingProbeResult* out);
// Current CPL of the caller (live CS&3).
u32  RingCurrentCpl();
