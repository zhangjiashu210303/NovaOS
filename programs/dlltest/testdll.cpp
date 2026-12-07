// Test DLL for the NovaOS PE32+ loader.  Freestanding: no CRT imports, so the
// only thing the loader has to do is map/relocate the image and call DllMain.

static int g_attach_reason = 0;
static int g_detach_reason = -1;

extern "C" int __stdcall DllMain(void* module, unsigned long reason, void* reserved)
{
    (void)module;
    (void)reserved;
    if (reason == 0) g_detach_reason = 0;
    g_attach_reason = (int)reason;
    return 1;
}

extern "C" int dll_add(int a, int b) { return a + b; }

extern "C" const char* dll_hello() { return "hello from TESTDLL"; }

extern "C" int dll_version() { return 0x0102; }

extern "C" int dll_attach_reason() { return g_attach_reason; }

extern "C" int dll_detach_reason() { return g_detach_reason; }
