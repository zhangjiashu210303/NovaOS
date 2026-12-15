// Shared DllMain + module ABI for the three NOVAOS-class subsystem DLLs
// (UI.DLL, GL.DLL, VK.DLL).  The kernel calls nova_mod_init() with a NovaApi*
// table of real kernel function addresses right after mapping the image.

#include "types.h"
#include "nova_api.h"

NovaApi* g_api = 0;

extern "C" int __stdcall nova_mod_init(void* api)
{
    g_api = (NovaApi*)api;
    return g_api ? 0 : -1;
}

extern "C" void __stdcall nova_mod_info(char* buf, unsigned cap)
{
    static const char text[] = "NOVAOS subsystem DLL (UI/GL/VK), NovaApi injected";
    unsigned i = 0;
    for (; text[i] && i + 1 < cap; ++i) buf[i] = text[i];
    buf[i] = 0;
}

extern "C" int __stdcall DllMain(void*, unsigned long, void*) { return 1; }

// Freestanding MSVC target references _fltused for float literals.
extern "C" int _fltused = 0;
