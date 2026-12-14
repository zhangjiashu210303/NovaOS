// ---------------------------------------------------------------------------
// Second half of the import table (USER32 / GDI32 / SHELL32 / ADVAPI32) and
// the public entry points used by the PE loader.
// ---------------------------------------------------------------------------
const char* PeGetArg();   // launch argument set by the shell / file manager

static const ApiEntry kWin32Api2[] = {
#define A(n, f) { n, reinterpret_cast<void (*)()>(f) },
    // USER32
    A("MessageBoxA", w_MessageBoxA)
    A("MessageBoxW", w_MessageBoxW)
    A("MessageBoxExA", w_MessageBoxExA)
    A("MessageBoxExW", w_MessageBoxExW)
    A("GetSystemMetrics", w_GetSystemMetrics)
    A("GetDC", w_GetDC)
    A("GetWindowDC", w_GetWindowDC)
    A("ReleaseDC", w_ReleaseDC)
    A("CreateCompatibleDC", w_CreateCompatibleDC)
    A("GetClientRect", w_GetClientRect)
    A("GetWindowRect", w_GetWindowRect)
    A("ScreenToClient", w_ScreenToClient)
    A("ClientToScreen", w_ClientToScreen)
    A("CreateWindowExA", w_CreateWindowExA)
    A("CreateWindowExW", w_CreateWindowExW)
    A("RegisterClassA", w_RegisterClassA)
    A("RegisterClassW", w_RegisterClassW)
    A("RegisterClassExA", w_RegisterClassExA)
    A("RegisterClassExW", w_RegisterClassExW)
    A("UnregisterClassA", w_UnregisterClassA)
    A("UnregisterClassW", w_UnregisterClassW)
    A("ShowWindow", w_ShowWindow)
    A("ShowWindowAsync", w_ShowWindowAsync)
    A("UpdateWindow", w_UpdateWindow)
    A("DestroyWindow", w_DestroyWindow)
    A("DefWindowProcA", w_DefWindowProcA)
    A("DefWindowProcW", w_DefWindowProcW)
    A("GetMessageA", w_GetMessageA)
    A("GetMessageW", w_GetMessageW)
    A("PeekMessageA", w_PeekMessageA)
    A("PeekMessageW", w_PeekMessageW)
    A("TranslateMessage", w_TranslateMessage)
    A("DispatchMessageA", w_DispatchMessageA)
    A("DispatchMessageW", w_DispatchMessageW)
    A("PostQuitMessage", w_PostQuitMessage)
    A("PostMessageA", w_PostMessageA)
    A("PostMessageW", w_PostMessageW)
    A("SendMessageA", w_SendMessageA)
    A("SendMessageW", w_SendMessageW)
    A("SetWindowTextA", w_SetWindowTextA)
    A("SetWindowTextW", w_SetWindowTextW)
    A("GetWindowTextA", w_GetWindowTextA)
    A("GetWindowTextW", w_GetWindowTextW)
    A("GetWindowTextLengthA", w_GetWindowTextLengthA)
    A("GetWindowTextLengthW", w_GetWindowTextLengthW)
    A("FindWindowA", w_FindWindowA)
    A("FindWindowW", w_FindWindowW)
    A("GetForegroundWindow", w_GetForegroundWindow)
    A("SetForegroundWindow", w_SetForegroundWindow)
    A("GetDesktopWindow", w_GetDesktopWindow)
    A("GetParent", w_GetParent)
    A("SetFocus", w_SetFocus)
    A("GetFocus", w_GetFocus)
    A("GetActiveWindow", w_GetActiveWindow)
    A("IsWindow", w_IsWindow)
    A("IsWindowVisible", w_IsWindowVisible)
    A("EnableWindow", w_EnableWindow)
    A("SetWindowPos", w_SetWindowPos)
    A("MoveWindow", w_MoveWindow)
    A("InvalidateRect", w_InvalidateRect)
    A("ValidateRect", w_ValidateRect)
    A("BeginPaint", w_BeginPaint)
    A("EndPaint", w_EndPaint)
    A("GetUpdateRect", w_GetUpdateRect)
    A("LoadCursorA", w_LoadCursorA)
    A("LoadCursorW", w_LoadCursorW)
    A("LoadIconA", w_LoadIconA)
    A("LoadIconW", w_LoadIconW)
    A("SetCursor", w_SetCursor)
    A("GetCursorPos", w_GetCursorPos)
    A("SetCursorPos", w_SetCursorPos)
    A("ShowCursor", w_ShowCursor)
    A("MessageBeep", w_MessageBeep)
    A("wsprintfA", w_wsprintfA)
    A("wvsprintfA", w_wvsprintfA)
    A("GetKeyState", w_GetKeyState)
    A("GetAsyncKeyState", w_GetAsyncKeyState)
    A("GetKeyboardState", w_GetKeyboardState)
    A("SetKeyboardState", w_SetKeyboardState)
    A("MapVirtualKeyA", w_MapVirtualKeyA)
    A("MapVirtualKeyW", w_MapVirtualKeyW)
    A("VkKeyScanA", w_VkKeyScanA)
    A("VkKeyScanW", w_VkKeyScanW)
    A("GetKeyboardLayout", w_GetKeyboardLayout)
    A("GetKeyboardLayoutNameA", w_GetKeyboardLayoutNameA)
    A("GetKeyboardLayoutNameW", w_GetKeyboardLayoutNameW)
    A("LoadStringA", w_LoadStringA)
    A("LoadStringW", w_LoadStringW)
    A("FindResourceA", w_FindResourceA)
    A("FindResourceW", w_FindResourceW)
    A("SetTimer", w_SetTimer)
    A("KillTimer", w_KillTimer)

    // GDI32
    A("CreateSolidBrush", w_CreateSolidBrush)
    A("CreatePen", w_CreatePen)
    A("CreateCompatibleBitmap", w_CreateCompatibleBitmap)
    A("CreateBitmap", w_CreateBitmap)
    A("CreateFontA", w_CreateFontA)
    A("CreateFontW", w_CreateFontW)
    A("GetStockObject", w_GetStockObject)
    A("SelectObject", w_SelectObject)
    A("DeleteObject", w_DeleteObject)
    A("DeleteDC", w_DeleteDC)
    A("SetBkMode", w_SetBkMode)
    A("SetBkColor", w_SetBkColor)
    A("SetTextColor", w_SetTextColor)
    A("GetTextColor", w_GetTextColor)
    A("TextOutA", w_TextOutA)
    A("TextOutW", w_TextOutW)
    A("DrawTextA", w_DrawTextA)
    A("DrawTextW", w_DrawTextW)
    A("Rectangle", w_Rectangle)
    A("Ellipse", w_Ellipse)
    A("LineTo", w_LineTo)
    A("MoveToEx", w_MoveToEx)
    A("FillRect", w_FillRect)
    A("FrameRect", w_FrameRect)
    A("PatBlt", w_PatBlt)
    A("BitBlt", w_BitBlt)
    A("StretchBlt", w_StretchBlt)
    A("GetDeviceCaps", w_GetDeviceCaps)
    A("SetMapMode", w_SetMapMode)
    A("SetViewportOrgEx", w_SetViewportOrgEx)
    A("SetWindowOrgEx", w_SetWindowOrgEx)
    A("GetTextExtentPoint32A", w_GetTextExtentPoint32A)
    A("GetTextExtentPoint32W", w_GetTextExtentPoint32W)
    A("CreateRectRgn", w_CreateRectRgn)
    A("SelectClipRgn", w_SelectClipRgn)
    A("GetObjectA", w_GetObjectA)
    A("GetObjectW", w_GetObjectW)

    // SHELL32
    A("ShellExecuteA", w_ShellExecuteA)
    A("ShellExecuteW", w_ShellExecuteW)
    A("SHGetFolderPathA", w_SHGetFolderPathA)
    A("SHGetFolderPathW", w_SHGetFolderPathW)
    A("SHGetKnownFolderPath", w_SHGetKnownFolderPath)
    A("CommandLineToArgvW", w_CommandLineToArgvW)

    // ADVAPI32
    A("RegOpenKeyExA", w_RegOpenKeyExA)
    A("RegOpenKeyExW", w_RegOpenKeyExW)
    A("RegCreateKeyExA", w_RegCreateKeyExA)
    A("RegCreateKeyExW", w_RegCreateKeyExW)
    A("RegCloseKey", w_RegCloseKey)
    A("RegFlushKey", w_RegFlushKey)
    A("RegQueryValueExA", w_RegQueryValueExA)
    A("RegQueryValueExW", w_RegQueryValueExW)
    A("RegSetValueExA", w_RegSetValueExA)
    A("RegSetValueExW", w_RegSetValueExW)
    A("RegDeleteKeyA", w_RegDeleteKeyA)
    A("RegDeleteKeyW", w_RegDeleteKeyW)
    A("RegDeleteValueA", w_RegDeleteValueA)
    A("RegDeleteValueW", w_RegDeleteValueW)
    A("RegEnumKeyExA", w_RegEnumKeyExA)
    A("RegEnumKeyExW", w_RegEnumKeyExW)
    A("RegEnumValueA", w_RegEnumValueA)
    A("RegEnumValueW", w_RegEnumValueW)
    A("RegQueryInfoKeyA", w_RegQueryInfoKeyA)
    A("RegQueryInfoKeyW", w_RegQueryInfoKeyW)
    A("RegGetValueA", w_RegGetValueA)
    A("RegGetValueW", w_RegGetValueW)
    A("RegOpenCurrentUser", w_RegOpenCurrentUser)
    A("GetUserNameA", w_GetUserNameA)
    A("GetUserNameW", w_GetUserNameW)
    A("OpenProcessToken", w_OpenProcessToken)
    A("GetTokenInformation", w_GetTokenInformation)
    A("AllocateAndInitializeSid", w_AllocateAndInitializeSid)
    A("FreeSid", w_FreeSid)
    A("InitializeSecurityDescriptor", w_InitializeSecurityDescriptor)
    A("SetSecurityDescriptorDacl", w_SetSecurityDescriptorDacl)
    A("AdjustTokenPrivileges", w_AdjustTokenPrivileges)
    A("LookupPrivilegeValueA", w_LookupPrivilegeValueA)
    A("LookupPrivilegeValueW", w_LookupPrivilegeValueW)

    // D2D1-lite compatibility (see win32_d2d1.inc / d2d1.cpp)
    A("D2D1CreateFactory", w_D2D1CreateFactory)
    A("D2D1CreateRenderTarget", w_D2D1CreateRenderTarget)
    A("D2D1DestroyRenderTarget", w_D2D1DestroyRenderTarget)
    A("D2D1BeginDraw", w_D2D1BeginDraw)
    A("D2D1EndDraw", w_D2D1EndDraw)
    A("D2D1Clear", w_D2D1Clear)
    A("D2D1FillRect", w_D2D1FillRect)
    A("D2D1DrawRect", w_D2D1DrawRect)
    A("D2D1FillRoundedRect", w_D2D1FillRoundedRect)
    A("D2D1DrawLine", w_D2D1DrawLine)
    A("D2D1DrawText", w_D2D1DrawText)
    A("D2D1DrawIcon", w_D2D1DrawIcon)
    A("D2D1Present", w_D2D1Present)

    // Extra imports used by the Rust windows crate
    A("lstrlenA", w_lstrlenA)
    A("lstrlenW", w_lstrlenW)
    A("RtlGetVersion", w_RtlGetVersion)
};

#undef A

// ---------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------
static u64 find_in(const ApiEntry* table, usize count, const char* name)
{
    if (!name) return 0;
    for (usize i = 0; i < count; ++i) {
        const char* a = table[i].name;
        const char* b = name;
        while (*a && *a == *b) { ++a; ++b; }
        if (!*a && !*b)
            return (u64)(usize)table[i].fn;
    }
    return 0;
}

u64 Win32Resolve(const char* name)
{
    if (!name) return 0;
    const char* n = name;
    // MSVC decorates some imports with an extra leading underscore or
    // stdcall "@N" suffix; strip what is safe to strip.
    char clean[128];
    usize len = 0;
    while (n[len] && len + 1 < sizeof(clean)) { clean[len] = n[len]; ++len; }
    clean[len] = 0;

    u64 v = find_in(kWin32Api1,
                    sizeof(kWin32Api1) / sizeof(kWin32Api1[0]), clean);
    if (!v)
        v = find_in(kWin32Api2,
                    sizeof(kWin32Api2) / sizeof(kWin32Api2[0]), clean);
    return v;
}

void Win32SetHooks(void (*writeN)(const char*, usize), void (*exitFn)(int))
{
    g_writeN = writeN;
    g_exitFn = exitFn;
}

void Win32BeginRun(const char* exeName, void* imageBase, const char* args)
{
    g_imageBase = imageBase;
    g_lastError = 0;
    TebSetLastError(0);
    g_mainTask = CurrentTask();
    g_stdIn = H_IN;
    g_stdOut = H_OUT;
    g_stdErr = H_ERR;

    if (exeName && exeName[0]) {
        usize i = 0;
        for (; exeName[i] && i + 1 < sizeof(g_exeName); ++i)
            g_exeName[i] = exeName[i];
        g_exeName[i] = 0;
    }
    PebSetImageBase(imageBase);
    // The caller may hand the argument over explicitly: NVP launches build the
    // command line before the guest's TLS/DLL setup runs.
    serial_printf("[wb] exe='%s' args='%s'\n", g_exeName, args ? args : "(fallback)");
    Win32SetCommandLine(g_exeName, args ? args : PeGetArg());
    serial_printf("[cmd] '%s'\n", g_cmdLineA);
    Win32EnvInit();

    // Reset per-run pools.
    for (int i = 0; i < MAX_FILES; ++i) {
        g_files[i].used = false;
        g_files[i].data = nullptr;
    }
    for (int i = 0; i < MAX_FINDS; ++i)
        g_finds[i].used = false;
    for (int i = 0; i < g_threadCount; ++i)
        g_threads[i] = nullptr;
    g_threadCount = 0;
}
