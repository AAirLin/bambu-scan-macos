// A square splat is the union of the 3x3 footprints of a small set of
// centers. Scatter one packed atomic per center instead of nine per point,
// then gather the frontmost center over the 3x3 neighborhood of each pixel.
// A second plane handles 1/2 px footprints and clipped strips with no halo.
// Use the original vertex transform, color, size, visibility and depth bits.
static const char *bs_stamp_scatter=R"MSL(
        if (bs_defer != 0u) {
            int w=int(_r__r81), h=int(_r__r82), x=int(_r__r48), y=int(_r__r49);
            int d=max(1,int(_r__r68));
            int left=x-d/2, top=y-d/2;
            int x0=max(0,left), y0=max(0,top), x1=min(w-1,left+(d-1)), y1=min(h-1,top+(d-1));
            if (x1<x0 || y1<y0) return;
            device atomic_ulong *layers=(device atomic_ulong*)bs_prior;
            if (x1-x0>=2 && y1-y0>=2) {
                // The last center is clamped to the far edge to cover the
                // remainder exactly, also for even and non-multiple sizes.
                for (int j=y0+1;j<=y1+1;j+=3) {
                    uint row=uint(min(j,y1-1))*uint(w);
                    for (int i=x0+1;i<=x1+1;i+=3) {
                        uint index=row+uint(min(i,x1-1));
                        atomic_min_explicit(layers+index,_r__rd25,memory_order_relaxed);
                    }
                }
            } else {
                for (int j=y0;j<=y1;++j) for (int i=x0;i<=x1;++i) {
                    uint index=uint(w)*uint(h+j)+uint(i);
                    atomic_min_explicit(layers+index,_r__rd25,memory_order_relaxed);
                }
            }
            return;
        }
)MSL";
static const char *bs_stamp_resolve=R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void bs_resolve(device const ulong *layers [[buffer(0)]], device ulong *target [[buffer(1)]],
                       constant uint2 &size [[buffer(2)]],uint2 xy [[thread_position_in_grid]]) {
    if (any(xy>=size)) return;
    uint w=size.x,h=size.y,k=xy.y*w+xy.x;
    ulong best=layers[w*h+k];
    // Centers are strictly interior; clamp the reads at the outside edge.
    uint left=xy.x>0 ? xy.x-1 : 0, right=min(w-1,xy.x+1);
    uint above=xy.y>0 ? xy.y-1 : 0, below=min(h-1,xy.y+1);
    uint rows[3]={above*w, xy.y*w, below*w};
    #pragma unroll
    for (uint row=0;row<3;++row) {
        device const ulong *r=layers+rows[row];
        best=min(best,min(r[left],min(r[xy.x],r[right])));
    }
    // No other thread owns target[k]. Never replace an equal-depth prior layer.
    if ((best >> 32) < (target[k] >> 32)) target[k]=best;
}
)MSL";
static bool bs_stamp_ready(BsMetalContext *ctx) {
    if (ctx->stamp_tried) return ctx->stamp_pso!=nil;
    ctx->stamp_tried=true;
    if (getenv("BAMBUSCAN_DISABLE_STAMP")) return false;
    NSError *err=nil;
    auto opts=[MTLCompileOptions new];opts.languageVersion=MTLLanguageVersion3_2;
    auto lib=[ctx->device newLibraryWithSource:[NSString stringWithUTF8String:bs_stamp_resolve] options:opts error:&err];
    auto fn=[lib newFunctionWithName:@"bs_resolve"];
    if (fn) ctx->stamp_pso=[ctx->device newComputePipelineStateWithFunction:fn error:&err];
    if (!ctx->stamp_pso || ctx->stamp_pso.maxTotalThreadsPerThreadgroup<128) {
        ctx->stamp_pso=nil;
        fprintf(stderr,"[M5Lab] stamp resolve unavailable; using direct point draw\n");
    }
    return ctx->stamp_pso!=nil;
}
struct BsStamp {
    id<MTLBuffer> target=nil;
    uint64_t offset=0;
    uint32_t size[2]={};
    bool resolve(BsMetalContext *ctx,id<MTLCommandBuffer> cb,id<MTLBuffer> layers) const {
        auto enc=[cb computeCommandEncoder];
        if (!enc) return false;
        [enc setComputePipelineState:ctx->stamp_pso];
        [enc setBuffer:layers offset:0 atIndex:0];
        [enc setBuffer:target offset:offset atIndex:1];
        [enc setBytes:size length:sizeof(size) atIndex:2];
        [enc dispatchThreadgroups:MTLSizeMake((size[0]+31)/32,(size[1]+3)/4,1)
             threadsPerThreadgroup:MTLSizeMake(32,4,1)];
        [enc endEncoding];
        return true;
    }
};
