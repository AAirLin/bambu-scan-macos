#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include "../../include/bambuscan_unix_ipc.h"
#include <cassert>
// Replay the observed 40-byte synchronous clear, queued behind a delayed draw.
int main(int argc,char**argv){@autoreleasepool {
    assert(argc==3);alarm(20); BsMetalContext c{};pthread_mutex_init(&c.lock,NULL);
    c.next_slab_id=1;c.next_cmd_buf_tag=1;c.device=MTLCreateSystemDefaultDevice();
    c.streams[0].queue=[c.device newCommandQueue];c.streams[3].queue=[c.device newCommandQueue];
    int l=socket(AF_UNIX,SOCK_STREAM,0);sockaddr_un addr={};addr.sun_family=AF_UNIX;
    strlcpy(addr.sun_path,argv[1],sizeof(addr.sun_path));assert(!bind(l,(sockaddr*)&addr,sizeof(addr)));assert(!listen(l,1));
    int s=accept(l,NULL,NULL),batches=0;assert(s>=0);
    for(;;){@autoreleasepool {
        BsMsgHeader h={},out={};if(bs_ipc_read_exact(s,&h,sizeof(h))) break;
        uint8_t b[128],*payload=nullptr;assert(h.payload_size<=sizeof(b));assert(!bs_ipc_read_exact(s,b,h.payload_size));
        if(h.cmd==BS_CMD_LAUNCH_BATCH && ++batches==1){
            assert(h.payload_size==40);auto gate=[c.device newSharedEvent];auto cb=[c.streams[0].queue commandBuffer];
            [cb encodeWaitForEvent:gate value:1];[cb commit];c.streams[0].last_cmd_buf=cb;
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW,200*NSEC_PER_MSEC),dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{gate.signaledValue=1;});
            close(open(argv[2],O_CREAT|O_WRONLY,0600));
        }
        int fd=-1;assert(!bs_metal_handle_request(&c,&h,b,h.payload_size,&out,&payload,&fd));
        assert(!bs_metal_send_response(s,&out,payload,fd));free(payload);if(fd>=0)close(fd);
    }}
    assert(batches==101);close(s);close(l);unlink(argv[1]);unlink(argv[2]);pthread_mutex_destroy(&c.lock);
}}
