// NOVASYS.DLL — a NOVAOS-class kernel module, loaded at boot by
// startsystem.nvp.  Freestanding PE32+: no CRT, no imports, only the standard
// module exports.  The kernel resolves them with DllGetProc() and calls
// nova_mod_init() as part of the EFI -> startsystem.nvp -> NovaOS chain.

#define EXPORT extern "C" __declspec(dllexport)

static volatile unsigned g_state = 0;

EXPORT int __stdcall DllMain(void* module, unsigned long reason, void* reserved)
{
    (void)module;
    (void)reserved;
    (void)reason;
    return 1;
}

EXPORT int __stdcall nova_mod_init(void* ctx)
{
    (void)ctx;
    g_state = 0x4E4F5641u;   // 'NOVA'
    return 0;                // 0 = module healthy
}

EXPORT void __stdcall nova_mod_info(char* buf, unsigned cap)
{
    static const char text[] =
        "NOVASYS 1.0 - NOVAOS-class kernel module (freestanding PE32+)";
    unsigned i = 0;
    for (; text[i] && i + 1 < cap; ++i)
        buf[i] = text[i];
    buf[i] = 0;
}

EXPORT unsigned __stdcall nova_mod_version() { return 0x00010000u; }
EXPORT unsigned __stdcall nova_mod_state()  { return g_state; }
