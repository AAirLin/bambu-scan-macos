// Move PTX .local storage of reviewed kernels from a device buffer to Metal's
// own thread address space. The original translation reserves local_bytes for
// EVERY invocation of the grid: 2,160 B * 596k points is 1.2 GiB for a single
// filter dispatch, allocated, zero-filled, paged in and dropped again. These
// kernels only touch the stack through direct loads and stores. No tagged local
// pointer is dereferenced generically and no helper receives the context, so
// the storage is private to one invocation and its address never escapes.
// Values, arithmetic, control flow and buffer indices stay untouched.
struct BsStackAbi { const char *name; unsigned params, shared, local, stack_ops; };
struct BsStackModule { const char *sha; size_t bytes; unsigned kernels, count; BsStackAbi abi[3]; };
static constexpr BsStackModule bs_stack_modules[]={
    {"121f0c1bca2b3b2b7b9d49cf3c7a06d68bedb26f6f7e9e2ff352cfb3d4add294",821624,3,3,{
        {"_Z5do_rsiP6ResultP6float4S2_Pi13SpatialKDTreeiibb",128,0,1600,25},
        {"_Z22deleteOutliersKDKerneliiPiP6float4S1_P6Resultib",48,0,288,305},
        {"_Z18filterCudaKDKerneliiPiP6float4S1_P6ResultiS1_S1_b",80,0,2160,1523}}},
    {"2cab49eaa31497b1da062d6a3d0da0ec275c9ede65e895c43b85902aa4491598",268270,1,1,{
        {"_Z6do_knnP6Result13SpatialKDTreePK6float4PS2_P6float3PiPhiii",144,0,1664,142}}},
    // Its sibling multifilterKernel stays on the original translation: it adds
    // floats atomically into shared vertices, so the result depends on order
    // and cannot be compared exactly.
    {"6311521870484e8d2a98c81c6f78deb85f2e5217735f8493ba4639bc0ba43526",377221,2,1,{
        {"_Z12filterKernelPiS_PfS_P6float4S2_S_S_S0_S2_N4mesh12eSmoothLevelE",96,0,10848,178}}}
};
static const BsStackModule *bs_stack_match(id<MTLDevice> device, const std::string &source, const std::vector<BsKernel> &kernels) {
    if (getenv("BAMBUSCAN_DISABLE_KD_STACK") || ![device supportsFamily:MTLGPUFamilyApple9]) return nullptr;
    for (auto &m:bs_stack_modules) {
        if (source.size()!=m.bytes || kernels.size()!=m.kernels ||
            bs_sha256_hex((const uint8_t*)source.data(),source.size(),nullptr,nullptr)!=m.sha) continue;
        for (unsigned i=0;i<m.count;++i) {
            const auto &a=m.abi[i];
            unsigned found=0;
            for (auto &k:kernels) if (k.name==a.name) {
                if (k.msl_name!=k.name || !k.compile_ok || k.param_total_bytes!=a.params ||
                    k.static_shared_bytes!=a.shared || k.local_bytes!=a.local || k.uses_dyn_shared ||
                    k.spilled_shared_bytes || k.uses_locks || k.uses_surfaces) return nullptr;
                ++found;
            }
            if (found!=1) return nullptr;
        }
        return &m;
    }
    return nullptr;
}
static unsigned bs_count(const std::string &s, const char *token, size_t from=0) {
    unsigned n=0;
    const size_t len=strlen(token);
    for (size_t i=from;(i=s.find(token,i))!=std::string::npos;i+=len) ++n;
    return n;
}
// All or nothing: any unexpected use of the stack leaves the source unchanged.
static bool bs_stack_rewrite(std::string &src, const BsStackAbi &abi) {
    const auto split=src.find("kernel void "+std::string(abi.name)+"(");
    if (split==std::string::npos || src.find("kernel void ",split+1)!=std::string::npos) return false;
    // A generic access or a callee could reach the old buffer through a tagged pointer.
    for (auto token:{"_generic<","_gen(","(_ptx_ctx,","(_ptx_ctx)","_ptx_atom","_fn_"})
        if (src.find(token,split)!=std::string::npos) return false;
    const char *direct="_ptx_ctx.lmem +";
    const char *alias="device uchar* _cparams = _ptx_ctx.lmem; (void)_cparams;";
    // Besides the direct accesses only the unused .param alias may name the buffer.
    if (bs_count(src,"_ptx_ctx.lmem",split)!=abi.stack_ops+bs_count(src,"_ptx_ctx.lmem_base",split)+1 ||
        bs_count(src,direct,split)!=abi.stack_ops || bs_count(src,alias,split)!=1 ||
        bs_count(src,"_cparams",split)!=2) return false;
    const std::string pool="    device uchar* _ptx_lmem = _ptx_lmem_pool + _ptx_gtid * "+std::to_string(abi.local)+"ul;";
    if (bs_count(src,"_ptx_lmem_pool",split)!=2 || bs_count(src,pool.c_str(),split)!=1) return false;
    std::string out=src.substr(0,split);
    out.reserve(src.size()+256);
    unsigned moved=0;
    // One access per statement: "_ptx_read_bytes_dev<T>(_ptx_ctx.lmem + ...".
    const std::string load="_ptx_read_bytes_dev<", store="_ptx_write_bytes_dev<";
    size_t pos=split;
    for (size_t hit;(hit=src.find(direct,pos))!=std::string::npos;pos=hit+strlen(direct)) {
        const size_t rd=src.rfind(load,hit), wr=src.rfind(store,hit);
        const size_t begin=rd==std::string::npos ? wr : wr==std::string::npos ? rd : std::max(rd,wr);
        if (begin==std::string::npos || begin<pos) return false;
        const bool reading=begin==rd;
        const size_t type=begin+(reading ? load : store).size(), close=src.find(">(",type);
        if (close==std::string::npos || close+2!=hit) return false;
        out.append(src,pos,begin-pos);
        out+=reading ? "_ptx_read_bytes_thr<" : "_ptx_write_bytes_thr<";
        out.append(src,type,hit-type);
        out+="bs_stack +";
        ++moved;
    }
    out.append(src,pos,std::string::npos);
    const size_t at=out.find(pool,split);
    if (moved!=abi.stack_ops || at==std::string::npos) return false;
    // Keep index 5 bound to the runtime's dummy buffer; nothing reads it.
    out.replace(at,pool.size(),"    device uchar* _ptx_lmem = _ptx_lmem_pool;\n    alignas(16) thread uchar bs_stack["+
                std::to_string(abi.local)+"];");
    src.swap(out);
    return true;
}
