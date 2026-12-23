/* Short-lived windows and GL contexts, as the application makes one per second. Then stay alive to be counted.
 * usage: context mode rounds.  mode bits: 1 clear, 2 swap, 4 destroy the window while current, 8 show it,
 * 16 share with another context, 32 go on drawing elsewhere, 64 destroy the window before the context.
 * Mode 0 only asks for the version: nothing is drawn, which used to leak the window's swapchain. */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef HGLRC (WINAPI *cca_t)(HDC,HGLRC,const int*);
static cca_t cca; static PIXELFORMATDESCRIPTOR p={sizeof p,1,PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER,PFD_TYPE_RGBA,32};
static HWND win(int show){HWND w=CreateWindowA("bs","x",WS_OVERLAPPED|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,0,0,100,100,0,0,0,0);if(show)ShowWindow(w,SW_SHOWNA);HDC d=GetDC(w);SetPixelFormat(d,ChoosePixelFormat(d,&p),&p);ReleaseDC(w,d);return w;}
static void pump(void){MSG m;while(PeekMessageA(&m,0,0,0,PM_REMOVE))DispatchMessageA(&m);}
static int mode,n;static HGLRC share;
static HGLRC mk(HDC d){int a[]={0x2091,4,0x2092,6,0x9126,2,0};return cca?cca(d,(mode&16)?share:0,a):wglCreateContext(d);}
static DWORD WINAPI work(void*x){HWND keep=win(0);HDC kd=GetDC(keep);HGLRC kc=mk(kd);wglMakeCurrent(kd,kc);glClear(0x4000);glFinish();
 for(int i=0;i<n;i++){HWND w=win(mode&8);HDC d=GetDC(w);HGLRC c=mk(d);wglMakeCurrent(d,c);glGetString(GL_VERSION);
  if(mode&1){glClearColor(1,0,0,1);glClear(0x4000);glFlush();}
  if(mode&2)SwapBuffers(d);
  if(mode&4){DestroyWindow(w);wglMakeCurrent(kd,(mode&32)?c:kc);if(mode&32){glClear(0x4000);glFinish();wglMakeCurrent(kd,kc);}wglDeleteContext(c);}
  else{wglMakeCurrent(kd,kc);if(mode&64){DestroyWindow(w);wglDeleteContext(c);}else{wglDeleteContext(c);ReleaseDC(w,d);DestroyWindow(w);}}
  pump();}
 glClear(0x4000);glFinish();return 0;}
int main(int c,char**v){mode=atoi(v[1]);n=atoi(v[2]);WNDCLASSA k={CS_OWNDC,DefWindowProcA,0,0,GetModuleHandleA(0),0,0,0,0,"bs"};RegisterClassA(&k);
 HWND w=win(0);HDC d=GetDC(w);HGLRC g=wglCreateContext(d);wglMakeCurrent(d,g);cca=(cca_t)(void*)wglGetProcAddress("wglCreateContextAttribsARB");wglMakeCurrent(0,0);share=mk(d);
 HANDLE t=CreateThread(0,0,work,0,0,0);while(MsgWaitForMultipleObjects(1,&t,0,INFINITE,QS_ALLINPUT)!=WAIT_OBJECT_0)pump();
 printf("READY\n");fflush(stdout);for(int i=0;i<1000;i++){pump();Sleep(10);}return 0;}
