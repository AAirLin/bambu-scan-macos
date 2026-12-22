// Stable adjacent unique for three exact Thrust instantiations. Original tile-state
// storage is temporary; no threadgroup polls a predecessor in these passes.
struct BsUniqueType { const char *name; unsigned words, tile; };
static const BsUniqueType bs_unique_types[] = {
    {"_ZN6thrust32THRUST_200301_610_750_860_890_NS8cuda_cub4core13_kernel_agentINS1_8__unique11UniqueAgentINS0_6detail15normal_iteratorINS0_10device_ptrIN6fusion6Point3IiEEEEEESD_NS9_12point_fusion13POS_CMP_EQUALEiPiEESD_SD_SF_SG_iN3cub29CUB_200301_610_750_860_890_NS13ScanTileStateIiLb1EEEyEEvT0_T1_T2_T3_T4_T5_T6_", 3, 192},
    {"_ZN6thrust32THRUST_200301_610_750_860_890_NS8cuda_cub4core13_kernel_agentINS1_8__unique11UniqueAgentINS0_6detail15normal_iteratorINS0_10device_ptrI18RawSurfaceBlockPosEEEESB_28RawSurfaceBlockPos_CMP_EQUALiPiEESB_SB_SC_SD_iN3cub29CUB_200301_610_750_860_890_NS13ScanTileStateIiLb1EEEyEEvT0_T1_T2_T3_T4_T5_T6_", 3, 192},
    {"_ZN6thrust32THRUST_200301_610_750_860_890_NS8cuda_cub4core13_kernel_agentINS1_8__unique11UniqueAgentINS0_6detail15normal_iteratorINS0_10device_ptrIN6fusion11mesh_fusion9WorkVoxelEEEEESD_NSA_13POS_CMP_EQUALEiPiEESD_SD_SE_SF_iN3cub29CUB_200301_610_750_860_890_NS13ScanTileStateIiLb1EEEyEEvT0_T1_T2_T3_T4_T5_T6_", 4, 128},
};
static const char *bs_unique_src = R"metal(
#include <metal_stdlib>
using namespace metal;
struct Args { uint n, words, groups, aliasing; };
kernel void mark_runs(device const uint *src [[buffer(0)]], device uchar *rank [[buffer(1)]],
    device uint *sums [[buffer(2)]], device uint *copyBuf [[buffer(3)]], constant Args &a [[buffer(4)]],
    uint i [[thread_position_in_grid]], uint lane [[thread_index_in_simdgroup]]) {
    uint keep = 0;
    if (i < a.n) {
        device const uint *p = src + ulong(i)*a.words;
        if (i == 0) keep = 1;
        else {
            device const uint *prev = p - a.words;
            keep = uint(p[0]!=prev[0] || p[1]!=prev[1] || p[2]!=prev[2]);
        }
        if (a.aliasing) for (uint j=0; j<a.words; j++) copyBuf[ulong(i)*a.words+j]=p[j];
    }
    uint pos = simd_prefix_exclusive_sum(keep);
    if (i<a.n) rank[i] = keep ? uchar(pos) : uchar(255);
    if (lane==31) sums[i>>5] = pos + keep;
}
kernel void scan_counts(device uint *sums [[buffer(0)]], device uint *total [[buffer(1)]],
    constant Args &a [[buffer(2)]], uint lane [[thread_index_in_simdgroup]]) {
    uint carry=0;
    for (uint base=0; base<a.groups; base+=32) {
        uint k=base+lane;
        uint v=k<a.groups ? sums[k] : 0;
        uint offset=simd_prefix_exclusive_sum(v);
        if (k<a.groups) sums[k]=carry+offset;
        carry+=simd_sum(v);
    }
    if (lane==0) *total=carry;
}
kernel void pack_runs(device const uint *src [[buffer(0)]], device const uchar *rank [[buffer(1)]],
    device const uint *sums [[buffer(2)]], device uint *dst [[buffer(3)]], constant Args &a [[buffer(4)]],
    uint i [[thread_position_in_grid]]) {
    if (i>=a.n || rank[i]==255) return;
    ulong pos=ulong(sums[i>>5]+rank[i])*a.words;
    for (uint j=0;j<a.words;j++) dst[pos+j]=src[ulong(i)*a.words+j];
}
)metal";
static bool bs_unique_ready(BsMetalContext *ctx) {
    if (ctx->unique_tried) return ctx->unique_pso[2]!=nil;
    ctx->unique_tried=true;
    if (getenv("BAMBUSCAN_DISABLE_UNIQUE")) return false;
    NSError *err=nil;
    id<MTLLibrary> lib=[ctx->device newLibraryWithSource:[NSString stringWithUTF8String:bs_unique_src] options:nil error:&err];
    int i=0;
    for (NSString *s in @[@"mark_runs",@"scan_counts",@"pack_runs"]) {
        id<MTLFunction> f=[lib newFunctionWithName:s];
        id<MTLComputePipelineState> p=f?[ctx->device newComputePipelineStateWithFunction:f error:&err]:nil;
        if (!p || p.threadExecutionWidth!=32) {
            NSLog(@"[M5Lab] Native unique unavailable: %@ %@",s,err); return false;
        }
        ctx->unique_pso[i++]=p;
    }
    return true;
}
static bool bs_encode_unique(BsMetalContext *ctx,id<MTLCommandBuffer> cb,const BsKernel &k,
        const BsBatchLaunchOp *op,const uint8_t *params) {
    if (k.param_total_bytes!=64 || op->param_bytes_len!=64 || op->block_x!=64 ||
        op->block_y!=1 || op->block_z!=1 || op->grid_y!=1 || op->grid_z!=1) return false;
    const BsUniqueType *ty=nullptr;
    for (const auto &t:bs_unique_types) if (k.name==t.name) {ty=&t; break;}
    if (!ty) return false;
    uint64_t p[8]; memcpy(p,params,sizeof(p));
    uint32_t n=(uint32_t)p[4];
    if (!n || n>INT32_MAX || op->grid_x!=(n+ty->tile-1)/ty->tile || (uint32_t)p[6]!=op->grid_x) return false;
    uint64_t bytes=uint64_t(n)*ty->words*4;
    struct Slice { id<MTLBuffer> buf; NSUInteger off; };
    auto resolve=[&](uint64_t addr,uint64_t len)->Slice {
        if (addr%4==0) for (auto &kv:ctx->slabs) {
            const BsSlab &s=kv.second;
            if(s.owner_client_id!=k.owner_client_id || addr<s.gpu_va || len>s.size_bytes) continue;
            if(addr-s.gpu_va<=s.size_bytes-len) return {s.mtl_buf,addr-s.gpu_va};
        }
        return {nil,0};
    };
    Slice src=resolve(p[0],bytes), dst=resolve(p[1],bytes), cnt=resolve(p[3],4);
    if (!src.buf || !dst.buf || !cnt.buf || !bs_unique_ready(ctx)) return false;
    bool aliasing=(p[0]<p[1]+bytes && p[1]<p[0]+bytes);
    uint32_t groups=(n+31)/32, args[]={n,ty->words,groups,(uint32_t)aliasing};
    NSUInteger sumOff=bs_align_up_64(n,16), copyOff=bs_align_up_64(sumOff+4ull*groups,16);
    NSUInteger length=copyOff+(aliasing?bytes:16);
    if (length>ctx->device.maxBufferLength) return false;
    // Each command owns its own private scratch, including in-place source snapshot.
    id<MTLBuffer> tmp=[ctx->device newBufferWithLength:length options:MTLResourceStorageModePrivate];
    if (!tmp) return false;
    id<MTLComputeCommandEncoder> e=[cb computeCommandEncoder];
    if (!e) return false;
    e.label=@"M5Lab: stable position unique";
    MTLSize threads=MTLSizeMake(32,1,1), grid=MTLSizeMake(groups,1,1);
    [e setComputePipelineState:ctx->unique_pso[0]];
    [e setBuffer:src.buf offset:src.off atIndex:0];
    [e setBuffer:tmp offset:0 atIndex:1];
    [e setBuffer:tmp offset:sumOff atIndex:2];
    [e setBuffer:tmp offset:copyOff atIndex:3];
    [e setBytes:args length:sizeof(args) atIndex:4];
    [e dispatchThreadgroups:grid threadsPerThreadgroup:threads];
    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    [e setComputePipelineState:ctx->unique_pso[1]];
    [e setBuffer:tmp offset:sumOff atIndex:0];
    [e setBuffer:cnt.buf offset:cnt.off atIndex:1];
    [e setBytes:args length:sizeof(args) atIndex:2];
    [e dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:threads];
    [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
    [e setComputePipelineState:ctx->unique_pso[2]];
    [e setBuffer:(aliasing?tmp:src.buf) offset:(aliasing?copyOff:src.off) atIndex:0];
    [e setBuffer:tmp offset:0 atIndex:1];
    [e setBuffer:tmp offset:sumOff atIndex:2];
    [e setBuffer:dst.buf offset:dst.off atIndex:3];
    [e setBytes:args length:sizeof(args) atIndex:4];
    [e dispatchThreadgroups:grid threadsPerThreadgroup:threads];
    [e endEncoding];
    ++ctx->unique_hits; if ((ctx->unique_hits & (ctx->unique_hits-1))==0)
        fprintf(stderr,"[M5Lab] native unique hit=%llu words=%u n=%u alias=%d\n",(unsigned long long)ctx->unique_hits,ty->words,n,aliasing);
    return true;
}
