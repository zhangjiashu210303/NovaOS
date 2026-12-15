// ---------------------------------------------------------------------------
// Code pages, locales and string conversion
// ---------------------------------------------------------------------------
static u32 w_GetACP() { return 1252; }
static u32 w_GetOEMCP() { return 437; }
static u32 w_GetUserDefaultLCID() { return 0x0409; }
static u32 w_GetSystemDefaultLCID() { return 0x0409; }
static u32 w_GetUserDefaultUILanguage() { return 0x0409; }
static u32 w_GetSystemDefaultLangID() { return 0x0409; }
static u32 w_GetUserDefaultLangID() { return 0x0409; }
static u32 w_GetThreadLocale() { return g_threadLocale; }
static int w_SetThreadLocale(u32 l) { g_threadLocale = l ? l : 0x0409; return 1; }
static u16 w_GetThreadUILanguage() { return (u16)g_threadUILang; }
static u16 w_SetThreadUILanguage(u16 l)
{
    u16 old = (u16)g_threadUILang;
    g_threadUILang = l ? l : 0x0409;
    return old;                          // returns previous language
}
// Code pages NovaOS actually recognises: ANSI/OEM/UTF-8 + the CJK/CP125x set.
static int w_IsValidCodePage(u32 cp)
{
    switch (cp) {
    case 0: case 37: case 437: case 850: case 932: case 936: case 949:
    case 950: case 1200: case 1250: case 1251: case 1252: case 1253:
    case 1254: case 1255: case 1256: case 1257: case 1258: case 65001:
        return 1;
    default:
        return 0;
    }
}

static int w_GetCPInfo(u32 cp, u8* info)
{
    if (!info) return 0;
    memset(info, 0, 20);
    // CPINFO: MaxCharSize (u32) + MaxDefaultChar[2] + LeadByte[12].
    // DBCS code pages use 2-byte lead bytes; UTF-8 / SBCS use 1.
    u32 maxChar = (cp == 932 || cp == 936 || cp == 949 || cp == 950) ? 2u : 1u;
    *(u32*)info = maxChar;
    info[4] = '?';                       // MaxDefaultChar[0]
    info[5] = '?';
    return 1;
}
static int w_GetCPInfoExA(u32 cp, u32 flags, void* info)
{
    (void)cp; (void)flags;
    if (info) memset(info, 0, 72);
    return 1;
}
static int w_GetCPInfoExW(u32 cp, u32 flags, void* info)
{
    (void)cp; (void)flags;
    if (info) memset(info, 0, 72);
    return 1;
}

static int w_MultiByteToWideChar(u32 cp, u32 flags, const char* src, int srcLen,
                                 u16* dst, int dstLen)
{
    (void)cp; (void)flags;
    if (!src) return 0;
    int n = srcLen < 0 ? (int)strlen(src) + 1 : srcLen;
    if (dstLen <= 0) return n;
    int w = n < dstLen ? n : dstLen;
    for (int i = 0; i < w; ++i)
        dst[i] = (u16)(u8)src[i];
    return w;
}

static int w_WideCharToMultiByte(u32 cp, u32 flags, const u16* src, int srcLen,
                                 char* dst, int dstLen, const char* def, int* used)
{
    (void)cp; (void)flags; (void)def;
    if (used) *used = 0;
    if (!src) return 0;
    int n = srcLen < 0 ? wlen(src) + 1 : srcLen;
    if (dstLen <= 0) return n;
    int w = n < dstLen ? n : dstLen;
    for (int i = 0; i < w; ++i)
        dst[i] = (src[i] < 0x100) ? (char)src[i] : '?';
    return w;
}

static int w_CompareStringA(u32 locale, u32 flags, const char* a, int aLen,
                            const char* b, int bLen)
{
    (void)locale; (void)flags;
    int i = 0;
    for (;;) {
        bool ea = (aLen < 0) ? (a[i] == 0) : (i >= aLen);
        bool eb = (bLen < 0) ? (b[i] == 0) : (i >= bLen);
        if (ea && eb) return 2;
        if (ea) return 1;
        if (eb) return 3;
        if (a[i] != b[i]) return (u8)a[i] < (u8)b[i] ? 1 : 3;
        ++i;
    }
}
static int w_CompareStringW(u32 locale, u32 flags, const u16* a, int aLen,
                            const u16* b, int bLen)
{
    (void)locale; (void)flags;
    int i = 0;
    for (;;) {
        bool ea = (aLen < 0) ? (a[i] == 0) : (i >= aLen);
        bool eb = (bLen < 0) ? (b[i] == 0) : (i >= bLen);
        if (ea && eb) return 2;
        if (ea) return 1;
        if (eb) return 3;
        if (a[i] != b[i]) return a[i] < b[i] ? 1 : 3;
        ++i;
    }
}
static int w_CompareStringEx(const u16* locale, u32 flags, const u16* a, int aLen,
                             const u16* b, int bLen, void* version, void* reserved,
                             i64 handle)
{
    (void)locale; (void)version; (void)reserved; (void)handle;
    return w_CompareStringW(0, flags, a, aLen, b, bLen);
}

static int w_LCMapStringA(u32 locale, u32 flags, const char* src, int srcLen,
                          char* dst, int dstLen)
{
    (void)locale; (void)flags;
    if (!src) return 0;
    int n = srcLen < 0 ? (int)strlen(src) + 1 : srcLen;
    if (!dst || dstLen <= 0) return n;
    int w = n < dstLen ? n : dstLen;
    memcpy(dst, src, w);
    return w;
}
static int w_LCMapStringW(u32 locale, u32 flags, const u16* src, int srcLen,
                          u16* dst, int dstLen)
{
    (void)locale; (void)flags;
    if (!src) return 0;
    int n = srcLen < 0 ? wlen(src) + 1 : srcLen;
    if (!dst || dstLen <= 0) return n;
    int w = n < dstLen ? n : dstLen;
    for (int i = 0; i < w; ++i) dst[i] = src[i];
    return w;
}
static int w_LCMapStringEx(const u16* locale, u32 flags, const u16* src, int srcLen,
                           u16* dst, int dstLen, void* version, void* reserved, i64 handle)
{
    (void)locale; (void)version; (void)reserved; (void)handle;
    return w_LCMapStringW(0, flags, src, srcLen, dst, dstLen);
}

static u16 classify_char(u16 c)
{
    u16 t = 0;
    if (c >= 'A' && c <= 'Z') t |= 0x0001;
    if (c >= 'a' && c <= 'z') t |= 0x0002;
    if (c >= '0' && c <= '9') t |= 0x0004;
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') t |= 0x0008;
    if (w_ispunct(c)) t |= 0x0010;
    if (c < 32 || c == 127) t |= 0x0020;
    if (c == ' ' || c == '\t') t |= 0x0040;
    if (w_isxdigit(c)) t |= 0x0080;
    if (t & (0x0001 | 0x0002)) t |= 0x0100;
    return t;
}
static int w_GetStringTypeA(u32 info, const char* src, int n, u16* out)
{
    (void)info;
    if (!src || !out) return 0;
    if (n < 0) { n = (int)strlen(src) + 1; }
    for (int i = 0; i < n; ++i) out[i] = classify_char((u8)src[i]);
    return 1;
}
static int w_GetStringTypeW(u32 info, const u16* src, int n, u16* out)
{
    (void)info;
    if (!src || !out) return 0;
    if (n < 0) n = wlen(src) + 1;
    for (int i = 0; i < n; ++i) out[i] = classify_char(src[i]);
    return 1;
}

static int w_IsValidLocale(u32 locale, u32 flags)
{
    (void)flags;
    return locale == 0x0409 ? 1 : 0;
}
// Common LCTYPE values (en-US only, the single locale NovaOS reports).
static const char* locale_info_a(u32 type)
{
    switch (type) {
    case 0x0002: return "en";            // LOCALE_SISO639LANGNAME
    case 0x0004: return "US";            // LOCALE_SISO3166CTRYNAME
    case 0x000A: return "English";       // LOCALE_SENGLANGUAGE
    case 0x000E: return "United States"; // LOCALE_SENGCOUNTRY
    case 0x0012: return "en-US";         // LOCALE_SENGLANGUAGE2 / NAME
    case 0x1009: return "English (United States)"; // LOCALE_SLANGUAGE
    case 0x000C: return "";              // LOCALE_SABBREVLANGNAME
    case 0x001D: return ".";             // LOCALE_SDECIMAL
    case 0x001F: return ",";             // LOCALE_STHOUSAND
    case 0x000D: return "0409";          // LOCALE_ILANGUAGE
    default: return nullptr;
    }
}
static int copy_a(char* buf, int cch, const char* s)
{
    if (!s) return 0;
    usize n = strlen(s);
    if (buf && cch > 0) {
        usize c = n < (usize)cch ? n : (usize)(cch - 1);
        memcpy(buf, s, c);
        buf[c] = 0;
    }
    return (int)n + 1;                   // includes terminating NUL
}
static int w_GetLocaleInfoA(u32 locale, u32 type, char* buf, int cch)
{
    if (locale != 0x0409 && locale != 0) return 0;
    return copy_a(buf, cch, locale_info_a(type));
}
static int w_GetLocaleInfoW(u32 locale, u32 type, u16* buf, int cch)
{
    const char* s = (locale == 0x0409 || locale == 0) ? locale_info_a(type) : nullptr;
    if (!s) return 0;
    usize n = strlen(s);
    if (buf && cch > 0) {
        usize c = n < (usize)cch ? n : (usize)(cch - 1);
        a2w(s, buf, (int)cch);
        buf[c] = 0;
    }
    return (int)n + 1;
}
static int w_GetLocaleInfoEx(const u16* locale, u32 type, u16* buf, int cch)
{
    // Accept "en-US" / nullptr as the default locale.
    return w_GetLocaleInfoW(0x0409, type, buf, cch);
}
// Locale enumeration callback convention: BOOL CALLBACK(u16* or char* locale).
static int w_EnumSystemLocalesA(void* cb, u32 flags)
{
    (void)flags;
    if (!cb) return 0;
    char loc[16] = "0409";
    int (*fn)(char*) = (int (*)(char*))(usize)cb;
    return fn(loc) ? 1 : 0;
}
static int w_EnumSystemLocalesW(void* cb, u32 flags)
{
    (void)flags;
    if (!cb) return 0;
    u16 loc[16] = { '0','4','0','9', 0 };
    int (*fn)(u16*) = (int (*)(u16*))(usize)cb;
    return fn(loc) ? 1 : 0;
}

static u32 w_FormatMessageA(u32 flags, const void* src, u32 msgId, u32 lang,
                            char* buf, u32 size, va_list* args)
{
    (void)flags; (void)src; (void)msgId; (void)lang; (void)args;
    if (buf && size) buf[0] = 0;
    return 0;
}
static u32 w_FormatMessageW(u32 flags, const void* src, u32 msgId, u32 lang,
                            u16* buf, u32 size, va_list* args)
{
    (void)flags; (void)src; (void)msgId; (void)lang; (void)args;
    if (buf && size) buf[0] = 0;
    return 0;
}

// ---------------------------------------------------------------------------
// Registry: no persistent store; report "not found" so programs fall back.
// ---------------------------------------------------------------------------
#define REG_ERR_NOT_FOUND 2u
static u32 w_RegOpenKeyExA(void* key, const char* sub, u32 opt, u32 sam, void** out)
{
    (void)key; (void)sub; (void)opt; (void)sam;
    if (out) *out = nullptr;
    return REG_ERR_NOT_FOUND;
}
static u32 w_RegOpenKeyExW(void* key, const u16* sub, u32 opt, u32 sam, void** out)
{
    (void)key; (void)sub; (void)opt; (void)sam;
    if (out) *out = nullptr;
    return REG_ERR_NOT_FOUND;
}
static u32 w_RegCreateKeyExA(void* key, const char* sub, u32 r, char* cls,
                             u32 opt, u32 sam, void* sa, void** out, u32* disp)
{
    (void)key; (void)sub; (void)r; (void)cls; (void)opt; (void)sam; (void)sa;
    if (out) *out = nullptr;
    if (disp) *disp = 0;
    return REG_ERR_NOT_FOUND;
}
static u32 w_RegCreateKeyExW(void* key, const u16* sub, u32 r, u16* cls,
                             u32 opt, u32 sam, void* sa, void** out, u32* disp)
{
    (void)key; (void)sub; (void)r; (void)cls; (void)opt; (void)sam; (void)sa;
    if (out) *out = nullptr;
    if (disp) *disp = 0;
    return REG_ERR_NOT_FOUND;
}
static u32 w_RegCloseKey(void* key) { (void)key; return 0; }
static u32 w_RegFlushKey(void* key) { (void)key; return 0; }
static u32 w_RegQueryValueExA(void* key, const char* name, u32* res, u32* type,
                              u8* data, u32* cb)
{
    (void)key; (void)name; (void)res; (void)type; (void)data;
    if (cb) *cb = 0;
    return REG_ERR_NOT_FOUND;
}
static u32 w_RegQueryValueExW(void* key, const u16* name, u32* res, u32* type,
                              u8* data, u32* cb)
{
    (void)key; (void)name; (void)res; (void)type; (void)data;
    if (cb) *cb = 0;
    return REG_ERR_NOT_FOUND;
}
static u32 w_RegSetValueExA(void* key, const char* name, u32 res, u32 type,
                            const u8* data, u32 cb)
{
    (void)key; (void)name; (void)res; (void)type; (void)data; (void)cb;
    return 5;                            // ERROR_ACCESS_DENIED
}
static u32 w_RegSetValueExW(void* key, const u16* name, u32 res, u32 type,
                            const u8* data, u32 cb)
{
    (void)key; (void)name; (void)res; (void)type; (void)data; (void)cb;
    return 5;
}
static u32 w_RegDeleteKeyA(void* key, const char* sub) { (void)key; (void)sub; return 5; }
static u32 w_RegDeleteKeyW(void* key, const u16* sub) { (void)key; (void)sub; return 5; }
static u32 w_RegDeleteValueA(void* key, const char* name) { (void)key; (void)name; return 5; }
static u32 w_RegDeleteValueW(void* key, const u16* name) { (void)key; (void)name; return 5; }
static u32 w_RegEnumKeyExA(void* key, u32 i, char* name, u32* cb, u32* res,
                           char* cls, u32* clsLen, u64* ft)
{
    (void)key; (void)i; (void)name; (void)cb; (void)res; (void)cls; (void)clsLen; (void)ft;
    return 259;                          // ERROR_NO_MORE_ITEMS
}
static u32 w_RegEnumKeyExW(void* key, u32 i, u16* name, u32* cb, u32* res,
                           u16* cls, u32* clsLen, u64* ft)
{
    (void)key; (void)i; (void)name; (void)cb; (void)res; (void)cls; (void)clsLen; (void)ft;
    return 259;
}
static u32 w_RegEnumValueA(void* key, u32 i, char* name, u32* cb, u32* res,
                           u32* type, u8* data, u32* dataCb)
{
    (void)key; (void)i; (void)name; (void)cb; (void)res; (void)type; (void)data; (void)dataCb;
    return 259;
}
static u32 w_RegEnumValueW(void* key, u32 i, u16* name, u32* cb, u32* res,
                           u32* type, u8* data, u32* dataCb)
{
    (void)key; (void)i; (void)name; (void)cb; (void)res; (void)type; (void)data; (void)dataCb;
    return 259;
}
static u32 w_RegQueryInfoKeyA(void* key, char* cls, u32* clsLen, u32* res,
                              u32* subKeys, u32* maxSub, u32* maxCls,
                              u32* values, u32* maxName, u32* maxValue,
                              u32* secDesc, u64* ft)
{
    (void)key; (void)cls; (void)clsLen; (void)res; (void)subKeys; (void)maxSub;
    (void)maxCls; (void)values; (void)maxName; (void)maxValue; (void)secDesc; (void)ft;
    return 5;
}
static u32 w_RegQueryInfoKeyW(void* key, u16* cls, u32* clsLen, u32* res,
                              u32* subKeys, u32* maxSub, u32* maxCls,
                              u32* values, u32* maxName, u32* maxValue,
                              u32* secDesc, u64* ft)
{
    (void)key; (void)cls; (void)clsLen; (void)res; (void)subKeys; (void)maxSub;
    (void)maxCls; (void)values; (void)maxName; (void)maxValue; (void)secDesc; (void)ft;
    return 5;
}
static u32 w_RegGetValueA(void* key, const char* sub, const char* name,
                          u32 flags, u32* type, void* data, u32* cb)
{
    (void)key; (void)sub; (void)name; (void)flags; (void)type; (void)data;
    if (cb) *cb = 0;
    return REG_ERR_NOT_FOUND;
}
static u32 w_RegGetValueW(void* key, const u16* sub, const u16* name,
                          u32 flags, u32* type, void* data, u32* cb)
{
    (void)key; (void)sub; (void)name; (void)flags; (void)type; (void)data;
    if (cb) *cb = 0;
    return REG_ERR_NOT_FOUND;
}
static u32 w_RegOpenCurrentUser(u32 sam, void** out)
{
    (void)sam;
    if (out) *out = nullptr;
    return REG_ERR_NOT_FOUND;
}

// ---------------------------------------------------------------------------
// Security / service shims
// ---------------------------------------------------------------------------
static int w_GetUserNameA(char* buf, u32* size)
{
    const char* n = "nova";
    u32 len = 4;
    if (buf && size && *size > len) { strcpy(buf, n); *size = len; return 1; }
    if (size) *size = len + 1;
    return 0;
}
static int w_GetUserNameW(u16* buf, u32* size)
{
    if (buf && size && *size > 4) { a2w("nova", buf, (int)*size); *size = 4; return 1; }
    if (size) *size = 5;
    return 0;
}
static int w_OpenProcessToken(void* proc, u32 access, void** token)
{
    (void)proc; (void)access;
    if (token) *token = nullptr;
    return 0;
}
static int w_GetTokenInformation(void* token, u32 cls, void* info, u32 len, u32* ret)
{
    (void)token; (void)cls; (void)info; (void)len;
    if (ret) *ret = 0;
    return 0;
}
static int w_AllocateAndInitializeSid(void* id, u8 count, u32 a0, u32 a1,
                                      u32 a2, u32 a3, u32 a4, u32 a5,
                                      u32 a6, u32 a7, void** sid)
{
    (void)id; (void)count; (void)a0; (void)a1; (void)a2; (void)a3;
    (void)a4; (void)a5; (void)a6; (void)a7;
    if (sid) *sid = nullptr;
    return 0;
}
static void* w_FreeSid(void* sid) { (void)sid; return nullptr; }
static int w_InitializeSecurityDescriptor(void* sd, u32 rev) { (void)sd; (void)rev; return 1; }
static int w_SetSecurityDescriptorDacl(void* sd, int present, void* dacl, int def)
{
    (void)sd; (void)present; (void)dacl; (void)def;
    return 1;
}
static int w_AdjustTokenPrivileges(void* token, int disable, void* newState,
                                   u32 len, void* prev, u32* ret)
{
    (void)token; (void)disable; (void)newState; (void)len; (void)prev;
    if (ret) *ret = 0;
    return 1;
}
static int w_LookupPrivilegeValueA(const char* sys, const char* name, i64* luid)
{
    (void)sys; (void)name;
    if (luid) *luid = 0;
    return 1;
}
static int w_LookupPrivilegeValueW(const u16* sys, const u16* name, i64* luid)
{
    (void)sys; (void)name;
    if (luid) *luid = 0;
    return 1;
}

// ---------------------------------------------------------------------------
// USER32: message boxes are real text; windows/messages are inert.
// ---------------------------------------------------------------------------
static int w_MessageBoxA(void* hwnd, const char* text, const char* caption, u32 type)
{
    (void)hwnd; (void)type;
    outf("[MessageBoxA] %s\n", caption ? caption : "NovaOS");
    outf("  %s\n", text ? text : "");
    return 1;
}
static int w_MessageBoxW(void* hwnd, const u16* text, const u16* caption, u32 type)
{
    char t[512], c[128];
    w2a(text, t, sizeof(t));
    w2a(caption, c, sizeof(c));
    return w_MessageBoxA(hwnd, t, c, type);
}
static int w_MessageBoxExA(void* hwnd, const char* text, const char* caption,
                           u32 type, u16 lang)
{
    (void)lang;
    return w_MessageBoxA(hwnd, text, caption, type);
}
static int w_MessageBoxExW(void* hwnd, const u16* text, const u16* caption,
                           u32 type, u16 lang)
{
    (void)lang;
    return w_MessageBoxW(hwnd, text, caption, type);
}

static int w_GetSystemMetrics(int idx)
{
    if (idx == 0) return (int)GpuWidth();     // SM_CXSCREEN
    if (idx == 1) return (int)GpuHeight();    // SM_CYSCREEN
    if (idx == 2 || idx == 3) return 32;      // icons
    if (idx == 4) return 20;                  // caption height
    if (idx == 11 || idx == 12) return 20;    // scrollbars
    return 0;
}
static void* w_GetDC(void* hwnd) { (void)hwnd; return fake_obj(0x100); }
static void* w_GetWindowDC(void* hwnd) { (void)hwnd; return fake_obj(0x101); }
static int w_ReleaseDC(void* hwnd, void* dc) { (void)hwnd; (void)dc; return 1; }
static void* w_CreateCompatibleDC(void* dc) { (void)dc; return fake_obj(0x102); }
static int w_GetClientRect(void* hwnd, void* rect)
{
    (void)hwnd;
    if (rect) {
        i32* r = (i32*)rect;
        r[0] = 0; r[1] = 0;
        r[2] = (i32)GpuWidth();
        r[3] = (i32)GpuHeight();
    }
    return 1;
}
static int w_GetWindowRect(void* hwnd, void* rect) { return w_GetClientRect(hwnd, rect); }
static int w_ScreenToClient(void* hwnd, void* pt) { (void)hwnd; (void)pt; return 1; }
static int w_ClientToScreen(void* hwnd, void* pt) { (void)hwnd; (void)pt; return 1; }

static void* w_CreateWindowExA(u32 ex, const char* cls, const char* title,
                               u32 style, int x, int y, int w, int h,
                               void* parent, void* menu, void* inst, void* param)
{
    (void)ex; (void)cls; (void)title; (void)style; (void)x; (void)y;
    (void)w; (void)h; (void)parent; (void)menu; (void)inst; (void)param;
    return fake_obj(0x200);
}
static void* w_CreateWindowExW(u32 ex, const u16* cls, const u16* title,
                               u32 style, int x, int y, int w, int h,
                               void* parent, void* menu, void* inst, void* param)
{
    (void)ex; (void)cls; (void)title; (void)style; (void)x; (void)y;
    (void)w; (void)h; (void)parent; (void)menu; (void)inst; (void)param;
    return fake_obj(0x200);
}
static int w_RegisterClassA(const void* cls) { (void)cls; return 1; }
static int w_RegisterClassW(const void* cls) { (void)cls; return 1; }
static int w_RegisterClassExA(const void* cls) { (void)cls; return 1; }
static int w_RegisterClassExW(const void* cls) { (void)cls; return 1; }
static int w_UnregisterClassA(const char* cls, void* inst) { (void)cls; (void)inst; return 1; }
static int w_UnregisterClassW(const u16* cls, void* inst) { (void)cls; (void)inst; return 1; }
static int w_ShowWindow(void* w, int cmd) { (void)w; (void)cmd; return 1; }
static int w_ShowWindowAsync(void* w, int cmd) { (void)w; (void)cmd; return 1; }
static int w_UpdateWindow(void* w) { (void)w; return 1; }
static int w_DestroyWindow(void* w) { (void)w; return 1; }
static i64 w_DefWindowProcA(void* w, u32 msg, u64 wp, i64 lp)
{
    (void)w; (void)msg; (void)wp; (void)lp;
    return 0;
}
static i64 w_DefWindowProcW(void* w, u32 msg, u64 wp, i64 lp)
{
    (void)w; (void)msg; (void)wp; (void)lp;
    return 0;
}
static int w_GetMessageA(void* msg, void* w, u32 min, u32 max)
{
    (void)msg; (void)w; (void)min; (void)max;
    return 0;                            // WM_QUIT: let GUI loops end
}
static int w_GetMessageW(void* msg, void* w, u32 min, u32 max)
{
    (void)msg; (void)w; (void)min; (void)max;
    return 0;
}
static int w_PeekMessageA(void* msg, void* w, u32 min, u32 max, u32 remove)
{
    (void)msg; (void)w; (void)min; (void)max; (void)remove;
    return 0;
}
static int w_PeekMessageW(void* msg, void* w, u32 min, u32 max, u32 remove)
{
    (void)msg; (void)w; (void)min; (void)max; (void)remove;
    return 0;
}
static int w_TranslateMessage(const void* msg) { (void)msg; return 1; }
static i64 w_DispatchMessageA(const void* msg) { (void)msg; return 0; }
static i64 w_DispatchMessageW(const void* msg) { (void)msg; return 0; }
static void w_PostQuitMessage(int code) { (void)code; }
static int w_PostMessageA(void* w, u32 msg, u64 wp, i64 lp)
{
    (void)w; (void)msg; (void)wp; (void)lp;
    return 1;
}
static int w_PostMessageW(void* w, u32 msg, u64 wp, i64 lp)
{
    (void)w; (void)msg; (void)wp; (void)lp;
    return 1;
}
static i64 w_SendMessageA(void* w, u32 msg, u64 wp, i64 lp)
{
    (void)w; (void)msg; (void)wp; (void)lp;
    return 0;
}
static i64 w_SendMessageW(void* w, u32 msg, u64 wp, i64 lp)
{
    (void)w; (void)msg; (void)wp; (void)lp;
    return 0;
}
static int w_SetWindowTextA(void* w, const char* s) { (void)w; (void)s; return 1; }
static int w_SetWindowTextW(void* w, const u16* s) { (void)w; (void)s; return 1; }
static int w_GetWindowTextA(void* w, char* buf, int cap)
{
    (void)w;
    if (buf && cap) buf[0] = 0;
    return 0;
}
static int w_GetWindowTextW(void* w, u16* buf, int cap)
{
    (void)w;
    if (buf && cap) buf[0] = 0;
    return 0;
}
static int w_GetWindowTextLengthA(void* w) { (void)w; return 0; }
static int w_GetWindowTextLengthW(void* w) { (void)w; return 0; }
static void* w_FindWindowA(const char* cls, const char* title)
{
    (void)cls; (void)title;
    return nullptr;
}
static void* w_FindWindowW(const u16* cls, const u16* title)
{
    (void)cls; (void)title;
    return nullptr;
}
static void* w_GetForegroundWindow() { return fake_obj(0x200); }
static int w_SetForegroundWindow(void* w) { (void)w; return 1; }
static void* w_GetDesktopWindow() { return fake_obj(0x201); }
static void* w_GetParent(void* w) { (void)w; return nullptr; }
static void* w_SetFocus(void* w) { (void)w; return fake_obj(0x202); }
static void* w_GetFocus() { return fake_obj(0x202); }
static void* w_GetActiveWindow() { return fake_obj(0x200); }
static int w_IsWindow(void* w) { (void)w; return 1; }
static int w_IsWindowVisible(void* w) { (void)w; return 1; }
static int w_EnableWindow(void* w, int enable) { (void)w; (void)enable; return 0; }
static int w_SetWindowPos(void* w, void* after, int x, int y, int cx, int cy, u32 flags)
{
    (void)w; (void)after; (void)x; (void)y; (void)cx; (void)cy; (void)flags;
    return 1;
}
static int w_MoveWindow(void* w, int x, int y, int cx, int cy, int repaint)
{
    (void)w; (void)x; (void)y; (void)cx; (void)cy; (void)repaint;
    return 1;
}
static int w_InvalidateRect(void* w, const void* r, int erase)
{
    (void)w; (void)r; (void)erase;
    return 1;
}
static int w_ValidateRect(void* w, const void* r) { (void)w; (void)r; return 1; }
static void* w_BeginPaint(void* w, void* ps) { (void)w; (void)ps; return fake_obj(0x103); }
static int w_EndPaint(void* w, const void* ps) { (void)w; (void)ps; return 1; }
static int w_GetUpdateRect(void* w, void* r, int erase)
{
    (void)w; (void)r; (void)erase;
    return 0;
}
static void* w_LoadCursorA(void* inst, const char* name) { (void)inst; (void)name; return fake_obj(0x300); }
static void* w_LoadCursorW(void* inst, const u16* name) { (void)inst; (void)name; return fake_obj(0x300); }
static void* w_LoadIconA(void* inst, const char* name) { (void)inst; (void)name; return fake_obj(0x301); }
static void* w_LoadIconW(void* inst, const u16* name) { (void)inst; (void)name; return fake_obj(0x301); }
static void* w_SetCursor(void* c) { (void)c; return fake_obj(0x300); }
static int w_GetCursorPos(void* pt) { (void)pt; return 1; }
static int w_SetCursorPos(int x, int y) { (void)x; (void)y; return 1; }
static int w_ShowCursor(int show) { (void)show; return 0; }
static int w_MessageBeep(u32 type) { (void)type; AudioBeep(880, 150); return 1; }

static char* w_CharUpperA(char* s)
{
    u64 v = (u64)(usize)s;
    if (v < 0x10000) return (char*)(usize)(u64)w_toupper((int)v);
    for (char* p = s; *p; ++p) *p = (char)w_toupper((u8)*p);
    return s;
}
static char* w_CharLowerA(char* s)
{
    u64 v = (u64)(usize)s;
    if (v < 0x10000) return (char*)(usize)(u64)w_tolower((int)v);
    for (char* p = s; *p; ++p) *p = (char)w_tolower((u8)*p);
    return s;
}
static u16* w_CharUpperW(u16* s)
{
    for (u16* p = s; p && *p; ++p) *p = (u16)w_toupper(*p);
    return s;
}
static u16* w_CharLowerW(u16* s)
{
    for (u16* p = s; p && *p; ++p) *p = (u16)w_tolower(*p);
    return s;
}
static int w_wsprintfA(char* dst, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = (int)format_va(dst, 4096, fmt, ap);
    va_end(ap);
    return n;
}
static int w_wvsprintfA(char* dst, const char* fmt, va_list ap)
{
    return (int)format_va(dst, 4096, fmt, ap);
}
static int w_GetKeyState(int vk) { (void)vk; return 0; }
static int w_GetAsyncKeyState(int vk) { (void)vk; return 0; }
static int w_GetKeyboardState(u8* state)
{
    if (state) memset(state, 0, 256);
    return 1;
}
static int w_SetKeyboardState(const u8* state) { (void)state; return 1; }
static u32 w_MapVirtualKeyA(u32 code, u32 type) { (void)code; (void)type; return 0; }
static u32 w_MapVirtualKeyW(u32 code, u32 type) { (void)code; (void)type; return 0; }
static int w_VkKeyScanA(char c) { (void)c; return -1; }
static int w_VkKeyScanW(u16 c) { (void)c; return -1; }
static void* w_GetKeyboardLayout(u32 tid) { (void)tid; return (void*)(usize)0x04090409; }
static int w_GetKeyboardLayoutNameA(char* name)
{
    if (name) strcpy(name, "00000409");
    return 1;
}
static int w_GetKeyboardLayoutNameW(u16* name)
{
    if (name) a2w("00000409", name, 16);
    return 1;
}
static int w_LoadStringA(void* inst, u32 id, char* buf, int cap)
{
    (void)inst; (void)id;
    if (buf && cap) buf[0] = 0;
    return 0;
}
static int w_LoadStringW(void* inst, u32 id, u16* buf, int cap)
{
    (void)inst; (void)id;
    if (buf && cap) buf[0] = 0;
    return 0;
}
static void* w_FindResourceA(void* inst, const char* type, const char* name)
{
    (void)inst; (void)type; (void)name;
    return nullptr;
}
static void* w_FindResourceW(void* inst, const u16* type, const u16* name)
{
    (void)inst; (void)type; (void)name;
    return nullptr;
}
static u64 w_SetTimer(void* w, u64 id, u32 elapse, void* fn)
{
    (void)w; (void)elapse; (void)fn;
    return id ? id : 1;
}
static int w_KillTimer(void* w, u64 id) { (void)w; (void)id; return 1; }

// ---------------------------------------------------------------------------
// GDI32: inert drawing shims
// ---------------------------------------------------------------------------
static void* w_CreateSolidBrush(u32 color) { (void)color; return fake_obj(0x400); }
static void* w_CreatePen(u32 style, int width, u32 color)
{
    (void)style; (void)width; (void)color;
    return fake_obj(0x401);
}
static void* w_CreateCompatibleBitmap(void* dc, int w, int h)
{
    (void)dc; (void)w; (void)h;
    return fake_obj(0x402);
}
static void* w_CreateBitmap(int w, int h, u32 planes, u32 bits, const void* data)
{
    (void)w; (void)h; (void)planes; (void)bits; (void)data;
    return fake_obj(0x403);
}
static void* w_CreateFontA(int h, int w, int esc, int orient, int weight,
                           u32 italic, u32 underline, u32 strike, u32 charset,
                           u32 outPrec, u32 clipPrec, u32 quality, u32 pitch,
                           const char* face)
{
    (void)h; (void)w; (void)esc; (void)orient; (void)weight; (void)italic;
    (void)underline; (void)strike; (void)charset; (void)outPrec; (void)clipPrec;
    (void)quality; (void)pitch; (void)face;
    return fake_obj(0x404);
}
static void* w_CreateFontW(int h, int w, int esc, int orient, int weight,
                           u32 italic, u32 underline, u32 strike, u32 charset,
                           u32 outPrec, u32 clipPrec, u32 quality, u32 pitch,
                           const u16* face)
{
    (void)h; (void)w; (void)esc; (void)orient; (void)weight; (void)italic;
    (void)underline; (void)strike; (void)charset; (void)outPrec; (void)clipPrec;
    (void)quality; (void)pitch; (void)face;
    return fake_obj(0x404);
}
static void* w_GetStockObject(int idx) { (void)idx; return fake_obj(0x405); }
static void* w_SelectObject(void* dc, void* obj) { (void)dc; (void)obj; return fake_obj(0x406); }
static int w_DeleteObject(void* obj) { (void)obj; return 1; }
static int w_DeleteDC(void* dc) { (void)dc; return 1; }
// GDI colour/mode state is pure metadata (no raster backend needed), so keep
// a real round-trip: the Set* functions return the previous value as Win32
// requires, and the corresponding Get* reads it back.
static int w_SetBkMode(void* dc, int mode)
{
    (void)dc;
    int old = (int)g_bkMode;
    g_bkMode = (u32)mode;
    return old;                          // returns previous mode
}
static u32 w_SetBkColor(void* dc, u32 color)
{
    (void)dc;
    u32 old = g_bkColor;
    g_bkColor = color;
    return old;                          // returns previous background colour
}
static u32 w_SetTextColor(void* dc, u32 color)
{
    (void)dc;
    u32 old = g_textColor;
    g_textColor = color;
    return old;                          // returns previous text colour
}
static u32 w_GetTextColor(void* dc) { (void)dc; return g_textColor; }
static int w_TextOutA(void* dc, int x, int y, const char* s, int n)
{
    (void)dc; (void)x; (void)y; (void)s; (void)n;
    return 1;
}
static int w_TextOutW(void* dc, int x, int y, const u16* s, int n)
{
    (void)dc; (void)x; (void)y; (void)s; (void)n;
    return 1;
}
static int w_DrawTextA(void* dc, const char* s, int n, void* r, u32 flags)
{
    (void)dc; (void)s; (void)n; (void)r; (void)flags;
    return 0;
}
static int w_DrawTextW(void* dc, const u16* s, int n, void* r, u32 flags)
{
    (void)dc; (void)s; (void)n; (void)r; (void)flags;
    return 0;
}
static int w_Rectangle(void* dc, int l, int t, int r, int b)
{
    (void)dc; (void)l; (void)t; (void)r; (void)b;
    return 1;
}
static int w_Ellipse(void* dc, int l, int t, int r, int b)
{
    (void)dc; (void)l; (void)t; (void)r; (void)b;
    return 1;
}
static int w_LineTo(void* dc, int x, int y) { (void)dc; (void)x; (void)y; return 1; }
static int w_MoveToEx(void* dc, int x, int y, void* old)
{
    (void)dc; (void)x; (void)y; (void)old;
    return 1;
}
static int w_FillRect(void* dc, const void* r, void* brush)
{
    (void)dc; (void)r; (void)brush;
    return 1;
}
static int w_FrameRect(void* dc, const void* r, void* brush)
{
    (void)dc; (void)r; (void)brush;
    return 1;
}
static int w_PatBlt(void* dc, int x, int y, int w, int h, u32 rop)
{
    (void)dc; (void)x; (void)y; (void)w; (void)h; (void)rop;
    return 1;
}
static int w_BitBlt(void* dst, int x, int y, int w, int h, void* src, int sx, int sy, u32 rop)
{
    (void)dst; (void)x; (void)y; (void)w; (void)h; (void)src; (void)sx; (void)sy; (void)rop;
    return 1;
}
static int w_StretchBlt(void* dst, int x, int y, int w, int h, void* src,
                        int sx, int sy, int sw, int sh, u32 rop)
{
    (void)dst; (void)x; (void)y; (void)w; (void)h; (void)src;
    (void)sx; (void)sy; (void)sw; (void)sh; (void)rop;
    return 1;
}
static int w_GetDeviceCaps(void* dc, int idx)
{
    (void)dc;
    if (idx == 8) return (int)GpuWidth();   // HORZRES
    if (idx == 10) return (int)GpuHeight(); // VERTRES
    if (idx == 12) return 32;               // BITSPIXEL
    if (idx == 88) return 96;               // LOGPIXELSX
    if (idx == 90) return 96;               // LOGPIXELSY
    return 0;
}
static int w_SetMapMode(void* dc, int mode) { (void)dc; (void)mode; return 1; }
static int w_SetViewportOrgEx(void* dc, int x, int y, void* old)
{
    (void)dc; (void)x; (void)y; (void)old;
    return 1;
}
static int w_SetWindowOrgEx(void* dc, int x, int y, void* old)
{
    (void)dc; (void)x; (void)y; (void)old;
    return 1;
}
static int w_GetTextExtentPoint32A(void* dc, const char* s, int n, void* size)
{
    (void)dc;
    if (size) {
        i32* p = (i32*)size;
        p[0] = (n > 0 ? n : (int)strlen(s ? s : "")) * 8;
        p[1] = 16;
    }
    return 1;
}
static int w_GetTextExtentPoint32W(void* dc, const u16* s, int n, void* size)
{
    (void)dc;
    if (size) {
        i32* p = (i32*)size;
        p[0] = (n > 0 ? n : wlen(s)) * 8;
        p[1] = 16;
    }
    return 1;
}
static void* w_CreateRectRgn(int l, int t, int r, int b)
{
    (void)l; (void)t; (void)r; (void)b;
    return fake_obj(0x407);
}
static int w_SelectClipRgn(void* dc, void* rgn) { (void)dc; (void)rgn; return 1; }
static int w_GetObjectA(void* obj, int n, void* buf)
{
    (void)obj; (void)n;
    if (buf && n > 0) memset(buf, 0, (usize)n);
    return 0;
}
static int w_GetObjectW(void* obj, int n, void* buf) { return w_GetObjectA(obj, n, buf); }

// ---------------------------------------------------------------------------
// SHELL32
// ---------------------------------------------------------------------------
static int w_ShellExecuteA(void* w, const char* op, const char* file,
                           const char* params, const char* dir, int show)
{
    (void)w; (void)op; (void)file; (void)params; (void)dir; (void)show;
    seterr(1150);
    return 2;
}
static int w_ShellExecuteW(void* w, const u16* op, const u16* file,
                           const u16* params, const u16* dir, int show)
{
    (void)w; (void)op; (void)file; (void)params; (void)dir; (void)show;
    seterr(1150);
    return 2;
}
static int w_SHGetFolderPathA(void* w, int csidl, void* token, u32 flags, char* path)
{
    (void)w; (void)csidl; (void)token; (void)flags;
    if (path) strcpy(path, "C:\\");
    return 0;
}
static int w_SHGetFolderPathW(void* w, int csidl, void* token, u32 flags, u16* path)
{
    (void)w; (void)csidl; (void)token; (void)flags;
    if (path) a2w("C:\\", path, 260);
    return 0;
}
static int w_SHGetKnownFolderPath(const void* id, u32 flags, void* token, u16** path)
{
    (void)id; (void)flags; (void)token;
    if (path) *path = nullptr;
    return 1;                            // E_FAIL
}
static u16 g_argvText[64];
static u16* g_argvList[1];
static u16** w_CommandLineToArgvW(const u16* cmd, int* argc)
{
    char a[64];
    w2a(cmd ? cmd : g_cmdLineW, a, sizeof(a));
    int n = 0;
    while (a[n] && a[n] != ' ') ++n;
    int i = 0;
    for (; i < n && i < 63; ++i) g_argvText[i] = (u16)(u8)a[i];
    g_argvText[i] = 0;
    g_argvList[0] = g_argvText;
    if (argc) *argc = 1;
    return g_argvList;
}
