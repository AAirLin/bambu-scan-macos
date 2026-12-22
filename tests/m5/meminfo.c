/* Built twice: as dragon.dll / other.dll (exports ask) and as the test program that loads them. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
__declspec(dllimport) int cudaMemGetInfo(size_t *f, size_t *t);
#ifdef BUILD_DLL
/* Same shape as the SDK: register a fat binary from an initializer, then ask for memory through the import. */
__declspec(dllimport) void **__cudaRegisterFatBinary(void *);
static unsigned long long empty[8];
BOOL WINAPI DllMain(HINSTANCE h, DWORD why, LPVOID r) { (void)h; (void)r; if (why == DLL_PROCESS_ATTACH) { void **volatile x = __cudaRegisterFatBinary(empty); (void)x; } return TRUE; }
__declspec(dllexport) unsigned long long used(void) {
    MEMORYSTATUSEX m = { sizeof(m) };
    return GlobalMemoryStatusEx(&m) ? m.ullTotalPageFile - m.ullAvailPageFile : 0;
}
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
    /* Only Mesh.dll stops counting swap as memory in use. */
    typedef unsigned long long (*used_t)(void);
    used_t mesh_used = (used_t)(void *)GetProcAddress(LoadLibraryA("Mesh.dll"), "used");
    used_t other_used = (used_t)(void *)GetProcAddress(GetModuleHandleA("other.dll"), "used");
    MEMORYSTATUSEX m = { sizeof(m) };
    if (!mesh_used || !other_used || !GlobalMemoryStatusEx(&m)) return 5;
    unsigned long long phys = (m.ullTotalPhys - m.ullAvailPhys) >> 20, commit = (m.ullTotalPageFile - m.ullAvailPageFile) >> 20;
    unsigned long long a = mesh_used() >> 20, b = other_used() >> 20;
    printf("used MiB: physical=%llu with swap=%llu | Mesh.dll=%llu other.dll=%llu\n", phys, commit, a, b);
    int fixed = !getenv("BAMBUSCAN_DISABLE_MESH_MEMORY_FIX");
    unsigned long long want = fixed && phys < commit ? phys : commit;
    if ((a > want ? a - want : want - a) > 512 || (b > commit ? b - commit : commit - b) > 512) return 6;
    printf("PASS meminfo: only dragon.dll is bounded (limit %llu)\n", max);
    return 0;
}
#endif
