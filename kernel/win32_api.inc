// ---------------------------------------------------------------------------
// Assorted KERNEL32 helpers and the first half of the import table
// ---------------------------------------------------------------------------
static u64 w_ret0() { return 0; }
static u64 w_ret1() { return 1; }
static u64 w_fake() { return 0x9000; }
static void w_nop() {}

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
static int w_AreFileApisANSI() { return 1; }
static u32 w_SetThreadExecutionState(u32 flags) { (void)flags; return 1; }
static int w_GetSystemPowerStatus(void* s)
{
    if (s) memset(s, 0, 12);
    return 1;
}
static u32 w_GetActiveProcessorCount(u16 group) { (void)group; return 1; }
static u32 w_GetCurrentProcessorNumber() { return 0; }
static u64 w_SetThreadAffinityMask(void* th, u64 mask) { (void)th; return mask; }
static int w_SetProcessAffinityMask(void* p, u64 mask) { (void)p; (void)mask; return 1; }
static int w_GetProcessAffinityMask(void* p, u64* a, u64* b)
{
    (void)p;
    if (a) *a = 1;
    if (b) *b = 1;
    return 0;
}
static int w_SetProcessWorkingSetSize(void* p, usize min, usize max)
{
    (void)p; (void)min; (void)max;
    return 1;
}
static void* w_CreateToolhelp32Snapshot(u32 flags, u32 pid)
{
    (void)flags; (void)pid;
    seterr(6);
    return H_INVALID;
}
static int w_Process32First(void* s, void* e) { (void)s; (void)e; return 0; }
static int w_Process32Next(void* s, void* e) { (void)s; (void)e; return 0; }
static int w_Thread32First(void* s, void* e) { (void)s; (void)e; return 0; }
static int w_Thread32Next(void* s, void* e) { (void)s; (void)e; return 0; }
static int w_Module32First(void* s, void* e) { (void)s; (void)e; return 0; }
static int w_Module32Next(void* s, void* e) { (void)s; (void)e; return 0; }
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
    A("time", w_time)
    A("_time64", w_time)
    A("clock", w_clock)

    // Process / thread
    A("GetCurrentProcess", w_GetCurrentProcess)
    A("GetCurrentThread", w_GetCurrentThread)
    A("GetCurrentProcessId", w_GetCurrentProcessId)
    A("GetCurrentThreadId", w_GetCurrentThreadId)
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
    A("GetProcessTimes", w_ret1)
    A("GetThreadTimes", w_ret1)
    A("GetProcessId", w_ret1)
    A("GetThreadId", w_ret1)
    A("GetSystemTimes", w_ret1)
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
};

#undef A
