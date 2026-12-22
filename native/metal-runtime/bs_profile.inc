// Opt-in, command-buffer granularity. Never log pointer values, arguments or project data.
// Mixed batches count once: assigning the full duration to each launch double-counts it.
enum class BsStage : unsigned { transfer, insert, field, ray, radix, unique, clear, draw, unpack, kdbuild, kdsearch, kdoutlier, kdfilter, smooth, mesh, other, mixed };
static bool bs_profile_enabled() {
    static const bool enabled=[] { const char *v=getenv("BAMBUSCAN_METAL_PROFILE"); return v && !strcmp(v,"1"); }();
    return enabled;
}
static BsStage bs_stage(const BsKernel &k, int radix) {
    if (k.name==bs_field_name) return BsStage::field;
    if (k.name==bs_ray_name) return BsStage::ray;
    if (k.name.find("18insertPointsKernel")!=std::string::npos) return BsStage::insert;
    if (radix>=0) return BsStage::radix;
    if (k.name.find("11UniqueAgent")!=std::string::npos) return BsStage::unique;
    if (k.name.find("ClearRenderTargetKernel")!=std::string::npos) return BsStage::clear;
    if (k.name.find("UnpackRenderTarget")!=std::string::npos) return BsStage::unpack;
    if (k.native_draw || k.name==bs_draw_names[0] || k.name==bs_draw_names[1]) return BsStage::draw;
    static constexpr struct { const char *token; BsStage stage; } more[]={
        {"_Z5do_rsi",BsStage::kdsearch},{"_Z6do_knn",BsStage::kdsearch},{"deleteOutliersKDKernel",BsStage::kdoutlier},
        {"filterCudaKDKernel",BsStage::kdfilter},{"11updatePrims",BsStage::kdbuild},{"12selectSplits",BsStage::kdbuild},
        {"10writeNodes",BsStage::kdbuild},{"writePrimsAndLeafOffsets",BsStage::kdbuild},{"12filterKernel",BsStage::smooth},
        {"17multifilterKernel",BsStage::smooth},{"11mesh_fusion",BsStage::mesh}};
    for (auto &m:more) if (k.name.find(m.token)!=std::string::npos) return m.stage;
    return BsStage::other;
}
struct BsBatchProfile {
    BsStage stage=BsStage::transfer;
    unsigned launches=0;
    double started=0;
    uint64_t scratch=0, cleared=0; // bytes allocated for this batch / filled by it
    void launch(BsStage next) {
        stage=(!launches || next==stage) ? next : BsStage::mixed;
        ++launches;
    }
    static const char *label(BsStage stage) {
        static constexpr const char *names[]={"transfer","insert","field","ray","radix","unique","clear","draw","unpack",
            "kdbuild","kdsearch","kdoutlier","kdfilter","smooth","mesh","other","mixed"};
        return names[(unsigned)stage];
    }
    // Always on. A gap between GPU and wall time points at paging or queueing, not
    // at the kernel, so report both together with the memory touched for the first time.
    void watch(id<MTLCommandBuffer> cb, unsigned ops) const {
        const char *name=label(stage);
        const double submit=bs_now_ms();
        const uint64_t mib=scratch>>20, fill=cleared>>20;
        [cb addCompletedHandler:^(id<MTLCommandBuffer> done){
            const double wall=bs_now_ms()-submit;
            if (wall<250.) return;
            fprintf(stderr,"[M5Lab] slow batch stage=%s ops=%u gpu_ms=%.1f wall_ms=%.1f scratch_mib=%llu clear_mib=%llu error=%d\n",
                    name,ops,1000.*(done.GPUEndTime-done.GPUStartTime),wall,(unsigned long long)mib,(unsigned long long)fill,
                    done.status==MTLCommandBufferStatusError);
        }];
    }
    void attach(id<MTLCommandBuffer> cb, unsigned ops) const {
        const char *name=label(stage);
        const unsigned count=launches;
        const double submit=bs_now_ms(), encode=submit-started;
        [cb addCompletedHandler:^(id<MTLCommandBuffer> done){
            const double wall=bs_now_ms()-submit, start=done.GPUStartTime, end=done.GPUEndTime;
            const double gpu=start>0 && end>=start ? 1000.*(end-start) : -1.;
            fprintf(stderr,"[M5Profile] stage=%s ops=%u kernels=%u encode_ms=%.4f gpu_ms=%.4f wall_ms=%.4f error=%d\n",
                    name,ops,count,encode,gpu,wall,done.status==MTLCommandBufferStatusError);
        }];
    }
};
