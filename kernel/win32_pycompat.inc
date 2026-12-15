// ---------------------------------------------------------------------------
// Extra Win32/UCRT entry points pulled in by RustPython.  Math routines are
// small self-contained implementations because the kernel links without the
// MSVC CRT; console/fiber/clipboard stubs keep the interpreter running on the
// text-only NovaOS shell.
// ---------------------------------------------------------------------------
static double py_fabs(double x) { return x < 0 ? -x : x; }

static double py_sqrt(double x)
{
    if (x <= 0) return 0;
    double y = x > 1 ? x : 1;
    for (int i = 0; i < 24; ++i) y = (y + x / y) * 0.5;
    return y;
}
static double py_trunc(double x) { return (double)(i64)x; }
static double py_ceil(double x)
{
    double t = py_trunc(x);
    return t < x ? t + 1 : t;
}
static double py_floor(double x)
{
    double t = py_trunc(x);
    return t > x ? t - 1 : t;
}
static double py_rint(double x)
{
    return x >= 0 ? py_floor(x + 0.5) : py_ceil(x - 0.5);
}
static double py_fmod(double x, double y)
{
    if (y == 0) return 0;
    for (int i = 0; i < 64 && py_fabs(x) >= py_fabs(y); ++i)
        x -= py_trunc(x / y) * y;
    return x;
}
static double py_hypot(double x, double y) { return py_sqrt(x * x + y * y); }
static double py_fma(double a, double b, double c) { return a * b + c; }

static double py_sin(double x)
{
    while (x > 3.141592653589793) x -= 6.283185307179586;
    while (x < -3.141592653589793) x += 6.283185307179586;
    double t = x, sum = x;
    for (int n = 1; n < 12; ++n) {
        t *= -x * x / ((2 * n) * (2 * n + 1));
        sum += t;
    }
    return sum;
}
static double py_cos(double x)
{
    while (x > 3.141592653589793) x -= 6.283185307179586;
    while (x < -3.141592653589793) x += 6.283185307179586;
    double t = 1, sum = 1;
    for (int n = 1; n < 12; ++n) {
        t *= -x * x / ((2 * n - 1) * (2 * n));
        sum += t;
    }
    return sum;
}
static double py_exp(double x)
{
    if (x > 700) x = 700;
    if (x < -700) x = -700;
    double r = 1;
    while (x > 0.5) { r *= 2.718281828459045; x -= 1; }
    while (x < -0.5) { r *= 0.36787944117144233; x += 1; }
    double t = 1, sum = 1;
    for (int n = 1; n < 20; ++n) {
        t *= x / n;
        sum += t;
    }
    return r * sum;
}
static double py_log(double x)
{
    if (x <= 0) return 0;
    int e = 0;
    while (x > 2) { x *= 0.5; ++e; }
    while (x < 0.5) { x *= 2; --e; }
    double z = (x - 1) / (x + 1);
    double z2 = z * z, t = z, sum = z;
    for (int n = 1; n < 20; ++n) {
        t *= z2;
        sum += t / (2 * n + 1);
    }
    return 2 * sum + e * 0.6931471805599453;
}
static double py_pow(double x, double y)
{
    if (x == 0) return y > 0 ? 0 : 1;
    if (x < 0) return py_trunc(y) == y ? (py_trunc(y) / 2 == py_trunc(py_trunc(y) / 2) ? py_exp(y * py_log(-x)) : -py_exp(y * py_log(-x))) : 0;
    return py_exp(y * py_log(x));
}
static double py_atan(double x)
{
    if (x > 1) return 1.5707963267948966 - py_atan(1 / x);
    if (x < -1) return -1.5707963267948966 - py_atan(1 / x);
    double t = x, sum = x;
    for (int n = 1; n < 24; ++n) {
        t *= -x * x;
        sum += t / (2 * n + 1);
    }
    return sum;
}
static double py_atan2(double y, double x)
{
    if (x > 0) return py_atan(y / x);
    if (x < 0) return y >= 0 ? py_atan(y / x) + 3.141592653589793
                             : py_atan(y / x) - 3.141592653589793;
    return y > 0 ? 1.5707963267948966 : (y < 0 ? -1.5707963267948966 : 0);
}

// UCRT math imports ---------------------------------------------------------
static double w_atan2(double y, double x) { return py_atan2(y, x); }
static double w_ceil(double x) { return py_ceil(x); }
static double w_cos(double x) { return py_cos(x); }
static double w_exp(double x) { return py_exp(x); }
static double w_floor(double x) { return py_floor(x); }
static double w_fma(double a, double b, double c) { return py_fma(a, b, c); }
static double w_fmod(double x, double y) { return py_fmod(x, y); }
static double w_hypot(double x, double y) { return py_hypot(x, y); }
static double w_log(double x) { return py_log(x); }
static double w_pow(double x, double y) { return py_pow(x, y); }
static double w_rint(double x) { return py_rint(x); }
static double w_sin(double x) { return py_sin(x); }
static double w_trunc(double x) { return py_trunc(x); }

// CRT time / locale ---------------------------------------------------------
struct PyTm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
};
static void epoch_to_tm(i64 t, PyTm* out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    i64 days = t / 86400;
    i64 sod = t % 86400;
    if (sod < 0) { sod += 86400; --days; }
    out->tm_hour = (int)(sod / 3600);
    out->tm_min = (int)((sod / 60) % 60);
    out->tm_sec = (int)(sod % 60);
    // Howard Hinnant's civil-from-days algorithm.
    days += 719468;
    i64 era = (days >= 0 ? days : days - 146096) / 146097;
    i64 doe = days - era * 146097;
    i64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i64 y = yoe + era * 400;
    i64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    i64 mp = (5 * doy + 2) / 153;
    i64 d = doy - (153 * mp + 2) / 5 + 1;
    i64 m = mp < 10 ? mp + 3 : mp - 9;
    y += (m <= 2);
    out->tm_year = (int)(y - 1900);
    out->tm_mon = (int)(m - 1);
    out->tm_mday = (int)d;
    out->tm_wday = (int)((t / 86400 + 4) % 7);
    if (out->tm_wday < 0) out->tm_wday += 7;
    out->tm_yday = (int)doy;
}
static int w_gmtime64_s(PyTm* tm, const i64* time)
{
    if (!tm || !time) return 22;
    epoch_to_tm(*time, tm);
    return 0;
}
static int w_localtime64_s(PyTm* tm, const i64* time)
{
    return w_gmtime64_s(tm, time);      // NovaOS runs at UTC
}
static i64 w_mktime64(PyTm* tm)
{
    if (!tm) return -1;
    i64 y = 1900 + tm->tm_year;
    i64 m = tm->tm_mon + 1;
    if (m <= 2) { --y; m += 12; }
    i64 era = (y >= 0 ? y : y - 399) / 400;
    i64 yoe = y - era * 400;
    i64 doy = (153 * (m - 3) + 2) / 5 + tm->tm_mday - 1;
    i64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    i64 days = era * 146097 + doe - 719468;
    return days * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec;
}
static usize w_wcsftime(u16* buf, usize cap, const u16* fmt, const PyTm* tm)
{
    if (!buf || !fmt || !tm || !cap) return 0;
    usize n = 0;
    for (usize i = 0; fmt[i] && n + 1 < cap; ++i) {
        if (fmt[i] != '%' || !fmt[i + 1]) { buf[n++] = fmt[i]; continue; }
        ++i;
        char tmp[16];
        usize k = 0;
        switch (fmt[i]) {
        case 'Y': { i64 y = 1900 + tm->tm_year; while (y && k < 14) { tmp[k++] = (char)('0' + y % 10); y /= 10; } break; }
        case 'm': tmp[k++] = (char)('0' + tm->tm_mon / 10); tmp[k++] = (char)('0' + tm->tm_mon % 10); break;
        case 'd': tmp[k++] = (char)('0' + tm->tm_mday / 10); tmp[k++] = (char)('0' + tm->tm_mday % 10); break;
        case 'H': tmp[k++] = (char)('0' + tm->tm_hour / 10); tmp[k++] = (char)('0' + tm->tm_hour % 10); break;
        case 'M': tmp[k++] = (char)('0' + tm->tm_min / 10); tmp[k++] = (char)('0' + tm->tm_min % 10); break;
        case 'S': tmp[k++] = (char)('0' + tm->tm_sec / 10); tmp[k++] = (char)('0' + tm->tm_sec % 10); break;
        case '%': tmp[k++] = '%'; break;
        default: tmp[k++] = (char)fmt[i]; break;
        }
        for (usize j = k; j > 0 && n + 1 < cap; --j) buf[n++] = (u16)(u8)tmp[j - 1];
    }
    buf[n] = 0;
    return n;
}
struct PyLconv {
    char* decimal_point;
    char* thousands_sep;
    char* grouping;
    char* int_curr_symbol;
    char* currency_symbol;
    char* mon_decimal_point;
    char* mon_thousands_sep;
    char* mon_grouping;
    char* positive_sign;
    char* negative_sign;
    char int_frac_digits;
    char frac_digits;
    char p_cs_precedes;
    char p_sep_by_space;
    char n_cs_precedes;
    char n_sep_by_space;
    char p_sign_posn;
    char n_sign_posn;
};
static PyLconv g_lconv = { (char*)".", (char*)"", (char*)"", (char*)"", (char*)"",
                           (char*)"", (char*)"", (char*)"", (char*)"", (char*)"",
                           2, 2, 1, 0, 1, 0, 1, 1 };
static PyLconv* w_localeconv() { return &g_lconv; }
static const char* w_strerror(int err)
{
    (void)err;
    return "NovaOS error";
}
static void w_set_thread_local_invalid_parameter_handler(void* handler)
{
    g_invalidParamHandler = handler;     // stored for observability
}
static int w_setmode(int fd, int mode)
{
    (void)fd;
    // _O_TEXT=0x4000, _O_BINARY=0x8000 -> map to the CRT text/binary mode.
    g_crtFmode = (mode & 0x4000) ? 0 : (mode & 0x8000) ? 1 : g_crtFmode;
    return 0;
}
static void w_CxxThrowException(void* obj, void* info)
{
    (void)obj; (void)info;
    w_crt_terminate();
}

// Console / input -----------------------------------------------------------
static int w_FillConsoleOutputAttribute(void* h, u16 attr, u32 n, void* pos, u32* written)
{
    (void)h; (void)attr; (void)pos;
    if (written) *written = n;
    return 1;
}
static int w_FillConsoleOutputCharacterA(void* h, char ch, u32 n, void* pos, u32* written)
{
    (void)h; (void)pos;
    for (u32 i = 0; i < n; ++i) outn(&ch, 1);
    if (written) *written = n;
    return 1;
}
static int w_GetConsoleCursorInfo(void* h, void* info)
{
    (void)h;
    if (info) memset(info, 0, 8);
    return 1;
}
static int w_SetConsoleCursorInfo(void* h, const void* info) { (void)h; (void)info; return 1; }
static int w_ReadConsoleInputW(void* h, void* buf, u32 n, u32* read)
{
    (void)h; (void)buf;
    if (read) *read = 0;
    return 1;
}
static void* w_CreateWaitableTimerExW(void* sa, const u16* name, u32 flags, u32 access)
{
    char a[260]; w2a(name, a, sizeof(a));
    return w_CreateWaitableTimerA(sa, (flags & 1) ? 1 : 0, a);
}
static int w_GetSystemTimeAdjustment(u32* adj, u32* inc, int* disabled)
{
    if (adj) *adj = 100000;
    if (inc) *inc = 100000;
    if (disabled) *disabled = 1;
    return 1;
}
static int w_SystemTimeToTzSpecificLocalTime(const void* tz, const void* in, void* out)
{
    (void)tz;
    if (in && out) memcpy(out, in, 16);
    return 1;
}

// Fibers / clipboard / misc -------------------------------------------------
static void* w_ConvertThreadToFiber(void* param)
{
    (void)param;
    return (void*)(usize)0x9001;
}
static int w_ConvertFiberToThread() { return 1; }
static void* w_CreateFiber(usize stack, void (*fn)(void*), void* param)
{
    (void)stack; (void)fn; (void)param;
    return (void*)(usize)0x9002;
}
static void w_DeleteFiber(void* f) { (void)f; }
static void w_SwitchToFiber(void* f) { (void)f; thread_yield(); }
static int w_OpenClipboard(void* hwnd) { (void)hwnd; return 0; }
static int w_CloseClipboard() { return 1; }
static void* w_GetClipboardData(u32 fmt) { (void)fmt; return nullptr; }
static void w_GetCurrentThreadStackLimits(u64* low, u64* high)
{
    Teb* teb = TebCurrent();
    if (low) *low = teb ? *(u64*)(teb->raw + 0x10) : 0;
    if (high) *high = teb ? *(u64*)(teb->raw + 0x08) : 0;
}
static int w_ImpersonateAnonymousToken(void* h) { (void)h; return 1; }
static int w_RevertToSelf() { return 1; }
static int w_LockFileEx(void* f, u32 flags, u32 reserved, u32 low, u32 high, void* ov)
{
    (void)f; (void)flags; (void)reserved; (void)low; (void)high; (void)ov;
    return 1;
}
static u32 w_ProcessPrng(void* buf, u32 len)
{
    if (buf) {
        u8* p = (u8*)buf;
        u64 s = read_tsc();
        for (u32 i = 0; i < len; ++i) { s = s * 6364136223846793005ULL + 1; p[i] = (u8)(s >> 33); }
    }
    return 1;
}
static u32 w_GetFileVersionInfoSizeW(const u16* name, u32* handle)
{
    (void)name;
    if (handle) *handle = 0;
    return 0;
}
static int w_GetFileVersionInfoW(const u16* name, u32 handle, u32 len, void* data)
{
    (void)name; (void)handle; (void)len; (void)data;
    return 0;
}
static int w_VerQueryValueW(const void* data, const u16* path, void** out, u32* len)
{
    (void)data; (void)path;
    if (out) *out = nullptr;
    if (len) *len = 0;
    return 0;
}

// More UCRT math used by the frozen Python stdlib ----------------------------
static int g_pyErrno = 0;
static int* w_errno() { return &g_pyErrno; }
static double w_sqrt(double x) { return py_sqrt(x); }
static double w_atan(double x) { return py_atan(x); }
static double w_tan(double x) { return py_sin(x) / py_cos(x); }
static double w_asin(double x)
{
    if (x >= 1) return 1.5707963267948966;
    if (x <= -1) return -1.5707963267948966;
    return py_atan(x / py_sqrt(1 - x * x));
}
static double w_acos(double x) { return 1.5707963267948966 - w_asin(x); }
static double w_sinh(double x) { return (py_exp(x) - py_exp(-x)) * 0.5; }
static double w_cosh(double x) { return (py_exp(x) + py_exp(-x)) * 0.5; }
static double w_tanh(double x) { return w_sinh(x) / w_cosh(x); }
static double w_asinh(double x) { return py_log(x + py_sqrt(x * x + 1)); }
static double w_acosh(double x) { return py_log(x + py_sqrt(x * x - 1)); }
static double w_atanh(double x) { return 0.5 * py_log((1 + x) / (1 - x)); }
static double w_cbrt(double x) { return x < 0 ? -py_pow(-x, 1.0 / 3) : py_pow(x, 1.0 / 3); }
static double w_erf(double x)
{
    double t = 1 / (1 + 0.3275911 * py_fabs(x));
    double y = 1 - (((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t
                    - 0.284496736) * t + 0.254829592) * t) * py_exp(-x * x);
    return x < 0 ? -y : y;
}
static double w_erfc(double x) { return 1 - w_erf(x); }
static double w_exp2(double x) { return py_pow(2, x); }
static double w_expm1(double x) { return py_exp(x) - 1; }
static int w_frexp(double x, int* exp)
{
    if (exp) *exp = 0;
    if (x == 0) return 0;
    int e = 0;
    while (py_fabs(x) >= 1) { x *= 0.5; ++e; }
    while (py_fabs(x) < 0.5) { x *= 2; --e; }
    if (exp) *exp = e;
    return (int)x;
}
static double w_ldexp(double x, int exp)
{
    for (; exp > 0; --exp) x *= 2;
    for (; exp < 0; ++exp) x *= 0.5;
    return x;
}
static double w_log10(double x) { return py_log(x) / py_log(10); }
static double w_log2(double x) { return py_log(x) / py_log(2); }
static double w_log1p(double x) { return py_log(1 + x); }
static double w_modf(double x, double* ip)
{
    double t = py_trunc(x);
    if (ip) *ip = t;
    return x - t;
}
static double w_nextafter(double x, double y)
{
    u64 bits;
    memcpy(&bits, &x, 8);
    u64 step = (x >= 0) == (y >= x) ? 1 : (u64)-1;
    bits += step;
    double out;
    memcpy(&out, &bits, 8);
    return out;
}
static double w_round(double x) { return x >= 0 ? py_floor(x + 0.5) : py_ceil(x - 0.5); }

// Process / module / path helpers -------------------------------------------
static u32 w_GetFinalPathNameByHandleW(void* h, u16* buf, u32 cap, u32 flags)
{
    (void)flags;
    FileObj* f = file_at(h);
    if (!f || !buf || !cap) { seterr(6); return 0; }
    u32 n = 0;
    const char* p = f->name;
    for (; *p && n + 1 < cap; ++p) buf[n++] = (u16)(u8)*p;
    buf[n] = 0;
    return n;
}
// Toolhelp wide variants are implemented in win32_api.inc (included later);
// forward-declare and delegate to the real scheduler-backed versions.
static int toolhelp_proc_first_w(void* snap, void* entry);
static int toolhelp_proc_next_w(void* snap, void* entry);
static int w_Module32FirstW(void* snap, void* entry) { (void)snap; (void)entry; return 0; }
static int w_Module32NextW(void* snap, void* entry) { (void)snap; (void)entry; return 0; }
static int w_Process32FirstW(void* snap, void* entry) { return toolhelp_proc_first_w(snap, entry); }
static int w_Process32NextW(void* snap, void* entry) { return toolhelp_proc_next_w(snap, entry); }
static void* w_OpenProcess(u32 access, int inherit, u32 pid)
{
    (void)access; (void)inherit; (void)pid;
    seterr(5);
    return nullptr;
}
static u32 w_QueryDosDeviceW(const u16* name, u16* buf, u32 cap)
{
    char a[64]; w2a(name, a, sizeof(a));
    if (a[1] == ':') {
        char out[8]; out[0] = a[0]; out[1] = ':'; out[2] = '\\'; out[3] = 0;
        if (buf && cap) a2w(out, buf, (int)cap);
        return 4;
    }
    seterr(2);
    return 0;
}
static int w_ReadProcessMemory(void* proc, const void* addr, void* out,
                               usize n, usize* read)
{
    (void)proc; (void)addr; (void)out; (void)n;
    if (read) *read = 0;
    seterr(5);
    return 0;
}
