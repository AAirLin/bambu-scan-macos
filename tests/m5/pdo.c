#include <windows.h>
#include <stdio.h>
#include <assert.h>
#include "../../wine-dlls/wineusb/pdo_lock.h"
/* Actual Wine 11 ntoskrnl, not a mock. A finite wait prevents a baseline hang. */
static void (WINAPI *init)(void*,ULONG);
static LONG (WINAPI *take)(void*,int,int,BOOLEAN,LARGE_INTEGER*);
static LONG (WINAPI *drop)(void*,BOOLEAN);
static struct {DWORD type;volatile LONG state; volatile ULONG_PTR waiters;ULONG_PTR handle,rest[8];} km;
static LONG entered, rounds,active,collisions;
static DWORD WINAPI other(void *old){
 InterlockedExchange(&entered,1);
 if(old){LARGE_INTEGER t;t.QuadPart=-3000000;LONG rc=take(&km,0,0,FALSE,&t);if(!rc)drop(&km,FALSE);return rc;}
 lock();unlock();return 0;
}
static DWORD WINAPI stress(void *arg){(void)arg;for(int i=0;i<25000;i++){
 lock();if(InterlockedIncrement(&active)!=1)InterlockedIncrement(&collisions);rounds++;InterlockedDecrement(&active);unlock();}return 0;}
int main(void){setbuf(stdout,NULL);HMODULE nt=LoadLibraryW(L"ntoskrnl.exe");assert(nt);
 init=(void*)GetProcAddress(nt,"KeInitializeMutex");take=(void*)GetProcAddress(nt,"KeWaitForSingleObject");drop=(void*)GetProcAddress(nt,"KeReleaseMutex");assert(init&&take&&drop);
 for(int old=1;old>=0;old--){entered=0;
 if(old){init(&km,0);assert(!take(&km,0,0,FALSE,NULL));}else lock();
 HANDLE t=CreateThread(NULL,0,other,(void*)(uintptr_t)old,0,NULL);assert(t);DWORD start=GetTickCount();
 while(!InterlockedCompareExchange(&entered,0,0)||(old&&!km.waiters)){assert(GetTickCount()-start<200);Sleep(1);}Sleep(10);
 if(old){drop(&km,FALSE);printf("KMUTEX after release: state=%ld waiters=%llu\n",km.state,(unsigned long long)km.waiters);}else unlock();
 assert(WaitForSingleObject(t,1500)==WAIT_OBJECT_0);DWORD rc;GetExitCodeThread(t,&rc);CloseHandle(t);
 printf("%s contender status=0x%lx elapsed=%lu ms\n",old?"KMUTEX":"SRW",rc,GetTickCount()-start);if(!old)assert(rc==0);}
 HANDLE th[8];for(int i=0;i<8;i++)th[i]=CreateThread(NULL,0,stress,NULL,0,NULL);
 assert(WaitForMultipleObjects(8,th,TRUE,30000)==WAIT_OBJECT_0);printf("SRW stress: rounds=%ld overlaps=%ld\n",rounds,collisions);assert(rounds==200000 && !collisions);return 0;}
