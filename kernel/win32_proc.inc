// ---------------------------------------------------------------------------
// Process, thread, module, environment and synchronization
// ---------------------------------------------------------------------------
static u32  w_GetLastError()
{
    Teb* teb = TebCurrent();
    return teb ? TebGetLastError() : g_lastError;
}
static void w_SetLastError(u32 e)
{
    g_lastError = e;
    TebSetLastError(e);
}

static void* w_GetCurrentProcess() { return (void*)(usize)-1; }
static void* w_GetCurrentThread() { return (void*)(usize)-2; }
// Pseudo-handles -1/-2 above are Windows-legal; the IDs below are real.
static u32   w_GetCurrentProcessId()
{
    Task* t = CurrentTask();
    return t ? (u32)t->id : 1u;
}
static u32   w_GetCurrentThreadId() { return TebThreadId(TebCurrent()); }
static int   w_IsThreadAFiber() { return 0; }

static void w_ExitProcess(u32 code)
{
    if (g_exitFn) g_exitFn((int)code);
    for (;;) thread_yield();
}

// A created thread runs as a real NovaOS task with its own TEB, TLS blocks
// and FPU state.  The handle encodes a box holding the entry and its result.
struct ThreadBox {
    u32 (*fn)(void*);
    void* arg;
    volatile u32 result;
    Task* task;
    volatile int finished;
    u32 id;
};
// Threads started by the app, for ExitThread/GetExitCodeThread.  Grown on demand:
// PhotoCraft starts one thread per background job, and the table used to stop
// tracking after 16.
static ThreadBox** g_threads = nullptr;
static int g_threadCount = 0;
static int g_threadCap = 0;

static void thread_track(ThreadBox* b)
{
    if (g_threadCount >= g_threadCap) {
        int cap = g_threadCap ? g_threadCap * 2 : 64;
        ThreadBox** n = (ThreadBox**)mem_alloc((usize)cap * sizeof(ThreadBox*));
        if (!n) return;                       // untracked: the thread still runs
        if (g_threads)
            memcpy(n, g_threads, (usize)g_threadCount * sizeof(ThreadBox*));
        g_threads = n;
        g_threadCap = cap;
    }
    g_threads[g_threadCount++] = b;
}
static void fls_destruct_all();

static void thread_entry(u64 p)
{
    ThreadBox* b = (ThreadBox*)(usize)p;
    if (b && b->fn)
        b->result = b->fn(b->arg);
    if (b) b->finished = 1;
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
    (void)sa; (void)flags;               // CREATE_SUSPENDED is not supported
    serial_printf("THREADSPAWN ra0=%p ra1=%p ra2=%p\n",
                  __builtin_return_address(0), __builtin_return_address(1),
                  __builtin_return_address(2));
    if (!fn) { seterr(87); return nullptr; }
    ThreadBox* b = (ThreadBox*)mem_alloc(sizeof(ThreadBox));
    if (!b) { seterr(8); return nullptr; }
    memset(b, 0, sizeof(*b));
    b->fn = fn;
    b->arg = arg;
    b->task = TaskCreate("pe-thread", thread_entry, (u64)(usize)b, stack);
    if (!b->task) { seterr(8); return nullptr; }
    b->id = (u32)b->task->id;
    if (tid) *tid = b->id;
    thread_track(b);
    return thread_handle(b);
}

static void w_ExitThread(u32 code)
{
    Task* t = CurrentTask();
    if (t && t != g_mainTask) {
        for (int i = 0; i < g_threadCount; ++i)
            if (g_threads[i] && g_threads[i]->task == t) {
                g_threads[i]->result = code;
                g_threads[i]->finished = 1;
            }
        t->exitCode = code;
        fls_destruct_all();
        TebThreadDetach(t->teb);
        t->alive = false;
        for (;;) thread_yield();
    }
    w_ExitProcess(code);
}

static int w_TerminateProcess(void* proc, u32 code) { (void)proc; w_ExitProcess(code); return 1; }
static int w_TerminateThread(void* th, u32 code)
{
    ThreadBox* b = thread_from(th);
    if (!b || !b->task) { seterr(6); return 0; }
    b->result = code;
    b->finished = 1;
    b->task->exitCode = code;
    b->task->alive = false;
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
    if (!b || !code) { seterr(6); return 0; }
    *code = b->finished ? b->result : 259;  // STILL_ACTIVE
    return 1;
}

// Generic placeholder handle used by the registry/GDI stubs in win32_lib.inc.
static void* fake_obj(u32 tag) { return (void*)(usize)(0x2000 + tag); }

// Kernel objects: mutex, auto/manual-reset events and semaphores.  Their
// handles are tagged so WaitForSingleObject can distinguish them from thread
// and file handles.
enum { SYNC_MUTEX = 0, SYNC_EVENT = 1, SYNC_SEMAPHORE = 2 };
struct SyncObj {
    u32 kind;
    u32 manual;
    volatile i64 count;
    volatile u32 owner;
    u32 recursion;
};
static SyncObj* g_sync[32];

static void* sync_handle(u32 index)
{
    return (void*)(usize)(0x6000000000000000ULL | index);
}
static int sync_index(void* h)
{
    u64 v = (u64)(usize)h;
    if ((v >> 56) != 0x60) return -1;
    u32 i = (u32)v;
    return i < 32 ? (int)i : -1;
}
static SyncObj* sync_from(void* h)
{
    int i = sync_index(h);
    return i >= 0 ? g_sync[i] : nullptr;
}
static SyncObj* sync_new(u32 kind, u32 manual, i64 initial)
{
    for (u32 i = 0; i < 32; ++i) {
        if (g_sync[i]) continue;
        SyncObj* s = (SyncObj*)mem_alloc(sizeof(SyncObj));
        if (!s) { seterr(8); return nullptr; }
        s->kind = kind;
        s->manual = manual;
        s->count = initial;
        s->owner = 0;
        s->recursion = 0;
        g_sync[i] = s;
        return s;
    }
    seterr(8);
    return nullptr;
}
static void* sync_obj_handle(SyncObj* s)
{
    for (u32 i = 0; i < 32; ++i)
        if (g_sync[i] == s) return sync_handle(i);
    return H_INVALID;
}
static int sync_try_acquire(SyncObj* s)
{
    if (!s) return 0;
    u32 tid = w_GetCurrentThreadId();
    if (s->kind == SYNC_MUTEX) {
        if (s->owner == tid) { ++s->recursion; return 1; }
        if (s->owner == 0 && s->count == 0) { s->owner = tid; return 1; }
        return 0;
    }
    if (s->kind == SYNC_SEMAPHORE) {
        if (s->count > 0) { --s->count; return 1; }
        return 0;
    }
    if (s->count > 0) {
        if (!s->manual) s->count = 0;
        return 1;
    }
    return 0;
}
static int handle_signaled(void* h)
{
    if (!h || h == H_INVALID) return 0;
    ThreadBox* b = thread_from(h);
    if (b) return b->finished;
    return sync_try_acquire(sync_from(h));
}
static u32 wait_object(void* h, u32 ms)
{
    u64 start = TimerTicks();
    u64 budget = ms == 0xFFFFFFFFu ? 0 : (ms / 10 + 2);
    for (;;) {
        if (handle_signaled(h)) return 0;  // WAIT_OBJECT_0
        if (budget && TimerTicks() - start >= budget) return 0x102;
        thread_yield();
    }
}

static u32 w_WaitForSingleObject(void* h, u32 ms) { return wait_object(h, ms); }
static u32 w_WaitForSingleObjectEx(void* h, u32 ms, int alertable)
{
    (void)alertable;
    return w_WaitForSingleObject(h, ms);
}
static u32 w_WaitForMultipleObjects(u32 count, void** handles, int waitAll, u32 ms)
{
    if (!handles || count == 0 || count > 64) { seterr(87); return 0xFFFFFFFFu; }
    u64 start = TimerTicks();
    u64 budget = ms == 0xFFFFFFFFu ? 0 : (ms / 10 + 2);
    for (;;) {
        int first = -1, all = 1;
        for (u32 i = 0; i < count; ++i) {
            if (thread_from(handles[i])) {
                // Threads don't consume their signal; check the flag directly.
                if (!thread_from(handles[i])->finished) all = 0;
                else if (first < 0) first = (int)i;
            } else if (sync_index(handles[i]) >= 0) {
                SyncObj* s = sync_from(handles[i]);
                if (s && !sync_try_acquire(s)) all = 0;
                else if (first < 0) first = (int)i;
            } else {
                all = 0;
            }
        }
        if (waitAll && all) return 0;
        if (!waitAll && first >= 0) return (u32)first;
        if (budget && TimerTicks() - start >= budget) return 0x102;
        thread_yield();
    }
}
static u32 w_WaitForMultipleObjectsEx(u32 count, void** handles, int waitAll,
                                      u32 ms, int alertable)
{
    (void)alertable;
    return w_WaitForMultipleObjects(count, handles, waitAll, ms);
}

static int w_SwitchToThread() { thread_yield(); return 1; }
// Priority values are stored with a real round-trip.  NovaOS is cooperative
// so they do not change scheduling, but getters now report what was set.
static int w_SetThreadPriority(void* th, int prio) { (void)th; g_threadPriority = prio; return 1; }
static int w_GetThreadPriority(void* th) { (void)th; return g_threadPriority; }
static int w_SetPriorityClass(void* proc, u32 cls) { (void)proc; g_priorityClass = cls; return 1; }
static u32 w_GetPriorityClass(void* proc) { (void)proc; return g_priorityClass; }

static void w_GetSystemInfo(void* si)
{
    if (!si) return;
    // SYSTEM_INFO is 48 bytes on x64; zeroing 64 overwrote the caller's frame
    // (std::thread::available_parallelism keeps it on the stack).
    memset(si, 0, 48);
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

// SetErrorMode returns the PREVIOUS mode; SetThreadErrorMode reports it via
// the out-param.  Both keep a real stored value so callers can read it back.
static u32 w_SetErrorMode(u32 mode)
{
    u32 prev = g_errorMode;
    g_errorMode = mode;
    return prev;
}
static u32 w_GetErrorMode() { return g_errorMode; }
static int w_SetThreadErrorMode(u32 mode, u32* old)
{
    if (old) *old = g_threadErrorMode;
    g_threadErrorMode = mode;
    return 1;
}
static u32 w_GetThreadErrorMode() { return g_threadErrorMode; }

static void* w_SetUnhandledExceptionFilter(void* f)
{
    void* prev = g_unhandledFilter;
    g_unhandledFilter = f;               // stored; no Win32 unwinder to invoke it
    return prev;
}
static int w_UnhandledExceptionFilter(void* info)
{
    (void)info;
    return 1;                            // EXCEPTION_EXECUTE_HANDLER
}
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
static void w_GetStartupInfoW(void* si)
{
    w_GetStartupInfoA(si);
}


static char  g_cmdLineA[256] = "PROGRAM.EXE";
static u16   g_cmdLineW[256];
static const char* w_GetCommandLineA() { return g_cmdLineA; }
static const u16* w_GetCommandLineW()
{
    a2w(g_cmdLineA, g_cmdLineW, 256);
    return g_cmdLineW;
}

// Build the command line visible through GetCommandLine* and the PEB, and
// split it into argv for the UCRT startup.
static void Win32SetCommandLine(const char* exeName, const char* args)
{
    usize n = 0;
    const char* src = exeName && exeName[0] ? exeName : "PROGRAM.EXE";
    for (; src[n] && n + 1 < sizeof(g_cmdLineA); ++n)
        g_cmdLineA[n] = src[n];
    if (args && args[0]) {
        if (n + 1 < sizeof(g_cmdLineA)) g_cmdLineA[n++] = ' ';
        for (usize i = 0; args[i] && n + 1 < sizeof(g_cmdLineA); ++i)
            g_cmdLineA[n++] = args[i];
    }
    g_cmdLineA[n] = 0;

    PebSetProcessInfo(g_exeName, g_cmdLineA);
    PebSetStandardHandles(g_stdIn, g_stdOut, g_stdErr);

    // Split a *copy* for the UCRT argv.  Splitting g_cmdLineA in place used to
    // NUL-terminate at the first space, which truncated GetCommandLineA/W and
    // left every app seeing only its exe name in std::env::args().
    char split[256];
    {
        usize i = 0;
        for (; g_cmdLineA[i] && i + 1 < sizeof(split); ++i) split[i] = g_cmdLineA[i];
        split[i] = 0;
    }
    char* argv[16];
    int argc = 0;
    char* p = split;
    while (*p && argc < 15) {
        while (*p == ' ') ++p;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ') ++p;
        if (*p) *p++ = 0;
    }
    CrtSetCommandLine(argc, argv);
}

// Environment ---------------------------------------------------------
static char g_envNames[16][32];
static char g_envVals[16][96];
static int  g_envCount = 0;
static char g_envBlockA[1024];
static u16  g_envBlockW[1024];
static char* g_envPtrs[16];

static int env_find(const char* name)
{
    if (!name) return -1;
    for (int i = 0; i < g_envCount; ++i)
        if (w_stricmp(g_envNames[i], name) == 0) return i;
    return -1;
}

// Rebuild all three views of the environment: GetEnvironmentStringsA/W,
// the UCRT's initial environment and the PEB's Environment block.
static void env_rebuild()
{
    int p = 0;
    for (int i = 0; i < g_envCount; ++i) {
        const char* parts[3] = { g_envNames[i], "=", g_envVals[i] };
        g_envPtrs[i] = g_envBlockA + p;
        for (int k = 0; k < 3; ++k)
            for (const char* s = parts[k]; *s && p < (int)sizeof(g_envBlockA) - 2; ++s)
                g_envBlockA[p++] = *s;
        if (p < (int)sizeof(g_envBlockA) - 2) g_envBlockA[p++] = 0;
    }
    g_envPtrs[g_envCount < 15 ? g_envCount : 15] = nullptr;
    if (p < (int)sizeof(g_envBlockA) - 1) g_envBlockA[p++] = 0;
    g_envBlockA[p] = 0;

    // Wide block: every ASCII string followed by its terminator, then the
    // extra NUL that ends the block.  a2w() stops at the first NUL and cannot
    // be used for this.
    u32 w = 0;
    for (int i = 0; i <= p && w + 1 < 1024; ++i)
        g_envBlockW[w++] = (u16)(u8)g_envBlockA[i];
    g_envBlockW[w] = 0;
    PebSetEnvironment(g_envBlockW, w + 1);
    CrtSetEnvironment(g_envPtrs);
}

static int w_SetEnvironmentVariableA(const char* name, const char* value);

static void Win32EnvInit()
{
    g_envCount = 0;
    w_SetEnvironmentVariableA("PATH", "C:\\;C:\\SYSTEM;N:\\");
    w_SetEnvironmentVariableA("PATHEXT", ".COM;.EXE;.CMD;.BAT");
    w_SetEnvironmentVariableA("SYSTEMROOT", "C:\\WINDOWS");
    w_SetEnvironmentVariableA("WINDIR", "C:\\WINDOWS");
    w_SetEnvironmentVariableA("TEMP", "N:\\");
    w_SetEnvironmentVariableA("TMP", "N:\\");
    w_SetEnvironmentVariableA("USERPROFILE", "C:\\USERS\\NOVA");
    w_SetEnvironmentVariableA("HOMEDRIVE", "C:");
    w_SetEnvironmentVariableA("HOMEPATH", "\\USERS\\NOVA");
    w_SetEnvironmentVariableA("NUMBER_OF_PROCESSORS", "1");
    w_SetEnvironmentVariableA("OS", "Windows_NT");
    w_SetEnvironmentVariableA("NOVAOS", "1");
    w_SetEnvironmentVariableA("COMSPEC", "C:\\SYSTEM\\CMD.EXE");
    w_SetEnvironmentVariableA("RUSTPYTHONPATH", "C:\\");
    w_SetEnvironmentVariableA("PYTHONHOME", "C:\\");
    env_rebuild();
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
    // Windows returns the value length, or required length (incl. NUL) when
    // the supplied buffer is too small.
    return (buf && cap && n < cap) ? n : n + 1;
}
static u32 w_GetEnvironmentVariableW(const u16* name, u16* buf, u32 cap)
{
    char a[64];
    w2a(name, a, sizeof(a));
    int i = env_find(a);
    if (i < 0) { seterr(203); return 0; }
    u32 n = (u32)strlen(g_envVals[i]);
    if (buf && cap) {
        u32 c = n < cap - 1 ? n : cap - 1;
        for (u32 k = 0; k < c; ++k) buf[k] = (u16)(u8)g_envVals[i][k];
        buf[c] = 0;
    }
    return (buf && cap && n < cap) ? n : n + 1;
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
            env_rebuild();
        }
        return 1;
    }
    if (i < 0) {
        if (g_envCount >= 15) { seterr(8); return 0; }
        i = g_envCount++;
    }
    strncpy(g_envNames[i], name, 31);
    g_envNames[i][31] = 0;
    strncpy(g_envVals[i], value, 95);
    g_envVals[i][95] = 0;
    env_rebuild();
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
    if (!g_envBlockA[0]) env_rebuild();
    return g_envBlockA;
}
static u16* w_GetEnvironmentStringsW()
{
    if (!g_envBlockW[0]) env_rebuild();
    return g_envBlockW;
}
static int w_FreeEnvironmentStringsA(char* p) { (void)p; return 1; }
static int w_FreeEnvironmentStringsW(u16* p) { (void)p; return 1; }

static u32 w_ExpandEnvironmentStringsA(const char* src, char* dst, u32 cap)
{
    if (!src) return 0;
    u32 out = 0;
    for (u32 i = 0; src[i];) {
        const char* part = nullptr;
        u32 partLen = 0;
        if (src[i] == '%') {
            u32 j = i + 1;
            while (src[j] && src[j] != '%') ++j;
            if (src[j] == '%') {
                char name[64];
                u32 n = j - i - 1;
                if (n >= sizeof(name)) n = sizeof(name) - 1;
                memcpy(name, src + i + 1, n);
                name[n] = 0;
                int k = env_find(name);
                if (k >= 0) { part = g_envVals[k]; partLen = (u32)strlen(part); }
                i = j + 1;
            }
        }
        if (!part) { part = src + i; partLen = 1; ++i; }
        for (u32 k = 0; k < partLen; ++k) {
            if (dst && cap && out + 1 < cap) dst[out] = part[k];
            else if (dst && cap) dst[cap - 1] = 0;
            ++out;
        }
    }
    if (dst && cap) dst[out < cap ? out : cap - 1] = 0;
    return out + 1;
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
    const char* n = g_computerName;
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
static int w_SetComputerNameA(const char* n)
{
    if (!n || !*n) return 0;
    usize len = strlen(n);
    if (len >= sizeof(g_computerName)) return 0;
    strcpy(g_computerName, n);
    return 1;
}
static int w_SetComputerNameW(const u16* n)
{
    if (!n) return 0;
    char a[64];
    w2a(n, a, sizeof(a));
    return w_SetComputerNameA(a);
}

static int w_Beep(u32 freq, u32 dur)
{
    AudioBeep(freq ? freq : 440u, dur ? dur : 200u);
    return 1;
}

// Module / library -----------------------------------------------------
static void* w_GetModuleHandleA(const char* name)
{
    return DllGetModule(name);
}
static void* w_GetModuleHandleW(const u16* name)
{
    if (!name || !name[0]) return DllGetModule(nullptr);
    char a[260];
    w2a(name, a, sizeof(a));
    return DllGetModule(a);
}
static int w_GetModuleHandleExA(u32 flags, const char* name, void** out)
{
    void* h;
    if (flags & 0x4) h = DllFromAddress((const void*)name);   // FROM_ADDRESS
    else h = w_GetModuleHandleA(name);
    if (out) *out = h;
    return h ? 1 : 0;
}
static int w_GetModuleHandleExW(u32 flags, const u16* name, void** out)
{
    void* h;
    if (flags & 0x4) {
        h = DllFromAddress((const void*)name);
    } else {
        char a[260];
        if (name && name[0]) { w2a(name, a, sizeof(a)); h = w_GetModuleHandleA(a); }
        else h = DllGetModule(nullptr);
    }
    if (out) *out = h;
    return h ? 1 : 0;
}
static u32 w_GetModuleFileNameA(void* mod, char* buf, u32 cap)
{
    if (!buf || !cap) return 0;
    const char* name = mod ? DllModuleName(mod) : nullptr;
    if (!name) name = g_exeName;
    u32 n = (u32)strlen(name);
    u32 c = n < cap - 1 ? n : cap - 1;
    memcpy(buf, name, c);
    buf[c] = 0;
    return c;
}
static u32 w_GetModuleFileNameW(void* mod, u16* buf, u32 cap)
{
    if (!buf || !cap) return 0;
    const char* name = mod ? DllModuleName(mod) : nullptr;
    if (!name) name = g_exeName;
    a2w(name, buf, (int)cap);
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
    if (!mod || !name || !*name) return nullptr;
    void* p = DllGetProc(mod, name);
    if (p) return p;
    // The main EXE and the pseudo system handle also expose the NovaOS Win32
    // shim; a real loaded DLL must only expose its own export table.
    if (mod == (void*)0x7000 || mod == g_imageBase)
        return (void*)(usize)Win32Resolve(name);
    return nullptr;
}
static void* w_LoadLibraryA(const char* name)
{
    if (!name || !name[0]) return g_imageBase;
    return DllLoad(name);
}
static void* w_LoadLibraryW(const u16* name)
{
    if (!name || !name[0]) return g_imageBase;
    char a[260];
    w2a(name, a, sizeof(a));
    return DllLoad(a);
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
static int w_FreeLibrary(void* mod) { return DllFree(mod) ? 1 : 0; }
static int w_DisableThreadLibraryCalls(void* mod)
{
    if (mod && mod != (void*)0x7000) DllDisableThreadCalls(mod);
    return 1;
}

// Synchronization ------------------------------------------------------
static void w_InitializeCriticalSection(void* cs) { if (cs) memset(cs, 0, 40); }
static int w_InitializeCriticalSectionEx(void* cs, u32 spin, u32 flags)
{
    (void)spin; (void)flags;
    if (cs) memset(cs, 0, 40);
    return 1;
}
static int w_InitializeCriticalSectionAndSpinCount(void* cs, u32 spin)
{
    (void)spin;
    if (cs) memset(cs, 0, 40);
    return 1;
}
// SRWLock word: bit 0 = exclusive owner, bits 1..63 = shared count.
static void w_InitializeSRWLock(void* l) { if (l) *(volatile u64*)l = 0; }
static int w_TryAcquireSRWLockExclusive(void* l)
{
    if (!l) return 0;
    volatile u64* s = (volatile u64*)l;
    if (*s) return 0;
    *s = 1;
    return 1;
}
static void w_AcquireSRWLockExclusive(void* l)
{
    if (!l) return;
    while (!w_TryAcquireSRWLockExclusive(l)) thread_yield();
}
static int w_TryAcquireSRWLockShared(void* l)
{
    if (!l) return 0;
    volatile u64* s = (volatile u64*)l;
    if (*s & 1) return 0;
    *s += 2;
    return 1;
}
static void w_AcquireSRWLockShared(void* l)
{
    if (!l) return;
    while (!w_TryAcquireSRWLockShared(l)) thread_yield();
}
static void w_ReleaseSRWLockExclusive(void* l)
{
    if (l) *(volatile u64*)l = 0;
}
static void w_ReleaseSRWLockShared(void* l)
{
    if (!l) return;
    volatile u64* s = (volatile u64*)l;
    if (*s >= 2) *s -= 2;
}

// Critical sections reuse the SRW word plus recursion/owner fields.
static void w_EnterCriticalSection(void* cs)
{
    if (!cs) return;
    volatile u64* s = (volatile u64*)cs;
    u32 tid = w_GetCurrentThreadId();
    if (*(volatile u32*)((u8*)cs + 16) == tid) {
        ++*(volatile u32*)((u8*)cs + 8);
        return;
    }
    while (!w_TryAcquireSRWLockExclusive(cs)) thread_yield();
    *(volatile u32*)((u8*)cs + 16) = tid;
    *(volatile u32*)((u8*)cs + 8) = 0;
}
static int w_TryEnterCriticalSection(void* cs)
{
    if (!cs) return 0;
    u32 tid = w_GetCurrentThreadId();
    if (*(volatile u32*)((u8*)cs + 16) == tid) {
        ++*(volatile u32*)((u8*)cs + 8);
        return 1;
    }
    if (!w_TryAcquireSRWLockExclusive(cs)) return 0;
    *(volatile u32*)((u8*)cs + 16) = tid;
    *(volatile u32*)((u8*)cs + 8) = 0;
    return 1;
}
static void w_LeaveCriticalSection(void* cs)
{
    if (!cs) return;
    volatile u32* rec = (volatile u32*)((u8*)cs + 8);
    if (*rec) { --*rec; return; }
    *(volatile u32*)((u8*)cs + 16) = 0;
    w_ReleaseSRWLockExclusive(cs);
}
static void w_DeleteCriticalSection(void* cs) { if (cs) memset(cs, 0, 40); }

// INIT_ONCE states: 0 = unused, 1 = in progress, 2 = done, 3 = failed.
static void w_InitOnceInitialize(void* once) { if (once) *(volatile u64*)once = 0; }
static int w_InitOnceExecuteOnce(void* once, int (*fn)(void*, void*, void**),
                                 void* param, void** ctx)
{
    if (!once) return 0;
    volatile u64* state = (volatile u64*)once;
    while (*state == 1) thread_yield();
    if (*state == 2) return 1;
    if (*state == 3) return 0;
    *state = 1;
    int ok = fn ? fn(once, param, ctx) : 0;
    *state = ok ? 2 : 3;
    return ok ? 1 : 0;
}
static int w_InitOnceBeginInitialize(void* once, u32 flags, int* pending, void** ctx)
{
    (void)flags;
    if (!once) return 0;
    volatile u64* state = (volatile u64*)once;
    if (ctx) *ctx = nullptr;
    if (*state == 2) { if (pending) *pending = 0; return 1; }
    while (*state == 1) thread_yield();
    if (*state == 2) { if (pending) *pending = 0; return 1; }
    *state = 1;
    if (pending) *pending = 1;
    return 1;
}
static int w_InitOnceComplete(void* once, u32 flags, void* ctx)
{
    (void)ctx;
    if (!once) return 0;
    *(volatile u64*)once = (flags & 4) ? 3 : 2;  // INIT_ONCE_INIT_FAILED
    return 1;
}

// CONDITION_VARIABLE: a generation counter woken by Wake*; the caller's lock
// is released while waiting and reacquired before returning.
static void w_WakeConditionVariable(void* cv)
{
    if (cv) ++*(volatile u64*)cv;
}
static void w_WakeAllConditionVariable(void* cv)
{
    if (cv) ++*(volatile u64*)cv;
}
static void w_SleepConditionVariableSRW(void* cv, void* lock, u32 ms, u32 flags)
{
    if (!cv) return;
    volatile u64* gen = (volatile u64*)cv;
    u64 seen = *gen;
    u64 start = TimerTicks();
    u64 budget = ms == 0xFFFFFFFFu ? 0 : (ms / 10 + 2);
    int shared = (flags & 1) ? 1 : 0;
    if (shared) w_ReleaseSRWLockShared(lock);
    else w_ReleaseSRWLockExclusive(lock);
    while (*gen == seen) {
        if (budget && TimerTicks() - start >= budget) break;
        thread_yield();
    }
    if (shared) w_AcquireSRWLockShared(lock);
    else w_AcquireSRWLockExclusive(lock);
}
static void w_SleepConditionVariableCS(void* cv, void* cs, u32 ms)
{
    if (!cv) return;
    volatile u64* gen = (volatile u64*)cv;
    u64 seen = *gen;
    u64 start = TimerTicks();
    u64 budget = ms == 0xFFFFFFFFu ? 0 : (ms / 10 + 2);
    w_LeaveCriticalSection(cs);
    while (*gen == seen) {
        if (budget && TimerTicks() - start >= budget) break;
        thread_yield();
    }
    w_EnterCriticalSection(cs);
}

static void* w_CreateMutexA(void* sa, int owner, const char* name)
{
    (void)sa; (void)name;
    SyncObj* s = sync_new(SYNC_MUTEX, 0, 0);
    if (s && owner) sync_try_acquire(s);
    return s ? sync_obj_handle(s) : H_INVALID;
}
static void* w_CreateMutexW(void* sa, int owner, const u16* name)
{
    char a[260]; w2a(name, a, sizeof(a));
    return w_CreateMutexA(sa, owner, a);
}
static void* w_CreateEventA(void* sa, int manual, int state, const char* name)
{
    (void)sa; (void)name;
    SyncObj* s = sync_new(SYNC_EVENT, manual ? 1 : 0, state ? 1 : 0);
    return s ? sync_obj_handle(s) : H_INVALID;
}
static void* w_CreateEventW(void* sa, int manual, int state, const u16* name)
{
    char a[260]; w2a(name, a, sizeof(a));
    return w_CreateEventA(sa, manual, state, a);
}
static void* w_CreateSemaphoreA(void* sa, i64 initial, i64 max, const char* name)
{
    (void)sa; (void)name;
    if (initial < 0 || max <= 0) { seterr(87); return H_INVALID; }
    if (initial > max) initial = max;
    SyncObj* s = sync_new(SYNC_SEMAPHORE, 0, initial);
    return s ? sync_obj_handle(s) : H_INVALID;
}
static void* w_CreateSemaphoreW(void* sa, i64 initial, i64 max, const u16* name)
{
    char a[260]; w2a(name, a, sizeof(a));
    return w_CreateSemaphoreA(sa, initial, max, a);
}
static void* w_OpenMutexA(u32 access, int inherit, const char* name)
{
    (void)access; (void)inherit; (void)name;
    seterr(2);
    return nullptr;
}
static void* w_OpenMutexW(u32 access, int inherit, const u16* name)
{
    char a[260]; w2a(name, a, sizeof(a));
    return w_OpenMutexA(access, inherit, a);
}
static void* w_OpenEventA(u32 access, int inherit, const char* name)
{
    (void)access; (void)inherit; (void)name;
    seterr(2);
    return nullptr;
}
static void* w_OpenEventW(u32 access, int inherit, const u16* name)
{
    char a[260]; w2a(name, a, sizeof(a));
    return w_OpenEventA(access, inherit, a);
}
static int w_ReleaseMutex(void* h)
{
    SyncObj* s = sync_from(h);
    if (!s || s->kind != SYNC_MUTEX) { seterr(6); return 0; }
    if (s->owner != w_GetCurrentThreadId()) { seterr(288); return 0; }
    if (s->recursion) { --s->recursion; return 1; }
    s->owner = 0;
    return 1;
}
static int w_ReleaseSemaphore(void* h, i64 count, i64* prev)
{
    SyncObj* s = sync_from(h);
    if (!s || s->kind != SYNC_SEMAPHORE || count < 0) { seterr(6); return 0; }
    if (prev) *prev = s->count;
    s->count += count;
    return 1;
}
static int w_SetEvent(void* h)
{
    SyncObj* s = sync_from(h);
    if (!s || s->kind != SYNC_EVENT) { seterr(6); return 0; }
    s->count = 1;
    return 1;
}
static int w_ResetEvent(void* h)
{
    SyncObj* s = sync_from(h);
    if (!s || s->kind != SYNC_EVENT) { seterr(6); return 0; }
    s->count = 0;
    return 1;
}
static int w_PulseEvent(void* h) { return w_SetEvent(h); }
static void* w_CreateWaitableTimerA(void* sa, int manual, const char* name)
{
    SyncObj* s = sync_new(SYNC_EVENT, manual, 0);
    (void)sa; (void)name;
    return s ? sync_obj_handle(s) : H_INVALID;
}
static void* w_CreateWaitableTimerW(void* sa, int manual, const u16* name)
{
    char a[260]; w2a(name, a, sizeof(a));
    return w_CreateWaitableTimerA(sa, manual, a);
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
// TlsAlloc and FlsAlloc share one process-wide slot namespace; the values live
// in the TEB, so they are per thread.  This also gives the UCRT a real per-thread
// data (PTD) pointer instead of one global copy.
static u32 w_TlsAlloc()
{
    u32 i = TlsSlotAlloc();
    if (i == 0xFFFFFFFFu) {
        seterr(1450);                    // ERROR_NO_SYSTEM_RESOURCES
        return 0xFFFFFFFFu;
    }
    return i;
}
static int w_TlsFree(u32 index) { return TlsSlotFree(index) ? 1 : 0; }
static void* w_TlsGetValue(u32 index)
{
    void* v = TlsSlotGet(TebCurrent(), index);
    if (v) serial_printf("TLSGET id=%u idx=%u v=%p\n", w_GetCurrentThreadId(), index, v);
    return v;
}
static int w_TlsSetValue(u32 index, void* value)
{
    if (!TlsSlotSet(TebCurrent(), index, value)) {
        seterr(87);                      // ERROR_INVALID_PARAMETER
        return 0;
    }
    return 1;
}

// FLS uses the same slot space as TLS but keeps its own destructor table so
// the per-thread value is cleaned up when a PE thread exits.
static void (*g_flsDtors[64])(void*);
static void fls_destruct_all()
{
    Teb* teb = TebCurrent();
    if (!teb) return;
    for (u32 i = 0; i < 64; ++i) {
        if (!g_flsDtors[i]) continue;
        void* value = TlsSlotGet(teb, i);
        if (value) g_flsDtors[i](value);
        TlsSlotSet(teb, i, nullptr);
    }
}
static u32 w_FlsAlloc(void (*dtor)(void*))
{
    u32 i = TlsSlotAlloc();
    if (i == 0xFFFFFFFFu) {
        seterr(1450);                    // ERROR_NO_SYSTEM_RESOURCES
        return 0xFFFFFFFFu;
    }
    g_flsDtors[i] = dtor;
    TlsSlotSet(TebCurrent(), i, nullptr);
    return i;
}
static int w_FlsFree(u32 index)
{
    if (index >= 64) return 0;
    g_flsDtors[index] = nullptr;
    return TlsSlotFree(index) ? 1 : 0;
}
static void* w_FlsGetValue(u32 index) { return TlsSlotGet(TebCurrent(), index); }
static int w_FlsSetValue(u32 index, void* value)
{
    if (!TlsSlotSet(TebCurrent(), index, value)) {
        seterr(87);
        return 0;
    }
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
