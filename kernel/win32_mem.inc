// ---------------------------------------------------------------------------
// Memory: a free-list allocator on top of the kernel's bump heap.  Freed
// blocks are coalesced and reused, so long-running Rust programs don't
// exhaust the 64 MiB heap through ordinary allocate/free cycles.
// ---------------------------------------------------------------------------
struct MemHdr {
    u64 size;
    u64 magic;
    MemHdr* next;
    MemHdr* prev;
    u32 used;
    u32 reserved;
    // Explicit tail padding: the header must be a multiple of 16 so the
    // payload returned by HeapAlloc stays 16-byte aligned.  Rust's `std`
    // allocator (and its SIMD memchr) assumes malloc returns max_align_t
    // alignment; without this, `movdqa` faults with #GP on misaligned heap
    // blocks.  sizeof was 40 before, i.e. 8 mod 16.
    u64 align_pad;
};
static const u64 MEM_MAGIC = 0x4D454D48444B5231ULL;   // "MEMHDRK1"
static const usize HDR_SIZE = sizeof(MemHdr);          // 48, multiple of 16
// The list must stay sorted by address so coalescing only merges neighbours.
static MemHdr* g_memHead = nullptr;
static MemHdr* g_memTail = nullptr;

static void mem_unlink(MemHdr* h)
{
    if (h->prev) h->prev->next = h->next;
    else g_memHead = h->next;
    if (h->next) h->next->prev = h->prev;
    else g_memTail = h->prev;
}

static void mem_link_after(MemHdr* where, MemHdr* h)
{
    h->prev = where;
    h->next = where->next;
    if (where->next) where->next->prev = h;
    else g_memTail = h;
    where->next = h;
}

static void* mem_alloc(usize size)
{
    if (size == 0) size = 1;
    size = (size + 15) & ~15ULL;
    for (MemHdr* h = g_memHead; h; h = h->next) {
        if (h->used || h->size < size) continue;
        if (h->size >= size + HDR_SIZE + 16) {
            MemHdr* tail = (MemHdr*)((u8*)h + HDR_SIZE + size);
            tail->size = h->size - size - HDR_SIZE;
            tail->magic = MEM_MAGIC;
            tail->used = 0;
            mem_link_after(h, tail);
            h->size = size;
        }
        h->used = 1;
        return (u8*)h + HDR_SIZE;
    }
    u8* raw = (u8*)kmalloc(HDR_SIZE + size, 16);
    if (!raw) { seterr(8); return nullptr; }
    MemHdr* h = (MemHdr*)raw;
    h->size = size;
    h->magic = MEM_MAGIC;
    h->used = 1;
    h->prev = g_memTail;
    h->next = nullptr;
    if (g_memTail) g_memTail->next = h;
    else g_memHead = h;
    g_memTail = h;
    return raw + HDR_SIZE;
}

static MemHdr* mem_hdr(void* p)
{
    if (!p) return nullptr;
    MemHdr* h = ((MemHdr*)p) - 1;
    return h->magic == MEM_MAGIC ? h : nullptr;
}

static void mem_free(void* p)
{
    MemHdr* h = mem_hdr(p);
    if (!h || !h->used) return;
    h->used = 0;
    if (h->next && !h->next->used) {
        MemHdr* n = h->next;
        h->size += HDR_SIZE + n->size;
        n->magic = 0;
        mem_unlink(n);
    }
    if (h->prev && !h->prev->used) {
        MemHdr* p2 = h->prev;
        p2->size += HDR_SIZE + h->size;
        h->magic = 0;
        mem_unlink(h);
    }
}

static usize mem_size(void* p)
{
    MemHdr* h = mem_hdr(p);
    return h ? (usize)h->size : 0;
}

static void* mem_realloc(void* p, usize size)
{
    if (!p) return mem_alloc(size);
    MemHdr* h = mem_hdr(p);
    if (!h || !h->used) return nullptr;
    if (size <= (usize)h->size) return p;
    usize need = (size + 15) & ~15ULL;
    if (h->next && !h->next->used &&
        h->size + HDR_SIZE + h->next->size >= need) {
        MemHdr* n = h->next;
        h->size += HDR_SIZE + n->size;
        n->magic = 0;
        mem_unlink(n);
        h->used = 1;
        return p;
    }
    void* np = mem_alloc(size);
    if (!np) return nullptr;
    memcpy(np, p, (usize)h->size);
    mem_free(p);
    return np;
}

static void* w_malloc(usize size) { return mem_alloc(size); }
static void  w_free(void* p) { mem_free(p); }
static void* w_calloc(usize n, usize size)
{
    usize total = n * size;
    void* p = mem_alloc(total);
    if (p) memset(p, 0, total);
    return p;
}
static void* w_realloc(void* p, usize size) { return mem_realloc(p, size); }
static usize w_msize(void* p) { return mem_size(p); }

static void* w_aligned_malloc(usize size, usize align)
{
    (void)align;
    return mem_alloc(size);
}
static void w_aligned_free(void* p) { w_free(p); }

// Heap* ---------------------------------------------------------------
static void* w_GetProcessHeap() { return (void*)(usize)0x1234; }
static void* w_HeapCreate(u32 flags, usize init, usize max)
{
    (void)flags; (void)init; (void)max;
    return (void*)(usize)0x1235;
}
static int w_HeapDestroy(void* heap) { (void)heap; return 1; }
static void* w_HeapAlloc(void* heap, u32 flags, usize size)
{
    (void)heap;
    void* p = mem_alloc(size);
    if (p && (flags & 8)) memset(p, 0, size);   // HEAP_ZERO_MEMORY
    return p;
}
static int w_HeapFree(void* heap, u32 flags, void* p)
{
    (void)heap; (void)flags;
    w_free(p);
    return 1;
}
static usize w_HeapSize(void* heap, u32 flags, const void* p)
{
    (void)heap; (void)flags;
    MemHdr* h = mem_hdr((void*)p);
    return h ? (usize)h->size : (usize)-1;
}
static void* w_HeapReAlloc(void* heap, u32 flags, void* p, usize size)
{
    (void)heap; (void)flags;
    return mem_realloc(p, size);
}
static int w_HeapValidate(void* heap, u32 flags, const void* p)
{
    (void)heap; (void)flags;
    if (!p) return 1;                    // validate whole heap: non-empty
    return mem_hdr((void*)p) ? 1 : 0;    // real block header magic check
}
static usize w_HeapCompact(void* heap, u32 flags)
{
    (void)heap; (void)flags;
    return (usize)HeapUsed();            // smallest committed heap size
}
static int w_HeapSetInformation(void* heap, int cls, void* info, usize len)
{
    (void)heap; (void)cls; (void)info; (void)len;
    return 1;
}
static int w_GetProcessHeaps(u32 n, void** heaps)
{
    if (n && heaps) { heaps[0] = w_GetProcessHeap(); return 1; }
    return 0;
}

// Virtual*: allocate from the kernel heap; frees are no-ops. ---------
static void* w_VirtualAlloc(void* addr, usize size, u32 type, u32 protect)
{
    (void)addr; (void)type; (void)protect;
    void* p = mem_alloc(size);
    if (p) memset(p, 0, size);
    return p;
}
static int w_VirtualFree(void* addr, usize size, u32 type)
{
    if (!addr) { seterr(87); return 0; }
    if (type & 0x8000) mem_free(addr);      // MEM_RELEASE
    else memset(addr, 0, size);             // MEM_DECOMMIT
    return 1;
}
static int w_VirtualProtect(void* addr, usize size, u32 prot, u32* old)
{
    (void)addr; (void)size; (void)prot;
    if (old) *old = 0x04;               // PAGE_READWRITE
    return 1;
}
static int w_VirtualLock(void* addr, usize size) { (void)addr; (void)size; return 1; }
static int w_VirtualUnlock(void* addr, usize size) { (void)addr; (void)size; return 1; }
static usize w_VirtualQuery(const void* addr, void* info, usize len)
{
    if (!info || len < 48) return 0;
    u8* p = (u8*)info;
    memset(p, 0, 48);
    *(u64*)(p + 0) = (u64)(usize)addr;  // BaseAddress
    *(u64*)(p + 8) = (u64)(usize)addr;  // AllocationBase
    *(u32*)(p + 16) = 0x04;             // AllocationProtect
    *(u64*)(p + 24) = 4096;             // RegionSize
    *(u32*)(p + 32) = 0x1000;           // MEM_COMMIT
    *(u32*)(p + 36) = 0x04;             // PAGE_READWRITE
    *(u32*)(p + 40) = 0x20000;          // MEM_PRIVATE
    return 48;
}

// Global/Local ---------------------------------------------------------
static void* w_GlobalAlloc(u32 flags, usize size)
{
    void* p = mem_alloc(size);
    if (p && (flags & 0x40)) memset(p, 0, size);    // GMEM_ZEROINIT
    return p;
}
static void* w_GlobalFree(void* p) { w_free(p); return nullptr; }
static void* w_GlobalLock(void* p) { return p; }
static int w_GlobalUnlock(void* p) { (void)p; return 1; }
static usize w_GlobalSize(void* p) { return mem_size(p); }
static void* w_GlobalReAlloc(void* p, usize size, u32 flags)
{
    void* q = mem_realloc(p, size);
    if (q && (flags & 0x40)) memset(q, 0, size);
    return q;
}
static u32 w_GlobalFlags(void* p)
{
    MemHdr* h = mem_hdr(p);
    return h ? 0x0002 : 0xFFFFFFFF;      // GMEM_MOVEABLE when valid, else invalid
}

static void* w_LocalAlloc(u32 flags, usize size)
{
    void* p = mem_alloc(size);
    if (p && (flags & 0x40)) memset(p, 0, size);
    return p;
}
static void* w_LocalFree(void* p) { w_free(p); return nullptr; }
static void* w_LocalLock(void* p) { return p; }
static int w_LocalUnlock(void* p) { (void)p; return 1; }
static usize w_LocalSize(void* p) { return mem_size(p); }
static void* w_LocalReAlloc(void* p, usize size, u32 flags)
{
    void* q = mem_realloc(p, size);
    if (q && (flags & 0x40)) memset(q, 0, size);
    return q;
}

// ---------------------------------------------------------------------------
// C string / memory functions (the names the CRT and programs import)
// ---------------------------------------------------------------------------
static void* w_memcpy(void* d, const void* s, usize n) { return memcpy(d, s, n); }
static void* w_memmove(void* d, const void* s, usize n) { return memmove(d, s, n); }
static void* w_memset(void* d, int c, usize n) { return memset(d, c, n); }
static int w_memcmp(const void* a, const void* b, usize n) { return memcmp(a, b, n); }
static void* w_memchr(const void* p, int c, usize n)
{
    const u8* x = (const u8*)p;
    for (usize i = 0; i < n; ++i)
        if (x[i] == (u8)c) return (void*)(x + i);
    return nullptr;
}
static usize w_strlen(const char* s) { return s ? strlen(s) : 0; }
static usize w_strnlen(const char* s, usize n)
{
    usize i = 0;
    while (i < n && s && s[i]) ++i;
    return i;
}
static char* w_strcpy(char* d, const char* s) { return strcpy(d, s); }
static char* w_strncpy(char* d, const char* s, usize n) { return strncpy(d, s, n); }
static int w_strcmp(const char* a, const char* b) { return strcmp(a, b); }
static int w_strncmp(const char* a, const char* b, usize n) { return strncmp(a, b, n); }
static char* w_strcat(char* d, const char* s)
{
    char* p = d;
    while (*p) ++p;
    while ((*p++ = *s++) != 0) {}
    return d;
}
static char* w_strncat(char* d, const char* s, usize n)
{
    char* p = d;
    while (*p) ++p;
    while (n-- && *s) *p++ = *s++;
    *p = 0;
    return d;
}
static int w_stricmp(const char* a, const char* b)
{
    while (*a && *b) {
        int ca = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a;
        int cb = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;
        if (ca != cb) return ca - cb;
        ++a; ++b;
    }
    return (u8)*a - (u8)*b;
}
static int w_strnicmp(const char* a, const char* b, usize n)
{
    for (usize i = 0; i < n; ++i) {
        int ca = (a[i] >= 'A' && a[i] <= 'Z') ? a[i] + 32 : a[i];
        int cb = (b[i] >= 'A' && b[i] <= 'Z') ? b[i] + 32 : b[i];
        if (ca != cb) return ca - cb;
        if (!a[i]) return 0;
    }
    return 0;
}
static const char* w_strstr(const char* h, const char* n)
{
    if (!h || !n) return nullptr;
    if (!*n) return h;
    for (; *h; ++h) {
        const char* a = h;
        const char* b = n;
        while (*a && *b && *a == *b) { ++a; ++b; }
        if (!*b) return h;
    }
    return nullptr;
}
static char* w_strchr(const char* s, int c)
{
    if (!s) return nullptr;
    for (; *s; ++s) if (*s == (char)c) return (char*)s;
    return (c == 0) ? (char*)s : nullptr;
}
static char* w_strrchr(const char* s, int c)
{
    if (!s) return nullptr;
    const char* last = nullptr;
    for (;; ++s) {
        if (*s == (char)c) last = s;
        if (!*s) break;
    }
    return (char*)last;
}
static char* w_strdup(const char* s)
{
    if (!s) return nullptr;
    usize n = strlen(s) + 1;
    char* d = (char*)mem_alloc(n);
    if (d) memcpy(d, s, n);
    return d;
}
static int w_atoi(const char* s)
{
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') ++s;
    int sign = 1;
    if (*s == '-') { sign = -1; ++s; } else if (*s == '+') ++s;
    int v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); ++s; }
    return v * sign;
}
static i64 w_atoll(const char* s)
{
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') ++s;
    i64 sign = 1;
    if (*s == '-') { sign = -1; ++s; } else if (*s == '+') ++s;
    i64 v = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); ++s; }
    return v * sign;
}
static i64 w_strtol(const char* s, char** end, int base)
{
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') ++s;
    i64 sign = 1;
    if (*s == '-') { sign = -1; ++s; } else if (*s == '+') ++s;
    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0') base = 8;
        else base = 10;
    }
    i64 v = 0;
    for (;; ++s) {
        int d;
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'z') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z') d = *s - 'A' + 10;
        else break;
        if (d >= base) break;
        v = v * base + d;
    }
    if (end) *end = (char*)s;
    return v * sign;
}
static u64 w_strtoul(const char* s, char** end, int base)
{
    return (u64)w_strtol(s, end, base);
}
static i64 w_strtoll(const char* s, char** end, int base) { return w_strtol(s, end, base); }
static u64 w_strtoull(const char* s, char** end, int base)
{
    return (u64)w_strtol(s, end, base);
}
static char* w_itoa(int value, char* buf, int radix)
{
    char tmp[34];
    int n = 0;
    bool neg = value < 0;
    unsigned v = neg ? (unsigned)(-(i64)value) : (unsigned)value;
    if (radix < 2 || radix > 36) radix = 10;
    do {
        int d = (int)(v % (unsigned)radix);
        tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v /= (unsigned)radix;
    } while (v);
    int i = 0;
    if (neg) buf[i++] = '-';
    while (n) buf[i++] = tmp[--n];
    buf[i] = 0;
    return buf;
}
static char* w_ltoa(i64 value, char* buf, int radix)
{
    char tmp[66];
    int n = 0;
    bool neg = value < 0;
    u64 v = neg ? (u64)(-(value + 1)) + 1 : (u64)value;
    if (radix < 2 || radix > 36) radix = 10;
    do {
        int d = (int)(v % (u64)radix);
        tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        v /= (u64)radix;
    } while (v);
    int i = 0;
    if (neg) buf[i++] = '-';
    while (n) buf[i++] = tmp[--n];
    buf[i] = 0;
    return buf;
}
static char* w_ultoa(u64 value, char* buf, int radix)
{
    return w_ltoa((i64)value, buf, radix);
}

// character classification / case
static int w_isalpha(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
static int w_isdigit(int c) { return c >= '0' && c <= '9'; }
static int w_isalnum(int c) { return w_isalpha(c) || w_isdigit(c); }
static int w_isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
static int w_isupper(int c) { return c >= 'A' && c <= 'Z'; }
static int w_islower(int c) { return c >= 'a' && c <= 'z'; }
static int w_isxdigit(int c) { return w_isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
static int w_ispunct(int c)
{
    return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') ||
           (c >= '[' && c <= '`') || (c >= '{' && c <= '~');
}
static int w_isprint(int c) { return c >= 0x20 && c < 0x7F; }
static int w_tolower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }
static int w_toupper(int c) { return (c >= 'a' && c <= 'z') ? c - 32 : c; }

// wide strings
static usize w_wcslen(const u16* s) { return (usize)wlen(s); }
static u16* w_wcscpy(u16* d, const u16* s) { wcopy(d, s, 0x7FFFFFFF); return d; }
static u16* w_wcsncpy(u16* d, const u16* s, usize n)
{
    usize i = 0;
    for (; i < n && s && s[i]; ++i) d[i] = s[i];
    for (; i < n; ++i) d[i] = 0;
    return d;
}
static int w_wcscmp(const u16* a, const u16* b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return (int)*a - (int)*b;
}
static int w_wcsncmp(const u16* a, const u16* b, usize n)
{
    for (usize i = 0; i < n; ++i) {
        if (a[i] != b[i]) return (int)a[i] - (int)b[i];
        if (!a[i]) return 0;
    }
    return 0;
}
static u16* w_wcschr(const u16* s, u16 c)
{
    for (; *s; ++s) if (*s == c) return (u16*)s;
    return (c == 0) ? (u16*)s : nullptr;
}
static u16* w_wcsrchr(const u16* s, u16 c)
{
    const u16* last = nullptr;
    for (;; ++s) { if (*s == c) last = s; if (!*s) break; }
    return (u16*)last;
}

// ---------------------------------------------------------------------------
// Time
// ---------------------------------------------------------------------------
static u64 w_GetTickCount64() { return TimerTicks() * 10ull; }
static u32 w_GetTickCount() { return (u32)(TimerTicks() * 10ull); }

static void w_Sleep(u32 ms)
{
    u64 until = TimerTicks() + (ms + 9) / 10;
    while (TimerTicks() < until)
        thread_yield();
}
static u32 w_SleepEx(u32 ms, int alertable) { (void)alertable; w_Sleep(ms); return 0; }

static int w_QueryPerformanceFrequency(i64* f)
{
    if (f) *f = 10000000;
    return 1;
}
static int w_QueryPerformanceCounter(i64* c)
{
    if (c) *c = (i64)(TimerTicks() * 100000ull);
    return 1;
}

// SYSTEMTIME: year, month, dow, day, hour, minute, second, ms (u16 x8)
static void fill_systime(void* st)
{
    if (!st) return;
    u16* p = (u16*)st;
    u64 secs = TimerTicks() / 100;
    p[0] = 2026;
    p[1] = 1;
    p[2] = 4;                            // Thursday
    p[3] = (u16)(1 + (secs / 86400) % 28);
    p[4] = (u16)((secs / 3600) % 24);
    p[5] = (u16)((secs / 60) % 60);
    p[6] = (u16)(secs % 60);
    p[7] = (u16)((TimerTicks() % 100) * 10);
}
static void w_GetSystemTime(void* st) { fill_systime(st); }
static void w_GetLocalTime(void* st) { fill_systime(st); }

static void w_GetSystemTimeAsFileTime(u64* ft)
{
    if (ft) *ft = 132000000000000000ULL + TimerTicks() * 100000ull;
}
static void w_GetSystemTimePreciseAsFileTime(u64* ft) { w_GetSystemTimeAsFileTime(ft); }

static int w_FileTimeToSystemTime(const u64* ft, void* st)
{
    (void)ft;
    fill_systime(st);
    return 1;
}
static int w_SystemTimeToFileTime(const void* st, u64* ft)
{
    (void)st;
    w_GetSystemTimeAsFileTime(ft);
    return 1;
}
static u32 w_GetTimeZoneInformation(void* tz)
{
    if (tz) memset(tz, 0, 172);
    return 0;                            // TIME_ZONE_ID_UNKNOWN
}
static i64 w_time(i64* out)
{
    i64 t = 1767225600 + (i64)(TimerTicks() / 100);   // 2026-01-01 UTC
    if (out) *out = t;
    return t;
}
static i64 w_clock() { return (i64)(TimerTicks() * 10ull); }

// chrono's Local timezone support (used at WordCraft startup) calls these
// kernel32 bindings. NovaOS runs in UTC, so report a zero-bias/no-DST zone and
// make the conversion helpers identity transforms.
static int w_GetTimeZoneInformationForYear(u16 /*wYear*/, void* /*pDtzi*/, void* ptzi)
{
    if (!ptzi) return 0;
    memset(ptzi, 0, 172);            // Bias=0, StandardBias=0, DaylightBias=0
    return 1;                        // succeeded
}
static int w_TzSpecificLocalTimeToSystemTime(const void* /*tz*/, const void* local, void* utc)
{
    if (!local || !utc) return 0;
    memcpy(utc, local, 16);
    return 1;
}

// COM factory / HRESULT-returning APIs must fail explicitly. Returning 0
// (S_OK) without filling the out-parameter makes callers treat a null
// interface as valid and crash on the first virtual call (rip near 0).
static u64 w_eFail() { return 0x80004005ULL; }  // E_FAIL as HRESULT/u64
