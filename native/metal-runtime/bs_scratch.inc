// PTX local addresses are thread-local scratch, never visible across kernels.
// The ray kernel reserves 3,088 bytes * 32 lanes * grid.x. A new shared Metal
// allocation for each input frame easily costs hundreds of GB per project in
// cumulative requests. Use a tracked private high-water buffer on each queue.
// No SDK pointers or persistent application state point into this storage.
static constexpr const char *bs_field_name=
    "_ZN6fusion12point_fusion22computeFieldDataKernelENS0_13FrameHashPoolEPNS0_8HashPoolEfbbb";
static constexpr const char *bs_ray_name=
    "_ZN6fusion12point_fusion23computeRayCastingKernelENS0_12DeviceParamsENS0_13FrameHashPoolEPNS0_8HashPoolEfPiNS_5ModelENS_9GPUOcTreeEbbbbbii";

// Called under ctx->lock. nil means use the original per-dispatch allocation.
static id<MTLBuffer> bs_fusion_scratch(BsMetalContext *ctx, BsStream &stream, uint64_t client,
                                      const BsKernel &k, uint64_t bytes) {
    if (k.owner_client_id!=client || !bytes ||
        !((k.local_bytes==3088 && k.param_total_bytes==448 && k.name==bs_ray_name) ||
          (k.local_bytes==128 && k.param_total_bytes==96 && k.name==bs_field_name))) return nil;
    if (getenv("BAMBUSCAN_DISABLE_FUSION_POOL")) return nil;
    // Stream zero may be used by a different client after a disconnect.
    if (stream.fusion_client!=client) stream.fusion_local=nil;
    if (stream.fusion_local && stream.fusion_local.length>=bytes) return stream.fusion_local;
    constexpr uint64_t MiB=1024ull*1024;
    static const uint64_t budget=std::min<uint64_t>(1536*MiB,NSProcessInfo.processInfo.physicalMemory/16);
    if (bytes>budget) return nil;
    uint64_t cap=bs_align_up_64(bytes,32*MiB);
    if (stream.fusion_local) {
        auto old=stream.fusion_local.length;
        cap=std::max(cap,bs_align_up_64(old+old/4,32*MiB));
    }
    uint64_t available=budget;
    for (const auto &kv:ctx->streams) {
        if (&kv.second==&stream || !kv.second.fusion_local) continue;
        if (available<kv.second.fusion_local.length) return nil;
        available-=kv.second.fusion_local.length;
    }
    cap=std::min<uint64_t>(cap,std::min<uint64_t>(available,ctx->device.maxBufferLength));
    if (cap<bytes) return nil;
    id<MTLBuffer> next=[ctx->device newBufferWithLength:cap options:MTLResourceStorageModePrivate];
    if (!next) return nil;
    // Encoded command buffers retain old allocations until completion, even on growth.
    stream.fusion_client=client;
    stream.fusion_local=next;
    fprintf(stderr,"[M5Lab] fusion scratch grow need=%llu capacity=%llu MiB\n",
            (unsigned long long)bytes,(unsigned long long)(cap/MiB));
    return next;
}
