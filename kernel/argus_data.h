#pragma once

#include "types.h"

// ---------------------------------------------------------------------------
// Argus data interface
//
// The window never reads kernel globals directly.  It consumes an immutable
// ArgusSample produced by an ArgusProvider.  Today there is one provider — the
// in-kernel telemetry backend — but the same struct can be filled by a user
// mode NVP/NVL program over a shared-memory channel later, so the UI and the
// page logic stay unchanged when the source moves out of the kernel.
//
// Everything in ArgusSample is measured.  Nothing is synthesised: if the
// platform cannot report a quantity (per-core load, per-process memory), the
// field keeps its sentinel and the UI prints a dash instead of a fake number.
// ---------------------------------------------------------------------------

#define ARGUS_MAX_PROC 64
#define ARGUS_CORE_MAX 16
#define ARGUS_MAX_SERVICES 20
#define ARGUS_MAX_LINKS 8

enum ArgusProcState {
    ARGUS_PS_RUN = 0,
    ARGUS_PS_READY,
    ARGUS_PS_SLEEP,
    ARGUS_PS_DEAD,
};

struct ArgusProc {
    u32  pid;
    char name[32];
    u32  cpuPermille;      // share of scheduler yields in this window (0..1000)
    u32  slices;           // cumulative cooperative yields
    u32  state;            // ArgusProcState
    bool kernel;           // created by the kernel, not by a shell command
};

struct ArgusSample {
    // --- sampling identity ---
    u64 tick;              // timer ticks (100 Hz) when this sample was taken
    u64 uptimeSec;
    int year, month, day, hour, minute, second;

    // --- CPU ---
    u32 cpuPermille;       // scheduler load, 0..1000
    int cpuCount;          // processors in the MADT
    int cpuOnline;         // processors that reached the AP idle loop
    u32 apWakes;           // IPIs delivered to APs
    int procCount;         // rows in `procs`
    int procAlive;

    // --- memory (bytes) ---
    u64 memTotal;          // firmware-reported usable RAM
    u64 heapCapacity;      // kernel heap arena
    u64 heapUsed;

    // --- disk (bytes / ops, cumulative + per-second) ---
    u64 diskReadTotal, diskWriteTotal;
    u64 diskReadOps, diskWriteOps;
    u64 diskReadBps, diskWriteBps;
    int diskCount;

    // --- network ---
    u64 netRxTotal, netTxTotal;
    u64 netRxBps, netTxBps;
    int netUp;             // 1 when a virtio NIC is present and linked

    // --- graphics ---
    u32 gpuW, gpuH;
    u32 gpuFps;

    // --- processes ---
    ArgusProc procs[ARGUS_MAX_PROC];
};

struct ArgusService {
    char name[40];
    char detail[56];
    u8   up;               // 1 ready, 0 absent, 2 degraded
};

struct ArgusProvider {
    const char* id;                    // short machine id, e.g. "novaos-kernel"
    const char* label;                 // human label for the status bar
    void (*sample)(ArgusSample* out);  // fill one snapshot
    bool (*kill)(u32 pid);             // terminate a process (may be null)
    bool (*focus)(u32 pid);            // bring a process to the front (may be null)
};

// The built-in kernel backend.  Reads tasking / heap / blockdev / virtio_net /
// sysmem / timer / gfx3d through their public headers only.
const ArgusProvider* ArgusKernelProvider();

// Active backend used by argus.cpp.  Defaults to the kernel provider.
const ArgusProvider* ArgusProviderActive();
void ArgusSetProvider(const ArgusProvider* p);

// Live subsystem inventory, filled by the backend (drivers that actually
// initialised during boot).  Returns the number of entries written.
int ArgusServices(ArgusService* out, int cap);
