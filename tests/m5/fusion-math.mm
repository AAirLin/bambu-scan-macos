// Compare the exact helper source shipped by Rust with the deployed MSL pass.
// No model, SDK cache, user data or network needed.
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <random>
#include <string>
#include <vector>
#include "../../native/metal-runtime/bs_fusion_math.inc"

struct Pair { uint64_t a,b; };
struct Result { uint64_t div,root,product,sum; };
static uint64_t bits(double x) {
    uint64_t r;
    memcpy(&r,&x,sizeof(r));
    return std::isnan(x) ? 0x7ff8000000000000ull : r;
}
static double value(uint64_t x) { double r; memcpy(&r,&x,sizeof(r)); return r; }
static id<MTLComputePipelineState> build(id<MTLDevice> dev, const std::string &helpers) {
    const std::string msl="#include <metal_stdlib>\nusing namespace metal;\n"+helpers+R"MSL(
    kernel void measure(device const ulong2 *input [[buffer(0)]],device ulong4 *output [[buffer(1)]],
                        uint i [[thread_position_in_grid]]) {
        ulong2 v=input[i];
        output[i]=ulong4(_f64_div(v.x,v.y),_f64_sqrt(v.x),_f64_mul(v.x,v.y),_f64_add(v.x,v.y));
    })MSL";
    MTLCompileOptions *opt=[MTLCompileOptions new];opt.languageVersion=MTLLanguageVersion3_2;
    NSError *error=nil;
    auto lib=[dev newLibraryWithSource:[NSString stringWithUTF8String:msl.c_str()] options:opt error:&error];
    if (!lib) fprintf(stderr,"%s\n",error.localizedDescription.UTF8String);
    assert(lib);
    auto p=[dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"measure"] error:&error];
    assert(p);return p;
}
int main() { @autoreleasepool {
    auto dev=MTLCreateSystemDefaultDevice();assert(dev);auto queue=[dev newCommandQueue];
    std::ifstream in("crates/ptx2msl/src/soft_fp64.rs");assert(in);
    std::string src((std::istreambuf_iterator<char>(in)),{});
    size_t begin=src.find("r#\"")+3;
    src=src.substr(begin,src.rfind("\"#;")-begin);
    auto original=build(dev,src);
    assert(bs_fusion_math(src));auto optimized=build(dev,src);
    std::vector<uint64_t> edge;
    for (unsigned e: {0,1,2,3,511,1022,1023,1024,1534,2045,2046,2047})
        for (uint64_t m: {0ull,1ull,2ull,3ull,0x7ffffffffffffull,0x8000000000000ull,0xffffffffffffeull,0xfffffffffffffull})
            for (unsigned s: {0,1}) edge.push_back((uint64_t(s)<<63)|(uint64_t(e)<<52)|m);
    constexpr size_t n=1048576;
    auto input=[dev newBufferWithLength:n*sizeof(Pair) options:MTLResourceStorageModeShared];
    auto a=[dev newBufferWithLength:n*sizeof(Result) options:MTLResourceStorageModeShared];
    auto b=[dev newBufferWithLength:n*sizeof(Result) options:MTLResourceStorageModeShared];
    auto data=(Pair*)input.contents;
    std::mt19937_64 rnd(0x7a8b3537);
    for (size_t i=0;i<n;++i) {
        if (i<edge.size()*edge.size()) data[i]={edge[i/edge.size()],edge[i%edge.size()]};
        else if (i%4==0) data[i]={rnd(),rnd()};
        else if (i%4==1) data[i]={rnd()>>12,rnd()>>12};
        else if (i%4==2) data[i]={bits(1.+double(rnd()>>12)*0x1p-52),bits(1.+double(rnd()>>12)*0x1p-52)};
        else {
            uint64_t x=bits(double(1+(rnd()&0x1ffffff)));
            data[i]={bits(value(x)*value(x))+rnd()%3-1,x};
        }
    }
    auto run=[&](id<MTLComputePipelineState> p,id<MTLBuffer> dst){
        auto cb=[queue commandBuffer];auto enc=[cb computeCommandEncoder];
        [enc setComputePipelineState:p];[enc setBuffer:input offset:0 atIndex:0];[enc setBuffer:dst offset:0 atIndex:1];
        [enc dispatchThreadgroups:MTLSizeMake(n/128,1,1) threadsPerThreadgroup:MTLSizeMake(128,1,1)];
        [enc endEncoding];[cb commit];[cb waitUntilCompleted];assert(cb.status==MTLCommandBufferStatusCompleted);
        return (cb.GPUEndTime-cb.GPUStartTime)*1e3;
    };
    std::vector<double> before,after;
    for(int j=0;j<9;j++) {
        if (j%2) { after.push_back(run(optimized,b));before.push_back(run(original,a)); }
        else { before.push_back(run(original,a));after.push_back(run(optimized,b)); }
    }
    auto ref=(Result*)a.contents,got=(Result*)b.contents;
    for (size_t i=0;i<n;++i) {
        double x=value(data[i].a),y=value(data[i].b);
        if (memcmp(&ref[i],&got[i],sizeof(Result)) || got[i].div!=bits(x/y) || got[i].root!=bits(std::sqrt(x))) {
            fprintf(stderr,"mismatch i=%zu x=%016llx y=%016llx div=%016llx/%016llx root=%016llx/%016llx\n",
                    i,data[i].a,data[i].b,got[i].div,bits(x/y),got[i].root,bits(std::sqrt(x)));
            return 1;
        }
    }
    std::sort(before.begin(),before.end());std::sort(after.begin(),after.end());
    printf("PASS fusion binary64: %zu pairs, 4 operations vs original, div/sqrt vs CPU; GPU P50 %.3f -> %.3f ms\n",n,before[4],after[4]);
} }
