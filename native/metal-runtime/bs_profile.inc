// Opt-in, command-buffer granularity. Never log pointer values, arguments or project data.
// Mixed batches count once: assigning the full duration to each launch double-counts it.
enum class BsStage : unsigned { transfer, insert, field, ray, radix, unique, clear, draw, unpack, other, mixed };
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
    return BsStage::other;
}
struct BsBatchProfile {
    BsStage stage=BsStage::transfer;
    unsigned launches=0;
    double started=0;
    void launch(BsStage next) {
        stage=(!launches || next==stage) ? next : BsStage::mixed;
        ++launches;
    }
    void attach(id<MTLCommandBuffer> cb, unsigned ops) const {
        static constexpr const char *names[]={"transfer","insert","field","ray","radix","unique","clear","draw","unpack","other","mixed"};
        const char *name=names[(unsigned)stage];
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
