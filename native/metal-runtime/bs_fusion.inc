// Lower only the reviewed .50 point_fusion translation, never arbitrary PTX.
// All generics in these two leaf kernels originate in device buffers. The
// translator emits separate local/shared/constant operations here and never
// constructs a tagged pointer. Local stack offsets do not escape the thread.
#include "bs_fusion_math.inc"
// Keep insertion on the original translation. Its atomic hash-table build
// showed a systematic shift in reconstructed output under specialization.
struct BsFusionAbi {
    const char *name;
    unsigned params, shared, local, loads, stores, atoms, stack_ops;
};
static constexpr BsFusionAbi bs_fusion_abis[]={
    {bs_field_name,96,0,128,1493,1124,519,303},
    {bs_ray_name,448,2048,3088,2607,1858,926,424}
};
static bool bs_fusion_match(id<MTLDevice> device, const std::string &source, const std::vector<BsKernel> &kernels) {
    if (getenv("BAMBUSCAN_DISABLE_FUSION_MSL") || kernels.size()!=21 || source.size()!=18089170 ||
        ![device supportsFamily:MTLGPUFamilyApple9]) return false;
    if (bs_sha256_hex((const uint8_t*)source.data(),source.size(),nullptr,nullptr)!=
        "77b77606c27576ff18377ac42c9194077b3e97862685755fdd47510128956e44") return false;
    for (auto &a:bs_fusion_abis) {
        unsigned count=0;
        for (auto &k:kernels) if (k.name==a.name) {
            if (k.msl_name!=k.name || !k.compile_ok || k.param_total_bytes!=a.params ||
                k.static_shared_bytes!=a.shared || k.local_bytes!=a.local || k.uses_dyn_shared ||
                k.spilled_shared_bytes || k.uses_locks || k.uses_surfaces) return false;
            ++count;
        }
        if (count!=1) return false;
    }
    return true;
}
static bool bs_fusion_rewrite(std::string &src, const BsFusionAbi &abi) {
    const auto split=src.find("kernel void "+std::string(abi.name)+"(");
    if (split==std::string::npos || src.find("kernel void ",split+1)!=std::string::npos ||
        src.find("ul << 56)",split)!=std::string::npos) return false;
    std::string out=src.substr(0,split);
    if (abi.params==96 && !bs_fusion_math(out)) return false;
    out+=R"MSL(
template <typename T> inline T bs_global_ld(_PtxCtx, ulong addr) {
    return _ptx_read_bytes_dev<T>((device const uchar*)addr);
}
template <typename T> inline void bs_global_st(_PtxCtx, ulong addr, T value) {
    _ptx_write_bytes_dev<T>((device uchar*)addr,value);
}
inline uint bs_global_atom(_PtxCtx, ulong addr, int op, uint a, uint b) {
    return _ptx_atom32_dev((device uchar*)(addr & ~_BS_PTR_TAG_MASK),op,a,b);
}
)MSL";
    out.reserve(out.size()+src.size()-split);
    // Single pass. A missing or extra site rejects the whole unit before any
    // metadata changes. Preserve the original buffer ABI (including index 5).
    unsigned loads=0,stores=0,atoms=0,stack=0,decls=0;
    for (size_t pos=split;pos<src.size();) {
        size_t end=src.find('\n',pos);
        if (end==std::string::npos) end=src.size(); else ++end;
        std::string line=src.substr(pos,end-pos);
        pos=end;
        auto sub=[&](const std::string &from,const std::string &to) {
            unsigned n=0;
            for (size_t i=0;(i=line.find(from,i))!=std::string::npos;i+=to.size()) {
                line.replace(i,from.size(),to); ++n;
            }
            return n;
        };
        if (line.find("_ptx_")!=std::string::npos) {
            if (line.find("device uchar* _ptx_lmem = ")!=std::string::npos) {
                line="    device uchar* _ptx_lmem = _ptx_lmem_pool;\n    alignas(16) thread uchar bs_stack["+
                    std::to_string(abi.local)+"];\n";
                ++decls;
            }
            if (unsigned n=sub("_ptx_ctx.lmem +","bs_stack +")) {
                if (sub("_ptx_read_bytes_dev<","_ptx_read_bytes_thr<")+
                    sub("_ptx_write_bytes_dev<","_ptx_write_bytes_thr<")!=n) return false;
                stack+=n;
            }
            loads+=sub("_ptx_ld_generic<","bs_global_ld<");
            stores+=sub("_ptx_st_generic<","bs_global_st<");
            atoms+=sub("_ptx_atom32_gen(","bs_global_atom(");
        }
        out+=line;
    }
    if (decls!=1 || loads!=abi.loads || stores!=abi.stores || atoms!=abi.atoms || stack!=abi.stack_ops) return false;
    src.swap(out);
    return true;
}
