#include "tasking.h"
#include "gdt.h"
#include "keyboard.h"
#include "mouse.h"
#include "heap.h"
#include "serial.h"
#include "format.h"
#include "idt.h"

static const int MAX_TASKS = 64;
// Reuse the slot of a finished thread (see TaskCreate).
static const bool kReuseSlots = false;
// Default thread stack.  Rust's std passes 0 (the platform default) for every
// std::thread, and rustc's own default is 2 MiB: 64 KiB overflowed silently
// (the kernel has no guard pages) and trampled the heap next to it.
static const u64 STACK_SIZE = 1024 * 1024;
static Task g_tasks[MAX_TASKS];
static int g_count = 0;
static int g_current = 0;
static u64 g_nextId = 1;
static bool g_ready = false;

extern "C" void TaskTrampoline();

// Interrupts only keep time and collect input.  Task switching happens in
// thread_yield() through context_switch(), which restores a task's stack.
extern "C" u64 interrupt_dispatch(InterruptRegs* regs)
{
    if (regs->vector < 32) {
        ExceptionHandler(regs);              // does not return
        return (u64)(usize)regs;
    }
    if (regs->vector == 0x20) {
        TimerAdvance();
        PicEoi(0);
    } else if (regs->vector == 0x21) {
        KeyboardIrq();
        PicEoi(1);
    } else if (regs->vector == 0x2C) {
        MouseIrq();
        PicEoi(12);
    } else if (regs->vector >= 0x20 && regs->vector < 0x30) {
        PicEoi((u8)(regs->vector - 0x20));
    }
    return (u64)(usize)regs;
}

void TaskTrampoline()
{
    Task* self = CurrentTask();
    // A brand-new task reaches here via context_switch without passing through
    // thread_yield's TebActivate, so GS_BASE still points at the previous
    // thread's TEB.  Activate our own TEB before any guest code (notably Rust's
    // thread-local `set_current`) runs, otherwise all threads share one TLS.
    if (self && self->teb) { TebActivate(self->teb); TebThreadAttach(self->teb); }
    if (self) {
        u64 gs = 0; __asm__ volatile("movq %%gs:0, %0" : "=r"(gs));
        serial_printf("TRAMP id=%u teb=%p gsbase=%p ldrslots=%p\n", (u32)self->id,
                      (void*)self->teb, (void*)read_msr(0xC0000101u), (void*)gs);
        u64* ldr = (u64*)(usize)*(u64*)((u8*)self->teb + 0x58);
        serial_printf("  ldrtls=%p [0]=%p [1]=%p [2]=%p [3]=%p\n", (void*)ldr,
                      ldr ? (void*)(usize)ldr[0] : nullptr, ldr ? (void*)(usize)ldr[1] : nullptr,
                      ldr ? (void*)(usize)ldr[2] : nullptr, ldr ? (void*)(usize)ldr[3] : nullptr);
        for (u32 i = 0; i < 64; ++i) {
            void* v = TlsSlotGet(self->teb, i);
            if (v) serial_printf("  slot%u=%p\n", i, v);
        }
    }
    if (self && self->entry)
        self->entry(self->arg);
    if (self && self->teb) TebThreadDetach(self->teb);
    if (self)
        self->alive = false;
    for (;;)
        thread_yield();
}

void SchedulerInit()
{
    memset(g_tasks, 0, sizeof(g_tasks));
    g_count = 0;
    g_current = 0;
    Task* boot = &g_tasks[g_count++];
    boot->id = 1;
    boot->rsp = 0;
    boot->stack_top = get_rsp();
    boot->stack_base = boot->stack_top > 0x10000 ? boot->stack_top - 0x10000 : 0;
    boot->alive = true;
    boot->started = true;
    boot->stack_size = 0x10000;
    strcpy(boot->name, "kernel-main");
    g_nextId = 2;
    TebInitSystem(get_rsp());
    boot->teb = TebCurrent();
    fxsave(boot->fx);
    g_ready = true;
    serial_printf("Scheduler: main task registered\n");
}

Task* TaskCreate(const char* name, TaskEntry entry, u64 arg, u64 stackSize)
{
    u64 size = stackSize ? stackSize : STACK_SIZE;
    if (size < 16 * 1024) size = 16 * 1024;
    if (size > 1024 * 1024) size = 1024 * 1024;
    u64 flags = irq_save();
    // Reuse the slot (and the stack) of a finished thread.  An app that starts one
    // thread per background job (PhotoCraft) would otherwise exhaust the table in
    // one session: threads are never reaped, and this kernel's kfree is a no-op, so
    // a fresh 64 KiB stack per thread would leak as well.
    int slot = -1;
    u64 reuseBase = 0, reuseSize = 0;
    for (int i = 1; i < g_count && kReuseSlots; ++i) {
        if (!g_tasks[i].alive) {
            slot = i;
            reuseBase = g_tasks[i].stack_base;
            reuseSize = g_tasks[i].stack_size;
            break;
        }
    }
    if (slot < 0) {
        if (g_count >= MAX_TASKS) {
            irq_restore(flags);
            return nullptr;
        }
        slot = g_count++;
    }
    Task* t = &g_tasks[slot];
    memset(t, 0, sizeof(*t));
    t->id = g_nextId++;
    if (reuseBase && reuseSize >= size) {
        t->stack_base = reuseBase;
        t->stack_size = reuseSize;
    } else {
        t->stack_base = (u64)(usize)kmalloc_aligned((usize)size, 16);
        if (!t->stack_base) {
            t->alive = false;
            irq_restore(flags);
            return nullptr;
        }
        t->stack_size = size;
    }
    u64 stackLen = t->stack_size;
    // x64 ABI: rsp % 16 == 8 on function entry.  context_switch's final RET
    // lands exactly at stack_top, so leave an 8-byte offset from the page.
    t->stack_top = t->stack_base + stackLen - 8;
    t->entry = entry;
    t->arg = arg;
    t->alive = true;
    t->started = false;
    if (name)
        strncpy(t->name, name, 31);

    // Frame consumed by context_switch: FLAGS, r15, r14, r13, r12, rbx, rbp, RET.
    u64* sp = (u64*)t->stack_top;
    *--sp = (u64)(usize)&TaskTrampoline;
    *--sp = 0;                  // rbp
    *--sp = 0;                  // rbx
    *--sp = 0;                  // r12
    *--sp = 0;                  // r13
    *--sp = 0;                  // r14
    *--sp = 0;                  // r15
    *--sp = 0x202;              // RFLAGS (IF set)
    t->rsp = (u64)(usize)sp;
    fxsave(t->fx);
    t->teb = TebCreate(t->stack_base, t->stack_top, (u32)t->id);
    // Diagnostic: a fresh task must see its own zero-based loader TLS blocks.
    if (t->teb) {
        u64* slots = (u64*)(usize)*(u64*)((u8*)t->teb + 0x58);
        serial_printf("TLSDBG task %u teb=%p b=%p %p %p %p (parent teb=%p)\n",
                      (u32)t->id, (void*)t->teb,
                      slots ? (void*)(usize)slots[0] : nullptr,
                      slots ? (void*)(usize)slots[1] : nullptr,
                      slots ? (void*)(usize)slots[2] : nullptr,
                      slots ? (void*)(usize)slots[3] : nullptr,
                      (void*)TebCurrent());
    }
    irq_restore(flags);
    serial_printf("Scheduler: task %u '%s'\n", (u32)t->id, t->name);
    return t;
}

void thread_yield()
{
    if (!g_ready || g_count < 2)
        return;
    // Periodic scheduler dump (every ~2 s) to trace stalled worker threads.
    {
        static u64 last = 0;
        u64 now = TimerTicks();
        if (now - last > 200) {
            last = now;
            serial_printf("[sched] t=%u cur=%d:", (unsigned)now, g_current);
            for (int i = 0; i < g_count; ++i)
                if (g_tasks[i].alive)
                    serial_printf(" %d:%s/%u", i, g_tasks[i].name, (unsigned)g_tasks[i].slices);
            serial_printf("\n");
        }
    }
    Task* cur = &g_tasks[g_current];
    int next = g_current;
    for (int step = 0; step < g_count; ++step) {
        next = (next + 1) % g_count;
        if (g_tasks[next].alive)
            break;
    }
    if (next == g_current)
        return;
    ++cur->slices;
    g_current = next;
    Task* nxt = &g_tasks[next];
    GdtTss()->rsp0 = nxt->stack_top;
    if (nxt->teb) TebActivate(nxt->teb);
    fxsave(cur->fx);
    fxrstor(nxt->fx);
    context_switch(&cur->rsp, nxt->rsp);
}

bool TaskWait(Task* t, u32 maxYields)
{
    u32 idleSpins = 0;
    while (t && t->alive) {
        u64 before = TimerTicks();
        thread_yield();
        if (TimerTicks() == before) {
            if (maxYields && ++idleSpins > maxYields) return false;
        } else {
            idleSpins = 0;
        }
    }
    return true;
}

Task* CurrentTask() { return g_ready ? &g_tasks[g_current] : nullptr; }
int CurrentTaskIndex() { return g_current; }
int TaskCount() { return g_count; }
Task* TaskAt(int index) { return (index >= 0 && index < g_count) ? &g_tasks[index] : nullptr; }

void SchedulerDump(char* out, usize cap)
{
    char line[128];
    usize pos = 0;
    out[0] = 0;
    for (int i = 0; i < g_count; ++i) {
        Task* t = &g_tasks[i];
        format(line, sizeof(line), "%c%d %-12s %6llu slices %s\n",
               i == g_current ? '>' : ' ', (u32)t->id, t->name,
               (unsigned long long)t->slices, t->alive ? "RUN" : "DEAD");
        usize n = strlen(line);
        if (pos + n + 1 >= cap)
            break;
        memcpy(out + pos, line, n);
        pos += n;
        out[pos] = 0;
    }
}
