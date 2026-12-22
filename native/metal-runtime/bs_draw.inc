// Bambu Scan 01.00.00.50: the two rasterizers use a packed depth:RGBA word.
// The general PTX CAS translation locks one of 4096 stripes and retries. Here the
// only use of the returned word is to retry if the new unsigned depth is smaller.
// Replace just these six loops, NOT arbitrary atomicCAS operations. This is gated
// on both the exact translation and the module ABI. Keep the cache source intact.
static constexpr const char *bs_draw_names[] = {
    "_Z17lanchDrawVertices9ColorModePP8VerticesPPhiiN6Shader7UniformEN7Texture11FrameBufferEfPi",
    "_Z20lanchDrawPolygonMesh9ColorModePP8VerticesPPhiPP11PolygonMeshiiiN6Shader7UniformEN7Texture11FrameBufferEPi"
};
static constexpr unsigned bs_draw_bytes[] = {736,752};
static bool bs_draw_rewrite(std::string &source) {
    if (source.size()!=481712 || bs_sha256_hex((const uint8_t*)source.data(),source.size(),nullptr,nullptr)
        != "d5aae4c609ab632ec136b55951ce3209a266894b38ab8ebda3b6ea734371bdec") return false;
    std::string s=source;
    for (auto name:bs_draw_names) {
        auto pos=s.find(std::string("kernel void ")+name+"(\n");
        if(pos==std::string::npos) return false;
        s.insert(s.find('\n',pos)+1,name==bs_draw_names[0] ?
            "    device ulong* bs_prior [[buffer(7)]], constant uint& bs_defer [[buffer(8)]],\n" :
            "    device const ulong* bs_prior [[buffer(7)]],\n");
    }
    struct Site {unsigned base, addr, oldval, packed, next;};
    // Registers in this one translation. Both outcomes of the old CAS loop
    // have the same continuation, except for an early return at the point tail.
    const Site sites[]={{2,30,66,25,0},{2,26,65,25,24},{4,81,233,83,61},
                        {4,76,232,78,71},{4,147,254,149,38},{4,142,253,144,48}};
    for(auto &site:sites) {
        auto reg=[](unsigned n){return "_r__rd"+std::to_string(n);};
        auto addr=reg(site.addr), old=reg(site.oldval), packed=reg(site.packed);
        std::string load="{ ulong _la = ("+addr+"); "+old+" = _ptx_read_bytes_dev<ulong>((device const uchar*)(_la & ~_BS_PTR_TAG_MASK)); }";
        auto loc=s.find(load);
        if(loc==std::string::npos) return false;
        // Never mix non-atomic reads of the live render target with atomic_min.
        // Preserve the STRICT test against a prior draw, including equal depth.
        s.replace(loc,load.size(),old+" = bs_prior[("+addr+" - "+reg(site.base)+") >> 3];");
        std::string cas="_ptx_atom64_dev(_ptx_ctx, (device uchar*)(("+addr+") & ~_BS_PTR_TAG_MASK), 10, "+old+", "+packed+");";
        auto at=s.find(cas,loc); if(at==std::string::npos) return false;
        auto begin=s.rfind("while (true) {",at); if(begin==std::string::npos || begin<=loc) return false;
        size_t end=s.find('{',begin),level=0;
        do { if(end>=s.size()) return false; if(s[end]=='{') ++level; if(s[end]=='}') --level; ++end; } while(level);
        if(end<=at+cas.size()) return false;
        // A same-dispatch tie may select any frontmost fragment. Choose the
        // smaller packed color deterministically and never separate RGB from Z.
        auto update="atomic_min_explicit((device atomic_ulong*)"+addr+", "+packed+", memory_order_relaxed);";
        if(site.next) update+=" _bb = "+std::to_string(site.next)+"u;";
        s.replace(begin,end-begin,update);
    }
    if(s.find("_ptx_atom64_dev(_ptx_ctx,")!=std::string::npos) return false;
    const auto at=s.find("        _r__p88 = ((((int)(_r__r68))) < (2));");
    if (at==std::string::npos) return false;
    s.insert(at,bs_stamp_scatter);
    source.swap(s);return true;
}

static bool bs_draw_specialize(id<MTLDevice> device, std::string &source, std::vector<BsKernel> &kernels) {
    if (getenv("BAMBUSCAN_DISABLE_NATIVE_DRAW") || kernels.size()!=5 ||
        ![device supportsFamily:MTLGPUFamilyApple9]) return false;
    BsKernel *found[2]={};
    for(auto &k:kernels) for(unsigned i=0;i<2;++i) {
        if(k.name!=bs_draw_names[i] || k.msl_name!=k.name) continue;
        if(found[i] || !k.compile_ok || k.param_total_bytes!=bs_draw_bytes[i]) return false;
        found[i]=&k;
    }
    if(!found[0] || !found[1] || !bs_draw_rewrite(source)) return false;
    for(unsigned i=0;i<2;++i) {found[i]->native_draw=i+1; found[i]->uses_locks=0;}
    fprintf(stderr,"[M5Lab] native draw ready: point+mesh, 6 depth CAS loops -> atomic_min(ulong)\n");
    return true;
}

// A tracked queue-local buffer holds either the original layer (direct draw)
// or two new layers (deferred draw). Never read back or modify the vertices.
static uint32_t bs_prepare_draw(BsMetalContext *ctx, uint64_t client, BsStream &stream,
    id<MTLCommandBuffer> cb, const BsKernel &k, const BsBatchLaunchOp *op, const uint8_t *p, BsStamp &stamp) {
    const unsigned kind=k.native_draw-1;
    if(kind>1 || k.owner_client_id!=client || op->param_bytes_len!=bs_draw_bytes[kind] ||
        k.name!=bs_draw_names[kind]) return BS_ERR_INVALID_ARGUMENT;
    unsigned w,h,n; uint64_t va; unsigned frame=kind?696:680;
    memcpy(&w,p+frame+4,4);memcpy(&h,p+frame+8,4);memcpy(&va,p+frame+32,8);
    memcpy(&n,p+(kind?40:24),4);
    if(!w || !h || (va&7) || va>>56 || uint64_t(w)*h>INT32_MAX) return BS_ERR_INVALID_ARGUMENT;
    const uint64_t bytes=uint64_t(w)*h*8;
    id<MTLBuffer> src=nil; uint64_t off=0;
    for(auto &kv:ctx->slabs) {
        auto &s=kv.second;
        if(s.owner_client_id!=client || va<s.gpu_va || bytes>s.size_bytes || va-s.gpu_va>s.size_bytes-bytes) continue;
        src=s.mtl_buf;off=va-s.gpu_va;break;
    }
    if(!src || off+bytes>src.length) return BS_ERR_INVALID_ARGUMENT;
    float diameter=0;
    if (!kind) memcpy(&diameter,p+720,sizeof(diameter));
    bool defer=!kind && diameter>=2.5f && n>=250000 && uint64_t(n)*16>=uint64_t(w)*h && w<=16384 && h<=16384 &&
               bytes<=128ull*1024*1024 && bs_stamp_ready(ctx);
    if (defer && (!stream.draw_prior || stream.draw_prior.length<2*bytes)) {
        auto layers=[ctx->device newBufferWithLength:2*bytes options:MTLResourceStorageModePrivate];
        if (layers) stream.draw_prior=layers;
        else defer=false;
    }
    if(!stream.draw_prior || stream.draw_prior.length<bytes) {
        stream.draw_prior=[ctx->device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
        if(!stream.draw_prior) return BS_ERR_OUT_OF_MEMORY;
    }
    id<MTLBlitCommandEncoder> blit=[cb blitCommandEncoder];
    if(!blit) return BS_ERR_METAL_ERROR;
    if (defer) {
        [blit fillBuffer:stream.draw_prior range:NSMakeRange(0,2*bytes) value:255];
        stamp.target=src;stamp.offset=off;stamp.size[0]=w;stamp.size[1]=h;
    } else {
        [blit copyFromBuffer:src sourceOffset:off toBuffer:stream.draw_prior destinationOffset:0 size:bytes];
    }
    [blit endEncoding];
    auto hit=++ctx->draw_count[kind];
    if(hit<=2 || !(hit&(hit-1)) || (kind==0 && n>=360000 && !ctx->draw_360k)) {
        fprintf(stderr,"[M5Lab] native draw %s hit=%llu elements=%u viewport=%ux%u grid=%u stamp=%d\n",
                kind?"mesh":"point",(unsigned long long)hit,n,w,h,op->grid_x,defer);
        if(!kind && n>=360000) ctx->draw_360k=true;
    }
    return BS_OK;
}
