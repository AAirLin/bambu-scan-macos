#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include "../../include/bambuscan_unix_ipc.h"
#include <cassert>
int main(int argc,char**argv){@autoreleasepool {
    const int stress=argc>3 ? atoi(argv[3]) : 0;
    alarm(stress?120:8); BsMetalContext c{}; pthread_mutex_init(&c.lock,NULL);
    c.next_shared_event_val=1;c.next_cmd_buf_tag=1;c.device=MTLCreateSystemDefaultDevice(); auto q=[c.device newCommandQueue];
    c.streams[0].queue=q; c.streams[1].queue=[c.device newCommandQueue];c.streams[3].queue=[c.device newCommandQueue];
    int l=socket(AF_UNIX,SOCK_STREAM,0); struct sockaddr_un un={};un.sun_family=AF_UNIX;
    strlcpy(un.sun_path,argv[1],sizeof(un.sun_path)); assert(!bind(l,(sockaddr*)&un,sizeof(un)));assert(!listen(l,2));
    int s=accept(l,NULL,NULL);assert(s>=0);int i=0;
    int pending=0;
    id<MTLBuffer> scratch=stress ? [c.device newBufferWithLength:4096 options:MTLResourceStorageModePrivate] : nil;
    while(true){@autoreleasepool {
        BsMsgHeader h={},out={}; if(bs_ipc_read_exact(s,&h,sizeof(h)))break;
        uint8_t b[64],*payload=nullptr; assert(h.payload_size<=64); assert(!bs_ipc_read_exact(s,b,h.payload_size));
        if(stress) {
            ++i; assert(h.cmd==BS_CMD_FENCE_DEVICE);
            auto cb=[q commandBuffer]; auto e=[cb blitCommandEncoder];
            [e fillBuffer:scratch range:NSMakeRange(0,4096) value:128];
            [e endEncoding];[cb commit];c.streams[0].last_cmd_buf=cb;
        } else if(!i++) {
            id<MTLSharedEvent> gate=[c.device newSharedEvent]; auto cb=[q commandBuffer];
            [cb encodeWaitForEvent:gate value:1]; [cb commit];c.streams[0].last_cmd_buf=cb;
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW,150*NSEC_PER_MSEC),dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{gate.signaledValue=1;});
            for(unsigned j=0;j<2;j++) {
                c.events[7+j]=BsEvent{}; BsEventRecordReq rec={7+j,j}; BsMsgHeader eh={},er={}; eh.cmd=BS_CMD_EVENT_RECORD;
                int tmp=-1; assert(!bs_metal_handle_request(&c,&eh,(uint8_t*)&rec,sizeof(rec),&er,&payload,&tmp)); assert(er.status==BS_OK);
            }
            assert(c.events[7].timeline && c.events[7].timeline!=c.events[8].timeline);
            c.streams[2].queue=[c.device newCommandQueue];
            BsStreamWaitEventReq wait={2,7,0,0}; BsMsgHeader wh={},wr={}; wh.cmd=BS_CMD_STREAM_WAIT_EVENT;
            int tmp=-1; assert(!bs_metal_handle_request(&c,&wh,(uint8_t*)&wait,sizeof(wait),&wr,&payload,&tmp)); assert(wr.status==BS_OK);
            close(open(argv[2],O_CREAT|O_WRONLY,0600));
        }
        int fd=-1; assert(!bs_metal_handle_request(&c,&h,b,h.payload_size,&out,&payload,&fd));
        assert(!bs_metal_send_response(s,&out,payload,fd));free(payload);if(fd>=0) {++pending;close(fd);}
    }}
    if(stress) {
        printf("fences=%d async=%d\n",i,pending); assert(i==stress && pending>0);
    } else assert(i==5);
    close(s);close(l);unlink(argv[1]);unlink(argv[2]);pthread_mutex_destroy(&c.lock);
}}
