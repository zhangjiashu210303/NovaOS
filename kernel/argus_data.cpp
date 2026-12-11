#include "argus_data.h"

#include "ata.h"
#include "audio.h"
#include "blockdev.h"
#include "gfx3d.h"
#include "gpu.h"
#include "heap.h"
#include "idt.h"
#include "net.h"
#include "smp.h"
#include "sysmem.h"
#include "tasking.h"
#include "usb.h"
#include "virtio_net.h"
#include "volume.h"
#include "wifi.h"
#include "format.h"

// ---------------------------------------------------------------------------
// Kernel backend for Argus.
//
// This file is the only place where the window's data model touches kernel
// internals.  Swapping in a NVP/NVL provider means writing one more file with
// the same ArgusProvider shape; neither argus.cpp nor the renderer change.
// ---------------------------------------------------------------------------

static void ArgusSampleKernel(ArgusSample* out);
static bool ArgusKillKernel(u32 pid);

static const ArgusProvider g_kernelProvider = {
    "novaos-kernel",
    "NovaOS 内核遥测",
    &ArgusSampleKernel,
    &ArgusKillKernel,
    nullptr,
};

static const ArgusProvider* g_active = &g_kernelProvider;

const ArgusProvider* ArgusKernelProvider() { return &g_kernelProvider; }
const ArgusProvider* ArgusProviderActive() { return g_active; }
void ArgusSetProvider(const ArgusProvider* p)
{
    if (p && p->sample)
        g_active = p;
}

// --- helpers --------------------------------------------------------------
static void copy_str(char* dst, usize cap, const char* src)
{
    if (!dst || !cap)
        return;
    usize i = 0;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = 0;
}

static bool name_has(const char* s, const char* needle)
{
    if (!s || !needle)
        return false;
    for (; *s; ++s) {
        const char* a = s;
        const char* b = needle;
        while (*a && *b && *a == *b) { ++a; ++b; }
        if (!*b)
            return true;
    }
    return false;
}

static u64 rate_per_sec(u64 delta, u64 deltaTicks)
{
    if (deltaTicks == 0)
        return 0;
    return delta * 100 / deltaTicks;   // timer runs at 100 Hz
}

// --- previous-sample state ------------------------------------------------
struct PrevProc {
    u32 pid;
    u32 slices;
};

static u64 g_prevTick = 0;
static u64 g_prevDiskR = 0, g_prevDiskW = 0;
static u64 g_prevNetRx = 0, g_prevNetTx = 0;
static u64 g_prevFrames = 0;
static PrevProc g_prevProc[ARGUS_MAX_PROC];
static int g_prevProcCount = 0;

void ArgusSampleKernel(ArgusSample* out)
{
    if (!out)
        return;

    // Zero first: every field is either measured below or stays at its sentinel.
    u8* raw = (u8*)out;
    for (usize i = 0; i < sizeof(ArgusSample); ++i)
        raw[i] = 0;

    u64 tick = TimerTicks();
    out->tick = tick;
    out->uptimeSec = tick / 100;

    SystemTime now;
    SystemClockNow(&now);
    out->year = now.year; out->month = now.month; out->day = now.day;
    out->hour = now.hour; out->minute = now.minute; out->second = now.second;

    // --- memory ---
    out->memTotal     = SystemMemoryBytes();
    out->heapCapacity = (u64)HeapCapacity();
    out->heapUsed     = (u64)HeapUsed();

    // --- cpu topology ---
    out->cpuCount  = SmpCpuCount();
    out->cpuOnline = SmpOnlineCount();
    out->apWakes   = SmpApWakeCount();

    // --- storage ---
    out->diskCount = BdCount();
    u64 dr = 0, dw = 0, dro = 0, dwo = 0;
    BdStats(&dr, &dw, &dro, &dwo);
    out->diskReadTotal = dr;  out->diskWriteTotal = dw;
    out->diskReadOps   = dro; out->diskWriteOps   = dwo;

    // --- network ---
    u64 rxp = 0, txp = 0, rxb = 0, txb = 0;
    VirtioNetStats(&rxp, &txp, &rxb, &txb);
    out->netRxTotal = rxb;
    out->netTxTotal = txb;
    out->netUp      = (rxb || txb || txp) ? 1 : 0;

    // --- graphics ---
    out->gpuW = GpuWidth();
    out->gpuH = GpuHeight();

    // --- processes ---
    int n = TaskCount();
    u32 totalDelta = 0;
    u32 idleDelta  = 0;
    int alive = 0;
    int written = 0;

    for (int i = 0; i < n && written < ARGUS_MAX_PROC; ++i) {
        Task* t = TaskAt(i);
        if (!t || !t->alive)
            continue;

        u32 prev = 0;
        for (int k = 0; k < g_prevProcCount; ++k) {
            if (g_prevProc[k].pid == (u32)t->id) { prev = g_prevProc[k].slices; break; }
        }
        u32 delta = (u32)t->slices > prev ? (u32)t->slices - prev : 0;

        ArgusProc* p = &out->procs[written];
        p->pid    = (u32)t->id;
        p->slices = (u32)t->slices;
        copy_str(p->name, sizeof(p->name), t->name);
        p->kernel = true;
        p->state  = (CurrentTask() == t) ? ARGUS_PS_RUN : ARGUS_PS_READY;
        p->cpuPermille = 0;      // filled after the totals are known

        totalDelta += delta;
        if (name_has(t->name, "idle"))
            idleDelta += delta;
        ++alive;
        ++written;
    }

    // The shell main loop is not a scheduler task; show it as the foreground
    // execution context so the table is not just background workers.
    if (written < ARGUS_MAX_PROC) {
        ArgusProc* p = &out->procs[written++];
        p->pid = 0;
        copy_str(p->name, sizeof(p->name), "nova-shell");
        p->kernel = true;
        p->state  = ARGUS_PS_RUN;
        ++alive;
    }

    out->procCount = written;
    out->procAlive = alive;

    // Per-process share of the non-idle scheduler work.  The idle worker is
    // a spin-yield loop, not application work, so it must not dilute every
    // other row to 1/N.
    u32 busyTotal = totalDelta > idleDelta ? totalDelta - idleDelta : 0;
    for (int i = 0; i < written; ++i) {
        ArgusProc* p = &out->procs[i];
        if (p->pid == 0 || name_has(p->name, "idle"))
            continue;
        for (int k = 0; k < g_prevProcCount; ++k) {
            if (g_prevProc[k].pid != p->pid)
                continue;
            u32 delta = p->slices > g_prevProc[k].slices
                            ? p->slices - g_prevProc[k].slices : 0;
            p->cpuPermille = busyTotal ? (u32)((u64)delta * 1000 / busyTotal) : 0;
            break;
        }
    }

    // --- rates need a previous sample ---
    u64 dt = (g_prevTick && tick > g_prevTick) ? tick - g_prevTick : 0;
    if (dt) {
        out->diskReadBps  = rate_per_sec(dr  >= g_prevDiskR ? dr  - g_prevDiskR : 0, dt);
        out->diskWriteBps = rate_per_sec(dw  >= g_prevDiskW ? dw  - g_prevDiskW : 0, dt);
        out->netRxBps     = rate_per_sec(rxb >= g_prevNetRx ? rxb - g_prevNetRx : 0, dt);
        out->netTxBps     = rate_per_sec(txb >= g_prevNetTx ? txb - g_prevNetTx : 0, dt);

        u64 frames = Gfx3dFrames();
        u64 df = frames >= g_prevFrames ? frames - g_prevFrames : 0;
        out->gpuFps = (u32)rate_per_sec(df, dt);

        // Scheduler load: cooperative yields per tick, idle worker excluded.
        u32 busy = totalDelta > idleDelta ? totalDelta - idleDelta : 0;
        u64 permille = (u64)busy * 1000 / dt;
        if (permille > 1000) permille = 1000;
        out->cpuPermille = (u32)permille;
    }

    // --- remember this sample ---
    g_prevTick  = tick;
    g_prevDiskR = dr;  g_prevDiskW = dw;
    g_prevNetRx = rxb; g_prevNetTx = txb;
    g_prevFrames = Gfx3dFrames();

    g_prevProcCount = 0;
    for (int i = 0; i < out->procCount && g_prevProcCount < ARGUS_MAX_PROC; ++i) {
        if (out->procs[i].pid == 0)
            continue;
        g_prevProc[g_prevProcCount].pid    = out->procs[i].pid;
        g_prevProc[g_prevProcCount].slices = out->procs[i].slices;
        ++g_prevProcCount;
    }
}

bool ArgusKillKernel(u32 pid)
{
    if (pid == 0)
        return false;
    return TaskTerminate(pid);
}

// ---------------------------------------------------------------------------
// Live subsystem inventory (services page).
// ---------------------------------------------------------------------------
int ArgusServices(ArgusService* out, int cap)
{
    if (!out || cap <= 0)
        return 0;
    int n = 0;
    char buf[64];

    auto add = [&](const char* name, const char* detail, u8 up) {
        if (n >= cap) return;
        copy_str(out[n].name, sizeof(out[n].name), name);
        copy_str(out[n].detail, sizeof(out[n].detail), detail);
        out[n].up = up;
        ++n;
    };

    add("任务调度器", "协作式 · 100 Hz tick", TaskCount() > 0 ? 1 : 0);

    format(buf, sizeof(buf), "%d 台在线 / %d 核", SmpOnlineCount(), SmpCpuCount());
    add("SMP 多核", buf, SmpOnlineCount() > 1 ? 1 : (SmpCpuCount() ? 2 : 0));

    format(buf, sizeof(buf), "%d 个块设备", BdCount());
    add("块设备层", buf, BdCount() > 0 ? 1 : 0);

    format(buf, sizeof(buf), "%d 个 ATA 通道", AtaDeviceCount());
    add("ATA / AHCI", buf, AtaDeviceCount() > 0 ? 1 : 0);

    format(buf, sizeof(buf), "%d 个已挂载卷", VolCount());
    add("卷管理器", buf, VolCount() > 0 ? 1 : 0);

    int vols = VolCount();
    for (int i = 0; i < vols && i < 6; ++i) {
        const Volume* v = VolInfo(i);
        if (!v || !v->mounted) continue;
        const char* fs = "未知";
        switch (v->fsType) {
        case FS_FAT32:   fs = "FAT32";   break;
        case FS_NTFS:    fs = "NTFS";    break;
        case FS_REFS:    fs = "ReFS";    break;
        case FS_EXFAT:   fs = "exFAT";   break;
        case FS_ISO9660: fs = "ISO9660"; break;
        case FS_FLOPPY:  fs = "FAT12";   break;
        case FS_BOOTFS:  fs = "BOOTFS";  break;
        case FS_RAM:     fs = "RAM";     break;
        default: break;
        }
        u32 ss = 512;
        const BlockDevice* bd = (v->bd >= 0) ? BdInfo(v->bd) : nullptr;
        if (bd && bd->sectorSize)
            ss = bd->sectorSize;
        u64 bytes = v->totalSectors * (u64)ss;
        u64 gb10 = bytes / (1024ULL * 1024 * 1024 / 10);   // 0.1 GB units
        format(buf, sizeof(buf), "%s  %llu.%llu GB%s", fs, gb10 / 10, gb10 % 10,
               v->writable ? " · 可写" : " · 只读");
        char letter[4];
        letter[0] = (char)v->driveLetter;
        letter[1] = 0;
        char label[40];
        format(label, sizeof(label), "卷 %s:", letter);
        add(label, buf, 1);
    }

    format(buf, sizeof(buf), "%d 个网络设备", NetDeviceCount());
    add("网络协议栈", buf, NetDeviceCount() > 0 ? 1 : 0);

    format(buf, sizeof(buf), "%s", WifiHardwarePresent() ? "硬件就绪" : "未检测到");
    add("Wi-Fi 802.11", buf, WifiHardwarePresent() ? 1 : 0);

    format(buf, sizeof(buf), "%d 个 xHCI 控制器", UsbXhciCount());
    add("USB", buf, UsbXhciCount() > 0 ? 1 : 0);

    add("音频", AudioReady() ? AudioDeviceName() : "未初始化",
        AudioReady() ? 1 : 0);

    format(buf, sizeof(buf), "%d 个显示模式", GopModeCount());
    add("图形输出 (GOP)", buf, GopModeCount() > 0 ? 1 : 0);

    format(buf, sizeof(buf), "%u 帧", Gfx3dFrames());
    add("3D 光栅器", buf, 1);

    format(buf, sizeof(buf), "%u MiB 可用", SystemMemoryMb());
    add("物理内存", buf, SystemMemoryMb() ? 1 : 0);

    return n;
}
