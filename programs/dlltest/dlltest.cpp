// Exercises both import paths:
//   1. the linker-generated import table (TESTDLL.dll!dll_add ...)
//   2. explicit LoadLibraryA / GetProcAddress
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

extern "C" __declspec(dllimport) int dll_add(int a, int b);
extern "C" __declspec(dllimport) const char* dll_hello();
extern "C" __declspec(dllimport) int dll_version();
extern "C" __declspec(dllimport) int dll_attach_reason();
extern "C" __declspec(dllimport) int dll_detach_reason();

int main()
{
    int failures = 0;
    int sum = dll_add(20, 22);
    printf("DLLTEST: static import dll_add(20,22) = %d\n", sum);
    if (sum != 42) { printf("  FAIL: expected 42\n"); ++failures; }

    const char* hello = dll_hello();
    printf("DLLTEST: dll_hello() = %s\n", hello ? hello : "(null)");
    printf("DLLTEST: dll_version() = 0x%X\n", dll_version());

    int reason = dll_attach_reason();
    printf("DLLTEST: DllMain attach reason = %d\n", reason);
    if (reason != 1) { printf("  FAIL: DllMain was not called\n"); ++failures; }

    HMODULE h = LoadLibraryA("TESTDLL");
    printf("DLLTEST: LoadLibraryA(TESTDLL) = %p\n", (void*)h);
    if (!h) {
        printf("  FAIL: dynamic load, GetLastError=%lu\n", GetLastError());
        ++failures;
    } else {
        typedef int (*AddFn)(int, int);
        AddFn add = (AddFn)GetProcAddress(h, "dll_add");
        printf("DLLTEST: GetProcAddress(dll_add) = %p\n", (void*)add);
        if (add) {
            int v = add(3, 4);
            printf("DLLTEST: dynamic add(3,4) = %d\n", v);
            if (v != 7) ++failures;
        } else {
            ++failures;
        }
        if (!GetProcAddress(h, "no_such_export"))
            printf("DLLTEST: missing export correctly rejected\n");
        else
            ++failures;

        HMODULE byName = GetModuleHandleA("TESTDLL.DLL");
        printf("DLLTEST: GetModuleHandleA(TESTDLL) = %p\n", (void*)byName);
        if (byName != h) { printf("  FAIL: handle mismatch\n"); ++failures; }

        char modPath[128] = {0};
        DWORD n = GetModuleFileNameA(h, modPath, (DWORD)sizeof(modPath));
        printf("DLLTEST: GetModuleFileNameA(dll) = %lu '%s'\n", (unsigned long)n, modPath);
        if (!n || !modPath[0]) ++failures;

        if (DisableThreadLibraryCalls(h))
            printf("DLLTEST: DisableThreadLibraryCalls ok\n");
        else { printf("  FAIL: DisableThreadLibraryCalls\n"); ++failures; }

        HMODULE byAddr = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                               reinterpret_cast<LPCSTR>(add), &byAddr) && byAddr == h)
            printf("DLLTEST: GetModuleHandleExA(FROM_ADDRESS) ok\n");
        else { printf("  FAIL: GetModuleHandleExA(FROM_ADDRESS)\n"); ++failures; }

        printf("DLLTEST: detach reason before exit = %d\n", dll_detach_reason());
        FreeLibrary(h);
    }

    HMODULE k = GetModuleHandleA("kernel32.dll");
    void* tick = k ? (void*)GetProcAddress(k, "GetTickCount") : nullptr;
    printf("DLLTEST: kernel32 handle=%p GetTickCount=%p\n", (void*)k, tick);
    if (!k || !tick) ++failures;

    printf(failures ? "DLLTEST FAILED (%d)\n" : "DLLTEST OK\n", failures);
    return failures ? 1 : 0;
}
