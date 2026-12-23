// The SDK numbers points by hash bucket, so neighbouring GPU threads of the
// radius search walk unrelated parts of the tree. Hand the thread slots out
// along a Morton curve instead. Each point still computes and writes exactly
// what it did before; only WHEN it runs changes. The kernel writes nothing that
// another thread reads. Do not use this for the KD filter: it deletes points
// that its neighbours read, and running neighbours together deletes ~8% fewer.
// The order is a permutation for any input, including NaN and moving points.
static const char *bs_order_src=R"metal(
#include <metal_stdlib>
using namespace metal;
inline uint up(float v) { uint b=as_type<uint>(v); return b&0x80000000u ? ~b : b|0x80000000u; }
inline float down(uint b) { return as_type<float>(b&0x80000000u ? b&0x7FFFFFFFu : ~b); }
kernel void order_box(device const packed_float4 *p [[buffer(0)]], device atomic_uint *box [[buffer(1)]],
    uint i [[thread_position_in_grid]]) {
    float3 v=float3(p[i].xyz); bool ok=all((as_type<uint3>(v)&0x7F800000u)!=0x7F800000u);
    float3 lo=simd_min(select(float3(FLT_MAX),v,ok)), hi=simd_max(select(float3(-FLT_MAX),v,ok));
    if(simd_is_first()) for(uint d=0;d<3;++d) {
        atomic_fetch_min_explicit(box+d,up(lo[d]),memory_order_relaxed);
        atomic_fetch_max_explicit(box+3+d,up(hi[d]),memory_order_relaxed);
    }
}
inline uint spread(uint x) {
    x=(x|(x<<16))&0x030000FFu; x=(x|(x<<8))&0x0300F00Fu; x=(x|(x<<4))&0x030C30C3u; return (x|(x<<2))&0x09249249u;
}
kernel void order_keys(device const packed_float4 *p [[buffer(0)]], device const uint *box [[buffer(1)]],
    device uint2 *key [[buffer(2)]], uint i [[thread_position_in_grid]]) {
    float3 lo(down(box[0]),down(box[1]),down(box[2])), hi(down(box[3]),down(box[4]),down(box[5]));
    float size=max(max(hi.x-lo.x,hi.y-lo.y),max(hi.z-lo.z,1e-20f));
    uint3 c=uint3(clamp((float3(p[i].xyz)-lo)/size*1024.0f,0.0f,1023.0f));
    key[i]=uint2(i,spread(c.x)|(spread(c.y)<<1)|(spread(c.z)<<2));
}
)metal";
static constexpr const char *bs_order_name="_Z5do_rsiP6ResultP6float4S2_Pi13SpatialKDTreeiibb";
static bool bs_order_rewrite(std::string &src, const std::string &name) {
    const auto split=src.find("kernel void "+name+"(");
    if (name!=bs_order_name || split==std::string::npos) return false;
    // The slot must be visible to the program through _ptx_tid / _ptx_ctaid only.
    for (auto token:{"barrier","simd_","_ptx_ctx.lid","_ptx_ctx.laneid","_ptx_ctx.warpid","_ptx_ctx.nctaid"})
        if (src.find(token,split)!=std::string::npos) return false;
    std::string out=src;
    auto once=[&](const std::string &from, const std::string &to) {
        const auto at=out.find(from,split);
        if (at==std::string::npos || out.find(from,at+1)!=std::string::npos) return false;
        out.replace(at,from.size(),to);
        return true;
    };
    if (!once("\tdevice uchar* _ptx_lmem_pool [[buffer(5)]],\n",
              "\tdevice uchar* _ptx_lmem_pool [[buffer(5)]],\n\tdevice const uint2* bs_order [[buffer(9)]],\n\tconstant uint& bs_count [[buffer(10)]],\n") ||
        !once("uint3 _ptx_tid [[thread_position_in_threadgroup]]","uint3 bs_tid [[thread_position_in_threadgroup]]") ||
        !once("uint3 _ptx_ctaid [[threadgroup_position_in_grid]]","uint3 bs_ctaid [[threadgroup_position_in_grid]]") ||
        !once("    ulong _ptx_gtid = ",R"MSL(    uint3 _ptx_tid = bs_tid, _ptx_ctaid = bs_ctaid;
    if (uint bs_i = bs_ctaid.x * _ptx_ntid.x + bs_tid.x; bs_i < bs_count) {
        bs_i = bs_order[bs_i].x;
        _ptx_ctaid.x = bs_i / _ptx_ntid.x;
        _ptx_tid.x = bs_i % _ptx_ntid.x;
    }
    ulong _ptx_gtid = )MSL")) return false;
    src.swap(out);
    return true;
}
static bool bs_order_ready(BsMetalContext *ctx) {
    if (ctx->order_tried) return ctx->order_pso[1]!=nil;
    ctx->order_tried=true;
    if (!bs_radix_ready(ctx)) return false;
    NSError *err=nil;
    MTLCompileOptions *opts=[MTLCompileOptions new]; opts.languageVersion=MTLLanguageVersion3_2;
    auto lib=[ctx->device newLibraryWithSource:[NSString stringWithUTF8String:bs_order_src] options:opts error:&err];
    int i=0;
    for (NSString *s in @[@"order_box",@"order_keys"]) {
        auto f=[lib newFunctionWithName:s];
        auto p=f?[ctx->device newComputePipelineStateWithFunction:f error:&err]:nil;
        if (!p) { NSLog(@"[M5Lab] spatial order unavailable: %@ %@",s,err); return false; }
        ctx->order_pso[i++]=p;
    }
    return true;
}
// nil keeps the original numbering. Buffers belong to this command buffer.
static id<MTLBuffer> bs_encode_order(BsMetalContext *ctx, id<MTLCommandBuffer> cb, const BsBatchLaunchOp *op,
                                     const uint8_t *bytes, uint32_t &count) {
    int32_t start,n; uint64_t va;
    memcpy(&start,bytes,4); memcpy(&va,bytes+16,8); memcpy(&n,bytes+116,4);
    if (n<65536 || start<0 || op->grid_y>1 || op->grid_z>1 || op->block_y>1 || op->block_z>1 ||
        uint64_t(op->grid_x)*op->block_x<uint64_t(n)) return nil;
    id<MTLBuffer> points=nil; uint64_t at=0;
    va+=16ull*start;
    if ((va&15) || !bs_find_buf_for_va(ctx,va,&points,&at) || points.length-at<16ull*n || !bs_order_ready(ctx)) return nil;
    const uint32_t groups=(uint32_t(n)+1023)/1024;
    auto make=[&](NSUInteger len,MTLResourceOptions mode){ return [ctx->device newBufferWithLength:len options:mode]; };
    id<MTLBuffer> key=make(8ull*n,MTLResourceStorageModePrivate), other=make(8ull*n,MTLResourceStorageModePrivate),
                  tiles=make(groups*1024ull,MTLResourceStorageModePrivate), bins=make(4*1024+64,MTLResourceStorageModeShared);
    if (!key || !other || !tiles || !bins) return nil;
    static constexpr NSUInteger box=4*1024;
    memset((uint8_t*)bins.contents+box,0xff,12); // minima; the rest of a new buffer is zero
    auto e=[cb computeCommandEncoder]; if (!e) return nil;
    e.label=@"M5Lab: spatial order";
    const auto all=MTLSizeMake(n,1,1), wide=MTLSizeMake(256,1,1), lane=MTLSizeMake(32,1,1);
    [e setComputePipelineState:ctx->order_pso[0]];
    [e setBuffer:points offset:at atIndex:0]; [e setBuffer:bins offset:box atIndex:1];
    [e dispatchThreads:all threadsPerThreadgroup:wide];
    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    [e setComputePipelineState:ctx->order_pso[1]]; [e setBuffer:key offset:0 atIndex:2];
    [e dispatchThreads:all threadsPerThreadgroup:wide];
    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    uint32_t a[]={uint32_t(n),32,32,groups,0};
    [e setComputePipelineState:ctx->radix_pso[0]];
    [e setBuffer:key offset:0 atIndex:0]; [e setBuffer:bins offset:0 atIndex:1]; [e setBytes:a length:sizeof(a) atIndex:2];
    [e dispatchThreadgroups:MTLSizeMake((n+2047)/2048,4,1) threadsPerThreadgroup:wide];
    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    [e setComputePipelineState:ctx->radix_pso[1]]; [e setBuffer:bins offset:0 atIndex:0];
    [e dispatchThreadgroups:MTLSizeMake(4,1,1) threadsPerThreadgroup:lane];
    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    a[2]=8;
    for (int pass=0;pass<4;++pass) {
        a[1]=32+8*pass;
        [e setBytes:a length:sizeof(a) atIndex:2];
        [e setComputePipelineState:ctx->radix_pso[2]];
        [e setBuffer:pass&1?other:key offset:0 atIndex:0]; [e setBuffer:tiles offset:0 atIndex:1];
        [e dispatchThreadgroups:MTLSizeMake(groups,1,1) threadsPerThreadgroup:wide];
        [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
        [e setComputePipelineState:ctx->radix_pso[3]];
        [e setBuffer:bins offset:pass*1024 atIndex:3]; [e setBuffer:bins offset:box+32 atIndex:4];
        [e dispatchThreadgroups:MTLSizeMake(256,1,1) threadsPerThreadgroup:lane];
        [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
        [e setComputePipelineState:ctx->radix_pso[4]];
        [e setBuffer:pass&1?key:other offset:0 atIndex:3];
        [e dispatchThreadgroups:MTLSizeMake(groups,1,1) threadsPerThreadgroup:wide];
        [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    }
    [e endEncoding];
    count=uint32_t(n);
    return key;
}
