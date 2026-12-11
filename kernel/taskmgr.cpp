#include "taskmgr.h"
#include "tasking.h"
#include "heap.h"
#include "idt.h"
#include "cpu.h"
#include "gpu.h"
#include "format.h"
#include "serial.h"

// CPU usage is derived from cooperative scheduler slices.  A task's share is
// its slices over the total slices across all tasks (a lightweight proxy that
// needs no per-tick accounting in the timer interrupt).

static u64 total_slices()
{
    u64 total = 0;
    for (int i = 0; i < TaskCount(); ++i) {
        const Task* t = TaskAt(i);
        if (t) total += t->slices;
    }
    return total;
}

void TaskMgrReport(char* out, usize cap)
{
    if (!out || !cap) return;
    char line[160];
    usize pos = 0;
    auto emit_line = [&](const char* s) {
        usize n = strlen(s);
        if (pos + n + 1 >= cap) return;
        memcpy(out + pos, s, n);
        pos += n;
        out[pos] = 0;
    };

    int count = TaskCount();
    u64 total = total_slices();
    usize heapUsed = HeapUsed();
    usize heapCap = HeapCapacity();
    u32 pct = heapCap ? (u32)(heapUsed * 100 / heapCap) : 0;
    u64 ticks = TimerTicks();

    emit_line("+------------------------------------------------------------------------------+\n");
    emit_line("|                        NovaOS Task Manager                                   |\n");
    emit_line("+------------------------------------------------------------------------------+\n");
    format(line, sizeof(line), "| Processes: %-3d  Threads: %-3d  Uptime: %llu ticks          |\n",
           count, count, (unsigned long long)ticks);
    emit_line(line);
    format(line, sizeof(line), "| Memory: %u / %u KB (%u%% used)                       |\n",
           (u32)(heapUsed / 1024), (u32)(heapCap / 1024), pct);
    emit_line(line);
    emit_line("+------+--------------------+--------+----------+-----------+\n");
    emit_line("| PID  | Name               | State  | CPU      | Stack KB  |\n");
    emit_line("+------+--------------------+--------+----------+-----------+\n");
    int cur = CurrentTaskIndex();
    for (int i = 0; i < count; ++i) {
        const Task* t = TaskAt(i);
        if (!t) continue;
        u32 cpu = total ? (u32)(t->slices * 100 / total) : 0;
        u32 stackKb = t->stack_top > t->stack_base
                      ? (u32)((t->stack_top - t->stack_base) / 1024) : 0;
        const char* state = !t->alive ? "DEAD" :
                            (i == cur ? "RUN" : "READY");
        format(line, sizeof(line), "| %-4u | %-18s | %-6s | %3u%%     | %5u     |\n",
               (u32)t->id, t->name, state, cpu, stackKb);
        emit_line(line);
    }
    emit_line("+------+--------------------+--------+----------+-----------+\n");
    emit_line("  CPU: ");
    emit_line(CpuBrand());
    emit_line("\n  Commands: taskmgr /g (GUI)   taskmgr /k <pid> (end task)\n");
    if (!pos) out[0] = 0;
}

void TaskMgrGui()
{
    int W = GpuWidth(), H = GpuHeight();
    int x = 120, y = 80, w = W - 240, h = H - 160;
    if (w < 480) w = 480;
    if (h < 300) h = 300;
    GpuFillRoundRect(x, y, w, h, 12, 0xFF1B2430);
    GpuDrawRoundRect(x, y, w, h, 12, 0xFF4A90E2, 2);
    GpuFillRoundRect(x, y, w, 44, 12, 0xFF2C3A4B);
    GpuDrawText("NovaOS Task Manager", x + 20, y + 14, 0xFFFFFFFF, 2);

    char line[128];
    usize heapUsed = HeapUsed(), heapCap = HeapCapacity();
    format(line, sizeof(line), "Processes: %d    Memory: %u/%u KB    Uptime: %llu ticks",
           TaskCount(), (u32)(heapUsed / 1024), (u32)(heapCap / 1024),
           (unsigned long long)TimerTicks());
    GpuDrawText(line, x + 20, y + 60, 0xFFB8C4D0, 1);
    GpuDrawText("PID    Name                 State   CPU    StackKB", x + 20, y + 92,
                0xFF7FC4FF, 1);

    int count = TaskCount();
    u64 total = total_slices();
    int cur = CurrentTaskIndex();
    int rowY = y + 116;
    for (int i = 0; i < count && rowY + 20 < y + h - 20; ++i) {
        const Task* t = TaskAt(i);
        if (!t) continue;
        u32 cpu = total ? (u32)(t->slices * 100 / total) : 0;
        u32 stackKb = t->stack_top > t->stack_base
                      ? (u32)((t->stack_top - t->stack_base) / 1024) : 0;
        const char* state = !t->alive ? "DEAD" : (i == cur ? "RUN" : "READY");
        format(line, sizeof(line), "%-6u %-20s %-7s %3u%%   %5u",
               (u32)t->id, t->name, state, cpu, stackKb);
        GpuDrawText(line, x + 20, rowY, i == cur ? 0xFFFFFF66 : 0xFFD8E0EA, 1);
        rowY += 20;
    }
    GpuDrawText("Press any key to return to shell", x + 20, y + h - 30,
                0xFF8899AA, 1);
    GpuPresent();
}
