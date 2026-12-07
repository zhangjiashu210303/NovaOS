// Generic Win32/UCRT compatibility stubs for the full RustPython build.
static int s_isatty(int fd);
#define PYSTUB0(n) static u64 n() { return 0; }
#define PYSTUB1(n) static u64 n() { return 1; }

PYSTUB1(AddDllDirectory)
PYSTUB1(AssignProcessToJobObject)
PYSTUB1(CancelIoEx)
PYSTUB1(CertCloseStore)
PYSTUB1(CertDuplicateCertificateContext)
PYSTUB1(CertEnumCRLsInStore)
PYSTUB1(CertEnumCertificatesInStore)
PYSTUB1(CertFreeCertificateContext)
PYSTUB1(CertGetEnhancedKeyUsage)
PYSTUB1(CertOpenStore)
PYSTUB1(CertOpenSystemStoreW)
PYSTUB0(CoCreateInstance)
PYSTUB1(CoInitializeEx)
PYSTUB1(CoInitializeSecurity)
PYSTUB1(CoSetProxyBlanket)
PYSTUB1(CoTaskMemFree)
PYSTUB1(CoUninitialize)
static int s_compareordinal(const u16* a, const u16* b, int n, int ignore)
{
    (void)ignore;
    if (!a || !b) return 0;
    for (int i = 0; i < n; ++i) if (a[i] != b[i]) return 1;
    return 2;
}
PYSTUB1(ConnectNamedPipe)
PYSTUB0(ConvertInterfaceLuidToNameW)
PYSTUB0(ConvertStringSecurityDescriptorToSecurityDescriptorW)
PYSTUB0(CopyFile2)
PYSTUB0(CreateHardLinkW)
PYSTUB0(CreateJobObjectW)
PYSTUB0(CreateNamedPipeW)
PYSTUB1(CreatePipe)
PYSTUB0(CreateProcessW)
PYSTUB0(CreateSymbolicLinkW)
PYSTUB0(DeleteProcThreadAttributeList)
PYSTUB1(DeregisterEventSource)
PYSTUB1(DuplicateHandle)
PYSTUB0(FindFirstVolumeW)
PYSTUB0(FindNextVolumeW)
PYSTUB1(FindVolumeClose)
PYSTUB1(FreeMibTable)
PYSTUB1(GenerateConsoleCtrlEvent)
PYSTUB0(GetErrorInfo)
PYSTUB0(GetErrorMode)
PYSTUB1(GetHandleInformation)
PYSTUB0(GetIfTable2Ex)
PYSTUB1(GetNamedPipeHandleStateW)
PYSTUB1(GetQueuedCompletionStatus)
PYSTUB1(GetThreadDescription)
PYSTUB0(GetVolumePathNameW)
PYSTUB0(GetVolumePathNamesForVolumeNameW)
PYSTUB0(InitializeProcThreadAttributeList)
PYSTUB0(NeedCurrentDirectoryForExePathW)
PYSTUB0(OpenFileMappingW)
// HRESULT PathCchSkipRoot(PCWSTR path, PCWSTR* rootEnd).  RustPython asserts
// that *rootEnd is non-null on success, so the generic "return S_OK" stub made
// every path lookup panic.  Report the root length like the real API does.
static u64 PathCchSkipRoot(const u16* path, const u16** rootEnd)
{
    if (!path || !rootEnd)
        return 0x80070057ULL;               // E_INVALIDARG
    usize n = 0;
    if (path[0] && path[1] == ':')
        n = 2;                              // drive designator
    else if (path[0] == '\\' && path[1] == '\\') {
        usize i = 2;                        // \\server\\share
        while (path[i] && path[i] != '\\') ++i;
        if (path[i] == '\\') ++i;
        while (path[i] && path[i] != '\\') ++i;
        n = i;
    }
    if (!n)
        return 0x80070057ULL;
    while (path[n] == '\\' || path[n] == '/')
        ++n;
    *rootEnd = path + n;
    return 0;
}
PYSTUB1(PeekNamedPipe)
PYSTUB0(PlaySoundW)
PYSTUB1(PostQueuedCompletionStatus)
PYSTUB0(ProgIDFromCLSID)
PYSTUB0(RegConnectRegistryW)
PYSTUB0(RegCreateKeyW)
PYSTUB0(RegDeleteKeyExW)
PYSTUB0(RegDeleteTreeW)
PYSTUB0(RegDisableReflectionKey)
PYSTUB0(RegEnableReflectionKey)
PYSTUB0(RegLoadKeyW)
PYSTUB0(RegQueryReflectionKey)
PYSTUB0(RegSaveKeyW)
PYSTUB1(RegisterEventSourceW)
PYSTUB1(RegisterWaitForSingleObject)
PYSTUB1(RemoveDllDirectory)
PYSTUB1(RemoveVectoredExceptionHandler)
PYSTUB1(ReportEventW)
PYSTUB1(ResumeThread)
PYSTUB1(RpcStringFreeW)
PYSTUB1(SetEndOfFile)
PYSTUB1(SetHandleInformation)
PYSTUB1(SetInformationJobObject)
PYSTUB1(SetNamedPipeHandleState)
PYSTUB1(SetThreadDescription)
PYSTUB0(SysAllocStringLen)
PYSTUB1(SysFreeString)
PYSTUB0(SysStringLen)
PYSTUB1(TerminateJobObject)
PYSTUB1(UnregisterWait)
PYSTUB1(UnregisterWaitEx)
PYSTUB1(UpdateProcThreadAttribute)
PYSTUB0(UuidCreateSequential)
PYSTUB0(UuidFromStringW)
PYSTUB0(UuidToStringW)
PYSTUB0(VariantToString)
PYSTUB0(WSAConnect)
PYSTUB0(WSADuplicateSocketW)
static int s_wsagetlasterror() { return 10022; }
PYSTUB0(WSAIoctl)
PYSTUB0(WSARecv)
PYSTUB0(WSARecvFrom)
PYSTUB0(WSASend)
PYSTUB0(WSASendTo)
PYSTUB0(WSASocketW)
static int s_wsastartup() { return 0; }
PYSTUB0(WSAStringToAddressW)
PYSTUB1(WaitNamedPipeW)
PYSTUB1(WriteConsoleInputW)
PYSTUB1(__CxxFrameHandler4)
static void* g_iob[3] = { (void*)1, (void*)2, (void*)3 };
static void* s_iob_func(u32 fd) { return fd < 3 ? g_iob[fd] : nullptr; }
static void s_std_terminate() { w_crt_terminate(); }
static int s_vfprintf() { return 0; }
static int s_vsprintf() { return 0; }
static int s_vsscanf() { return 0; }
static int s_chsize_s(int fd, i64 size) { (void)fd; (void)size; return -1; }
// CRT descriptors -----------------------------------------------------
// RustPython's io layer opens files with _wopen and reads them with
// read(fd, ...), so this table has to be real: the previous stubs made every
// import fail with OSError(0) right after the file was opened.
static const int MAX_CRT_FD = 64;
static void* g_crtHandle[MAX_CRT_FD];
static bool g_crtUsed[MAX_CRT_FD];

static void* crt_handle(int fd)
{
    if (fd < 0) return nullptr;
    if (fd == 0) return g_stdIn;
    if (fd == 1) return g_stdOut;
    if (fd == 2) return g_stdErr;
    if (fd >= MAX_CRT_FD || !g_crtUsed[fd]) return nullptr;
    return g_crtHandle[fd];
}

static int crt_alloc(void* h)
{
    for (int i = 3; i < MAX_CRT_FD; ++i)
        if (!g_crtUsed[i]) { g_crtUsed[i] = true; g_crtHandle[i] = h; return i; }
    return -1;
}

static int s_close(int fd)
{
    if (fd >= 0 && fd <= 2) return 0;
    void* h = crt_handle(fd);
    if (!h) { g_pyErrno = 9; return -1; }        // EBADF
    g_crtUsed[fd] = false;
    g_crtHandle[fd] = nullptr;
    w_CloseHandle(h);
    return 0;
}
PYSTUB1(_commit)
PYSTUB0(_cwait)
static int s_dup(int fd) { return s_isatty(fd) ? fd : -1; }
PYSTUB1(_dup2)
static int s_fileno(void* f) { return f == g_iob[0] ? 0 : f == g_iob[1] ? 1 : f == g_iob[2] ? 2 : -1; }
static int s_get_doserrno() { return g_pyErrno; }
static int s_get_errno() { return g_pyErrno; }
static void* s_osfhandle(int fd) { return crt_handle(fd); }
static int s_getch() { return -1; }
static int s_getche() { return -1; }
static int s_getwch() { return -1; }
static int s_getwche() { return -1; }
PYSTUB1(_heapmin)
static int s_isatty(int fd) { return fd >= 0 && fd <= 2 ? 1 : 0; }
static int s_kbhit() { return 0; }
PYSTUB1(_locking)
static i64 s_lseek(int fd, i64 off, int whence)
{
    void* h = crt_handle(fd);
    if (!h) { g_pyErrno = 9; return -1; }
    i64 np = 0;
    u32 method = whence == 1 ? 1u : whence == 2 ? 2u : 0u;
    if (!w_SetFilePointerEx(h, off, &np, method)) { g_pyErrno = 5; return -1; }
    return np;
}
static int _open_osfhandle(void* h, int flags)
{
    (void)flags;
    if (!h || h == H_INVALID) { g_pyErrno = 9; return -1; }
    int fd = crt_alloc(h);
    if (fd < 0) { g_pyErrno = 24; return -1; }   // EMFILE
    return fd;
}
static int s_putch(int ch) { char c = (char)ch; outn(&c, 1); return ch; }
static int s_putwch(int ch) { char c = (char)ch; outn(&c, 1); return ch; }
static int s_read(int fd, void* buf, u32 n)
{
    void* h = crt_handle(fd);
    if (!h) { g_pyErrno = 9; return -1; }
    u32 got = 0;
    if (!w_ReadFile(h, buf, n, &got, nullptr)) { g_pyErrno = 5; return -1; }
    return (int)got;
}
static void s_set_doserrno(int v) { g_pyErrno = v; }
static void s_set_errno(int v) { g_pyErrno = v; }
PYSTUB1(_umask)
static int s_ungetch(int ch) { (void)ch; return -1; }
static int s_ungetwch(int ch) { (void)ch; return -1; }
static void s_wassert() {}
static int s_wexecv() { return -1; }
static int s_wexecve() { return -1; }
static int s_wopen(const u16* path, int flags, int mode)
{
    (void)mode;
    if (!path) { g_pyErrno = 22; return -1; }    // EINVAL
    u32 access = 0x80000000u;                    // GENERIC_READ
    int acc = flags & 3;
    if (acc == 1 || acc == 2)
        access |= 0x40000000u;                   // GENERIC_WRITE
    u32 disp = 3;                                // OPEN_EXISTING
    if (flags & 0x0100)                          // _O_CREAT
        disp = (flags & 0x0200) ? 2u : 4u;       // CREATE_ALWAYS : OPEN_ALWAYS
    else if (flags & 0x0200)                     // _O_TRUNC
        disp = 2;                                // CREATE_ALWAYS (truncates)

    char a[260];
    w2a(path, a, sizeof(a));
    void* h = w_CreateFileA(a, access, 3, nullptr, disp, 0, nullptr);
    if (h == H_INVALID) {
        g_pyErrno = 2;                           // ENOENT
        return -1;
    }
    int fd = crt_alloc(h);
    if (fd < 0) {
        w_CloseHandle(h);
        g_pyErrno = 24;                          // EMFILE
        return -1;
    }
    if (acc == 1)                                // append: seek to end
        w_SetFilePointerEx(h, 0, nullptr, 2);
    return fd;
}
static int s_wputenv() { return -1; }
static int s_write(int fd, const void* buf, u32 n)
{
    void* h = crt_handle(fd);
    if (!h) { g_pyErrno = 9; return -1; }
    u32 written = 0;
    if (!w_WriteFile(h, buf, n, &written, nullptr)) { g_pyErrno = 5; return -1; }
    return (int)written;
}
static int s_wspawnv() { return -1; }
static int s_wspawnve() { return -1; }
static void s_abort() { w_crt_terminate(); }
PYSTUB1(accept)
PYSTUB1(bind)
static void* s_bsearch(const void* key, const void* base, usize n, usize sz,
                       int (*cmp)(const void*, const void*))
{
    const u8* p = (const u8*)base;
    while (n) {
        usize half = n / 2;
        const void* mid = p + half * sz;
        int r = cmp ? cmp(key, mid) : 0;
        if (r == 0) return (void*)mid;
        if (r < 0) n = half;
        else { p = (const u8*)mid + sz; n -= half + 1; }
    }
    return nullptr;
}
PYSTUB1(closesocket)
PYSTUB1(connect)
PYSTUB0(freeaddrinfo)
PYSTUB0(getaddrinfo)
static char* s_getenv(const char* n)
{
    int i = env_find(n);
    return i < 0 ? nullptr : g_envVals[i];
}
PYSTUB0(getnameinfo)
PYSTUB0(getpeername)
PYSTUB0(getprotobyname)
PYSTUB0(getservbyname)
PYSTUB0(getservbyport)
PYSTUB0(getsockname)
PYSTUB0(getsockopt)
PYSTUB1(if_indextoname)
PYSTUB0(if_nametoindex)
PYSTUB1(ioctlsocket)
PYSTUB1(listen)
static int s_raise(int sig) { (void)sig; w_crt_terminate(); return 0; }
PYSTUB1(recv)
PYSTUB1(recvfrom)
PYSTUB1(select)
PYSTUB1(send)
PYSTUB1(sendto)
static char* s_setlocale(int cat, const char* loc) { (void)cat; (void)loc; return (char*)"C"; }
PYSTUB1(setsockopt)
PYSTUB1(shutdown)
static void* s_signal(int sig, void* h) { (void)sig; (void)h; return nullptr; }
PYSTUB0(socket)
static int s_system(const char* cmd) { (void)cmd; return -1; }
PYSTUB0(wcscoll)
PYSTUB0(wcsxfrm)
#undef PYSTUB0
#undef PYSTUB1
