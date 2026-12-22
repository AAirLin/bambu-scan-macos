/* Built twice: as dragon.dll / other.dll (exports ask) and as the test program that loads them. */
#include <windows.h>
#include <stdio.h>
__declspec(dllimport) int cudaMemGetInfo(size_t *f, size_t *t);
#ifdef BUILD_DLL
__declspec(dllexport) int ask(size_t *f, size_t *t) { volatile int e = cudaMemGetInfo(f, t); return e; } /* no tail call: the SDK uses a plain call */
#else
typedef int (*ask_t)(size_t *, size_t *);
int main(int argc, char **argv) {
    size_t f[3] = {0}, t[3] = {0};
    unsigned long long max = argc > 1 ? strtoull(argv[1], NULL, 10) : 4096;
    ask_t other = (ask_t)(void *)GetProcAddress(LoadLibraryA("other.dll"), "ask");
    ask_t dragon = (ask_t)(void *)GetProcAddress(LoadLibraryA("dragon.dll"), "ask");
    if (!other || !dragon || cudaMemGetInfo(f, t) || other(f + 1, t + 1) || dragon(f + 2, t + 2)) return 2;
    printf("free MiB: program=%zu other.dll=%zu dragon.dll=%zu, total=%zu\n", f[0] >> 20, f[1] >> 20, f[2] >> 20, t[2] >> 20);
    if (t[0] != t[2] || f[0] != f[1]) return 3;
    if (max ? f[2] > max << 20 || f[2] < 2048ull << 20 || f[2] >= f[0] : f[2] != f[0]) return 4;
    printf("PASS meminfo: only dragon.dll is bounded (limit %llu)\n", max);
    return 0;
}
#endif
