// Bambu Scan 01.00.00.50: only CUB 2.3.1 Policy900, unsigned long long,
// ascending keys, identity decomposer, no payload. Keep the CUB buffer protocol;
// replace inter-block lookback with ordered Metal dispatches, never CPU sort.
static const char *const bs_radix_names[] = {
    "_ZN3cub29CUB_200301_610_750_860_890_NS30DeviceRadixSortHistogramKernelINS0_21DeviceRadixSortPolicyIyNS0_8NullTypeEjE9Policy900ELb0EyjNS0_6detail21identity_decomposer_tEEEvPT2_PKT1_S8_iiT3_",
    "_ZN3cub29CUB_200301_610_750_860_890_NS33DeviceRadixSortExclusiveSumKernelINS0_21DeviceRadixSortPolicyIyNS0_8NullTypeEjE9Policy900EjEEvPT0_",
    "_ZN3cub29CUB_200301_610_750_860_890_NS29DeviceRadixSortOnesweepKernelINS0_21DeviceRadixSortPolicyIyNS0_8NullTypeEjE9Policy900ELb0EyS3_jiiNS0_6detail21identity_decomposer_tEEEvPT5_S9_PT3_PKSA_PT1_PKSE_PT2_PKSI_T4_iiT6_",
};
static int bs_radix_kind(const std::string &s) {
    if (s.find("DeviceRadixSort")!=std::string::npos)
        for (int i=0;i<3;++i) if (s==bs_radix_names[i]) return i;
    return -1;
}
static const char *bs_radix_src=R"metal(
#include <metal_stdlib>
using namespace metal;
struct RArgs { uint n, bit, bits, groups, launched; };
inline uint digit(ulong key, uint bit, uint bits) {
    return uint(key>>bit) & ((1u<<bits)-1u);
}
// Global per-pass histograms. d_bins is explicitly cleared by the caller.
kernel void radix_hist(device const ulong *keys [[buffer(0)]], device atomic_uint *bins [[buffer(1)]],
    constant RArgs &a [[buffer(2)]], uint t [[thread_index_in_threadgroup]], uint2 g [[threadgroup_position_in_grid]]) {
    threadgroup atomic_uint h[256];
    atomic_store_explicit(h+t,0u,memory_order_relaxed);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    uint bit=a.bit+8*g.y, bits=min(8u,a.bits-8*g.y);
    for(uint i=g.x*2048+t;i<min(a.n,(g.x+1)*2048u);i+=256)
        atomic_fetch_add_explicit(h+digit(keys[i],bit,bits),1u,memory_order_relaxed);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    uint count=atomic_load_explicit(h+t,memory_order_relaxed);
    if(count) atomic_fetch_add_explicit(bins+256*g.y+t,count,memory_order_relaxed);
}
kernel void radix_global_scan(device uint *bins [[buffer(0)]], uint lane [[thread_index_in_simdgroup]],
    uint g [[threadgroup_position_in_grid]]) {
    uint carry=0;
    for(uint i=0;i<256;i+=32) {
        uint k=g*256+i+lane,v=bins[k];
        bins[k]=carry+simd_prefix_exclusive_sum(v);
        carry+=simd_sum(v);
    }
}
// Each tile contains 8 SIMD groups of 128 consecutive keys. Count in parallel.
kernel void radix_count(device const ulong *keys [[buffer(0)]], device uint *counts [[buffer(1)]],
    constant RArgs &a [[buffer(2)]], uint t [[thread_index_in_threadgroup]], uint g [[threadgroup_position_in_grid]]) {
    threadgroup atomic_uint h[256];
    atomic_store_explicit(h+t,0u,memory_order_relaxed);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    for(uint q=0;q<4;++q) {
        uint i=g*1024+q*256+t;
        if(i<a.n) atomic_fetch_add_explicit(h+digit(keys[i],a.bit,a.bits),1u,memory_order_relaxed);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    counts[t*a.groups+g]=atomic_load_explicit(h+t,memory_order_relaxed);
}
// One independent SIMD group per digit. Its scan runs in input order, not
// scheduler order. Seed with the absolute bin start from the full-key histogram.
kernel void radix_offsets(device uint *counts [[buffer(1)]], constant RArgs &a [[buffer(2)]],
    device const uint *bins [[buffer(3)]], device uint *ctr [[buffer(4)]],
    uint lane [[thread_index_in_simdgroup]], uint d [[threadgroup_position_in_grid]]) {
    uint carry=bins[d];
    for(uint t=0;t<a.groups;t+=32) {
        uint g=t+lane, k=d*a.groups+g;
        uint v=g<a.groups ? counts[k] : 0u;
        uint prefix=simd_prefix_exclusive_sum(v);
        if(g<a.groups) counts[k]=carry+prefix;
        carry+=simd_sum(v);
    }
    if(!d && !lane) *ctr=a.launched;
}
kernel void radix_scatter(device const ulong *keys [[buffer(0)]], device const uint *counts [[buffer(1)]],
    constant RArgs &a [[buffer(2)]], device ulong *out [[buffer(3)]], uint t [[thread_index_in_threadgroup]],
    uint g [[threadgroup_position_in_grid]], uint lane [[thread_index_in_simdgroup]],uint w [[simdgroup_index_in_threadgroup]]) {
    threadgroup uint hist[8*256];
    for(uint s=0;s<8;++s) hist[s*256+t]=0;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    ulong key[4]; uint rank[4],d[4];
    uint start=g*1024+w*128+lane;
    #pragma unroll
    for(uint q=0;q<4;++q) {
        uint i=start+q*32;
        key[q]=i<a.n?keys[i]:0ul;
        uint b=digit(key[q],a.bit,a.bits); d[q]=b;
        uint same=uint(simd_vote::vote_t(simd_ballot(i<a.n)));
        #pragma unroll
        for(uint bit=1;bit<256;bit<<=1) {
            uint mask=uint(simd_vote::vote_t(simd_ballot((b&bit)!=0)));
            same&=(b&bit)?mask:~mask;
        }
        uint lower=popcount(same&((1u<<lane)-1u));
        uint prior=hist[w*256+b];
        rank[q]=prior+lower;
        simdgroup_barrier(mem_flags::mem_threadgroup);
        if(i<a.n && lower==0) hist[w*256+b]=prior+popcount(same);
        simdgroup_barrier(mem_flags::mem_threadgroup);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    uint pos=counts[t*a.groups+g];
    #pragma unroll
    for(uint s=0;s<8;++s) {
        uint x=hist[s*256+t]; hist[s*256+t]=pos; pos+=x;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    #pragma unroll
    for(uint q=0;q<4;++q) if(start+q*32<a.n) {
        uint j=hist[w*256+d[q]]+rank[q];
        if(j<a.n) out[j]=key[q];
    }
}
)metal";
static bool bs_radix_ready(BsMetalContext *ctx) {
    if(ctx->radix_tried) return ctx->radix_pso[4]!=nil;
    ctx->radix_tried=true;
    NSError *err=nil;
    MTLCompileOptions *opts=[MTLCompileOptions new]; opts.languageVersion=MTLLanguageVersion3_2;
    auto lib=[ctx->device newLibraryWithSource:[NSString stringWithUTF8String:bs_radix_src] options:opts error:&err];
    int i=0;
    for(NSString *s in @[@"radix_hist",@"radix_global_scan",@"radix_count",@"radix_offsets",@"radix_scatter"]) {
        auto f=[lib newFunctionWithName:s];
        auto p=f?[ctx->device newComputePipelineStateWithFunction:f error:&err]:nil;
        if(!p || p.threadExecutionWidth!=32 || p.maxTotalThreadsPerThreadgroup<256) {
            NSLog(@"[M5Lab] native radix unavailable: %@ %@",s,err); return false;
        }
        ctx->radix_pso[i++]=p;
    }
    return true;
}
struct BsRadixHist { uint64_t bins,src; uint32_t n,begin,end,pad; };
struct BsRadixPass { uint64_t flags,ctr,next,bins,dst,src,vout,vin; uint32_t n,bit,bits,pad; };
static_assert(sizeof(BsRadixHist)==32 && sizeof(BsRadixPass)==80);
static uint32_t bs_encode_radix(BsMetalContext *ctx,id<MTLCommandBuffer> cb,uint64_t client,int kind,
        const BsKernel &k,const BsBatchLaunchOp *op,const uint8_t *bytes,id<MTLBuffer> __strong &scratch) {
    static constexpr uint32_t lengths[]={32,16,80}, counts[]={6,1,12}, blocks[]={128,256,384};
    if(k.owner_client_id!=client || k.param_total_bytes!=lengths[kind] || op->param_bytes_len!=lengths[kind] ||
        op->arg_count!=counts[kind] || op->block_x!=blocks[kind] || op->block_y!=1 || op->block_z!=1 ||
        !op->grid_x || op->grid_y!=1 || op->grid_z!=1 || op->shared_mem_bytes) return BS_ERR_INVALID_ARGUMENT;
    struct Range { id<MTLBuffer> buf; NSUInteger off; };
    auto resolve=[&](uint64_t addr,uint64_t len,unsigned align)->Range {
        if(addr && !(addr%align)) for(auto &pair:ctx->slabs) {
            const auto &s=pair.second;
            if(s.owner_client_id!=client || addr<s.gpu_va || len>s.size_bytes) continue;
            if(addr-s.gpu_va<=s.size_bytes-len) return {s.mtl_buf,addr-s.gpu_va};
        }
        return {nil,0};
    };
    if(!bs_radix_ready(ctx)) return BS_ERR_COMPILE_FAILED;
    if(kind==0) {
        BsRadixHist p; memcpy(&p,bytes,sizeof(p));
        if(!p.n || p.n>INT32_MAX || p.begin>=p.end || p.end>64) return BS_ERR_INVALID_ARGUMENT;
        uint32_t passes=(p.end-p.begin+7)/8, a[]={p.n,p.begin,p.end-p.begin,0,0};
        auto src=resolve(p.src,8ull*p.n,8),bins=resolve(p.bins,1024*passes,4);
        if(!src.buf || !bins.buf) return BS_ERR_INVALID_ARGUMENT;
        auto e=[cb computeCommandEncoder]; if(!e) return BS_ERR_METAL_ERROR;
        e.label=@"M5Lab: radix histograms";
        [e setComputePipelineState:ctx->radix_pso[0]];
        [e setBuffer:src.buf offset:src.off atIndex:0];
        [e setBuffer:bins.buf offset:bins.off atIndex:1];
        [e setBytes:a length:sizeof(a) atIndex:2];
        [e dispatchThreadgroups:MTLSizeMake((p.n+2047)/2048,passes,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)];
        [e endEncoding]; return BS_OK;
    }
    if(kind==1) {
        uint64_t ptr; memcpy(&ptr,bytes,sizeof(ptr));
        if(op->grid_x>8) return BS_ERR_INVALID_ARGUMENT;
        auto bins=resolve(ptr,op->grid_x*1024,4); if(!bins.buf) return BS_ERR_INVALID_ARGUMENT;
        auto e=[cb computeCommandEncoder]; if(!e) return BS_ERR_METAL_ERROR;
        e.label=@"M5Lab: global bin scan";
        [e setComputePipelineState:ctx->radix_pso[1]];
        [e setBuffer:bins.buf offset:bins.off atIndex:0];
        [e dispatchThreadgroups:MTLSizeMake(op->grid_x,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
        [e endEncoding]; return BS_OK;
    }
    BsRadixPass p; memcpy(&p,bytes,sizeof(p));
    // The local SM89 PTX increments by 3840. The Windows SDK can instead
    // issue 20 groups for 112501 keys (consistent with 5760/group). The
    // launch count is NOT a work bound. Process exactly p.n, and only echo
    // grid_x for the disposable CUB counter. Never consume the lookback flags.
    // Only single-portion calls have next == 0 and fully local bin offsets.
    if(p.next || !p.n || p.n>INT32_MAX || !p.bits || p.bits>8 || p.bit>64-p.bits ||
        (op->grid_x!=(p.n+3839)/3840 && op->grid_x!=(p.n+5759)/5760)) return BS_ERR_INVALID_ARGUMENT;
    uint64_t len=8ull*p.n;
    auto src=resolve(p.src,len,8),dst=resolve(p.dst,len,8),bins=resolve(p.bins,1024,4),ctr=resolve(p.ctr,4,4);
    if(!src.buf || !dst.buf || !bins.buf || !ctr.buf || (p.src<p.dst+len && p.dst<p.src+len))
        return BS_ERR_INVALID_ARGUMENT;
    uint32_t groups=(p.n+1023)/1024, a[]={p.n,p.bit,p.bits,groups,op->grid_x};
    NSUInteger need=groups*1024ull;
    if(need>ctx->device.maxBufferLength) return BS_ERR_OUT_OF_MEMORY;
    if(!scratch || scratch.length<need) scratch=[ctx->device newBufferWithLength:need options:MTLResourceStorageModePrivate];
    if(!scratch) return BS_ERR_OUT_OF_MEMORY;
    auto e=[cb computeCommandEncoder]; if(!e) return BS_ERR_METAL_ERROR;
    e.label=@"M5Lab: stable u64 radix pass";
    auto grid=MTLSizeMake(groups,1,1),block=MTLSizeMake(256,1,1);
    [e setComputePipelineState:ctx->radix_pso[2]];
    [e setBuffer:src.buf offset:src.off atIndex:0];
    [e setBuffer:scratch offset:0 atIndex:1];
    [e setBytes:a length:sizeof(a) atIndex:2];
    [e dispatchThreadgroups:grid threadsPerThreadgroup:block];
    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    [e setComputePipelineState:ctx->radix_pso[3]];
    [e setBuffer:bins.buf offset:bins.off atIndex:3];
    [e setBuffer:ctr.buf offset:ctr.off atIndex:4];
    [e dispatchThreadgroups:MTLSizeMake(256,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    [e setComputePipelineState:ctx->radix_pso[4]];
    [e setBuffer:dst.buf offset:dst.off atIndex:3];
    [e dispatchThreadgroups:grid threadsPerThreadgroup:block];
    [e endEncoding];
    ++ctx->radix_hits;
    if(ctx->radix_hits<=8 || !(ctx->radix_hits&(ctx->radix_hits-1)))
        fprintf(stderr,"[M5Lab] native radix hit=%llu n=%u bit=%u bits=%u cub_groups=%u metal_groups=%u\n",
            (unsigned long long)ctx->radix_hits,p.n,p.bit,p.bits,op->grid_x,groups);
    return BS_OK;
}
