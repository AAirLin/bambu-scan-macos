#include "cudart_unixlib.h"
#include <assert.h>
#include <dlfcn.h>
#include <time.h>
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>
#include <stdlib.h>
static int (**ops)(void*);
static double start,done[4];
static double ms(void){return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW)/1e6;}
static void *sync_one(void*arg){int i=(int)(long)arg; CudartStreamArgs a={.stream_handle=i==1?3:2};
    if(i==3){ CudartEventArgs ev={.event_handle=7};assert(!ops[CUDART_UNIX_EVENT_SYNC](&ev));assert(!ev.cuda_err);done[i]=ms()-start;return NULL;}
    assert(!ops[i?CUDART_UNIX_STREAM_SYNC:CUDART_UNIX_DEVICE_SYNC](&a)); assert(!a.cuda_err);done[i]=ms()-start;return NULL;}
int main(int argc,char**argv){
    alarm(argc>4?120:6);void*lib=dlopen(argv[1],RTLD_NOW);assert(lib);ops=dlsym(lib,"__wine_unix_call_funcs");assert(ops);
    if(argc>4){
        int n=atoi(argv[4]),failed=0;double t=ms();
        for(int i=0;i<n;++i){
            CudartStreamArgs a={0};assert(!ops[CUDART_UNIX_DEVICE_SYNC](&a));failed+=a.cuda_err!=0;
        }
        printf("%s stress=%d failed=%d average=%.2fus\n",argv[3],n,failed,(ms()-t)*1000/n);
        return failed!=0;
    }
    pthread_t t,u,v;start=ms();pthread_create(&t,0,sync_one,NULL);while(access(argv[2],F_OK))usleep(100);
    pthread_create(&u,0,sync_one,(void*)2);pthread_create(&v,0,sync_one,(void*)3);double before=ms();sync_one((void*)1);pthread_join(t,NULL);pthread_join(u,NULL);pthread_join(v,NULL);
    printf("%s idle_wait=%.3fms busy=%.2fms dependent=%.2fms event=%.2fms\n",argv[3],done[1]-before+start,done[0],done[2],done[3]);
    assert(done[0]>135 && done[2]>135 && done[3]>135); if(argv[3][0]=='L')assert(done[1]<100);sync_one(NULL);return 0;}
