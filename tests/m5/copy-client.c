#include "cudart_unixlib.h"
#include <assert.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static int (**ops)(void*);
static double ms(void){return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW)/1e6;}
static uint64_t gpu_alloc(size_t n){CudartAllocArgs a={.size_bytes=n};assert(!ops[CUDART_UNIX_ALLOC](&a)&&!a.cuda_err&&a.ptr);return a.ptr;}
static void gpu_free(uint64_t p){CudartFreeArgs a={.ptr=p};assert(!ops[CUDART_UNIX_FREE](&a)&&!a.cuda_err);}
static void copy(void *d,const void *s,size_t n,int async,uint64_t st){
    CudartMemcpyArgs a={.dst=(uintptr_t)d,.src=(uintptr_t)s,.count_bytes=n,.is_async=async,.stream_handle=st};assert(!ops[CUDART_UNIX_MEMCPY](&a)&&!a.cuda_err);}
static void set(uint64_t p,int v,size_t n,int async,uint64_t st){
    CudartMemsetArgs a={.dst=p,.value=v,.count_bytes=n,.is_async=async,.stream_handle=st};assert(!ops[CUDART_UNIX_MEMSET](&a)&&!a.cuda_err);}
static uint64_t stream(void){CudartStreamArgs a={0};assert(!ops[CUDART_UNIX_STREAM_CREATE](&a)&&!a.cuda_err&&a.stream_handle);return a.stream_handle;}
static void check(const uint8_t *p,int v,size_t n){for(size_t i=0;i<n;i++)if(p[i]!=(uint8_t)v){fprintf(stderr,"mismatch at %zu: %d want %d\n",i,p[i],v);abort();}}
enum {BIG=24<<20};
static uint64_t big;static uint8_t *host;static double blocked;
static void *reader(void *x){(void)x;double t=ms();copy(host,(void*)(uintptr_t)big,BIG,0,0);blocked=ms()-t;check(host,0x77,BIG);return NULL;}
static atomic_uint done;
static void *stress(void *x){
    unsigned id=(unsigned)(uintptr_t)x,seed=id*7919+1;uint64_t st=stream();
    uint8_t *h=malloc(6<<20),*g=malloc(6<<20);
    for(int i=0;i<150;i++){
        size_t n=(rand_r(&seed)%3)?(size_t)(1+rand_r(&seed)%60000):(size_t)(1+rand_r(&seed)%(5<<20));int v=1+rand_r(&seed)%100,w=101+rand_r(&seed)%100;
        uint64_t a=gpu_alloc(n+32),b=gpu_alloc(n+32);
        set(a,v,n+32,0,st);copy(h,(void*)(uintptr_t)a,n,0,0);check(h,v,n);           // GPU clear -> host
        memset(g,w,n);copy((void*)(uintptr_t)(a+16),g,n,1,st);                      // host -> device
        copy((void*)(uintptr_t)b,(void*)(uintptr_t)a,n+32,1,st);                    // batched GPU copy
        copy(h,(void*)(uintptr_t)b,n+32,1,st);check(h,v,16);check(h+16,w,n);check(h+16+n,v,16);
        if(n>4096){size_t rows=n/512;CudartMemcpy2DArgs c={.dst=(uintptr_t)h,.dpitch=600,.src=b+16,.spitch=512,.width_bytes=512,.height=rows>8000?8000:rows,.is_async=0};
            memset(h,0,6<<20);assert(!ops[CUDART_UNIX_MEMCPY_2D](&c)&&!c.cuda_err);for(size_t r=0;r<c.height;r++){check(h+r*600,w,512);check(h+r*600+512,0,88);}}
        gpu_free(i&1?a:b);gpu_free(i&1?b:a);atomic_fetch_add(&done,1);
    }
    free(h);free(g);return NULL;
}
static _Atomic int copying;
static void *late(void *x){uint8_t *h=x;copying=1;copy(h,(void*)(uintptr_t)big,BIG,0,0);return NULL;}
int main(int argc,char**argv){
    assert(argc==4);alarm(160);void *lib=dlopen(argv[1],RTLD_NOW);assert(lib);ops=dlsym(lib,"__wine_unix_call_funcs");assert(ops);
    const int fresh=!strcmp(argv[3],"new");host=malloc(BIG);big=gpu_alloc(BIG);uint64_t other=gpu_alloc(4096),st=stream();uint8_t small[4096];
    set(other,9,4096,0,0);
    set(big,0x77,BIG,1,0);                                  // batched behind a 250 ms GPU stall
    pthread_t t;pthread_create(&t,0,reader,NULL);while(access(argv[2],F_OK))usleep(100);
    double s=ms();copy(small,(void*)(uintptr_t)other,4096,1,st);double idle=ms()-s;check(small,9,4096);
    s=ms();uint64_t extra=gpu_alloc(8<<20);double alloc=ms()-s;
    pthread_join(t,NULL);
    printf("copy %s: caller=%.1f ms, unrelated stream=%.2f ms, unrelated alloc=%.2f ms\n",argv[3],blocked,idle,alloc);
    assert(blocked>175);if(fresh)assert(idle<120 && alloc<120);
    gpu_free(extra);
    if(fresh){
        pthread_t w[8];for(uintptr_t i=0;i<8;i++)pthread_create(w+i,0,stress,(void*)(i+1));for(int i=0;i<8;i++)pthread_join(w[i],NULL);
        // Freeing under a running copy is an application bug, but must not fault.
        for(int i=0;i<12;i++){if(i){big=gpu_alloc(BIG);}set(big,3,BIG,0,0);copying=0;pthread_create(&t,0,late,host);while(!copying)usleep(1);usleep(40*i);gpu_free(big);pthread_join(t,NULL);}
        printf("PASS copy: %u concurrent rounds on 8 streams, 2D + guards, 12 frees under copy\n",done);
    }
}
