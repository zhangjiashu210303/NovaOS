// A genuine Win32 PE that imports KERNEL32.dll and USER32.dll by name.
// No CRT: the kernel calls mainCRTStartup directly, and the NovaOS loader
// resolves the imports against its small Win32 shim table.

#include <windows.h>

static unsigned cstrlen(const char* s)
{
    unsigned n = 0;
    while (s[n])
        ++n;
    return n;
}

static void write_str(HANDLE h, const char* s)
{
    DWORD written = 0;
    WriteConsoleA(h, s, cstrlen(s), &written, nullptr);
}

static char* hex64(unsigned long long v, char* out)
{
    static const char digits[] = "0123456789ABCDEF";
    out[0] = '0';
    out[1] = 'x';
    for (int i = 0; i < 16; ++i)
        out[2 + i] = digits[(v >> ((15 - i) * 4)) & 0xF];
    out[18] = 0;
    return out;
}

static char* dec64(unsigned long long v, char* out)
{
    char tmp[24];
    int n = 0;
    if (!v)
        tmp[n++] = '0';
    while (v) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    int i = 0;
    while (n)
        out[i++] = tmp[--n];
    out[i] = 0;
    return out;
}

extern "C" void mainCRTStartup()
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    char num[24];

    write_str(out, "WINAPI.EXE: a real Win32 PE loaded by NovaOS\n");
    write_str(out, "Imports: KERNEL32.dll + USER32.dll, resolved by name.\n\n");

    write_str(out, "  GetModuleHandleA : ");
    write_str(out, hex64((unsigned long long)(unsigned long long)GetModuleHandleA(nullptr), num));
    write_str(out, "\n");

    write_str(out, "  GetTickCount64   : ");
    write_str(out, dec64((unsigned long long)GetTickCount64(), num));
    write_str(out, " ms\n");

    write_str(out, "  GetCurrentProcess: ");
    write_str(out, dec64(GetCurrentProcessId(), num));
    write_str(out, "\n");

    write_str(out, "  calling Sleep(50)...\n");
    Sleep(50);
    write_str(out, "  Sleep returned\n\n");

    write_str(out, "  calling MessageBoxA...\n");
    MessageBoxA(nullptr,
                "This text went through a real Win32 MessageBoxA import.",
                "NovaOS Win32 shim",
                MB_OK | MB_ICONINFORMATION);

    SetLastError(1234);
    write_str(out, "  GetLastError    : ");
    write_str(out, dec64(GetLastError(), num));
    write_str(out, "\n\n");

    write_str(out, "Calling ExitProcess(0)...\n");
    ExitProcess(0);
}
