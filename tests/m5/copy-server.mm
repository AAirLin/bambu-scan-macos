#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include "../../include/bambuscan_unix_ipc.h"
#include <cassert>
// Real engine context. A batch that clears with 0x77 first waits 250 ms on the GPU.
int main(int argc,char**argv){@autoreleasepool {
    assert(argc==3);alarm(170);setenv("BAMBUSCAN_GPU_KEEPWARM","0",1);
    auto c=bs_metal_context_create();assert(c);
    int l=socket(AF_UNIX,SOCK_STREAM,0);sockaddr_un addr={};addr.sun_family=AF_UNIX;
    strlcpy(addr.sun_path,argv[1],sizeof(addr.sun_path));assert(!bind(l,(sockaddr*)&addr,sizeof(addr)));assert(!listen(l,1));
    int s=accept(l,NULL,NULL);assert(s>=0);uint64_t freed=0;double worst=0;
    for(;;){@autoreleasepool {
        BsMsgHeader h={},out={};if(bs_ipc_read_exact(s,&h,sizeof(h))) break;
        std::vector<uint8_t> b(h.payload_size+1);uint8_t *payload=nullptr;assert(!h.payload_size||!bs_ipc_read_exact(s,b.data(),h.payload_size));
        if(h.cmd==BS_CMD_LAUNCH_BATCH && h.payload_size==40){
            BsBatchMemsetOp op;memcpy(&op,b.data()+16,sizeof op);
            if(op.kind==BS_BATCH_OP_MEMSET && op.value==0x77){
                auto gate=[c->device newSharedEvent];auto cb=[c->streams[0].queue commandBuffer];
                [cb encodeWaitForEvent:gate value:1];[cb commit];c->streams[0].last_cmd_buf=cb;
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW,250*NSEC_PER_MSEC),dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{gate.signaledValue=1;});
                close(open(argv[2],O_CREAT|O_WRONLY,0600));
            }
        }
        int fd=-1;double t=bs_now_ms();assert(!bs_metal_handle_request_for_client(c,1,&h,b.data(),h.payload_size,&out,&payload,&fd));
        if(h.cmd==BS_CMD_SHM_FREE){freed++;worst=std::max(worst,bs_now_ms()-t);}
        assert(!bs_metal_send_response(s,&out,payload,fd));free(payload);if(fd>=0)close(fd);
    }}
    assert(freed && worst<120); // never waits for the blocked queue
    bs_metal_client_disconnect(c,1);assert(c->slabs.empty());bs_metal_context_destroy(c);
    close(s);close(l);unlink(argv[1]);unlink(argv[2]);
    printf("PASS slab release: %llu frees, slowest request %.2f ms\n",(unsigned long long)freed,worst);
}}
