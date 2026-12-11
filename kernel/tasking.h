#pragma once

#include "types.h"
#include "idt.h"
#include "teb.h"

typedef void (*TaskEntry)(u64 arg);

struct Task {
    u64 id;
    u64 rsp;
    u64 stack_base;
    u64 stack_top;
    Teb* teb;
    alignas(16) u8 fx[512];
    char name[32];
    TaskEntry entry;
    u64 arg;
    u64 slices;
    u32 exitCode;
    bool alive;
    bool started;
};

void SchedulerInit();
Task* TaskCreate(const char* name, TaskEntry entry, u64 arg = 0,
                 u64 stackSize = 0);
Task* CurrentTask();
int  CurrentTaskIndex();
int  TaskCount();
Task* TaskAt(int index);
// Mark a task dead so the scheduler no longer runs it.  Returns false for an
// invalid id, a dead task, or an attempt to terminate the current task.
bool TaskTerminate(u64 id);
// Cooperatively yield until `t` finishes or the yield budget is exhausted.
// maxYields == 0 means wait indefinitely.
bool TaskWait(Task* t, u32 maxYields = 0);
void SchedulerDump(char* out, usize cap);
extern "C" void thread_yield();
