#pragma once

#include "types.h"
#include "idt.h"

// ---------------------------------------------------------------------------
// Crash handling: recover guest/module faults, blue-screen fatal kernel ones.
//
// The ISR stub saves a full InterruptRegs on the stack and restores it with
// iretq on return.  Rewriting regs->rip/rsp/cs/ss/rflags therefore relocates
// the post-iretq continuation: a fault inside a PE image or a NOVAOS-class
// DLL can be redirected to a clean shell stack instead of halting the whole
// machine.  Faults in statically linked core code (or a second fault while
// already recovering) get the blue screen.
// ---------------------------------------------------------------------------

// Record the clean continuation used for recovery (shell entry + stack top).
void PanicSetRecovery(u64 entryRip, u64 cleanRsp);

// Called from ExceptionHandler.  Returns true when regs was rewritten and the
// caller should simply return (the ISR will iretq to the recovery entry).
bool PanicTryRecover(InterruptRegs* regs);

// Render the classic blue screen for a fatal kernel fault, then halt.
void PanicBlueScreen(InterruptRegs* regs, const char* module);

// iretq target after a recoverable fault.  Re-enters the shell on a clean
// stack so the crashed program's frames are discarded.
extern "C" void PanicRecoveryEntry();

// Self test used by the `crash` shell command.  `recoverable` simulates a
// guest fault; otherwise the resulting fault is treated as fatal.
void PanicSelfTest(bool recoverable);
