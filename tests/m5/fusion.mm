// Test the actual translation gates without redistributing the SDK or cache.
#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include <cassert>
#include <fstream>
int main(int argc,char **argv) { @autoreleasepool {
    assert(argc==2);
    std::ifstream in(argv[1]);assert(in);
    std::string source((std::istreambuf_iterator<char>(in)),{});
    auto device=MTLCreateSystemDefaultDevice();assert(device);
    std::vector<BsKernel> kernels(21);
    for (unsigned i=0;i<2;i++) {
        const auto &abi=bs_fusion_abis[i];auto &k=kernels[i];
        k.msl_name=k.name=abi.name;k.compile_ok=1;k.param_total_bytes=abi.params;
        k.static_shared_bytes=abi.shared;k.local_bytes=abi.local;
    }
    assert(bs_fusion_match(device,source,kernels));
    source.back()^=1;assert(!bs_fusion_match(device,source,kernels));source.back()^=1;
    setenv("BAMBUSCAN_DISABLE_FUSION_MSL","1",1);
    assert(!bs_fusion_match(device,source,kernels));unsetenv("BAMBUSCAN_DISABLE_FUSION_MSL");
    kernels[1].param_total_bytes--;
    assert(!bs_fusion_match(device,source,kernels));kernels[1].param_total_bytes++;
    kernels[1].uses_dyn_shared=1;
    assert(!bs_fusion_match(device,source,kernels));kernels[1].uses_dyn_shared=0;
    kernels[4].name=kernels[0].name;
    assert(!bs_fusion_match(device,source,kernels));kernels[4].name.clear();
    ParsedMslModule pm;assert(bs_parse_msl_module(source,pm));
    for(auto &abi:bs_fusion_abis) {
        auto unit=bs_build_unit_msl(pm,{abi.name});
        auto damaged=unit+"\n_ptx_ld_generic<uint>(ctx,addr);\n";
        auto pristine=damaged;assert(!bs_fusion_rewrite(damaged,abi) && damaged==pristine);
        assert(bs_fusion_rewrite(unit,abi));
        auto start=unit.find("kernel void "+std::string(abi.name)+"(");assert(start!=std::string::npos);
        assert(unit.find("thread uchar bs_stack["+std::to_string(abi.local)+"]",start)!=std::string::npos);
        for(auto token:{"_ptx_gtid * ","_ptx_ctx.lmem +","_ptx_ld_generic<","_ptx_st_generic<","_ptx_atom32_gen("})
            assert(unit.find(token,start)==std::string::npos);
        assert(!bs_fusion_rewrite(unit,abi));
    }
    // Simulate a rejected replacement on a new compiler. Never run the
    // unmodified kernel with its backing local allocation switched off.
    BsCompileUnit test{};test.msl_source="not a valid kernel";
    test.fallback_msl="#include <metal_stdlib>\nusing namespace metal;\nkernel void test(device uint *p [[buffer(0)]]) { *p=1; }";
    BsKernel k{};k.name=k.msl_name="test";k.fusion_stack=true;k.local_bytes=128;
    bool hit=true,dirty=false;std::string error;std::vector<BsKernel*> ptrs{&k};
    bs_compile_unit_psos(device,test,{},ptrs,nil,false,false,hit,dirty,error);
    assert(!k.fusion_stack && k.compile_ok && k.pso && k.local_bytes==128 && error.empty());
    BsBatchProfile profile;assert(profile.stage==BsStage::transfer);
    profile.launch(bs_stage(kernels[0],-1));assert(profile.stage==BsStage::field);
    profile.launch(bs_stage(kernels[0],-1));assert(profile.stage==BsStage::field);
    profile.launch(bs_stage(kernels[1],-1));assert(profile.stage==BsStage::mixed && profile.launches==3);
    puts("PASS fusion: 2 guarded translations, source/ABI/site drift, compiler fallback and stage labels");
} }
