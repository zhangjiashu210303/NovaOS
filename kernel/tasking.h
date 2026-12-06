#pragma once

#include "types.h"
#include "idt.h"

typedef void (*TaskEntry)(u64 arg);

struct Task {
    u64 id;
    u64 rsp;
    u64 stack_base;
    u64 stack_top;
    alignas(16) u8 fx[512];
    char name[32];
    TaskEntry entry;
    u64 arg;
    u64 slices;
    bool alive;
    bool started;
};

void SchedulerInit();
Task* TaskCreate(const char* name, TaskEntry entry, u64 arg = 0);
Task* CurrentTask();
int  CurrentTaskIndex();
int  TaskCount();
Task* TaskAt(int index);
void SchedulerDump(char* out, usize cap);
extern "C" void thread_yield();
