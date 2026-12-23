/* Large scans hold hundreds of separate allocations. Usage: slabs bridge.so count */
#include "cudart_unixlib.h"
#include <assert.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
int main(int c,char**v){
    assert(c==3);void *lib=dlopen(v[1],RTLD_NOW);assert(lib);int (**ops)(void*)=dlsym(lib,"__wine_unix_call_funcs");assert(ops);
    const int n=atoi(v[2]);uint64_t *p=calloc(n,sizeof *p);
    for(int round=0;round<3;round++){
        for(int i=0;i<n;i++){CudartAllocArgs a={.size_bytes=(2<<20)+4096+(size_t)(i%7)*65536};ops[CUDART_UNIX_ALLOC](&a);
            if(a.cuda_err||!a.ptr){printf("FAIL allocation %d of %d: cuda error %d\n",i+1,n,a.cuda_err);return 1;}
            p[i]=a.ptr;*(volatile int*)(uintptr_t)a.ptr=i;}
        CudartMemsetArgs m={.dst=p[n-1]+64,.value=7,.count_bytes=64};assert(!ops[CUDART_UNIX_MEMSET](&m)&&!m.cuda_err);
        assert(((uint8_t*)(uintptr_t)p[n-1])[64]==7);
        for(int i=0;i<n;i++){assert(*(volatile int*)(uintptr_t)p[i]==i);CudartFreeArgs f={.ptr=p[i]};assert(!ops[CUDART_UNIX_FREE](&f)&&!f.cuda_err);}
    }
    printf("%d live allocations, 3 rounds, GPU clear and contents verified\n",n);return 0;
}
