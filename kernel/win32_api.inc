// ---------------------------------------------------------------------------
// Assorted KERNEL32 helpers and the first half of the import table
// ---------------------------------------------------------------------------
static u64 w_ret0() { return 0; }
static u64 w_ret1() { return 1; }
static u64 w_fake() { return 0x9000; }
static void w_nop() {}

// ---------------------------------------------------------------------------
// Real process / thread / system timing and IDs, backed by the scheduler.
// These used to be bound straight to w_ret1 (TRUE with no data written), so
// callers received success but zeroed/untouched output buffers.  FILETIME is
// 100 ns units since 1601-01-01; NovaOS tick is 10 ms, i.e. 100000 units.
// ---------------------------------------------------------------------------
static const u64 W_FILETIME_EPOCH = 132000000000000000ULL; // 1601 -> 1970 offset
static u64 w_filetime_now() { return W_FILETIME_EPOCH + TimerTicks() * 100000ull; }

static u32 w_GetProcessId(void* /*proc*/)
{
    Task* t = CurrentTask();
    return t ? (u32)t->id : 1u;
}
static u32 w_GetThreadId(void* /*thread*/) { return w_GetProcessId(nullptr); }

static int w_GetProcessTimes(void* /*proc*/, u64* create, u64* exit,
                             u64* kernel, u64* user)
{
    Task* t = CurrentTask();
    u64 cpu = t ? (u64)t->slices * 100000ull : 0ull; // consumed CPU time
    if (create) *create = w_filetime_now();
    if (exit)   *exit = 0;                           // still running
    if (kernel) *kernel = cpu;
    if (user)   *user = 0;                           // no user/kernel split
    return 1;
}
static int w_GetThreadTimes(void* thread, u64* create, u64* exit,
                            u64* kernel, u64* user)
{
    return w_GetProcessTimes(thread, create, exit, kernel, user);
}
static int w_GetSystemTimes(u64* idle, u64* kernel, u64* user)
{
    u64 busy = 0;
    for (int i = 0; i < TaskCount(); ++i) {
        Task* t = TaskAt(i);
        if (t) busy += (u64)t->slices;
    }
    u64 total = TimerTicks();
    u64 idleTicks = total > busy ? total - busy : 0;
    if (idle)   *idle = W_FILETIME_EPOCH + idleTicks * 100000ull;
    if (kernel) *kernel = W_FILETIME_EPOCH + busy * 100000ull;
    if (user)   *user = W_FILETIME_EPOCH;            // no user/system split
    return 1;
}

static u32 w_GetSystemDirectoryA(char* buf, u32 cap)
{
    const char* s = "C:\\SYSTEM";
    u32 n = (u32)strlen(s);
    if (buf && cap) { u32 c = n < cap - 1 ? n : cap - 1; memcpy(buf, s, c); buf[c] = 0; }
    return n;
}
static u32 w_GetSystemDirectoryW(u16* buf, u32 cap)
{
    if (buf && cap) a2w("C:\\SYSTEM", buf, (int)cap);
    return 8;
}
static u32 w_GetWindowsDirectoryA(char* buf, u32 cap)
{
    const char* s = "C:\\WINDOWS";
    u32 n = (u32)strlen(s);
    if (buf && cap) { u32 c = n < cap - 1 ? n : cap - 1; memcpy(buf, s, c); buf[c] = 0; }
    return n;
}
static u32 w_GetWindowsDirectoryW(u16* buf, u32 cap)
{
    if (buf && cap) a2w("C:\\WINDOWS", buf, (int)cap);
    return 10;
}
static u32 w_GetSystemWow64DirectoryA(char* buf, u32 cap)
{
    if (buf && cap) buf[0] = 0;
    seterr(2);
    return 0;
}
static u32 w_GetSystemWow64DirectoryW(u16* buf, u32 cap)
{
    if (buf && cap) buf[0] = 0;
    seterr(2);
    return 0;
}
static int w_GlobalMemoryStatusEx(void* m)
{
    if (!m) return 0;
    u8* p = (u8*)m;
    memset(p, 0, 64);
    *(u32*)(p + 0) = 64;
    *(u32*)(p + 4) = 30;                 // load %
    u64 total = 512ull * 1024 * 1024;
    *(u64*)(p + 8) = total;
    *(u64*)(p + 16) = total / 2;
    *(u64*)(p + 24) = total * 2;
    *(u64*)(p + 32) = total;
    *(u64*)(p + 40) = 0x7FFFFFFF;
    *(u64*)(p + 48) = 0x7FFFFFFF;
    return 1;
}
static int w_GetFileAttributesExA(const char* path, u32 level, void* data)
{
    (void)level;
    if (!data) return 0;
    u8* p = (u8*)data;
    u32 a = w_GetFileAttributesA(path);
    if (a == 0xFFFFFFFF) return 0;
    memset(p, 0, 36);
    *(u32*)p = a;
    if (!(a & 0x10)) {
        u8* libData = nullptr;
        u32 libSize = 0;
        if (pylib_find(path, &libData, &libSize)) {
            *(u32*)(p + 28) = 0;              // nFileSizeHigh
            *(u32*)(p + 32) = libSize;        // nFileSizeLow
        }
    }
    return 1;
}
static int w_GetFileAttributesExW(const u16* path, u32 level, void* data)
{
    char a[260];
    w2a(path, a, sizeof(a));
    return w_GetFileAttributesExA(a, level, data);
}
static u32 w_GetLongPathNameA(const char* src, char* dst, u32 cap)
{
    if (!src) return 0;
    u32 n = (u32)strlen(src);
    if (dst && cap) { u32 c = n < cap - 1 ? n : cap - 1; memcpy(dst, src, c); dst[c] = 0; }
    return n;
}
static u32 w_GetLongPathNameW(const u16* src, u16* dst, u32 cap)
{
    char a[260];
    w2a(src, a, sizeof(a));
    if (dst && cap) a2w(a, dst, (int)cap);
    return (u32)strlen(a);
}
static u32 w_GetShortPathNameA(const char* src, char* dst, u32 cap)
{
    return w_GetLongPathNameA(src, dst, cap);
}
static u32 w_GetShortPathNameW(const u16* src, u16* dst, u32 cap)
{
    return w_GetLongPathNameW(src, dst, cap);
}
static int w_AreFileApisANSI()
{
    // ANSI APIs are active unless the OEM CP is selected (NovaOS never does).
    return g_consoleOutputCP == 65001 ? 0 : 1;
}
static u32 w_SetThreadExecutionState(u32 flags)
{
    u32 old = g_execState;
    if (flags) g_execState = flags;       // zero flags = query only
    return old;                           // returns previous state
}
static int w_GetSystemPowerStatus(void* s)
{
    if (s) memset(s, 0, 12);
    return 1;
}
static u32 w_GetActiveProcessorCount(u16 group) { (void)group; return 1; }
static u32 w_GetCurrentProcessorNumber() { return 0; }
static u64 w_SetThreadAffinityMask(void* th, u64 mask) { (void)th; return mask; }
static int w_SetProcessAffinityMask(void* p, u64 mask)
{
    (void)p;
    if (!mask) return 0;                 // invalid mask: fail
    g_affinityMask = mask;
    return 1;
}
static int w_GetProcessAffinityMask(void* p, u64* a, u64* b)
{
    (void)p;
    if (a) *a = g_affinityMask;
    if (b) *b = g_affinityMask;          // system affinity == process (single group)
    return 1;                            // TRUE on success
}
static int w_SetProcessWorkingSetSize(void* p, usize min, usize max)
{
    (void)p; (void)min; (void)max;
    return 1;                            // cooperative scheduler: always succeeds
}
// ---------------------------------------------------------------------------
// Toolhelp32 snapshots, backed by the real scheduler task table.  A snapshot
// handle is a small heap object holding the snapshot kind and a cursor.  The
// PROCESSENTRY32 layouts below follow the Win32 x64 ABI so callers can read
// PID / thread count / exe name straight from the kernel's task list.
// ---------------------------------------------------------------------------
struct ToolhelpSnap {
    u32 kind;                            // TH32CS_SNAPPROCESS etc.
    u32 cursor;
    u32 magic;
};
static const u32 TOOLHELP_MAGIC = 0x5448534EU;  // "THSN"
static ToolhelpSnap* g_snaps[16];

static void* w_CreateToolhelp32Snapshot(u32 flags, u32 pid)
{
    (void)pid;
    ToolhelpSnap* s = (ToolhelpSnap*)mem_alloc(sizeof(ToolhelpSnap));
    if (!s) { seterr(8); return H_INVALID; }
    s->kind = flags;
    s->cursor = 0;
    s->magic = TOOLHELP_MAGIC;
    for (int i = 0; i < 16; ++i) {
        if (!g_snaps[i]) { g_snaps[i] = s; return s; }
    }
    return H_INVALID;
}
static ToolhelpSnap* toolhelp_snap(void* h)
{
    if (!h || h == H_INVALID) return nullptr;
    ToolhelpSnap* s = (ToolhelpSnap*)h;
    return s->magic == TOOLHELP_MAGIC ? s : nullptr;
}
// Fill PROCESSENTRY32[A/W] from task index.  Returns false when exhausted.
static int toolhelp_proc_entry(ToolhelpSnap* s, void* e, bool wide)
{
    int idx = (int)s->cursor;
    if (idx < 0 || idx >= TaskCount()) return 0;
    Task* t = TaskAt(idx);
    if (!t) return 0;
    s->cursor = (u32)(idx + 1);
    if (!e) return 1;

    u8* p = (u8*)e;
    u32 entrySize = wide ? 564u : 304u;
    *(u32*)(p + 0) = entrySize;           // dwSize (caller sets; keep if larger)
    *(u32*)(p + 4) = 0;                   // cntUsage
    *(u32*)(p + 8) = (u32)t->id;          // th32ProcessID
    *(u64*)(p + 16) = 0;                  // th32DefaultHeapID
    *(u32*)(p + 24) = 0;                  // th32ModuleID
    *(u32*)(p + 28) = 1;                  // cntThreads (NovaOS: one thread/task)
    *(u32*)(p + 32) = 1;                  // th32ParentProcessID (kernel-main)
    *(i32*)(p + 36) = 0;                  // pcPriClassBase
    *(u32*)(p + 40) = 0;                  // dwFlags
    usize n = strlen(t->name);
    if (n >= 260) n = 259;
    if (wide) {
        a2w(t->name, (u16*)(p + 44), (int)n);
        ((u16*)(p + 44))[n] = 0;
    } else {
        memcpy(p + 44, t->name, n);
        p[44 + n] = 0;
    }
    return 1;
}
static int w_Process32First(void* s, void* e)
{
    ToolhelpSnap* snap = toolhelp_snap(s);
    if (!snap) return 0;
    snap->cursor = 0;
    return toolhelp_proc_entry(snap, e, false);
}
static int w_Process32Next(void* s, void* e)
{
    ToolhelpSnap* snap = toolhelp_snap(s);
    return snap ? toolhelp_proc_entry(snap, e, false) : 0;
}
static int w_Thread32First(void* s, void* e)
{
    ToolhelpSnap* snap = toolhelp_snap(s);
    if (!snap) return 0;
    snap->cursor = 0;
    return toolhelp_proc_entry(snap, e, false); // one thread per task
}
static int w_Thread32Next(void* s, void* e)
{
    ToolhelpSnap* snap = toolhelp_snap(s);
    return snap ? toolhelp_proc_entry(snap, e, false) : 0;
}
static int w_Module32First(void* s, void* e) { (void)s; (void)e; return 0; }
static int w_Module32Next(void* s, void* e) { (void)s; (void)e; return 0; }
// Wide variants (PROCESSENTRY32W / 564-byte layout).  Declared here so the
// earlier pycompat.inc stubs can forward to them.
static int toolhelp_proc_first_w(void* s, void* e)
{
    ToolhelpSnap* snap = toolhelp_snap(s);
    if (!snap) return 0;
    snap->cursor = 0;
    return toolhelp_proc_entry(snap, e, true);
}
static int toolhelp_proc_next_w(void* s, void* e)
{
    ToolhelpSnap* snap = toolhelp_snap(s);
    return snap ? toolhelp_proc_entry(snap, e, true) : 0;
}
static int w_DeviceIoControl(void* d, u32 code, void* in, u32 inN,
                             void* out, u32 outN, u32* ret, void* ov)
{
    (void)d; (void)code; (void)in; (void)inN; (void)out; (void)outN; (void)ov;
    if (ret) *ret = 0;
    return 0;
}
static int w_GetOverlappedResult(void* h, void* ov, u32* n, int wait)
{
    (void)h; (void)ov; (void)wait;
    if (n) *n = 0;
    return 0;
}
static int w_CancelIo(void* h) { (void)h; return 1; }
static void* w_CreateIoCompletionPort(void* f, void* existing, u64 key, u32 threads)
{
    (void)f; (void)existing; (void)key; (void)threads;
    return nullptr;
}

// Extra imports commonly pulled in by the Rust `windows` / `windows-sys`
// crates.  Keeping these here avoids unresolved imports at PE load time.
static int w_lstrlenA(const char* s) { return s ? (int)strlen(s) : 0; }
static int w_lstrlenW(const u16* s)
{
    int n = 0;
    if (s) while (s[n]) ++n;
    return n;
}
static int w_RtlGetVersion(void* info)
{
    if (!info) return 0;                // STATUS_SUCCESS
    u8* p = (u8*)info;
    memset(p, 0, 28);
    u32* words = (u32*)p;
    words[0] = 10;                       // MajorVersion
    words[1] = 0;                        // MinorVersion
    words[2] = 26100;                    // BuildNumber
    words[3] = 26100;                    // PlatformId-like build value
    return 0;
}

struct ApiEntry {
    const char* name;
    void (*fn)();
};

#define A(n, f) { n, reinterpret_cast<void (*)()>(f) },

static const ApiEntry kWin32Api1[] = {
    // Console / handles
    A("GetStdHandle", w_GetStdHandle)
    A("SetStdHandle", w_SetStdHandle)
    A("WriteConsoleA", w_WriteConsoleA)
    A("WriteConsoleW", w_WriteConsoleW)
    A("WriteFile", w_WriteFile)
    A("ReadFile", w_ReadFile)
    A("ReadConsoleA", w_ReadConsoleA)
    A("ReadConsoleW", w_ReadConsoleW)
    A("GetFileType", w_GetFileType)
    A("GetConsoleMode", w_GetConsoleMode)
    A("SetConsoleMode", w_SetConsoleMode)
    A("GetConsoleOutputCP", w_GetConsoleOutputCP)
    A("SetConsoleOutputCP", w_SetConsoleOutputCP)
    A("GetConsoleCP", w_GetConsoleCP)
    A("GetConsoleScreenBufferInfo", w_GetConsoleScreenBufferInfo)
    A("SetConsoleTextAttribute", w_SetConsoleTextAttribute)
    A("SetConsoleCursorPosition", w_SetConsoleCursorPosition)
    A("SetConsoleTitleA", w_SetConsoleTitleA)
    A("SetConsoleTitleW", w_SetConsoleTitleW)
    A("GetConsoleWindow", w_GetConsoleWindow)
    A("AllocConsole", w_AllocConsole)
    A("FreeConsole", w_FreeConsole)
    A("GetNumberOfConsoleInputEvents", w_GetNumberOfConsoleInputEvents)
    A("PeekConsoleInputA", w_PeekConsoleInputA)
    A("PeekConsoleInputW", w_PeekConsoleInputW)
    A("FlushConsoleInputBuffer", w_FlushConsoleInputBuffer)
    A("FlushFileBuffers", w_FlushFileBuffers)
    A("CloseHandle", w_CloseHandle)
    A("GetFileInformationByHandle", w_GetFileInformationByHandle)

    // printf / stdio
    A("printf", w_printf)
    A("vprintf", w_vprintf)
    A("fprintf", w_fprintf)
    A("vfprintf", w_vfprintf)
    A("sprintf", w_sprintf)
    A("vsprintf", w_vsprintf)
    A("snprintf", w_snprintf)
    A("_snprintf", w_snprintf)
    A("vsnprintf", w_vsnprintf)
    A("_vsnprintf", w_vsnprintf)
    A("puts", w_puts)
    A("fputs", w_fputs)
    A("fputc", w_fputc)
    A("putc", w_fputc)
    A("putchar", w_putchar)
    A("fwrite", w_fwrite)
    A("fflush", w_fflush)
    A("fopen", w_fopen)
    A("fclose", w_fclose)
    A("fread", w_fread)
    A("fgets", w_fgets)
    A("fgetc", w_fgetc)
    A("getc", w_fgetc)
    A("fseek", w_fseek)
    A("ftell", w_ftell)
    A("rewind", w_rewind)
    A("feof", w_feof)
    A("ferror", w_ferror)
    A("perror", w_perror)

    // Memory
    A("malloc", w_malloc)
    A("free", w_free)
    A("calloc", w_calloc)
    A("realloc", w_realloc)
    A("_malloc", w_malloc)
    A("_free", w_free)
    A("_calloc", w_calloc)
    A("_realloc", w_realloc)
    A("_recalloc", w_realloc)
    A("_msize", w_msize)
    A("_aligned_malloc", w_aligned_malloc)
    A("_aligned_free", w_aligned_free)
    A("_aligned_realloc", w_realloc)
    A("VirtualAlloc", w_VirtualAlloc)
    A("VirtualFree", w_VirtualFree)
    A("VirtualProtect", w_VirtualProtect)
    A("VirtualQuery", w_VirtualQuery)
    A("VirtualLock", w_VirtualLock)
    A("VirtualUnlock", w_VirtualUnlock)
    A("GlobalAlloc", w_GlobalAlloc)
    A("GlobalFree", w_GlobalFree)
    A("GlobalLock", w_GlobalLock)
    A("GlobalUnlock", w_GlobalUnlock)
    A("GlobalSize", w_GlobalSize)
    A("GlobalReAlloc", w_GlobalReAlloc)
    A("GlobalFlags", w_GlobalFlags)
    A("LocalAlloc", w_LocalAlloc)
    A("LocalFree", w_LocalFree)
    A("LocalLock", w_LocalLock)
    A("LocalUnlock", w_LocalUnlock)
    A("LocalSize", w_LocalSize)
    A("LocalReAlloc", w_LocalReAlloc)
    A("HeapCreate", w_HeapCreate)
    A("HeapDestroy", w_HeapDestroy)
    A("HeapAlloc", w_HeapAlloc)
    A("HeapFree", w_HeapFree)
    A("HeapSize", w_HeapSize)
    A("HeapReAlloc", w_HeapReAlloc)
    A("HeapValidate", w_HeapValidate)
    A("HeapCompact", w_HeapCompact)
    A("HeapSetInformation", w_HeapSetInformation)
    A("GetProcessHeap", w_GetProcessHeap)
    A("GetProcessHeaps", w_GetProcessHeaps)

    // C strings / memory
    A("memcpy", w_memcpy)
    A("memmove", w_memmove)
    A("memset", w_memset)
    A("memcmp", w_memcmp)
    A("memchr", w_memchr)
    A("strlen", w_strlen)
    A("strnlen", w_strnlen)
    A("strcpy", w_strcpy)
    A("strncpy", w_strncpy)
    A("strcat", w_strcat)
    A("strncat", w_strncat)
    A("strcmp", w_strcmp)
    A("strncmp", w_strncmp)
    A("stricmp", w_stricmp)
    A("_stricmp", w_stricmp)
    A("strnicmp", w_strnicmp)
    A("_strnicmp", w_strnicmp)
    A("strstr", w_strstr)
    A("strchr", w_strchr)
    A("strrchr", w_strrchr)
    A("strdup", w_strdup)
    A("_strdup", w_strdup)
    A("atoi", w_atoi)
    A("atol", w_atoll)
    A("atoll", w_atoll)
    A("_atoi64", w_atoll)
    A("strtol", w_strtol)
    A("strtoul", w_strtoul)
    A("strtoll", w_strtoll)
    A("strtoull", w_strtoull)
    A("_strtoi64", w_strtoll)
    A("_strtoui64", w_strtoull)
    A("itoa", w_itoa)
    A("_itoa", w_itoa)
    A("ltoa", w_ltoa)
    A("_ltoa", w_ltoa)
    A("ultoa", w_ultoa)
    A("_ultoa", w_ultoa)
    A("_i64toa", w_ltoa)
    A("isalpha", w_isalpha)
    A("isdigit", w_isdigit)
    A("isalnum", w_isalnum)
    A("isspace", w_isspace)
    A("isupper", w_isupper)
    A("islower", w_islower)
    A("isxdigit", w_isxdigit)
    A("ispunct", w_ispunct)
    A("isprint", w_isprint)
    A("tolower", w_tolower)
    A("toupper", w_toupper)
    A("wcslen", w_wcslen)
    A("wcscpy", w_wcscpy)
    A("wcsncpy", w_wcsncpy)
    A("wcscmp", w_wcscmp)
    A("wcsncmp", w_wcsncmp)
    A("wcschr", w_wcschr)
    A("wcsrchr", w_wcsrchr)
    A("towlower", w_tolower)
    A("towupper", w_toupper)
    A("CharUpperA", w_CharUpperA)
    A("CharLowerA", w_CharLowerA)
    A("CharUpperW", w_CharUpperW)
    A("CharLowerW", w_CharLowerW)

    // Time
    A("GetTickCount", w_GetTickCount)
    A("GetTickCount64", w_GetTickCount64)
    A("Sleep", w_Sleep)
    A("SleepEx", w_SleepEx)
    A("QueryPerformanceCounter", w_QueryPerformanceCounter)
    A("QueryPerformanceFrequency", w_QueryPerformanceFrequency)
    A("GetSystemTime", w_GetSystemTime)
    A("GetLocalTime", w_GetLocalTime)
    A("GetSystemTimeAsFileTime", w_GetSystemTimeAsFileTime)
    A("GetSystemTimePreciseAsFileTime", w_GetSystemTimePreciseAsFileTime)
    A("FileTimeToSystemTime", w_FileTimeToSystemTime)
    A("SystemTimeToFileTime", w_SystemTimeToFileTime)
    A("GetTimeZoneInformation", w_GetTimeZoneInformation)
    A("GetTimeZoneInformationForYear", w_GetTimeZoneInformationForYear)
    A("TzSpecificLocalTimeToSystemTime", w_TzSpecificLocalTimeToSystemTime)
    A("time", w_time)
    A("_time64", w_time)
    A("clock", w_clock)

    // UCRT / VCRUNTIME startup helpers (no ucrtbase.dll on NovaOS)
    A("_initterm", w_crt_initterm)
    A("_initterm_e", w_crt_initterm_e)
    A("_initialize_onexit_table", w_crt_initialize_onexit_table)
    A("_register_onexit_function", w_crt_register_onexit_function)
    A("_crt_atexit", w_crt_atexit)
    A("_register_thread_local_exe_atexit_callback", w_crt_register_tl_atexit)
    A("_set_app_type", w_crt_set_app_type)
    A("_set_fmode", w_crt_set_fmode)
    A("_set_new_mode", w_crt_set_new_mode)
    A("_configthreadlocale", w_crt_configthreadlocale)
    A("__setusermatherr", w_crt_setusermatherr)
    A("_configure_narrow_argv", w_crt_configure_narrow_argv)
    A("_initialize_narrow_environment", w_crt_initialize_narrow_environment)
    A("_get_initial_narrow_environment", w_crt_get_initial_narrow_environment)
    A("__p___argc", w_crt_p_argc)
    A("__p___argv", w_crt_p_argv)
    A("__p__commode", w_crt_p_commode)
    A("_c_exit", w_crt_c_exit)
    A("_cexit", w_crt_cexit)
    A("_exit", w_crt_exit2)
    A("exit", w_crt_exit2)
    A("terminate", w_crt_terminate)
    A("_seh_filter_exe", w_crt_seh_filter)
    A("__C_specific_handler", w_crt_c_specific_handler)
    A("__CxxFrameHandler3", w_crt_cxx_frame_handler)
    A("__current_exception", w_crt_current_exception)
    A("__current_exception_context", w_crt_current_exception_context)
    A("AddVectoredExceptionHandler", w_AddVectoredExceptionHandler)
    A("RtlNtStatusToDosError", w_RtlNtStatusToDosError)
    A("SetThreadStackGuarantee", w_SetThreadStackGuarantee)
    A("WaitOnAddress", w_WaitOnAddress)
    A("WakeByAddressAll", w_WakeByAddressAll)
    A("WakeByAddressSingle", w_WakeByAddressSingle)
    A("NtWriteFile", w_NtWriteFile)
    A("NtReadFile", w_NtReadFile)
    A("GetFileInformationByHandleEx", w_GetFileInformationByHandleEx)
    A("SetFileInformationByHandle", w_SetFileInformationByHandle)

    // Process / thread
    A("GetCurrentProcess", w_GetCurrentProcess)
    A("GetCurrentThread", w_GetCurrentThread)
    A("GetCurrentProcessId", w_GetCurrentProcessId)
    A("GetCurrentThreadId", w_GetCurrentThreadId)
    A("IsThreadAFiber", w_IsThreadAFiber)
    A("ExitProcess", w_ExitProcess)
    A("ExitThread", w_ExitThread)
    A("TerminateProcess", w_TerminateProcess)
    A("TerminateThread", w_TerminateThread)
    A("GetExitCodeProcess", w_GetExitCodeProcess)
    A("GetExitCodeThread", w_GetExitCodeThread)
    A("CreateThread", w_CreateThread)
    A("WaitForSingleObject", w_WaitForSingleObject)
    A("WaitForSingleObjectEx", w_WaitForSingleObjectEx)
    A("WaitForMultipleObjects", w_WaitForMultipleObjects)
    A("WaitForMultipleObjectsEx", w_WaitForMultipleObjectsEx)
    A("SwitchToThread", w_SwitchToThread)
    A("SetThreadPriority", w_SetThreadPriority)
    A("GetThreadPriority", w_GetThreadPriority)
    A("SetPriorityClass", w_SetPriorityClass)
    A("GetPriorityClass", w_GetPriorityClass)
    A("GetSystemInfo", w_GetSystemInfo)
    A("GetNativeSystemInfo", w_GetNativeSystemInfo)
    A("GetVersion", w_GetVersion)
    A("GetVersionExA", w_GetVersionExA)
    A("GetVersionExW", w_GetVersionExW)
    A("SetErrorMode", w_SetErrorMode)
    A("SetThreadErrorMode", w_SetThreadErrorMode)
    A("GetThreadErrorMode", w_GetThreadErrorMode)
    A("SetUnhandledExceptionFilter", w_SetUnhandledExceptionFilter)
    A("UnhandledExceptionFilter", w_UnhandledExceptionFilter)
    A("IsDebuggerPresent", w_IsDebuggerPresent)
    A("IsProcessorFeaturePresent", w_IsProcessorFeaturePresent)
    A("DebugBreak", w_DebugBreak)
    A("OutputDebugStringA", w_OutputDebugStringA)
    A("OutputDebugStringW", w_OutputDebugStringW)
    A("GetStartupInfoA", w_GetStartupInfoA)
    A("GetStartupInfoW", w_GetStartupInfoW)
    A("GetCommandLineA", w_GetCommandLineA)
    A("GetCommandLineW", w_GetCommandLineW)
    A("GetEnvironmentVariableA", w_GetEnvironmentVariableA)
    A("GetEnvironmentVariableW", w_GetEnvironmentVariableW)
    A("SetEnvironmentVariableA", w_SetEnvironmentVariableA)
    A("SetEnvironmentVariableW", w_SetEnvironmentVariableW)
    A("GetEnvironmentStringsA", w_GetEnvironmentStringsA)
    A("GetEnvironmentStringsW", w_GetEnvironmentStringsW)
    A("FreeEnvironmentStringsA", w_FreeEnvironmentStringsA)
    A("FreeEnvironmentStringsW", w_FreeEnvironmentStringsW)
    A("ExpandEnvironmentStringsA", w_ExpandEnvironmentStringsA)
    A("ExpandEnvironmentStringsW", w_ExpandEnvironmentStringsW)
    A("GetComputerNameA", w_GetComputerNameA)
    A("GetComputerNameW", w_GetComputerNameW)
    A("GetComputerNameExA", w_GetComputerNameExA)
    A("GetComputerNameExW", w_GetComputerNameExW)
    A("SetComputerNameA", w_SetComputerNameA)
    A("SetComputerNameW", w_SetComputerNameW)
    A("Beep", w_Beep)
    A("GetLastError", w_GetLastError)
    A("SetLastError", w_SetLastError)
    A("GetProcessTimes", w_GetProcessTimes)
    A("GetThreadTimes", w_GetThreadTimes)
    A("GetProcessId", w_GetProcessId)
    A("GetThreadId", w_GetThreadId)
    A("GetSystemTimes", w_GetSystemTimes)
    A("FlushInstructionCache", w_ret1)

    // Module / library
    A("GetModuleHandleA", w_GetModuleHandleA)
    A("GetModuleHandleW", w_GetModuleHandleW)
    A("GetModuleHandleExA", w_GetModuleHandleExA)
    A("GetModuleHandleExW", w_GetModuleHandleExW)
    A("GetModuleFileNameA", w_GetModuleFileNameA)
    A("GetModuleFileNameW", w_GetModuleFileNameW)
    A("GetModuleFileNameExA", w_GetModuleFileNameExA)
    A("GetModuleFileNameExW", w_GetModuleFileNameExW)
    A("GetProcAddress", w_GetProcAddress)
    A("LoadLibraryA", w_LoadLibraryA)
    A("LoadLibraryW", w_LoadLibraryW)
    A("LoadLibraryExA", w_LoadLibraryExA)
    A("LoadLibraryExW", w_LoadLibraryExW)
    A("FreeLibrary", w_FreeLibrary)
    A("DisableThreadLibraryCalls", w_DisableThreadLibraryCalls)

    // Synchronization
    A("InitializeCriticalSection", w_InitializeCriticalSection)
    A("InitializeCriticalSectionEx", w_InitializeCriticalSectionEx)
    A("InitializeCriticalSectionAndSpinCount", w_InitializeCriticalSectionAndSpinCount)
    A("EnterCriticalSection", w_EnterCriticalSection)
    A("LeaveCriticalSection", w_LeaveCriticalSection)
    A("DeleteCriticalSection", w_DeleteCriticalSection)
    A("TryEnterCriticalSection", w_TryEnterCriticalSection)
    A("InitializeSRWLock", w_InitializeSRWLock)
    A("AcquireSRWLockExclusive", w_AcquireSRWLockExclusive)
    A("AcquireSRWLockShared", w_AcquireSRWLockShared)
    A("ReleaseSRWLockExclusive", w_ReleaseSRWLockExclusive)
    A("ReleaseSRWLockShared", w_ReleaseSRWLockShared)
    A("TryAcquireSRWLockExclusive", w_TryAcquireSRWLockExclusive)
    A("TryAcquireSRWLockShared", w_TryAcquireSRWLockShared)
    A("InitOnceInitialize", w_InitOnceInitialize)
    A("InitOnceExecuteOnce", w_InitOnceExecuteOnce)
    A("InitOnceBeginInitialize", w_InitOnceBeginInitialize)
    A("InitOnceComplete", w_InitOnceComplete)
    A("SleepConditionVariableCS", w_SleepConditionVariableCS)
    A("SleepConditionVariableSRW", w_SleepConditionVariableSRW)
    A("WakeConditionVariable", w_WakeConditionVariable)
    A("WakeAllConditionVariable", w_WakeAllConditionVariable)
    A("TlsAlloc", w_TlsAlloc)
    A("TlsFree", w_TlsFree)
    A("TlsGetValue", w_TlsGetValue)
    A("TlsSetValue", w_TlsSetValue)
    A("FlsAlloc", w_FlsAlloc)
    A("FlsFree", w_FlsFree)
    A("FlsGetValue", w_FlsGetValue)
    A("FlsSetValue", w_FlsSetValue)
    A("EncodePointer", w_EncodePointer)
    A("DecodePointer", w_DecodePointer)
    A("InitializeSListHead", w_InitializeSListHead)
    A("RaiseException", w_RaiseException)
    A("RtlCaptureContext", w_RtlCaptureContext)
    A("RtlLookupFunctionEntry", w_RtlLookupFunctionEntry)
    A("RtlVirtualUnwind", w_RtlVirtualUnwind)
    A("RtlPcToFileHeader", w_RtlPcToFileHeader)
    A("RtlUnwind", w_RtlUnwind)
    A("RtlUnwindEx", w_RtlUnwindEx)
    A("CreateMutexA", w_CreateMutexA)
    A("CreateMutexW", w_CreateMutexW)
    A("CreateEventA", w_CreateEventA)
    A("CreateEventW", w_CreateEventW)
    A("CreateSemaphoreA", w_CreateSemaphoreA)
    A("CreateSemaphoreW", w_CreateSemaphoreW)
    A("OpenMutexA", w_OpenMutexA)
    A("OpenMutexW", w_OpenMutexW)
    A("OpenEventA", w_OpenEventA)
    A("OpenEventW", w_OpenEventW)
    A("ReleaseMutex", w_ReleaseMutex)
    A("ReleaseSemaphore", w_ReleaseSemaphore)
    A("SetEvent", w_SetEvent)
    A("ResetEvent", w_ResetEvent)
    A("PulseEvent", w_PulseEvent)
    A("CreateWaitableTimerA", w_CreateWaitableTimerA)
    A("CreateWaitableTimerW", w_CreateWaitableTimerW)
    A("SetWaitableTimer", w_SetWaitableTimer)

    // Files
    A("CreateFileA", w_CreateFileA)
    A("CreateFileW", w_CreateFileW)
    A("GetFileSize", w_GetFileSize)
    A("GetFileSizeEx", w_GetFileSizeEx)
    A("SetFilePointer", w_SetFilePointer)
    A("SetFilePointerEx", w_SetFilePointerEx)
    A("GetFileAttributesA", w_GetFileAttributesA)
    A("GetFileAttributesW", w_GetFileAttributesW)
    A("SetFileAttributesA", w_SetFileAttributesA)
    A("SetFileAttributesW", w_SetFileAttributesW)
    A("GetFileTime", w_GetFileTime)
    A("SetFileTime", w_SetFileTime)
    A("FindFirstFileA", w_FindFirstFileA)
    A("FindFirstFileW", w_FindFirstFileW)
    A("FindFirstFileExW", w_FindFirstFileExW)
    A("FindNextFileA", w_FindNextFileA)
    A("FindNextFileW", w_FindNextFileW)
    A("FindClose", w_FindClose)
    A("DeleteFileA", w_DeleteFileA)
    A("DeleteFileW", w_DeleteFileW)
    A("CopyFileA", w_CopyFileA)
    A("CopyFileW", w_CopyFileW)
    A("MoveFileA", w_MoveFileA)
    A("MoveFileW", w_MoveFileW)
    A("MoveFileExA", w_MoveFileExA)
    A("MoveFileExW", w_MoveFileExW)
    A("CreateDirectoryA", w_CreateDirectoryA)
    A("CreateDirectoryW", w_CreateDirectoryW)
    A("RemoveDirectoryA", w_RemoveDirectoryA)
    A("RemoveDirectoryW", w_RemoveDirectoryW)
    A("GetCurrentDirectoryA", w_GetCurrentDirectoryA)
    A("GetCurrentDirectoryW", w_GetCurrentDirectoryW)
    A("SetCurrentDirectoryA", w_SetCurrentDirectoryA)
    A("SetCurrentDirectoryW", w_SetCurrentDirectoryW)
    A("GetFullPathNameA", w_GetFullPathNameA)
    A("GetFullPathNameW", w_GetFullPathNameW)
    A("GetTempPathA", w_GetTempPathA)
    A("GetTempPathW", w_GetTempPathW)
    // Rust std::env::temp_dir() calls GetTempPath2W on modern Windows; without
    // this export it hit the zero-returning import stub and PhotoCraft fell back
    // to a dead C:\TEMP path.  Same semantics as GetTempPathW here.
    A("GetTempPath2W", w_GetTempPathW)
    A("GetTempPath2A", w_GetTempPathA)
    A("GetTempFileNameA", w_GetTempFileNameA)
    A("GetTempFileNameW", w_GetTempFileNameW)
    A("GetDiskFreeSpaceA", w_GetDiskFreeSpaceA)
    A("GetDiskFreeSpaceW", w_GetDiskFreeSpaceW)
    A("GetDiskFreeSpaceExA", w_GetDiskFreeSpaceExA)
    A("GetDiskFreeSpaceExW", w_GetDiskFreeSpaceExW)
    A("GetDriveTypeA", w_GetDriveTypeA)
    A("GetDriveTypeW", w_GetDriveTypeW)
    A("GetVolumeInformationA", w_GetVolumeInformationA)
    A("GetVolumeInformationW", w_GetVolumeInformationW)
    A("GetLogicalDrives", w_GetLogicalDrives)
    A("GetLogicalDriveStringsA", w_GetLogicalDriveStringsA)
    A("GetLogicalDriveStringsW", w_GetLogicalDriveStringsW)
    A("CreateFileMappingA", w_CreateFileMappingA)
    A("CreateFileMappingW", w_CreateFileMappingW)
    A("MapViewOfFile", w_MapViewOfFile)
    A("UnmapViewOfFile", w_UnmapViewOfFile)
    A("FlushViewOfFile", w_FlushViewOfFile)

    // Code pages / locale
    A("GetACP", w_GetACP)
    A("GetOEMCP", w_GetOEMCP)
    A("GetUserDefaultLCID", w_GetUserDefaultLCID)
    A("GetSystemDefaultLCID", w_GetSystemDefaultLCID)
    A("GetUserDefaultUILanguage", w_GetUserDefaultUILanguage)
    A("GetSystemDefaultLangID", w_GetSystemDefaultLangID)
    A("GetUserDefaultLangID", w_GetUserDefaultLangID)
    A("GetThreadLocale", w_GetThreadLocale)
    A("SetThreadLocale", w_SetThreadLocale)
    A("GetThreadUILanguage", w_GetThreadUILanguage)
    A("SetThreadUILanguage", w_SetThreadUILanguage)
    A("IsValidCodePage", w_IsValidCodePage)
    A("GetCPInfo", w_GetCPInfo)
    A("GetCPInfoExA", w_GetCPInfoExA)
    A("GetCPInfoExW", w_GetCPInfoExW)
    A("MultiByteToWideChar", w_MultiByteToWideChar)
    A("WideCharToMultiByte", w_WideCharToMultiByte)
    A("CompareStringA", w_CompareStringA)
    A("CompareStringW", w_CompareStringW)
    A("CompareStringEx", w_CompareStringEx)
    A("LCMapStringA", w_LCMapStringA)
    A("LCMapStringW", w_LCMapStringW)
    A("LCMapStringEx", w_LCMapStringEx)
    A("GetStringTypeA", w_GetStringTypeA)
    A("GetStringTypeW", w_GetStringTypeW)
    A("IsValidLocale", w_IsValidLocale)
    A("GetLocaleInfoA", w_GetLocaleInfoA)
    A("GetLocaleInfoW", w_GetLocaleInfoW)
    A("GetLocaleInfoEx", w_GetLocaleInfoEx)
    A("EnumSystemLocalesA", w_EnumSystemLocalesA)
    A("EnumSystemLocalesW", w_EnumSystemLocalesW)
    A("FormatMessageA", w_FormatMessageA)
    A("FormatMessageW", w_FormatMessageW)

    // Misc KERNEL32
    A("GetSystemDirectoryA", w_GetSystemDirectoryA)
    A("GetSystemDirectoryW", w_GetSystemDirectoryW)
    A("GetWindowsDirectoryA", w_GetWindowsDirectoryA)
    A("GetWindowsDirectoryW", w_GetWindowsDirectoryW)
    A("GetSystemWow64DirectoryA", w_GetSystemWow64DirectoryA)
    A("GetSystemWow64DirectoryW", w_GetSystemWow64DirectoryW)
    A("GlobalMemoryStatusEx", w_GlobalMemoryStatusEx)
    A("GetFileAttributesExA", w_GetFileAttributesExA)
    A("GetFileAttributesExW", w_GetFileAttributesExW)
    A("GetLongPathNameA", w_GetLongPathNameA)
    A("GetLongPathNameW", w_GetLongPathNameW)
    A("GetShortPathNameA", w_GetShortPathNameA)
    A("GetShortPathNameW", w_GetShortPathNameW)
    A("AreFileApisANSI", w_AreFileApisANSI)
    A("SetThreadExecutionState", w_SetThreadExecutionState)
    A("GetSystemPowerStatus", w_GetSystemPowerStatus)
    A("GetActiveProcessorCount", w_GetActiveProcessorCount)
    A("GetCurrentProcessorNumber", w_GetCurrentProcessorNumber)
    A("SetThreadAffinityMask", w_SetThreadAffinityMask)
    A("SetProcessAffinityMask", w_SetProcessAffinityMask)
    A("GetProcessAffinityMask", w_GetProcessAffinityMask)
    A("SetProcessWorkingSetSize", w_SetProcessWorkingSetSize)
    A("CreateToolhelp32Snapshot", w_CreateToolhelp32Snapshot)
    A("Process32First", w_Process32First)
    A("Process32Next", w_Process32Next)
    A("Thread32First", w_Thread32First)
    A("Thread32Next", w_Thread32Next)
    A("Module32First", w_Module32First)
    A("Module32Next", w_Module32Next)
    A("DeviceIoControl", w_DeviceIoControl)
    A("GetOverlappedResult", w_GetOverlappedResult)
    A("CancelIo", w_CancelIo)
    A("CreateIoCompletionPort", w_CreateIoCompletionPort)

    // RustPython extras
    A("atan2", w_atan2)
    A("ceil", w_ceil)
    A("cos", w_cos)
    A("exp", w_exp)
    A("floor", w_floor)
    A("fma", w_fma)
    A("fmod", w_fmod)
    A("_hypot", w_hypot)
    A("log", w_log)
    A("pow", w_pow)
    A("rint", w_rint)
    A("sin", w_sin)
    A("trunc", w_trunc)
    A("_gmtime64_s", w_gmtime64_s)
    A("_localtime64_s", w_localtime64_s)
    A("_mktime64", w_mktime64)
    A("wcsftime", w_wcsftime)
    A("localeconv", w_localeconv)
    A("strerror", w_strerror)
    A("_set_thread_local_invalid_parameter_handler", w_set_thread_local_invalid_parameter_handler)
    A("_setmode", w_setmode)
    A("_CxxThrowException", w_CxxThrowException)
    A("FillConsoleOutputAttribute", w_FillConsoleOutputAttribute)
    A("FillConsoleOutputCharacterA", w_FillConsoleOutputCharacterA)
    A("GetConsoleCursorInfo", w_GetConsoleCursorInfo)
    A("SetConsoleCursorInfo", w_SetConsoleCursorInfo)
    A("ReadConsoleInputW", w_ReadConsoleInputW)
    A("CreateWaitableTimerExW", w_CreateWaitableTimerExW)
    A("GetSystemTimeAdjustment", w_GetSystemTimeAdjustment)
    A("SystemTimeToTzSpecificLocalTime", w_SystemTimeToTzSpecificLocalTime)
    A("ConvertThreadToFiber", w_ConvertThreadToFiber)
    A("ConvertFiberToThread", w_ConvertFiberToThread)
    A("CreateFiber", w_CreateFiber)
    A("DeleteFiber", w_DeleteFiber)
    A("SwitchToFiber", w_SwitchToFiber)
    A("OpenClipboard", w_OpenClipboard)
    A("CloseClipboard", w_CloseClipboard)
    A("GetClipboardData", w_GetClipboardData)
    A("GetCurrentThreadStackLimits", w_GetCurrentThreadStackLimits)
    A("ImpersonateAnonymousToken", w_ImpersonateAnonymousToken)
    A("RevertToSelf", w_RevertToSelf)
    A("LockFileEx", w_LockFileEx)
    A("ProcessPrng", w_ProcessPrng)
    A("GetFileVersionInfoSizeW", w_GetFileVersionInfoSizeW)
    A("GetFileVersionInfoW", w_GetFileVersionInfoW)
    A("VerQueryValueW", w_VerQueryValueW)

    A("_errno", w_errno)
    A("sqrt", w_sqrt)
    A("atan", w_atan)
    A("tan", w_tan)
    A("asin", w_asin)
    A("acos", w_acos)
    A("sinh", w_sinh)
    A("cosh", w_cosh)
    A("tanh", w_tanh)
    A("asinh", w_asinh)
    A("acosh", w_acosh)
    A("atanh", w_atanh)
    A("cbrt", w_cbrt)
    A("erf", w_erf)
    A("erfc", w_erfc)
    A("exp2", w_exp2)
    A("expm1", w_expm1)
    A("frexp", w_frexp)
    A("ldexp", w_ldexp)
    A("log10", w_log10)
    A("log2", w_log2)
    A("log1p", w_log1p)
    A("modf", w_modf)
    A("nextafter", w_nextafter)
    A("round", w_round)
    A("GetFinalPathNameByHandleW", w_GetFinalPathNameByHandleW)
    A("Module32FirstW", w_Module32FirstW)
    A("Module32NextW", w_Module32NextW)
    A("Process32FirstW", w_Process32FirstW)
    A("Process32NextW", w_Process32NextW)
    A("OpenProcess", w_OpenProcess)
    A("QueryDosDeviceW", w_QueryDosDeviceW)
    A("ReadProcessMemory", w_ReadProcessMemory)

    A("AddDllDirectory", AddDllDirectory)
    A("AssignProcessToJobObject", AssignProcessToJobObject)
    A("CancelIoEx", CancelIoEx)
    A("CertCloseStore", CertCloseStore)
    A("CertDuplicateCertificateContext", CertDuplicateCertificateContext)
    A("CertEnumCRLsInStore", CertEnumCRLsInStore)
    A("CertEnumCertificatesInStore", CertEnumCertificatesInStore)
    A("CertFreeCertificateContext", CertFreeCertificateContext)
    A("CertGetEnhancedKeyUsage", CertGetEnhancedKeyUsage)
    A("CertOpenStore", CertOpenStore)
    A("CertOpenSystemStoreW", CertOpenSystemStoreW)
    A("CoCreateInstance", w_eFail)
    A("CoCreateFreeThreadedMarshaler", w_eFail)
    A("CoIncrementMTAUsage", w_eFail)
    A("DWriteCreateFactory", w_eFail)
    A("PTOpenProvider", w_eFail)
    A("PTCloseProvider", w_eFail)
    A("PTConvertDevModeToPrintTicket", w_eFail)
    A("PTConvertPrintTicketToDevMode", w_eFail)
    A("PTGetPrintCapabilities", w_eFail)
    A("PTMergeAndValidatePrintTicket", w_eFail)
    A("CoInitializeEx", CoInitializeEx)
    A("CoInitializeSecurity", CoInitializeSecurity)
    A("CoSetProxyBlanket", CoSetProxyBlanket)
    A("CoTaskMemFree", CoTaskMemFree)
    A("CoUninitialize", CoUninitialize)
    A("CompareStringOrdinal", s_compareordinal)
    A("ConnectNamedPipe", ConnectNamedPipe)
    A("ConvertInterfaceLuidToNameW", ConvertInterfaceLuidToNameW)
    A("ConvertStringSecurityDescriptorToSecurityDescriptorW", ConvertStringSecurityDescriptorToSecurityDescriptorW)
    A("CopyFile2", CopyFile2)
    A("CreateHardLinkW", CreateHardLinkW)
    A("CreateJobObjectW", CreateJobObjectW)
    A("CreateNamedPipeW", CreateNamedPipeW)
    A("CreatePipe", CreatePipe)
    A("CreateProcessW", CreateProcessW)
    A("CreateSymbolicLinkW", CreateSymbolicLinkW)
    A("DeleteProcThreadAttributeList", DeleteProcThreadAttributeList)
    A("DeregisterEventSource", DeregisterEventSource)
    A("DuplicateHandle", DuplicateHandle)
    A("FindFirstVolumeW", FindFirstVolumeW)
    A("FindNextVolumeW", FindNextVolumeW)
    A("FindVolumeClose", FindVolumeClose)
    A("FreeMibTable", FreeMibTable)
    A("GenerateConsoleCtrlEvent", GenerateConsoleCtrlEvent)
    A("GetErrorInfo", GetErrorInfo)
    A("GetErrorMode", GetErrorMode)
    A("GetHandleInformation", GetHandleInformation)
    A("GetIfTable2Ex", GetIfTable2Ex)
    A("GetNamedPipeHandleStateW", GetNamedPipeHandleStateW)
    A("GetQueuedCompletionStatus", GetQueuedCompletionStatus)
    A("GetThreadDescription", GetThreadDescription)
    A("GetVolumePathNameW", GetVolumePathNameW)
    A("GetVolumePathNamesForVolumeNameW", GetVolumePathNamesForVolumeNameW)
    A("InitializeProcThreadAttributeList", InitializeProcThreadAttributeList)
    A("NeedCurrentDirectoryForExePathW", NeedCurrentDirectoryForExePathW)
    A("OpenFileMappingW", OpenFileMappingW)
    A("PathCchSkipRoot", PathCchSkipRoot)
    A("PeekNamedPipe", PeekNamedPipe)
    A("PlaySoundW", PlaySoundW)
    A("PostQueuedCompletionStatus", PostQueuedCompletionStatus)
    A("ProgIDFromCLSID", ProgIDFromCLSID)
    A("RegConnectRegistryW", RegConnectRegistryW)
    A("RegCreateKeyW", RegCreateKeyW)
    A("RegDeleteKeyExW", RegDeleteKeyExW)
    A("RegDeleteTreeW", RegDeleteTreeW)
    A("RegDisableReflectionKey", RegDisableReflectionKey)
    A("RegEnableReflectionKey", RegEnableReflectionKey)
    A("RegLoadKeyW", RegLoadKeyW)
    A("RegQueryReflectionKey", RegQueryReflectionKey)
    A("RegSaveKeyW", RegSaveKeyW)
    A("RegisterEventSourceW", RegisterEventSourceW)
    A("RegisterWaitForSingleObject", RegisterWaitForSingleObject)
    A("RemoveDllDirectory", RemoveDllDirectory)
    A("RemoveVectoredExceptionHandler", RemoveVectoredExceptionHandler)
    A("ReportEventW", ReportEventW)
    A("ResumeThread", ResumeThread)
    A("RpcStringFreeW", RpcStringFreeW)
    A("SetEndOfFile", SetEndOfFile)
    A("SetHandleInformation", SetHandleInformation)
    A("SetInformationJobObject", SetInformationJobObject)
    A("SetNamedPipeHandleState", SetNamedPipeHandleState)
    A("SetThreadDescription", SetThreadDescription)
    A("SysAllocStringLen", SysAllocStringLen)
    A("SysFreeString", SysFreeString)
    A("SysStringLen", SysStringLen)
    A("TerminateJobObject", TerminateJobObject)
    A("UnregisterWait", UnregisterWait)
    A("UnregisterWaitEx", UnregisterWaitEx)
    A("UpdateProcThreadAttribute", UpdateProcThreadAttribute)
    A("UuidCreateSequential", UuidCreateSequential)
    A("UuidFromStringW", UuidFromStringW)
    A("UuidToStringW", UuidToStringW)
    A("VariantToString", VariantToString)
    A("WSAConnect", WSAConnect)
    A("WSADuplicateSocketW", WSADuplicateSocketW)
    A("WSAGetLastError", s_wsagetlasterror)
    A("WSAIoctl", WSAIoctl)
    A("WSARecv", WSARecv)
    A("WSARecvFrom", WSARecvFrom)
    A("WSASend", WSASend)
    A("WSASendTo", WSASendTo)
    A("WSASocketW", WSASocketW)
    A("WSAStartup", s_wsastartup)
    A("WSAStringToAddressW", WSAStringToAddressW)
    A("WaitNamedPipeW", WaitNamedPipeW)
    A("WriteConsoleInputW", WriteConsoleInputW)
    A("__CxxFrameHandler4", __CxxFrameHandler4)
    A("__acrt_iob_func", s_iob_func)
    A("__std_terminate", s_std_terminate)
    A("__stdio_common_vfprintf", s_vfprintf)
    A("__stdio_common_vsprintf", s_vsprintf)
    A("__stdio_common_vsscanf", s_vsscanf)
    A("_chsize_s", s_chsize_s)
    A("_close", s_close)
    A("_commit", _commit)
    A("_cwait", _cwait)
    A("_dup", s_dup)
    A("_dup2", _dup2)
    A("_fileno", s_fileno)
    A("_get_doserrno", s_get_doserrno)
    A("_get_errno", s_get_errno)
    A("_get_osfhandle", s_osfhandle)
    A("_getch", s_getch)
    A("_getche", s_getche)
    A("_getwch", s_getwch)
    A("_getwche", s_getwche)
    A("_heapmin", _heapmin)
    A("_isatty", s_isatty)
    A("_kbhit", s_kbhit)
    A("_locking", _locking)
    A("_lseek", s_lseek)
    A("_open_osfhandle", _open_osfhandle)
    A("_putch", s_putch)
    A("_putwch", s_putwch)
    A("_read", s_read)
    A("_set_doserrno", s_set_doserrno)
    A("_set_errno", s_set_errno)
    A("_umask", _umask)
    A("_ungetch", s_ungetch)
    A("_ungetwch", s_ungetwch)
    A("_wassert", s_wassert)
    A("_wexecv", s_wexecv)
    A("_wexecve", s_wexecve)
    A("_wopen", s_wopen)
    A("_wputenv", s_wputenv)
    A("_write", s_write)
    A("_wspawnv", s_wspawnv)
    A("_wspawnve", s_wspawnve)
    A("abort", s_abort)
    A("accept", accept)
    A("bind", bind)
    A("bsearch", s_bsearch)
    A("closesocket", closesocket)
    A("connect", connect)
    A("freeaddrinfo", freeaddrinfo)
    A("getaddrinfo", getaddrinfo)
    A("getenv", s_getenv)
    A("getnameinfo", getnameinfo)
    A("getpeername", getpeername)
    A("getprotobyname", getprotobyname)
    A("getservbyname", getservbyname)
    A("getservbyport", getservbyport)
    A("getsockname", getsockname)
    A("getsockopt", getsockopt)
    A("if_indextoname", if_indextoname)
    A("if_nametoindex", if_nametoindex)
    A("ioctlsocket", ioctlsocket)
    A("listen", listen)
    A("raise", s_raise)
    A("recv", recv)
    A("recvfrom", recvfrom)
    A("select", select)
    A("send", send)
    A("sendto", sendto)
    A("setlocale", s_setlocale)
    A("setsockopt", setsockopt)
    A("shutdown", shutdown)
    A("signal", s_signal)
    A("socket", socket)
    A("system", s_system)
    A("wcscoll", wcscoll)
    A("wcsxfrm", wcsxfrm)
};

#undef A
