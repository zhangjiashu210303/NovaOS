#pragma once

#include "types.h"

struct InterruptRegs {
    u64 r15, r14, r13, r12, r11, r10, r9, r8;
    u64 rdi, rsi, rbp, rbx, rdx, rcx, rax;
    u64 vector;
    u64 error;
    u64 rip, cs, rflags, rsp, ss;
};

void IdtInit();
// Point the INT 0x80 gate's IST1 slot at a dedicated ring0 syscall stack.
void IdtSetSyscallStack(u64 ist1Top);
void PicInit();
void PicEoi(u8 irq);
void PitInit(u32 hz);
u64 TimerTicks();
void TimerAdvance();
void ExceptionHandler(InterruptRegs* regs);
