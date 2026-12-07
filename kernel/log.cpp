#include "log.h"
#include "format.h"

static char g_log[32768];
static usize g_logLen = 0;

void LogInit()
{
    g_logLen = 0;
    g_log[0] = 0;
}

void LogAdd(const char* line)
{
    if (!line) return;
    while (*line) {
        if (g_logLen + 1 >= sizeof(g_log)) {
            // Drop the oldest line to make room for the new one.
            usize drop = 0;
            while (drop < g_logLen && g_log[drop] != '\n') ++drop;
            if (drop < g_logLen) ++drop;
            for (usize i = drop; i < g_logLen; ++i)
                g_log[i - drop] = g_log[i];
            g_logLen -= drop;
        }
        g_log[g_logLen++] = *line++;
        g_log[g_logLen] = 0;
    }
    if (g_logLen && g_log[g_logLen - 1] != '\n') {
        if (g_logLen + 1 >= sizeof(g_log)) return;
        g_log[g_logLen++] = '\n';
        g_log[g_logLen] = 0;
    }
}

void LogFmt(const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    format_va(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    LogAdd(buf);
}

const char* LogText() { return g_log; }
usize LogLen() { return g_logLen; }
