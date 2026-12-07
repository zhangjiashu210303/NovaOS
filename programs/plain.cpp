#define WIN32_LEAN_AND_MEAN
#include <stdio.h>

// Exercises native loader TLS (__declspec(thread) -> gs:[0x58] + _tls_index).
__declspec(thread) int g_tlsValue = 41;

int main()
{
    g_tlsValue++;
    printf("PLAINMT: hello from a /MT console program\n");
    printf("PLAINMT: thread-local value = %d\n", g_tlsValue);
    fflush(stdout);
    return g_tlsValue == 42 ? 0 : 1;
}
