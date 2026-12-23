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
// GPU time of other processes as the driver accounts it, in ms since they started.
// Splits "our kernel is slow" from "our kernel shares the GPU". No names are logged.
static void bs_foreign_gpu_ms(double &window_server, double &apps) {
    window_server=apps=0;
    const std::string self="pid "+std::to_string(getpid())+",";
    io_iterator_t gpus=0, clients=0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault,IOServiceMatching("AGXAccelerator"),&gpus)!=KERN_SUCCESS) return;
    for (io_registry_entry_t gpu;(gpu=IOIteratorNext(gpus));IOObjectRelease(gpu)) {
        if (IORegistryEntryGetChildIterator(gpu,kIOServicePlane,&clients)!=KERN_SUCCESS) continue;
        for (io_registry_entry_t one;(one=IOIteratorNext(clients));IOObjectRelease(one)) {
            NSString *who=CFBridgingRelease(IORegistryEntryCreateCFProperty(one,CFSTR("IOUserClientCreator"),nullptr,0));
            NSArray *use=CFBridgingRelease(IORegistryEntryCreateCFProperty(one,CFSTR("AppUsage"),nullptr,0));
            if (![who isKindOfClass:NSString.class] || ![use isKindOfClass:NSArray.class] ||
                [who hasPrefix:[NSString stringWithUTF8String:self.c_str()]]) continue;
            double ms=0;
            for (NSDictionary *d in use) if ([d isKindOfClass:NSDictionary.class]) ms+=[d[@"accumulatedGPUTime"] doubleValue]/1e6;
            ([who hasSuffix:@", WindowServer"] ? window_server : apps)+=ms;
        }
        IOObjectRelease(clients);
    }
    IOObjectRelease(gpus);
}
// 0 nominal, 1 moderate, 2 heavy, 3 trapping, 4 sleeping (OSThermalNotification.h).
static int bs_thermal_level() {
    static const int token=[] { int t=-1; return notify_register_check("com.apple.system.thermalpressurelevel",&t)==NOTIFY_STATUS_OK ? t : -1; }();
    uint64_t level=0;
    if (token>=0 && notify_get_state(token,&level)==NOTIFY_STATUS_OK && level<=4) return int(level);
    return int(NSProcessInfo.processInfo.thermalState);
}
static constexpr const char *bs_stage_names[]={"transfer","insert","field","ray","radix","unique","clear","draw","unpack",
    "kdbuild","kdsearch","kdoutlier","kdfilter","smooth","mesh","other","mixed"};
// Running totals, at most one line per second and only while batches complete.
// scan_status.py takes the difference over the finish window. "busy" is the time
// with at least one batch in flight: the rest of a stage is the SDK's CPU work.
struct BsTotals {
    std::mutex lock;
    unsigned flying=0;
    double busy=0, since=0, printed=0;
    struct { unsigned long long batches; double gpu, wall; } stage[(unsigned)BsStage::mixed+1]={};
    void begin() { std::lock_guard<std::mutex> g(lock); if (!flying++) since=bs_now_ms(); }
    bool pending=false;
    void end(BsStage s, double gpu, double wall) {
        {
            std::lock_guard<std::mutex> g(lock);
            const double now=bs_now_ms();
            if (!--flying) busy+=now-since;
            auto &t=stage[(unsigned)s]; ++t.batches; t.gpu+=gpu>0?gpu:0; t.wall+=wall;
            if (now-printed<1000.) {
                // The last batches before a pause must still show up.
                if (!pending) {
                    pending=true;
                    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,NSEC_PER_SEC),dispatch_get_global_queue(QOS_CLASS_UTILITY,0),^{ this->print(); });
                }
                return;
            }
        }
        print();
    }
    void print() {
        std::string line; char part[96];
        {
            std::lock_guard<std::mutex> g(lock);
            const double now=bs_now_ms();
            printed=now; pending=false;
            snprintf(part,sizeof part," busy=%.0f",busy+(flying ? now-since : 0)); line=part;
            for (unsigned i=0;i<=(unsigned)BsStage::mixed;++i) if (stage[i].batches) {
                snprintf(part,sizeof part," %s=%llu/%.0f/%.0f",bs_stage_names[i],stage[i].batches,stage[i].gpu,stage[i].wall); line+=part;
            }
        }
        double ws,apps; bs_foreign_gpu_ms(ws,apps);
        fprintf(stderr,"[M5Lab] totals t=%.3f thermal=%d ws=%.0f apps=%.0f%s\n",NSDate.date.timeIntervalSince1970,
                bs_thermal_level(),ws,apps,line.c_str());
    }
};
static BsTotals &bs_totals() { static BsTotals *t=new BsTotals; return *t; } // outlives late handlers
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
        return bs_stage_names[(unsigned)stage];
    }
    // Always on. A gap between GPU and wall time points at paging or queueing, not
    // at the kernel, so report both together with the memory touched for the first time.
    void watch(id<MTLCommandBuffer> cb, unsigned ops) const {
        const char *name=label(stage);
        const double submit=bs_now_ms();
        const uint64_t mib=scratch>>20, fill=cleared>>20;
        const BsStage kind=stage;
        bs_totals().begin();
        [cb addCompletedHandler:^(id<MTLCommandBuffer> done){
            const double wall=bs_now_ms()-submit;
            bs_totals().end(kind,1000.*(done.GPUEndTime-done.GPUStartTime),wall);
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
