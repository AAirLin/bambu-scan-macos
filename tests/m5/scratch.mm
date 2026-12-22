// Exercise the same allocator used by BS_CMD_LAUNCH_BATCH, without SDK binaries.
#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include <cassert>
int main(){@autoreleasepool {
    BsMetalContext c{}; c.device=MTLCreateSystemDefaultDevice();assert(c.device);
    auto &s=c.streams[1], &other=c.streams[2];s.queue=[c.device newCommandQueue];other.queue=[c.device newCommandQueue];
    BsKernel k{};k.owner_client_id=12;k.name=bs_ray_name;k.local_bytes=3088;k.param_total_bytes=448;
    auto get=[&](BsStream &st,uint64_t n){return bs_fusion_scratch(&c,st,12,k,n);};
    assert(!bs_fusion_scratch(&c,s,33,k,8192));
    assert(!get(s,UINT64_MAX));assert(!get(s,0));
    k.param_total_bytes=447;assert(!get(s,8096));k.param_total_bytes=448;
    k.name+="x";assert(!get(s,8096));k.name=bs_ray_name;
    setenv("BAMBUSCAN_DISABLE_FUSION_POOL","1",1);assert(!get(s,8096));unsetenv("BAMBUSCAN_DISABLE_FUSION_POOL");
    uint64_t need=165*32*3088ull;
    auto first=get(s,need);assert(first && first.length>=need && first.storageMode==MTLStorageModePrivate);
    auto second=get(other,need);assert(second && first!=second);
    // Repeated GPU writes and readbacks in queue order. Overlap growth with pending work.
    auto captures=[c.device newBufferWithLength:4096*128 options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> last=nil;
    for(unsigned i=0;i<128;++i){@autoreleasepool {
        if(i==32) need=780*32*3088ull;
        auto temp=get(s,need);assert(temp.length>=need && temp!=second && (i<32 ? temp==first:temp!=first));
        auto cb=[s.queue commandBuffer];auto enc=[cb blitCommandEncoder];
        [enc fillBuffer:temp range:NSMakeRange(need-4096,4096) value:i];
        [enc copyFromBuffer:temp sourceOffset:need-4096 toBuffer:captures destinationOffset:i*4096 size:4096];
        [enc endEncoding];[cb commit];last=cb;
    }}
    [last waitUntilCompleted];assert(last.status==MTLCommandBufferStatusCompleted);
    for(unsigned i=0;i<4096*128;++i)assert(((uint8_t*)captures.contents)[i]==i/4096);
    auto grown=s.fusion_local;
    k.name=bs_field_name;k.local_bytes=128;k.param_total_bytes=96;
    assert(get(s,8192)==grown);
    k.owner_client_id=13;assert(bs_fusion_scratch(&c,s,13,k,8192)!=grown && s.fusion_client==13);
    assert(other.fusion_local==second);
    puts("PASS fusion scratch: 128 ordered GPU readbacks, growth, queue/client isolation, ABI + size guards");
}}
