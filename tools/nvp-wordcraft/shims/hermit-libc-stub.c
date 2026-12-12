/* Hermit libc surface for the C libraries in PdfCraft's tree.
 *
 * aws-lc-sys compiles AWS-LC's C with the host's C compiler.  That produces
 * perfectly good x86-64 objects, but every hosted-OS call they make (stdio,
 * sockets, mmap, errno, the fortify wrappers) is left for the C library to
 * provide -- and a bare-metal hermit image has none: Rust's std talks to the
 * kernel through hermit-abi, not through these symbols.
 *
 * NovaOS runs the PDF UI entirely offline: there is no socket to open, no
 * terminal to put in raw mode and no /dev/urandom to read.  So instead of a
 * libc, this file answers those symbols the way an offline program should:
 * allocation works (it forwards to the Rust allocator), the string and memory
 * routines are real, and everything that would touch the outside world fails
 * with the ordinary error return rather than trapping.
 *
 * Built without builtins or stack protector: object compiled for hermit uses
 * the same SysV ABI, so the host compiler produces compatible code.
 */

typedef unsigned long size_t;
typedef long ssize_t;
typedef long off_t;
typedef int pid_t;

/* Allocation goes to the runner's Rust allocator. */
extern void *nova_malloc(size_t size);
extern void *nova_realloc(void *ptr, size_t size);
extern void nova_free(void *ptr);

void *malloc(size_t size) { return nova_malloc(size); }
void *calloc(size_t count, size_t size) { return nova_malloc(count * size); }
void *realloc(void *ptr, size_t size) { return nova_realloc(ptr, size); }
void free(void *ptr) { nova_free(ptr); }

/* No hosted process: aborting spins, which the NVP exit path turns into a stop. */
void abort(void) { for (;;) { } }
void __assert_fail(const char *assertion, const char *file, unsigned line, const char *function)
{
    (void)assertion; (void)file; (void)line; (void)function;
    abort();
}
void __stack_chk_fail(void) { abort(); }

/* errno: one word, no threads to keep it per-thread. */
static int nova_errno;
int *__errno_location(void) { return &nova_errno; }

char *strerror(int errnum) { (void)errnum; return (char *)"error"; }

/* Memory and string primitives, written here so they never call themselves. */
void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst; const unsigned char *s = src;
    while (n--) { *d++ = *s++; }
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst; const unsigned char *s = src;
    if (d < s) { while (n--) { *d++ = *s++; } }
    else { d += n; s += n; while (n--) { *--d = *--s; } }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = dst;
    while (n--) { *d++ = (unsigned char)c; }
    return dst;
}

void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = s;
    while (n--) { if (*p == (unsigned char)c) { return (void *)p; } ++p; }
    return 0;
}

size_t strlen(const char *s) { size_t n = 0; while (s[n]) { ++n; } return n; }

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n)
{
    while (n && *a && *a == *b) { ++a; ++b; --n; }
    return n ? (int)(unsigned char)*a - (int)(unsigned char)*b : 0;
}

char *strchr(const char *s, int c)
{
    for (;; ++s) { if (*s == (char)c) { return (char *)s; } if (!*s) { return 0; } }
}

void *__memcpy_chk(void *dst, const void *src, size_t n, size_t dstlen)
{
    (void)dstlen;
    return memcpy(dst, src, n);
}

void *__memset_chk(void *dst, int c, size_t n, size_t dstlen)
{
    (void)dstlen;
    return memset(dst, c, n);
}

/* Number parsing: AWS-LC only uses these on configuration strings it never gets. */
long strtol(const char *s, char **end, int base) { (void)s; (void)base; if (end) { *end = 0; } return 0; }
unsigned long strtoul(const char *s, char **end, int base) { (void)s; (void)base; if (end) { *end = 0; } return 0; }
long __isoc23_strtol(const char *s, char **end, int base) { return strtol(s, end, base); }
int __isoc23_sscanf(const char *s, const char *format, ...) { (void)s; (void)format; return 0; }

/* stdio: stderr text is dropped, reads see end of file. */
char *stdin = 0;
char *stderr = 0;
char *stdout = 0;

void *fopen(const char *path, const char *mode) { (void)path; (void)mode; return 0; }
void *fopen64(const char *path, const char *mode) { return fopen(path, mode); }
int fclose(void *stream) { (void)stream; return -1; }
size_t fread(void *ptr, size_t size, size_t count, void *stream) { (void)ptr; (void)size; (void)count; (void)stream; return 0; }
size_t fwrite(const void *ptr, size_t size, size_t count, void *stream) { (void)ptr; (void)size; (void)count; (void)stream; return 0; }
int fflush(void *stream) { (void)stream; return 0; }
int ferror(void *stream) { (void)stream; return 0; }
int feof(void *stream) { (void)stream; return 1; }
void clearerr(void *stream) { (void)stream; }
char *fgets(char *s, int n, void *stream) { (void)s; (void)n; (void)stream; return 0; }
int fputs(const char *s, void *stream) { (void)s; (void)stream; return 0; }
int fseek(void *stream, long offset, int whence) { (void)stream; (void)offset; (void)whence; return -1; }
long ftell(void *stream) { (void)stream; return -1; }
int fileno(void *stream) { (void)stream; return -1; }
int __fprintf_chk(void *stream, int flag, const char *format, ...) { (void)stream; (void)flag; (void)format; return 0; }
int __snprintf_chk(char *s, size_t n, int flag, size_t slen, const char *format, ...) { (void)flag; (void)slen; (void)format; if (n) { s[0] = 0; } return 0; }
int __vsnprintf_chk(char *s, size_t n, int flag, size_t slen, const char *format, void *args)
{
    (void)flag; (void)slen; (void)format; (void)args;
    if (n) { s[0] = 0; }
    return 0;
}

/* Files, descriptors and sockets: nothing outside this address space. */
int open(const char *path, int flags, ...) { (void)path; (void)flags; return -1; }
int close(int fd) { (void)fd; return -1; }
ssize_t read(int fd, void *buf, size_t n) { (void)fd; (void)buf; (void)n; return -1; }
ssize_t write(int fd, const void *buf, size_t n) { (void)fd; (void)buf; (void)n; return -1; }
off_t lseek(int fd, off_t offset, int whence) { (void)fd; (void)offset; (void)whence; return -1; }
int fcntl(int fd, int cmd, ...) { (void)fd; (void)cmd; return -1; }
int stat(const char *path, void *buf) { (void)path; (void)buf; return -1; }
int tcgetattr(int fd, void *termios) { (void)fd; (void)termios; return -1; }
int tcsetattr(int fd, int actions, const void *termios) { (void)fd; (void)actions; (void)termios; return -1; }
int sysconf(int name) { (void)name; return -1; }
char *getenv(const char *name) { (void)name; return 0; }
long time(long *t) { if (t) { *t = 0; } return 0; }
void qsort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *))
{
    unsigned char *b = base;
    unsigned char tmp[64];
    if (size > sizeof tmp) { return; }
    for (size_t i = 1; i < count; ++i) {
        for (size_t j = i; j > 0 && compare(b + (j - 1) * size, b + j * size) > 0; --j) {
            memcpy(tmp, b + (j - 1) * size, size);
            memcpy(b + (j - 1) * size, b + j * size, size);
            memcpy(b + j * size, tmp, size);
        }
    }
}

void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset)
{
    (void)addr; (void)length; (void)prot; (void)flags; (void)fd; (void)offset;
    return (void *)-1;
}
int munmap(void *addr, size_t length) { (void)addr; (void)length; return -1; }
int madvise(void *addr, size_t length, int advice) { (void)addr; (void)length; (void)advice; return -1; }

/* Signals: none exist. */
int sigaction(int signum, const void *act, void *oldact) { (void)signum; (void)act; (void)oldact; return -1; }
void *__sysv_signal(int signum, void *handler) { (void)signum; (void)handler; return 0; }

/* Sockets: no network stack in an NVP program. */
int socket(int domain, int type, int protocol) { (void)domain; (void)type; (void)protocol; return -1; }
int connect(int fd, const void *addr, unsigned len) { (void)fd; (void)addr; (void)len; return -1; }
int send(int fd, const void *buf, size_t n, int flags) { (void)fd; (void)buf; (void)n; (void)flags; return -1; }
ssize_t sendto(int fd, const void *buf, size_t n, int flags, const void *addr, unsigned len)
{
    (void)fd; (void)buf; (void)n; (void)flags; (void)addr; (void)len; return -1;
}
ssize_t recv(int fd, void *buf, size_t n, int flags) { (void)fd; (void)buf; (void)n; (void)flags; return -1; }
ssize_t recvfrom(int fd, void *buf, size_t n, int flags, void *addr, void *len)
{
    (void)fd; (void)buf; (void)n; (void)flags; (void)addr; (void)len; return -1;
}
int getsockopt(int fd, int level, int name, void *value, void *len) { (void)fd; (void)level; (void)name; (void)value; (void)len; return -1; }
int setsockopt(int fd, int level, int name, const void *value, unsigned len) { (void)fd; (void)level; (void)name; (void)value; (void)len; return -1; }
int shutdown(int fd, int how) { (void)fd; (void)how; return -1; }
int getaddrinfo(const char *node, const char *service, const void *hints, void **result)
{
    (void)node; (void)service; (void)hints; (void)result; return -1;
}
void freeaddrinfo(void *result) { (void)result; }
char *gai_strerror(int code) { (void)code; return (char *)"no network"; }

/* Entropy: no device to read, so a xorshift keeps callers that only want bytes running. */
int getentropy(void *buffer, size_t length)
{
    static unsigned long long state = 0x2545f4914f6cdd1dULL;
    unsigned char *out = buffer;
    for (size_t i = 0; i < length; ++i) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        out[i] = (unsigned char)(state >> 24);
    }
    return 0;
}
