/* Race in zink_wait_on_batch(): the writer's batch and then the reader's own flush complete before the driver
 * starts its next batch, which recycles "last_batch_state". More threads than cores widen the window.
 * usage: readback seconds threads [ms to delay the next batch] */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define FBO 0x8D40
#define ATT 0x8CE0
typedef void (WINAPI *gen_t)(int, unsigned *); typedef void (WINAPI *bind_t)(unsigned, unsigned);
typedef void (WINAPI *att_t)(unsigned, unsigned, unsigned, unsigned, int);
static volatile LONG rounds, bad; static DWORD stop_at;
static LONG WINAPI crashed(EXCEPTION_POINTERS *e) {
    printf("CRASH code=%lx at %p after %ld readbacks\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress, rounds);
    fflush(stdout); TerminateProcess(GetCurrentProcess(), 9); return EXCEPTION_EXECUTE_HANDLER;
}
static DWORD WINAPI spin(void *arg) { (void)arg; while ((LONG)(GetTickCount() - stop_at) < 0) for (volatile int k = 0; k < 100000; k++); return 0; }
/* One context renders into a shared texture, another reads it back, like the SDK's scan and view threads. */
struct pair { HDC d[2]; HGLRC c[2]; unsigned tex; volatile LONG up; };
static struct pair pairs[32];
static DWORD WINAPI work(void *arg) {
    unsigned id = (unsigned)(uintptr_t)arg, reader = id & 1; struct pair *q = pairs + id / 2; unsigned char px[16 * 16 * 4];
    if (!wglMakeCurrent(q->d[reader], q->c[reader])) { InterlockedIncrement(&bad); return 1; }
    if (!reader) {
        gen_t gen = (gen_t)(void *)wglGetProcAddress("glGenFramebuffers"); bind_t bind = (bind_t)(void *)wglGetProcAddress("glBindFramebuffer");
        att_t att = (att_t)(void *)wglGetProcAddress("glFramebufferTexture2D"); unsigned f, t;
        glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); gen(1, &f); bind(FBO, f); att(FBO, ATT, GL_TEXTURE_2D, t, 0);
        glClearColor(0, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT); glFinish(); q->tex = t; InterlockedExchange(&q->up, 1);
        for (unsigned i = 0; (LONG)(GetTickCount() - stop_at) < 0; i++) {
            glClearColor((i % 255) / 255.f, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT); SwitchToThread(); glFlush();
        }
        glFinish();
    } else {
        while (!q->up) Sleep(1);
        glBindTexture(GL_TEXTURE_2D, q->tex);
        while ((LONG)(GetTickCount() - stop_at) < 0) {
            memset(px, 0, sizeof px); glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
            for (int k = 0; k < 256; k++) if (px[k * 4 + 1] || px[k * 4 + 2] != 255 || px[k * 4 + 3] != 255) { InterlockedIncrement(&bad); break; }
            InterlockedIncrement(&rounds);
        }
    }
    wglMakeCurrent(NULL, NULL);
    return 0;
}
/* Widen both windows without changing any logic, for the pinned driver build only:
 * 1. after waiting for the other context's submit, before its batch id is read (it may be recycled to 0);
 * 2. after submitting our own batch, before the next one starts (it may be recycled too). */
static int delay_call(unsigned site, unsigned target, unsigned ms) {
    unsigned char *base = (unsigned char *)GetModuleHandleA("libgallium_wgl.dll"); static unsigned char *page; DWORD old;
    if (!base || base[site] != 0xe8 || *(int *)(base + site + 1) != (int)(target - (site + 5))) return 0;
    for (size_t d = 0x2000000; d < 0x60000000 && !page; d += 0x100000) page = VirtualAlloc(base + d, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!page) return 0;
    /* sub rsp,28h; mov rax,target; call rax; mov [rsp+20h],rax; mov ecx,ms; mov rax,Sleep; call rax; mov rax,[rsp+20h]; add rsp,28h; ret */
    unsigned char after[] = { 0x48,0x83,0xec,0x28,0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xd0,0x48,0x89,0x44,0x24,0x20,0xb9,0,0,0,0,0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xd0,0x48,0x8b,0x44,0x24,0x20,0x48,0x83,0xc4,0x28,0xc3 };
    /* push rcx; sub rsp,20h; mov ecx,ms; mov rax,Sleep; call rax; add rsp,20h; pop rcx; mov rax,target; jmp rax */
    unsigned char before[] = { 0x51,0x48,0x83,0xec,0x20,0xb9,0,0,0,0,0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xd0,0x48,0x83,0xc4,0x20,0x59,0x48,0xb8,0,0,0,0,0,0,0,0,0xff,0xe0 };
    void *sleep = (void *)Sleep, *to = base + target; unsigned char *hook = page;
    if (site == 0xcc1768) { memcpy(after + 6, &to, 8); memcpy(after + 22, &ms, 4); memcpy(after + 28, &sleep, 8); memcpy(hook, after, sizeof after); page += 64; }
    else { memcpy(before + 6, &ms, 4); memcpy(before + 12, &sleep, 8); memcpy(before + 29, &to, 8); memcpy(hook, before, sizeof before); page += 64; }
    VirtualProtect(base + site, 5, PAGE_EXECUTE_READWRITE, &old); *(int *)(base + site + 1) = (int)(hook - (base + site + 5));
    VirtualProtect(base + site, 5, old, &old); FlushInstructionCache(GetCurrentProcess(), base + site, 5);
    return 1;
}
int main(int argc, char **argv) {
    int secs = argc > 1 ? atoi(argv[1]) : 20, n = argc > 2 ? atoi(argv[2]) : 24, delay = argc > 3 ? atoi(argv[3]) : 0; HANDLE h[64]; if (n > 64) n = 64;
    SetUnhandledExceptionFilter(crashed); stop_at = GetTickCount() + secs * 1000;
    PIXELFORMATDESCRIPTOR p = { sizeof p, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL, PFD_TYPE_RGBA, 32 };
    n &= ~1;
    for (int i = 0; i < n; i++) {
        HWND w = CreateWindowA("STATIC", "x", WS_POPUP, 0, 0, 16, 16, 0, 0, 0, 0); HDC d = pairs[i / 2].d[i & 1] = GetDC(w);
        SetPixelFormat(d, ChoosePixelFormat(d, &p), &p); pairs[i / 2].c[i & 1] = wglCreateContext(d);
        if ((i & 1) && !wglShareLists(pairs[i / 2].c[0], pairs[i / 2].c[1])) { printf("no sharing\n"); return 2; }
    }
    if (delay && !(delay_call(0xcc1768, 0xcc15a0, delay) && delay_call(0x6eae83, 0xd27140, delay))) { printf("unknown driver build\n"); return 3; }
    stop_at = GetTickCount() + secs * 1000;
    for (int i = 0; i < n; i++) h[i] = CreateThread(NULL, 0, work, (void *)(uintptr_t)i, 0, NULL);
    for (int i = 0; i < 24; i++) CloseHandle(CreateThread(NULL, 0, spin, NULL, 0, NULL)); /* preempt the GL threads */
    WaitForMultipleObjects(n, h, TRUE, INFINITE); printf("%s readback: %ld verified, %ld wrong\n", bad ? "FAIL" : "PASS", rounds, bad); return bad != 0;
}
