// ---------------------------------------------------------------------------
// Process, thread, module, environment and synchronization
// ---------------------------------------------------------------------------
static u32  w_GetLastError() { return g_lastError; }
static void w_SetLastError(u32 e) { g_lastError = e; }

static void* w_GetCurrentProcess() { return (void*)(usize)-1; }
static void* w_GetCurrentThread() { return (void*)(usize)-2; }
static u32   w_GetCurrentProcessId() { return 1; }
static u32   w_GetCurrentThreadId() { return 1; }

static void w_ExitProcess(u32 code)
{
    if (g_exitFn) g_exitFn((int)code);
    for (;;) thread_yield();
}

// A created thread runs as a real NovaOS task.  The handle encodes a box
// containing the user function and its result.
struct ThreadBox {
    u32 (*fn)(void*);
    void* arg;
    u32 result;
    Task* task;
};
static ThreadBox* g_threads[16];
static int g_threadCount = 0;

static void thread_entry(u64 p)
{
    ThreadBox* b = (ThreadBox*)(usize)p;
    if (b && b->fn)
        b->result = b->fn(b->arg);
}

static void* thread_handle(ThreadBox* b)
{
    return (void*)(usize)(0x5000000000000000ULL | (u64)(usize)b);
}
static ThreadBox* thread_from(void* h)
{
    u64 v = (u64)(usize)h;
    if ((v & 0xFFFF000000000000ULL) != 0x5000000000000000ULL)
        return nullptr;
    return (ThreadBox*)(usize)(v & 0x0000FFFFFFFFFFFFULL);
}

static void* w_CreateThread(void* sa, usize stack, u32 (*fn)(void*), void* arg,
                            u32 flags, u32* tid)
{
    (void)sa; (void)stack; (void)flags;
    if (!fn) { seterr(87); return nullptr; }
    ThreadBox* b = (ThreadBox*)mem_alloc(sizeof(ThreadBox));
    if (!b) { seterr(8); return nullptr; }
    memset(b, 0, sizeof(*b));
    b->fn = fn;
    b->arg = arg;
    b->task = TaskCreate("pe-thread", thread_entry, (u64)(usize)b);
    if (!b->task) { seterr(8); return nullptr; }
    if (tid) *tid = (u32)b->task->id;
    if (g_threadCount < 16) g_threads[g_threadCount++] = b;
    return thread_handle(b);
}

static void w_ExitThread(u32 code)
{
    Task* t = CurrentTask();
    if (t && t != g_mainTask) {
        t->alive = false;
        for (;;) thread_yield();
    }
    w_ExitProcess(code);
}

static int w_TerminateProcess(void* proc, u32 code) { (void)proc; w_ExitProcess(code); return 1; }
static int w_TerminateThread(void* th, u32 code)
{
    ThreadBox* b = thread_from(th);
    if (b && b->task) b->task->alive = false;
    (void)code;
    return 1;
}
static int w_GetExitCodeProcess(void* proc, u32* code)
{
    (void)proc;
    if (code) *code = 0;
    return 1;
}
static int w_GetExitCodeThread(void* th, u32* code)
{
    ThreadBox* b = thread_from(th);
    if (b && code) *code = b->result;
    return 1;
}

static u32 w_WaitForSingleObject(void* h, u32 ms)
{
    (void)ms;
    ThreadBox* b = thread_from(h);
    if (b && b->task) {
        while (b->task->alive)
            thread_yield();
        return 0;                        // WAIT_OBJECT_0
    }
    return 0;                            // events/mutexes are always signaled
}
static u32 w_WaitForSingleObjectEx(void* h, u32 ms, int alertable)
{
    (void)alertable;
    return w_WaitForSingleObject(h, ms);
}
static u32 w_WaitForMultipleObjects(u32 count, void** handles, int waitAll, u32 ms)
{
    (void)waitAll;
    for (u32 i = 0; i < count; ++i) {
        ThreadBox* b = thread_from(handles ? handles[i] : nullptr);
        if (b && b->task)
            while (b->task->alive) thread_yield();
    }
    (void)ms;
    return 0;
}
static u32 w_WaitForMultipleObjectsEx(u32 count, void** handles, int waitAll,
                                      u32 ms, int alertable)
{
    (void)alertable;
    return w_WaitForMultipleObjects(count, handles, waitAll, ms);
}

static int w_SwitchToThread() { thread_yield(); return 1; }
static int w_SetThreadPriority(void* th, int prio) { (void)th; (void)prio; return 1; }
static int w_GetThreadPriority(void* th) { (void)th; return 0; }
static int w_SetPriorityClass(void* proc, u32 cls) { (void)proc; (void)cls; return 1; }
static u32 w_GetPriorityClass(void* proc) { (void)proc; return 0x20; }

static void w_GetSystemInfo(void* si)
{
    if (!si) return;
    memset(si, 0, 64);
    *(u32*)((u8*)si + 0) = 0;            // architecture: x64 (9)
    *(u32*)((u8*)si + 4) = 4096;         // page size
    *(void**)((u8*)si + 8) = (void*)0x10000;
    *(void**)((u8*)si + 16) = (void*)0x7FFFFFFF;
    *(u32*)((u8*)si + 24) = 1;
    *(u32*)((u8*)si + 28) = 0x8664;
    *(u32*)((u8*)si + 32) = 1;           // number of processors
    *(u32*)((u8*)si + 36) = 0x1000;
}
static void w_GetNativeSystemInfo(void* si) { w_GetSystemInfo(si); }

static u32 w_GetVersion() { return 0x0A000000; }
static int w_GetVersionExA(void* vi)
{
    if (vi) memset(vi, 0, 284);
    return 1;
}
static int w_GetVersionExW(void* vi) { return w_GetVersionExA(vi); }

static u32 w_SetErrorMode(u32 mode) { (void)mode; return 0; }
static int w_SetThreadErrorMode(u32 mode, u32* old) { (void)mode; if (old) *old = 0; return 1; }
static u32 w_GetThreadErrorMode() { return 0; }

static void* w_SetUnhandledExceptionFilter(void* f) { (void)f; return nullptr; }
static int w_UnhandledExceptionFilter(void* info) { (void)info; return 1; }
static int w_IsDebuggerPresent() { return 0; }
static int w_IsProcessorFeaturePresent(u32 f)
{
    return (f == 12 || f == 13 || f == 17) ? 1 : 0;
}
static void w_DebugBreak() {}
static void w_OutputDebugStringA(const char* s) { if (s) outs(s); }
static void w_OutputDebugStringW(const u16* s)
{
    char a[256];
    w2a(s, a, sizeof(a));
    outs(a);
}

static void w_GetStartupInfoA(void* si)
{
    if (!si) return;
    memset(si, 0, 104);
    *(u32*)si = 104;
}
static void w_GetStartupInfoW(void* si) { w_GetStartupInfoA(si); }

static const char* w_GetCommandLineA() { return g_exeName; }
static u16 g_cmdLineW[128];
static const u16* w_GetCommandLineW()
{
    a2w(g_exeName, g_cmdLineW, 128);
    return g_cmdLineW;
}

// Environment ---------------------------------------------------------
static char g_envNames[8][32];
static char g_envVals[8][96];
static int  g_envCount = 0;
static char g_envBlockA[1024];
static u16  g_envBlockW[1024];

static int env_find(const char* name)
{
    if (!name) return -1;
    for (int i = 0; i < g_envCount; ++i)
        if (w_stricmp(g_envNames[i], name) == 0) return i;
    return -1;
}

static u32 w_GetEnvironmentVariableA(const char* name, char* buf, u32 cap)
{
    int i = env_find(name);
    if (i < 0) { seterr(203); return 0; }
    u32 n = (u32)strlen(g_envVals[i]);
    if (buf && cap) {
        u32 c = n < cap - 1 ? n : cap - 1;
        memcpy(buf, g_envVals[i], c);
        buf[c] = 0;
    }
    return n + 1;
}
static u32 w_GetEnvironmentVariableW(const u16* name, u16* buf, u32 cap)
{
    char a[64];
    w2a(name, a, sizeof(a));
    char v[96];
    u32 n = w_GetEnvironmentVariableA(a, v, sizeof(v));
    if (!n) return 0;
    if (buf && cap) { a2w(v, buf, (int)cap); }
    return n;
}

static int w_SetEnvironmentVariableA(const char* name, const char* value)
{
    if (!name) { seterr(87); return 0; }
    int i = env_find(name);
    if (!value) {
        if (i >= 0) {
            for (int j = i; j + 1 < g_envCount; ++j) {
                strcpy(g_envNames[j], g_envNames[j + 1]);
                strcpy(g_envVals[j], g_envVals[j + 1]);
            }
            --g_envCount;
        }
        return 1;
    }
    if (i < 0) {
        if (g_envCount >= 8) { seterr(8); return 0; }
        i = g_envCount++;
    }
    strncpy(g_envNames[i], name, 31);
    g_envNames[i][31] = 0;
    strncpy(g_envVals[i], value, 95);
    g_envVals[i][95] = 0;
    return 1;
}
static int w_SetEnvironmentVariableW(const u16* name, const u16* value)
{
    char a[64], b[96];
    w2a(name, a, sizeof(a));
    if (value) w2a(value, b, sizeof(b)); else b[0] = 0;
    return w_SetEnvironmentVariableA(a, value ? b : nullptr);
}

static char* w_GetEnvironmentStringsA()
{
    int p = 0;
    for (int i = 0; i < g_envCount; ++i) {
        const char* parts[3] = { g_envNames[i], "=", g_envVals[i] };
        for (int k = 0; k < 3; ++k)
            for (const char* s = parts[k]; *s && p < (int)sizeof(g_envBlockA) - 1; ++s)
                g_envBlockA[p++] = *s;
        if (p < (int)sizeof(g_envBlockA) - 1) g_envBlockA[p++] = 0;
    }
    if (p < (int)sizeof(g_envBlockA) - 1) g_envBlockA[p++] = 0;
    return g_envBlockA;
}
static u16* w_GetEnvironmentStringsW()
{
    char* a = w_GetEnvironmentStringsA();
    a2w(a, g_envBlockW, 1024);
    return g_envBlockW;
}
static int w_FreeEnvironmentStringsA(char* p) { (void)p; return 1; }
static int w_FreeEnvironmentStringsW(u16* p) { (void)p; return 1; }

static u32 w_ExpandEnvironmentStringsA(const char* src, char* dst, u32 cap)
{
    if (!src) return 0;
    u32 n = (u32)strlen(src);
    if (dst && cap) {
        u32 c = n < cap - 1 ? n : cap - 1;
        memcpy(dst, src, c);
        dst[c] = 0;
    }
    return n + 1;
}
static u32 w_ExpandEnvironmentStringsW(const u16* src, u16* dst, u32 cap)
{
    char a[256];
    w2a(src, a, sizeof(a));
    char b[256];
    u32 n = w_ExpandEnvironmentStringsA(a, b, sizeof(b));
    if (dst && cap) a2w(b, dst, (int)cap);
    return n;
}

static int w_GetComputerNameA(char* buf, u32* size)
{
    const char* n = "NOVAOS";
    u32 len = (u32)strlen(n);
    if (buf && size && *size > len) { strcpy(buf, n); *size = len; return 1; }
    if (size) *size = len + 1;
    return 0;
}
static int w_GetComputerNameW(u16* buf, u32* size)
{
    char a[32];
    u32 cap = 32;
    if (!w_GetComputerNameA(a, &cap)) return 0;
    if (buf && size && *size >= cap) { a2w(a, buf, (int)*size); *size = cap - 1; return 1; }
    if (size) *size = cap;
    return 0;
}
static int w_GetComputerNameExA(u32 fmt, char* buf, u32* size)
{
    (void)fmt;
    return w_GetComputerNameA(buf, size);
}
static int w_GetComputerNameExW(u32 fmt, u16* buf, u32* size)
{
    (void)fmt;
    return w_GetComputerNameW(buf, size);
}
static int w_SetComputerNameA(const char* n) { (void)n; return 1; }
static int w_SetComputerNameW(const u16* n) { (void)n; return 1; }

static int w_Beep(u32 freq, u32 dur)
{
    AudioBeep(freq ? freq : 440u, dur ? dur : 200u);
    return 1;
}

// Module / library -----------------------------------------------------
static void* w_GetModuleHandleA(const char* name)
{
    if (!name || !name[0]) return g_imageBase;
    return (void*)(usize)0x7000;
}
static void* w_GetModuleHandleW(const u16* name)
{
    if (!name || !name[0]) return g_imageBase;
    return (void*)(usize)0x7000;
}
static int w_GetModuleHandleExA(u32 flags, const char* name, void** out)
{
    (void)flags;
    if (out) *out = w_GetModuleHandleA(name);
    return 1;
}
static int w_GetModuleHandleExW(u32 flags, const u16* name, void** out)
{
    (void)flags;
    if (out) *out = w_GetModuleHandleW(name);
    return 1;
}
static u32 w_GetModuleFileNameA(void* mod, char* buf, u32 cap)
{
    (void)mod;
    if (!buf || !cap) return 0;
    u32 n = (u32)strlen(g_exeName);
    u32 c = n < cap - 1 ? n : cap - 1;
    memcpy(buf, g_exeName, c);
    buf[c] = 0;
    return c;
}
static u32 w_GetModuleFileNameW(void* mod, u16* buf, u32 cap)
{
    (void)mod;
    if (!buf || !cap) return 0;
    a2w(g_exeName, buf, (int)cap);
    return (u32)wlen(buf);
}
static u32 w_GetModuleFileNameExA(void* proc, void* mod, char* buf, u32 cap)
{
    (void)proc;
    return w_GetModuleFileNameA(mod, buf, cap);
}
static u32 w_GetModuleFileNameExW(void* proc, void* mod, u16* buf, u32 cap)
{
    (void)proc;
    return w_GetModuleFileNameW(mod, buf, cap);
}
static void* w_GetProcAddress(void* mod, const char* name)
{
    (void)mod;
    return (void*)(usize)Win32Resolve(name);
}
static void* w_LoadLibraryA(const char* name)
{
    if (!name || !name[0]) return g_imageBase;
    return (void*)(usize)0x7000;
}
static void* w_LoadLibraryW(const u16* name)
{
    if (!name || !name[0]) return g_imageBase;
    return (void*)(usize)0x7000;
}
static void* w_LoadLibraryExA(const char* name, void* file, u32 flags)
{
    (void)file; (void)flags;
    return w_LoadLibraryA(name);
}
static void* w_LoadLibraryExW(const u16* name, void* file, u32 flags)
{
    (void)file; (void)flags;
    return w_LoadLibraryW(name);
}
static int w_FreeLibrary(void* mod) { (void)mod; return 1; }

// Synchronization ------------------------------------------------------
static void w_InitializeCriticalSection(void* cs) { if (cs) memset(cs, 0, 40); }
static void w_InitializeCriticalSectionEx(void* cs, u32 spin, u32 flags)
{
    (void)spin; (void)flags;
    if (cs) memset(cs, 0, 40);
}
static int w_InitializeCriticalSectionAndSpinCount(void* cs, u32 spin)
{
    (void)spin;
    if (cs) memset(cs, 0, 40);
    return 1;
}
static void w_EnterCriticalSection(void* cs) { (void)cs; }
static void w_LeaveCriticalSection(void* cs) { (void)cs; }
static void w_DeleteCriticalSection(void* cs) { (void)cs; }
static int w_TryEnterCriticalSection(void* cs) { (void)cs; return 1; }

static void w_InitializeSRWLock(void* l) { if (l) *(u64*)l = 0; }
static void w_AcquireSRWLockExclusive(void* l) { (void)l; }
static void w_AcquireSRWLockShared(void* l) { (void)l; }
static void w_ReleaseSRWLockExclusive(void* l) { (void)l; }
static void w_ReleaseSRWLockShared(void* l) { (void)l; }
static int w_TryAcquireSRWLockExclusive(void* l) { (void)l; return 1; }
static int w_TryAcquireSRWLockShared(void* l) { (void)l; return 1; }

static void w_InitOnceInitialize(void* once) { if (once) *(u64*)once = 0; }
static int w_InitOnceExecuteOnce(void* once, int (*fn)(void*, void*, void**),
                                 void* param, void** ctx)
{
    (void)once;
    if (fn) fn(once, param, ctx);
    return 1;
}
static int w_InitOnceBeginInitialize(void* once, u32 flags, int* pending, void** ctx)
{
    (void)once; (void)flags;
    if (pending) *pending = 0;
    if (ctx) *ctx = nullptr;
    return 1;
}
static int w_InitOnceComplete(void* once, u32 flags, void* ctx)
{
    (void)once; (void)flags; (void)ctx;
    return 1;
}

static void* fake_obj(u32 tag) { return (void*)(usize)(0x2000 + tag); }
static void* w_CreateMutexA(void* sa, int owner, const char* name)
{
    (void)sa; (void)owner; (void)name;
    return fake_obj(0);
}
static void* w_CreateMutexW(void* sa, int owner, const u16* name)
{
    (void)sa; (void)owner; (void)name;
    return fake_obj(0);
}
static void* w_CreateEventA(void* sa, int manual, int state, const char* name)
{
    (void)sa; (void)manual; (void)state; (void)name;
    return fake_obj(1);
}
static void* w_CreateEventW(void* sa, int manual, int state, const u16* name)
{
    (void)sa; (void)manual; (void)state; (void)name;
    return fake_obj(1);
}
static void* w_CreateSemaphoreA(void* sa, i64 initial, i64 max, const char* name)
{
    (void)sa; (void)initial; (void)max; (void)name;
    return fake_obj(2);
}
static void* w_CreateSemaphoreW(void* sa, i64 initial, i64 max, const u16* name)
{
    (void)sa; (void)initial; (void)max; (void)name;
    return fake_obj(2);
}
static void* w_OpenMutexA(u32 access, int inherit, const char* name)
{
    (void)access; (void)inherit; (void)name;
    return fake_obj(0);
}
static void* w_OpenMutexW(u32 access, int inherit, const u16* name)
{
    (void)access; (void)inherit; (void)name;
    return fake_obj(0);
}
static void* w_OpenEventA(u32 access, int inherit, const char* name)
{
    (void)access; (void)inherit; (void)name;
    return fake_obj(1);
}
static void* w_OpenEventW(u32 access, int inherit, const u16* name)
{
    (void)access; (void)inherit; (void)name;
    return fake_obj(1);
}
static int w_ReleaseMutex(void* h) { (void)h; return 1; }
static int w_ReleaseSemaphore(void* h, i64 count, i64* prev)
{
    (void)h; (void)count;
    if (prev) *prev = 0;
    return 1;
}
static int w_SetEvent(void* h) { (void)h; return 1; }
static int w_ResetEvent(void* h) { (void)h; return 1; }
static int w_PulseEvent(void* h) { (void)h; return 1; }
static void* w_CreateWaitableTimerA(void* sa, int manual, const char* name)
{
    (void)sa; (void)manual; (void)name;
    return fake_obj(3);
}
static void* w_CreateWaitableTimerW(void* sa, int manual, const u16* name)
{
    (void)sa; (void)manual; (void)name;
    return fake_obj(3);
}
static int w_SetWaitableTimer(void* h, const void* due, i64 period,
                              void* routine, void* arg, int resume)
{
    (void)h; (void)due; (void)period; (void)routine; (void)arg; (void)resume;
    return 1;
}

// ---------------------------------------------------------------------------
// Fiber local storage and the SEH/Rtl stubs imported by the MSVC static CRT.
// NovaOS has no real structured exception unwinding, so these are safe no-ops
// that keep normal (non-throwing) C++ programs running.
// ---------------------------------------------------------------------------
static void* g_fls[16];
static bool  g_flsUsed[16];

static u32 w_FlsAlloc(void (*dtor)(void*))
{
    (void)dtor;
    for (u32 i = 0; i < 16; ++i) {
        if (!g_flsUsed[i]) {
            g_flsUsed[i] = true;
            g_fls[i] = nullptr;
            return i;
        }
    }
    seterr(1450);                        // ERROR_NO_SYSTEM_RESOURCES
    return 0xFFFFFFFFu;
}
static int w_FlsFree(u32 index)
{
    if (index >= 16) return 0;
    g_flsUsed[index] = false;
    g_fls[index] = nullptr;
    return 1;
}
static void* w_FlsGetValue(u32 index)
{
    return index < 16 ? g_fls[index] : nullptr;
}
static int w_FlsSetValue(u32 index, void* value)
{
    if (index >= 16) return 0;
    g_fls[index] = value;
    return 1;
}

static void* w_EncodePointer(void* p) { return p; }
static void* w_DecodePointer(void* p) { return p; }

static void w_InitializeSListHead(void* head)
{
    if (head) memset(head, 0, 16);
}

static void w_RaiseException(u32 code, u32 flags, u32 nargs, const u64* args)
{
    (void)code; (void)flags; (void)nargs; (void)args;
}

static void w_RtlCaptureContext(void* context)
{
    if (context) memset(context, 0, 0x4D0);   // sizeof(CONTEXT) on x64
}
static void* w_RtlLookupFunctionEntry(u64 pc, u64* base, void* history)
{
    (void)pc; (void)history;
    if (base) *base = 0;
    return nullptr;
}
static void* w_RtlVirtualUnwind(u32 handlerType, u64 imageBase, u64 pc,
                                void* entry, void* context, u64* data,
                                void** frame)
{
    (void)handlerType; (void)imageBase; (void)pc; (void)entry;
    (void)context; (void)data; (void)frame;
    return nullptr;
}
static void* w_RtlPcToFileHeader(u64 pc, u64* base)
{
    (void)pc;
    if (base) *base = (u64)(usize)g_imageBase;
    return g_imageBase;
}
static void w_RtlUnwind(void* target, void* frame, void* record, void* ret)
{
    (void)target; (void)frame; (void)record; (void)ret;
}
static void w_RtlUnwindEx(void* target, void* frame, void* record, void* ret,
                          void* context, void* history)
{
    (void)target; (void)frame; (void)record; (void)ret;
    (void)context; (void)history;
}
