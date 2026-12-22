#include "cudart_unixlib.h"
#include <assert.h>
#include <dlfcn.h>
#include <time.h>
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>
#include <string.h>
static int (**ops)(void*);static double busy;static unsigned char *p;
static double ms(void){return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW)/1e6;}
static void *set(void *arg){
    unsigned value=(unsigned)(uintptr_t)arg;
    CudartMemsetArgs a={.dst=(uintptr_t)(p+16),.count_bytes=4096,.value=value};
    double start=ms();assert(!ops[CUDART_UNIX_MEMSET](&a));assert(!a.cuda_err);busy=ms()-start;
    for(int i=0;i<4128;i++)assert(p[i]==(i<16||i>=4112?0xcd:value));
    return NULL;
}
int main(int argc,char**argv){
    assert(argc==4);alarm(15);void *lib=dlopen(argv[1],RTLD_NOW);assert(lib);ops=dlsym(lib,"__wine_unix_call_funcs");assert(ops);
    CudartAllocArgs a={.size_bytes=4128};assert(!ops[CUDART_UNIX_ALLOC](&a)&&!a.cuda_err&&a.ptr);
    p=(unsigned char*)(uintptr_t)a.ptr;memset(p,0xcd,4128);
    pthread_t t;pthread_create(&t,0,set,(void*)115);while(access(argv[2],F_OK))usleep(100);
    CudartStreamArgs idle={.stream_handle=3};double start=ms();assert(!ops[CUDART_UNIX_STREAM_SYNC](&idle));assert(!idle.cuda_err);
    double wait=ms()-start;pthread_join(t,NULL);double first=busy;assert(first>175);
    if(!strcmp(argv[3],"new"))assert(wait<120);
    for(int i=0;i<100;i++)set((void*)(uintptr_t)i);
    CudartFreeArgs f={.ptr=a.ptr};assert(!ops[CUDART_UNIX_FREE](&f)&&!f.cuda_err);
    printf("PASS memset %s caller=%.2fms idle=%.3fms checked=101 (payload + guards)\n",argv[3],first,wait);
}
