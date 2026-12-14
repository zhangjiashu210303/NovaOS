#include "teb.h"
#include "heap.h"
#include "tasking.h"
#include "serial.h"

// ---------------------------------------------------------------------------
// Small typed accessors into the raw TEB/PEB pages
// ---------------------------------------------------------------------------
template <typename T>
static inline T& at(u8* base, u32 off) { return *(T*)(base + off); }

static const u32 GS_BASE_MSR        = 0xC0000101;
static const u32 KERNEL_GS_BASE_MSR = 0xC0000102;
static const u32 TEB_SIZE           = sizeof(Teb);
static const u32 TLS_ARRAY_SLOTS    = 64;
static const u32 TEB_ATTACHED_MARK  = 0x16F0;  // spare byte inside the TEB

static u8*  g_peb = nullptr;
static u8*  g_params = nullptr;

// Wide strings backing the UNICODE_STRINGs in RTL_USER_PROCESS_PARAMETERS.
static u16 g_imagePathW[260];
static u16 g_cmdLineW[512];
static u16 g_dllPathW[260];
static u16 g_cwdW[260];
static u16 g_envW[1024];

static void copy_wide(u16* dst, u32 cap, const char* src)
{
    u32 i = 0;
    if (!dst || cap == 0) return;
    if (src) {
        for (; src[i] && i + 1 < cap; ++i)
            dst[i] = (u16)(u8)src[i];
    }
    dst[i] = 0;
}

static void set_unicode_string(u8* params, u32 off, const u16* buf, u32 cap)
{
    u32 chars = 0;
    if (buf) while (buf[chars] && chars < cap) ++chars;
    at<u16>(params, off) = (u16)(chars * 2);
    at<u16>(params, off + 2) = (u16)(cap * 2);
    at<u64>(params, off + 8) = (u64)(usize)buf;
}

// ---------------------------------------------------------------------------
// TlsAlloc/Fls slot namespace (value storage lives in each TEB)
// ---------------------------------------------------------------------------
static u64 g_slotBitmap = 0;

u32 TlsSlotAlloc()
{
    for (u32 i = 0; i < TLS_ARRAY_SLOTS; ++i) {
        u64 bit = 1ULL << i;
        if (!(g_slotBitmap & bit)) {
            g_slotBitmap |= bit;
            return i;
        }
    }
    return 0xFFFFFFFFu;
}

bool TlsSlotFree(u32 index)
{
    if (index >= TLS_ARRAY_SLOTS) return false;
    g_slotBitmap &= ~(1ULL << index);
    return true;
}

void* TlsSlotGet(Teb* teb, u32 index)
{
    if (!teb || index >= TLS_ARRAY_SLOTS) return nullptr;
    return (void*)(usize)at<u64>(teb->raw, TebOff::TlsSlots + index * 8);
}

bool TlsSlotSet(Teb* teb, u32 index, void* value)
{
    if (!teb || index >= TLS_ARRAY_SLOTS) return false;
    at<u64>(teb->raw, TebOff::TlsSlots + index * 8) = (u64)(usize)value;
    return true;
}

void TlsSlotClearThread(Teb* teb)
{
    if (!teb) return;
    memset(teb->raw + TebOff::TlsSlots, 0, TLS_ARRAY_SLOTS * 8);
    memset(teb->raw + TebOff::FlsSlots, 0, 8 * 8);
}

// ---------------------------------------------------------------------------
// Loader TLS (the ThreadLocalStoragePointer array used by __declspec(thread))
// ---------------------------------------------------------------------------
void* NativeTlsGet(Teb* teb, u32 index)
{
    if (!teb || index >= TLS_ARRAY_SLOTS) return nullptr;
    u64* slots = (u64*)(usize)at<u64>(teb->raw, TebOff::TlsPointer);
    return slots ? (void*)(usize)slots[index] : nullptr;
}

bool NativeTlsSet(Teb* teb, u32 index, void* value)
{
    if (!teb || index >= TLS_ARRAY_SLOTS) return false;
    u64* slots = (u64*)(usize)at<u64>(teb->raw, TebOff::TlsPointer);
    if (!slots) return false;
    slots[index] = (u64)(usize)value;
    return true;
}

// ---------------------------------------------------------------------------
// PEB / RTL_USER_PROCESS_PARAMETERS
// ---------------------------------------------------------------------------
void* PebImageBase()
{
    return g_peb ? (void*)(usize)at<u64>(g_peb, PebOff::ImageBaseAddress) : nullptr;
}

void PebSetImageBase(void* base)
{
    if (g_peb) at<u64>(g_peb, PebOff::ImageBaseAddress) = (u64)(usize)base;
}

void PebSetProcessInfo(const char* imagePath, const char* commandLine)
{
    if (!g_peb || !g_params) return;
    copy_wide(g_imagePathW, 260, imagePath ? imagePath : "PROGRAM.EXE");
    copy_wide(g_cmdLineW, 512, commandLine ? commandLine : imagePath);
    copy_wide(g_dllPathW, 260, "C:\\SYSTEM;C:\\WINDOWS");
    copy_wide(g_cwdW, 260, "C:\\");

    at<u32>(g_params, ProcParamOff::MaximumLength) = 0x478;
    at<u32>(g_params, ProcParamOff::Length) = 0x478;
    at<u64>(g_params, ProcParamOff::ConsoleHandle) = 0;
    at<u32>(g_params, ProcParamOff::ConsoleFlags) = 0;
    set_unicode_string(g_params, ProcParamOff::CurrentDirectory, g_cwdW, 260);
    set_unicode_string(g_params, ProcParamOff::DllPath, g_dllPathW, 260);
    set_unicode_string(g_params, ProcParamOff::ImagePathName, g_imagePathW, 260);
    set_unicode_string(g_params, ProcParamOff::CommandLine, g_cmdLineW, 512);
    if (!at<u64>(g_params, ProcParamOff::Environment))
        at<u64>(g_params, ProcParamOff::Environment) = (u64)(usize)g_envW;

    at<u64>(g_peb, PebOff::ProcessParameters) = (u64)(usize)g_params;
}

void PebSetCommandLine(const char* name)
{
    PebSetProcessInfo(name, name);
}

void PebSetStandardHandles(void* in, void* out, void* err)
{
    if (!g_params) return;
    at<u64>(g_params, ProcParamOff::ConsoleHandle) = (u64)(usize)out;
    at<u64>(g_params, ProcParamOff::StandardInput) = (u64)(usize)in;
    at<u64>(g_params, ProcParamOff::StandardOutput) = (u64)(usize)out;
    at<u64>(g_params, ProcParamOff::StandardError) = (u64)(usize)err;
}

u16* PebEnvironmentBuffer() { return g_envW; }
u32  PebEnvironmentCapacity() { return 1024; }

void PebSetEnvironment(const u16* block, u32 words)
{
    if (!g_params || !block) return;
    if (words > 1024) words = 1024;
    memcpy(g_envW, block, words * 2);
    at<u64>(g_params, ProcParamOff::Environment) = (u64)(usize)g_envW;
}

const u16* PebCommandLine() { return g_cmdLineW; }

static void PebCreate()
{
    if (g_peb) return;
    g_peb = (u8*)kzalloc(0x1000, 16);
    g_params = (u8*)kzalloc(0x600, 16);
    if (!g_peb || !g_params) return;
    at<u64>(g_peb, PebOff::ProcessHeap) = 0x8000;
    at<u32>(g_peb, PebOff::OSMajorVersion) = 10;
    at<u32>(g_peb, PebOff::OSMinorVersion) = 0;
    at<u32>(g_peb, PebOff::OSBuildNumber) = 19045;
    at<u32>(g_peb, PebOff::OSPlatformId) = 2;
    PebSetProcessInfo("PROGRAM.EXE", "PROGRAM.EXE");
    PebSetStandardHandles((void*)0x10, (void*)0x11, (void*)0x12);
}

// ---------------------------------------------------------------------------
// TEB
// ---------------------------------------------------------------------------
Teb* TebCurrent()
{
    return (Teb*)(usize)read_msr(GS_BASE_MSR);
}

void TebActivate(Teb* teb)
{
    if (!teb) return;
    write_msr(GS_BASE_MSR, (u64)(usize)teb);
    write_msr(KERNEL_GS_BASE_MSR, (u64)(usize)teb);
}

u32 TebThreadId(const Teb* teb)
{
    if (!teb) return 1;
    return (u32)at<u64>((u8*)teb, TebOff::ClientId + 8);
}

static Teb* TebAlloc(u64 stackLow, u64 stackHigh, u32 threadId)
{
    Teb* teb = (Teb*)kzalloc(TEB_SIZE, 16);
    if (!teb) return nullptr;
    u64* tls = (u64*)kzalloc(TLS_ARRAY_SLOTS * 8, 16);
    if (!tls) return nullptr;

    u8* p = teb->raw;
    at<u64>(p, TebOff::StackBase) = stackHigh;
    at<u64>(p, TebOff::StackLimit) = stackLow;
    at<u64>(p, TebOff::DeallocationStack) = stackLow;
    at<u64>(p, TebOff::Self) = (u64)(usize)teb;
    at<u64>(p, TebOff::EnvironmentPointer) = (u64)(usize)g_params;
    at<u64>(p, TebOff::ClientId) = 1;             // UniqueProcess
    at<u64>(p, TebOff::ClientId + 8) = threadId;  // UniqueThread
    at<u64>(p, TebOff::TlsPointer) = (u64)(usize)tls;
    at<u64>(p, TebOff::Peb) = (u64)(usize)g_peb;
    at<u32>(p, TebOff::CurrentLocale) = 0x409;    // LOCALE_USER_DEFAULT
    return teb;
}

u32 TebGetLastError()
{
    Teb* teb = TebCurrent();
    return teb ? at<u32>(teb->raw, TebOff::LastError) : 0;
}

void TebSetLastError(u32 value)
{
    Teb* teb = TebCurrent();
    if (teb) at<u32>(teb->raw, TebOff::LastError) = value;
}

// ---------------------------------------------------------------------------
// Loader TLS images
// ---------------------------------------------------------------------------
struct TlsImage {
    bool used;
    u32  index;
    void* base;
    const u8* initData;
    u32  initSize;
    u32  zeroSize;
    u32  blockSize;
    const u64* callbacks;
};

static const int MAX_TLS_IMAGES = 16;
static TlsImage g_tlsImages[MAX_TLS_IMAGES];
static u32 g_nextTlsIndex = 0;

static void* tls_block_for(Teb* teb, TlsImage& img)
{
    if (!teb || !img.used) return nullptr;
    void* block = NativeTlsGet(teb, img.index);
    if (!block) {
        block = kzalloc(img.blockSize, 16);
        if (!block) return nullptr;
        NativeTlsSet(teb, img.index, block);
    }
    if (img.initSize && img.initData)
        memcpy(block, img.initData, img.initSize);
    return block;
}

static void tls_call_callbacks(const TlsImage& img, u32 reason)
{
    if (!img.callbacks) return;
    typedef void (*TlsCallback)(void*, u32, void*);
    for (u32 i = 0; i < 32; ++i) {
        u64 fn = img.callbacks[i];
        if (!fn) break;
        ((TlsCallback)(usize)fn)(img.base, reason, nullptr);
    }
}

void TebThreadAttach(Teb* teb)
{
    // The .tls template is copied by TlsRegisterImage / TebCreate; arriving
    // threads only need the callback notification.
    if (!teb || teb->raw[TEB_ATTACHED_MARK]) return;
    for (int i = 0; i < MAX_TLS_IMAGES; ++i)
        if (g_tlsImages[i].used)
            tls_call_callbacks(g_tlsImages[i], 2 /* DLL_THREAD_ATTACH */);
    teb->raw[TEB_ATTACHED_MARK] = 1;
}

void TebThreadDetach(Teb* teb)
{
    if (!teb || !teb->raw[TEB_ATTACHED_MARK]) return;
    for (int i = 0; i < MAX_TLS_IMAGES; ++i)
        if (g_tlsImages[i].used)
            tls_call_callbacks(g_tlsImages[i], 3 /* DLL_THREAD_DETACH */);
    teb->raw[TEB_ATTACHED_MARK] = 0;
    TlsSlotClearThread(teb);
}

// A new guest image starts a fresh TLS namespace: Rust statically links .tls
// but has no TLS directory, so every image must land on entry 0 for its
// `_tls_index == 0` to be right.  The previous guest's threads are gone.
void TlsResetImages()
{
    memset(g_tlsImages, 0, sizeof(g_tlsImages));
    g_nextTlsIndex = 0;
    for (int i = 0; i < TaskCount(); ++i) {
        Task* t = TaskAt(i);
        if (!t || !t->teb) continue;
        u64* slots = (u64*)(usize)at<u64>(t->teb->raw, TebOff::TlsPointer);
        if (slots) memset(slots, 0, TLS_ARRAY_SLOTS * 8);
    }
}

void TlsRegisterImage(void* imageBase, usize imageSize,
                      u64 rawStartRva, u64 rawEndRva,
                      u64 indexRva, u64 callbacksRva,
                      u32 zeroFill)
{
    if (!imageBase)
        return;
    if (g_nextTlsIndex >= TLS_ARRAY_SLOTS) {
        serial_printf("TLS: out of indices for image %p\n", imageBase);
        return;
    }

    int slot = -1;
    for (int i = 0; i < MAX_TLS_IMAGES; ++i)
        if (!g_tlsImages[i].used) { slot = i; break; }
    if (slot < 0) {
        serial_printf("TLS: image table full\n");
        return;
    }

    if (rawStartRva >= imageSize) rawStartRva = 0;
    if (rawEndRva > imageSize) rawEndRva = imageSize;
    if (rawEndRva < rawStartRva) rawEndRva = rawStartRva;

    TlsImage& img = g_tlsImages[slot];
    img.used = true;
    img.base = imageBase;
    img.index = g_nextTlsIndex++;
    img.initSize = (u32)(rawEndRva - rawStartRva);
    img.initData = img.initSize ? (const u8*)imageBase + rawStartRva : nullptr;
    img.zeroSize = zeroFill;
    img.blockSize = img.initSize + img.zeroSize;
    if (img.blockSize == 0) img.blockSize = 1;
    img.callbacks = (callbacksRva && callbacksRva + 8 <= imageSize)
                      ? (const u64*)((const u8*)imageBase + callbacksRva)
                      : nullptr;

    // The image's _tls_index variable tells __declspec(thread) code which
    // entry of ThreadLocalStoragePointer to use.  Rust links its own .tls
    // section but (without the MSVC CRT's `_tls_used`) no TLS directory, so
    // there is no `_tls_index` to patch: its zero initialiser already selects
    // entry 0, which is what TlsResetImages guarantees this image gets.
    if (indexRva && indexRva + 4 <= imageSize)
        *(u32*)((u8*)imageBase + indexRva) = img.index;

    // Allocate a block for every live thread.  Only the loading thread gets
    // DLL_PROCESS_ATTACH now; others receive DLL_THREAD_ATTACH when their
    // trampoline activates the new TEB.
    for (int i = 0; i < TaskCount(); ++i) {
        Task* t = TaskAt(i);
        if (t && t->teb) tls_block_for(t->teb, img);
    }
    tls_call_callbacks(img, 1 /* DLL_PROCESS_ATTACH */);

    serial_printf("TLS: image %p index=%u block=%u bytes\n",
                  imageBase, img.index, img.blockSize);
}

// ---------------------------------------------------------------------------
// Public setup
// ---------------------------------------------------------------------------
// Firmware stack region discovered from the UEFI memory map.  Zero means
// "unknown", in which case a conservative estimate is used.
static u64 g_defaultStackLow = 0;
static u64 g_defaultStackHigh = 0;

void TebSetDefaultStackBounds(u64 low, u64 high)
{
    g_defaultStackLow = low;
    g_defaultStackHigh = high;
}

void TebSetCurrentStackBounds(u64 low, u64 high)
{
    Teb* teb = TebCurrent();
    if (!teb)
        return;
    *(u64*)(teb->raw + TebOff::StackBase) = high;
    *(u64*)(teb->raw + TebOff::StackLimit) = low;
}

void TebInitSystem(u64 currentRsp)
{
    PebCreate();
    u64 stackLow = 0;
    u64 stackHigh = 0;
    if (g_defaultStackHigh > g_defaultStackLow + 0x10000) {
        stackLow = g_defaultStackLow;
        stackHigh = g_defaultStackHigh;
    } else {
        stackLow = currentRsp > 0x20000 ? currentRsp - 0x10000 : 0;
        stackHigh = currentRsp;
        serial_printf("TEB: stack bounds unknown, estimating low=%p high=%p\n",
                      (void*)stackLow, (void*)stackHigh);
    }
    Teb* teb = TebAlloc(stackLow, stackHigh, 1);
    if (!teb) {
        serial_printf("TEB: allocation failed\n");
        return;
    }
    TebActivate(teb);
    teb->raw[TEB_ATTACHED_MARK] = 1;    // main thread is attached implicitly
    serial_printf("TEB: main teb=%p peb=%p params=%p\n",
                  (void*)teb, (void*)g_peb, (void*)g_params);
}

Teb* TebCreate(u64 stackBase, u64 stackTop, u32 threadId)
{
    Teb* teb = TebAlloc(stackBase, stackTop, threadId);
    if (!teb) return nullptr;
    for (int i = 0; i < MAX_TLS_IMAGES; ++i)
        if (g_tlsImages[i].used) tls_block_for(teb, g_tlsImages[i]);
    return teb;
}
