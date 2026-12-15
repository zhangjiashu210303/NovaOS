// ---------------------------------------------------------------------------
// UCRT / VCRUNTIME startup and runtime helpers imported by dynamically linked
// Rust (and C/C++) programs.  NovaOS has no ucrtbase.dll, so these entry points
// are implemented here.  Most are small: the initialiser tables are walked so
// ordinary static initialisers still run, while SEH/vector-handler hooks are
// safe no-ops because the kernel has no Win32 unwinder.
// ---------------------------------------------------------------------------
static int g_crtArgc = 1;
static char* g_crtArgv[16] = { (char*)"PROGRAM.EXE", nullptr };
static char** g_crtArgvPtr = g_crtArgv;
static char* g_crtEnv[1] = { nullptr };
static char** g_crtEnvPtr = nullptr;

// The UCRT startup reads argc/argv and the initial environment through these
// helpers; the PE launcher fills them from the real command line.
static void CrtSetCommandLine(int argc, char** argv)
{
    g_crtArgc = argc > 0 && argc < 16 ? argc : 1;
    for (int i = 0; i < g_crtArgc; ++i)
        g_crtArgv[i] = argv && argv[i] ? argv[i] : g_crtArgv[0];
    g_crtArgv[g_crtArgc] = nullptr;
}
static void CrtSetEnvironment(char** env) { g_crtEnvPtr = env; }
static int g_crtCommode = 0;
static int g_crtFmode = 0;
static int g_crtNewMode = 0;
static int g_crtAppType = 0;             // _set_app_type
static int g_crtThreadLocaleFlag = 0;    // _configthreadlocale (returns previous)
static void* g_crtMathErr = nullptr;     // _setusermatherr
static int g_crtNarrowArgvMode = 0;      // __acrt_configure_narrow_argv

// Real atexit registry.  MSVC passes an opaque table pointer to the
// _register_onexit_function family, but many programs also call plain atexit.
// Both funnel into this single LIFO stack so exit/cexit actually run handlers
// (the previous stubs silently dropped every registration).
static void** g_crtAtExit = nullptr;
static int g_crtAtExitCount = 0;
static int g_crtAtExitCap = 0;

static int crt_atexit_push(void* fn)
{
    if (!fn) return 0;
    if (g_crtAtExitCount >= g_crtAtExitCap) {
        int cap = g_crtAtExitCap ? g_crtAtExitCap * 2 : 32;
        void** n = (void**)mem_alloc((usize)cap * sizeof(void*));
        if (!n) return -1;
        if (g_crtAtExit)
            memcpy(n, g_crtAtExit, (usize)g_crtAtExitCount * sizeof(void*));
        g_crtAtExit = n;
        g_crtAtExitCap = cap;
    }
    g_crtAtExit[g_crtAtExitCount++] = fn;
    return 0;
}
static void crt_atexit_run()
{
    // LIFO, and re-entrant safe: clear the count first so a handler that calls
    // atexit again does not corrupt iteration.
    int n = g_crtAtExitCount;
    g_crtAtExitCount = 0;
    for (int i = n - 1; i >= 0; --i) {
        void (*fn)() = (void (*)())(usize)g_crtAtExit[i];
        if (fn) fn();
    }
}

// _initterm/_initterm_e walk the compiler-generated table of initialisers.
static void w_crt_initterm(void** first, void** last)
{
    if (!first || !last || last < first) return;
    for (void** p = first; p < last; ++p) {
        void (*fn)() = (void (*)())(usize)*p;
        if (fn) fn();
    }
}
static int w_crt_initterm_e(void** first, void** last)
{
    w_crt_initterm(first, last);
    return 0;
}

static int w_crt_initialize_onexit_table(void* table)
{
    // _onexit_table_t = { first, last, end }.  Initialise to an empty table.
    if (table) memset(table, 0, 3 * sizeof(void*));
    return 0;
}
static int w_crt_register_onexit_function(void* table, void* fn)
{
    (void)table;
    return crt_atexit_push(fn);
}
static int w_crt_atexit(void* fn) { return crt_atexit_push(fn); }
static int w_crt_register_tl_atexit(void* fn) { return crt_atexit_push(fn); }

static int w_crt_set_app_type(int type) { g_crtAppType = type; return 0; }
static int w_crt_set_fmode(int mode) { g_crtFmode = mode; return 0; }
static int w_crt_set_new_mode(int mode) { g_crtNewMode = mode; return 0; }
static int w_crt_configthreadlocale(int type)
{
    int prev = g_crtThreadLocaleFlag;
    g_crtThreadLocaleFlag = type;
    return prev;                         // MSVC returns the previous setting
}
static int w_crt_setusermatherr(void* fn) { g_crtMathErr = fn; return 0; }

static int w_crt_configure_narrow_argv(int mode) { g_crtNarrowArgvMode = mode; return 0; }
static int w_crt_initialize_narrow_environment() { return 0; }
static char** w_crt_get_initial_narrow_environment()
{
    return g_crtEnvPtr ? g_crtEnvPtr : g_crtEnv;
}

static int* w_crt_p_argc() { return &g_crtArgc; }
static char*** w_crt_p_argv() { return &g_crtArgvPtr; }
static int* w_crt_p_commode() { return &g_crtCommode; }

static void w_crt_exit(int code)
{
    crt_atexit_run();                    // run registered handlers before exit
    if (g_exitFn) g_exitFn(code);
    for (;;) thread_yield();
}
static void w_crt_c_exit(int code) { w_crt_exit(code); }
static void w_crt_exit2(int code) { w_crt_exit(code); }
static void w_crt_cexit() { crt_atexit_run(); } // handlers + flush, no exit
static void w_crt_terminate() { w_crt_exit(3); }
static int w_crt_seh_filter(int code, void* info) { (void)code; (void)info; return 0; }

static int w_crt_c_specific_handler(void* rec, void* frame, void* ctx, void* disp)
{
    (void)rec; (void)frame; (void)ctx; (void)disp;
    return 1;                            // ExceptionContinueSearch
}
static int w_crt_cxx_frame_handler(void* rec, void* frame, void* ctx, void* disp)
{
    (void)rec; (void)frame; (void)ctx; (void)disp;
    return 1;                            // continue search; no C++ unwinding
}
static void* w_crt_current_exception() { return nullptr; }
static void* w_crt_current_exception_context() { return nullptr; }

// Vector / stack helpers -----------------------------------------------------
static void* w_AddVectoredExceptionHandler(u32 first, void* handler)
{
    (void)first; (void)handler;
    return (void*)(usize)1;              // non-null handle is enough
}
static u32 w_RtlNtStatusToDosError(i64 status)
{
    return status == 0 ? 0u : 1u;
}
static void w_SetThreadStackGuarantee(u32* bytes)
{
    if (bytes) *bytes = 0;
}

// WaitOnAddress is Rust std's parking primitive.  The kernel scheduler only
// switches cooperatively, so a mismatching value returns immediately; a match
// yields until the value changes or the timeout budget is exhausted.
// A global wake epoch pairs WakeByAddress with WaitOnAddress.  Wake does not
// modify the awaited value on Windows; it only nudges waiters to re-check.  In
// this cooperative scheduler the epoch gives waiters a concrete signal to
// notice a wake instead of relying purely on unrelated yields.
static volatile u64 g_wakeEpoch = 0;

static int w_WaitOnAddress(volatile void* addr, void* compare, usize size,
                           u32 milliseconds)
{
    if (!addr || !compare) return 1;
    const volatile u8* a = (const volatile u8*)addr;
    const u8* c = (const u8*)compare;
    int same = 1;
    for (usize i = 0; i < size; ++i)
        if (a[i] != c[i]) { same = 0; break; }
    if (!same) return 1;

    u64 start = TimerTicks();
    u64 budget = milliseconds == 0xFFFFFFFFu ? 0 : (milliseconds / 10 + 2);
    u64 seenEpoch = g_wakeEpoch;
    for (;;) {
        if (budget && TimerTicks() - start >= budget) break;
        thread_yield();
        // Either the value changed or a WakeByAddress fired: re-check and
        // succeed once the awaited value no longer matches the compare bytes.
        if (g_wakeEpoch != seenEpoch) {
            seenEpoch = g_wakeEpoch;
            same = 1;
            for (usize i = 0; i < size; ++i)
                if (a[i] != c[i]) { same = 0; break; }
            if (!same) return 1;
        }
        same = 1;
        for (usize i = 0; i < size; ++i)
            if (a[i] != c[i]) { same = 0; break; }
        if (!same) return 1;
    }
    seterr(258);                         // WAIT_TIMEOUT
    return 0;
}
static int w_WakeByAddressAll(void* addr)
{
    (void)addr;
    ++g_wakeEpoch;                       // nudge all waiters to re-check
    thread_yield();
    return 1;
}
static int w_WakeByAddressSingle(void* addr)
{
    (void)addr;
    ++g_wakeEpoch;                       // cooperative: same as All here
    thread_yield();
    return 1;
}

// ntdll!NtWriteFile is used by some std paths for stdout/stderr.
struct NtIoStatusBlock {
    i64 status;
    usize information;
};
// File information queries used by Rust's std::fs metadata path.
static int w_GetFileInformationByHandleEx(void* h, u32 cls, void* out, u32 bytes)
{
    FileObj* f = file_at(h);
    if (!f || !out) { seterr(6); return 0; }
    u8* p = (u8*)out;
    if (cls == 0) {                      // FileBasicInfo
        if (bytes < 40) { seterr(87); return 0; }
        memset(p, 0, 40);
        *(u32*)(p + 32) = f->isdir ? 0x10u : 0x20u;
        return 1;
    }
    if (cls == 1) {                      // FileStandardInfo
        if (bytes < 32) { seterr(87); return 0; }
        memset(p, 0, 32);
        *(i64*)(p + 0) = (i64)f->size;   // AllocationSize
        *(i64*)(p + 8) = (i64)f->size;   // EndOfFile
        *(u32*)(p + 16) = 1;             // NumberOfLinks
        p[24] = 0;                       // DeletePending
        p[25] = f->isdir ? 1 : 0;        // Directory
        return 1;
    }
    if (cls == 9) {                      // FileAttributeTagInfo
        if (bytes < 8) { seterr(87); return 0; }
        memset(p, 0, 8);
        *(u32*)p = f->isdir ? 0x10u : 0x20u;
        return 1;
    }
    seterr(87);
    return 0;
}

static int w_SetFileInformationByHandle(void* h, u32 cls, const void* in, u32 bytes)
{
    FileObj* f = file_at(h);
    if (!f || !in) { seterr(6); return 0; }
    if (cls == 6) {                      // FileEndOfFileInfo
        if (bytes < 8) { seterr(87); return 0; }
        i64 size = *(const i64*)in;
        if (size < 0) { seterr(87); return 0; }
        if ((usize)size != f->size) {
            u8* data = (u8*)mem_realloc(f->data, (usize)size ? (usize)size : 1);
            if (!data) { seterr(8); return 0; }
            f->data = data;
            f->size = (usize)size;
            f->dirty = true;
        }
        return 1;
    }
    if (cls == 0 || cls == 4 || cls == 5) return 1;  // basic / disposition / allocation
    seterr(87);
    return 0;
}

static i64 w_NtReadFile(void* file, void* event, void* apc, void* apcCtx,
                        NtIoStatusBlock* iosb, void* buffer, u32 length,
                        i64* offset, u32* key)
{
    (void)event; (void)apc; (void)apcCtx; (void)key;
    FileObj* f = file_at(file);
    if (!f) {
        u32 dummy = 0;
        int ok = w_ReadFile(file, buffer, length, &dummy, nullptr);
        if (iosb) { iosb->status = ok ? 0 : -1; iosb->information = dummy; }
        return ok ? 0 : -1;
    }
    usize saved = f->pos;
    if (offset) f->pos = *offset < 0 ? 0 : (usize)*offset;
    u32 read = 0;
    int ok = w_ReadFile(file, buffer, length, &read, nullptr);
    if (offset) f->pos = saved;         // NtReadFile never updates the file pointer
    if (iosb) { iosb->status = ok ? 0 : -1; iosb->information = read; }
    return ok ? 0 : -1;
}

static i64 w_NtWriteFile(void* file, void* event, void* apc, void* apcCtx,
                         NtIoStatusBlock* iosb, void* buffer, u32 length,
                         i64* offset, u32* key)
{
    (void)event; (void)apc; (void)apcCtx; (void)offset; (void)key;
    u32 written = 0;
    int ok = w_WriteFile(file, buffer, length, &written, nullptr);
    if (iosb) {
        iosb->status = ok ? 0 : -1;
        iosb->information = written;
    }
    return ok ? 0 : -1;
}
