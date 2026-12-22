// Offline point-render regression. Only uses the local user's matching cache.
#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include <fstream>
#include <cassert>
#include <random>
#include <chrono>
#include <cmath>

static constexpr int W=2940, H=1530;
static constexpr size_t pixels=size_t(W)*H;
struct Vertex {float x,y,z;uint32_t xy=0, nz=0x3c00, flags=8;};
struct Packet {BsBatchHeader h; BsBatchLaunchOp op; uint8_t p[736];};
static_assert(sizeof(Vertex)==24 && sizeof(Packet)==800);
static uint32_t bits(float x){uint32_t b;memcpy(&b,&x,4);return b;}
static double quantile(std::vector<double> v,double p){std::sort(v.begin(),v.end());return v.at(size_t(ceil(v.size()*p))-1);}
static id<MTLComputePipelineState> compile(id<MTLDevice> d, const std::string &s, const char *name){
    ParsedMslModule pm;assert(bs_parse_msl_module(s,pm));auto unit=bs_build_unit_msl(pm,{name});
    NSError *err=nil;MTLCompileOptions *opts=[MTLCompileOptions new]; opts.languageVersion=MTLLanguageVersion3_2;
    auto lib=[d newLibraryWithSource:[NSString stringWithUTF8String:unit.c_str()] options:opts error:&err];
    auto f=[lib newFunctionWithName:[NSString stringWithUTF8String:name]];
    auto pso=f?[d newComputePipelineStateWithFunction:f error:&err]:nil;
    if(!pso){NSLog(@"%@",err);exit(3);}return pso;
}
// Optional local fixture: exactly six little-endian floats per vertex. No file is stored.
static std::vector<Vertex> read_xyz(const char *path){
    std::ifstream in(path,std::ios::binary); assert(in); std::string line; unsigned n=0,props=0;
    while(std::getline(in,line) && line!="end_header") {
        if(line.find("element vertex ")==0)n=std::stoul(line.substr(15));
        if(line.find("property float ")==0)props++;
    }
    assert(n && n<=2000003 && props==6 && line=="end_header"); std::vector<Vertex> v(n);
    float scaleX=1,scaleY=1,scaleZ=1;
    for(auto &x:v){float a[6];in.read((char*)a,sizeof a);assert(in);
        assert(std::isfinite(a[0]) && std::isfinite(a[1]) && std::isfinite(a[2]));
        x.x=a[0];x.y=a[1];x.z=a[2];
        scaleX=std::max(scaleX,fabsf(x.x));scaleY=std::max(scaleY,fabsf(x.y));scaleZ=std::max(scaleZ,fabsf(x.z));
    }
    // Fit to the test viewport; +Z normals. Not the scanner's own camera.
    auto scale=std::min((W/2-3)/scaleX,(H/2-3)/scaleY);
    for(auto &x:v){x.x=roundf(x.x*scale)/2048;x.y=roundf(x.y*scale)/1024;x.z=roundf(x.z*(4000/scaleZ))/4096;}
    assert(in.peek()==EOF);return v;
}
int main(int argc,char **argv){@autoreleasepool {
    assert(argc==2);std::ifstream in(argv[1]);std::string orig((std::istreambuf_iterator<char>(in)),{});
    auto source=orig;assert(bs_draw_rewrite(source));auto changed=orig;changed.back()^=1;
    assert(!bs_draw_rewrite(changed));assert(!bs_draw_rewrite(source));
    BsMetalContext c{}; pthread_mutex_init(&c.lock,nullptr);c.device=MTLCreateSystemDefaultDevice();
    assert([c.device supportsFamily:MTLGPUFamilyApple9]);c.default_queue=[c.device newCommandQueue];
    c.streams[0].queue=c.default_queue;c.next_cmd_buf_tag=1;
    auto add=[&](unsigned index,size_t len){auto &s=c.slabs[index];s.mtl_buf=[c.device newBufferWithLength:len options:MTLResourceStorageModeShared];
        assert(s.mtl_buf);s.gpu_va=s.mtl_buf.gpuAddress;s.size_bytes=len;return s.mtl_buf;};
    auto vb=add(1,2000003*sizeof(Vertex)), table=add(2,4096), fb=add(3,8*(pixels+4));
    c.dummy_const_buf=c.dummy_surfaces_buf=add(4,65536);c.locks_buf=add(5,65536);
    auto pso=compile(c.device,source,bs_draw_names[0]), base=compile(c.device,orig,bs_draw_names[0]); assert(compile(c.device,source,bs_draw_names[1]));
    const char *names[]={"_Z23ClearRenderTargetKernelPyyi","_Z24UnpackRenderTargetKernelPyPhPfii",
                         "_Z31UnpackRenderTargetSurfaceKernelPKyyyii"};
    for(int j=0;j<3;j++){
        auto &kernel=c.kernels[j+2];kernel.name=names[j];kernel.param_total_bytes=32;
        kernel.pso=compile(c.device,source,names[j]);
    }
    auto color=add(6,(pixels+8)*4), depth=add(7,(pixels+8)*4);
    // The actual live preview writes through two surface descriptors. Include
    // a padded pitch: the two 4-byte planes need not be tightly packed.
    constexpr unsigned stride=W+7;
    auto surfColor=add(8,(stride*H+8)*4),surfDepth=add(9,(stride*H+8)*4);
    auto surface=[&](id<MTLBuffer> dst,unsigned channels,unsigned format){
        auto buf=[c.device newBufferWithLength:sizeof(BsSurfaceDesc) options:MTLResourceStorageModeShared];
        *(BsSurfaceDesc*)buf.contents={uint64_t(dst.gpuAddress+16),W,H,1,stride*4,4,channels,format,0,0,0,2,0};
        c.surfaces[buf.gpuAddress]={buf.gpuAddress,0,buf};return uint64_t(buf.gpuAddress);
    };
    auto rgbaHandle=surface(surfColor,4,0),zHandle=surface(surfDepth,1,2);
    auto &k=c.kernels[1];k.name=bs_draw_names[0];k.param_total_bytes=736;
    *(uint64_t*)table.contents=vb.gpuAddress;
    auto out=(uint64_t*)fb.contents+2;auto v=(Vertex*)vb.contents;
    std::mt19937 rng(975); int count=0;
    auto run=[&](unsigned n,int size,int mode, unsigned frames, const Vertex *xyz=nullptr,int chain=0,bool split=false){@autoreleasepool {
        Packet q{};q.h={0,1,0};q.op={BS_BATCH_OP_LAUNCH,(n+255)/256,1,1,256,1,1,0,1,736,9};
        auto set=[&](int off,auto val){memcpy(q.p+off,&val,sizeof val);};
        set(8,uint64_t(table.gpuAddress));set(24,n);set(28,n);
        for(int off:{184,204,224,244,328,344,360,412,556,560,564,568})set(off,1.f);
        set(372,2048.f);set(384,W/2.f);set(392,1024.f);set(400,H/2.f);
        for(int i=184+407;i<=184+428;i+=3){q.p[i]=24;q.p[i+1]=48;q.p[i+2]=96;}
        set(684,W);set(688,H);set(712,uint64_t(fb.gpuAddress+16));set(720,float(size));
        std::vector<uint64_t> prior(pixels,UINT64_MAX);
        // Equal and closer fragments from an earlier layer must not be overwritten.
        if(!chain)for(unsigned i=0;i<pixels;i+=37)prior[i]=(uint64_t(bits(.5f))<<32)|0xffefefffu;
        auto gold=prior;
        for(unsigned i=0;i<n;i++){
            int x=mode==1?W/2:mode==2?(int)(rng()%64)+W/2:(int)(rng()%W);
            int y=mode==1?H/2:mode==2?(int)(rng()%64)+H/2:(int)(rng()%H);
            if((mode==0 || mode==4) && i<4){x=(i%2)*(W-1);y=(i/2)*(H-1);}
            if(mode==0 && i==4){x=37;y=0;}
            v[i]=xyz?xyz[i]:Vertex{(x-W/2)/2048.f,(y-H/2)/1024.f,i%5?float(int(rng()%8191)-4095)/4096:0.f};
            if(xyz){x=int(v[i].x*2048+W/2);y=int(v[i].y*1024+H/2);}
            int diameter=size;
            if (mode==4) {
                const unsigned levels[]={24,12,8,6,5,4,3,2};
                unsigned level=levels[i%8];
                v[i].flags=level;
                diameter=int(size*8.f/level+.5f);
            }
            uint32_t depth=bits((v[i].z+1.f)*.5f);
            for(int sy=y-diameter/2;sy<y-diameter/2+diameter;sy++)for(int sx=x-diameter/2;sx<x-diameter/2+diameter;sx++){
                if(unsigned(sx)>=W||unsigned(sy)>=H)continue;
                auto &word=gold[sy*W+sx];if(depth<(word>>32))word=(uint64_t(depth)<<32)|0xff603018u;
            }
        }
        // In addition to a throughput batch, model the observed SDK boundary:
        // three separate synchronous requests for clear, draw and surface output.
        // CPU reference work is outside the timed region in both cases.
        std::vector<std::vector<uint8_t>> requests;
        auto push=[&](const void *p,size_t len){
            auto &payload=requests.back();auto b=(const uint8_t*)p;payload.insert(payload.end(),b,b+len);
        };
        auto beginOp=[&] {
            if (!split && !requests.empty()) return;
            requests.emplace_back();
            q.h.op_count=(chain && !split)?3:1;
            push(&q.h,sizeof q.h);
        };
        auto extra=[&](unsigned handle,const uint64_t (&args)[4]){
            BsBatchLaunchOp op={BS_BATCH_OP_LAUNCH,unsigned((pixels+255)/256),1,1,256,1,1,0,handle,32,handle==2?3u:5u};
            if(handle==4){op.grid_x=(W+15)/16;op.grid_y=(H+15)/16;op.block_x=op.block_y=16;}
            beginOp();push(&op,sizeof op);push(args,32);
        };
        if(chain)extra(2,{uint64_t(fb.gpuAddress+16),UINT64_MAX,pixels,0});
        beginOp();push(&q.op,sizeof q.op);push(q.p,sizeof q.p);
        if(chain==2)extra(4,{uint64_t(fb.gpuAddress+16),rgbaHandle,zHandle,uint64_t(W)|(uint64_t(H)<<32)});
        if(chain==1)extra(3,{uint64_t(fb.gpuAddress+16),uint64_t(color.gpuAddress+16),uint64_t(depth.gpuAddress+16),uint64_t(W)|(uint64_t(H)<<32)});
        std::vector<double> gpu,wall;
        for(int turn=n<=256?-1:0;turn<int(frames);turn++){@autoreleasepool {
            k.native_draw=turn<0?0:1;k.pso=turn<0?base:pso;
            out[-1]=out[pixels]=0x12345678;
            auto dstC=chain==2?surfColor:color,dstZ=chain==2?surfDepth:depth;
            auto rgba=(uint32_t*)dstC.contents+4, z=(uint32_t*)dstZ.contents+4;
            if(chain){
                memset(out,0,pixels*8);memset(dstC.contents,0,dstC.length);memset(dstZ.contents,0,dstZ.length);
            }else memcpy(out,prior.data(),pixels*8);
            BsMsgHeader h={},r={};h.cmd=BS_CMD_LAUNCH_BATCH;uint8_t *reply=nullptr;int fd=-1;
            auto stamps=c.stamp_count;
            double elapsed=0;
            auto t=std::chrono::steady_clock::now();
            for (const auto &payload:requests) {
                assert(!bs_metal_handle_request(&c,&h,payload.data(),payload.size(),&r,&reply,&fd));
                assert(r.status==BS_OK);
                // Retain the command before the sync detaches the queue's strong reference.
                id<MTLCommandBuffer> cb=c.streams[0].last_cmd_buf;
                assert(cb);
                if (split) {
                    BsMsgHeader sync={};sync.cmd=BS_CMD_DEVICE_SYNC;
                    assert(!bs_metal_handle_request(&c,&sync,nullptr,0,&r,&reply,&fd));
                    assert(r.status==BS_OK && !c.streams[0].last_cmd_buf);
                } else [cb waitUntilCompleted];
                if (cb.status!=MTLCommandBufferStatusCompleted){NSLog(@"%@",cb.error);exit(2);}
                elapsed+=(cb.GPUEndTime-cb.GPUStartTime)*1000;
            }
            double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
            bool deferred=n>=250000 && n*16>=pixels && size>=3 && !getenv("BAMBUSCAN_DISABLE_STAMP");
            assert(c.stamp_count==stamps+deferred);
            if(deferred)
                assert(c.stamp_pso && c.streams[0].draw_prior.length>=pixels*16);
            if(turn>=0 && (frames<5||turn>=3)){gpu.push_back(elapsed);wall.push_back(ms);}
            assert(out[-1]==0x12345678 && out[pixels]==0x12345678);
            if(memcmp(out,gold.data(),pixels*8)){
                int errors=0;for(size_t j=0;j<pixels;j++)if(gold[j]!=out[j] && ++errors<=6)
                    fprintf(stderr,"%zu,%zu want=%016llx got=%016llx\n",j%W,j/W,gold[j],out[j]);
                fprintf(stderr,"FAIL n=%u size=%d mode=%d turn=%d errors=%d\n",n,size,mode,turn,errors);exit(4);
            }
            if(chain){
                const unsigned pitch=chain==2 ? stride : W;
                assert(!rgba[-1] && !rgba[pitch*H] && !z[-1] && !z[pitch*H]);
                for(unsigned y=0;y<H;y++)for(unsigned x=0;x<pitch;x++) {
                    unsigned j=y*pitch+x;
                    uint64_t want=x<W ? gold[y*W+x] : 0;
                    assert(rgba[j]==uint32_t(want) && z[j]==uint32_t(want>>32));
                }
            }
            count++;
        }}
        printf("%s n=%u size=%d mode=%d frames=%zu gpu_ms p50=%.3f p95=%.3f max=%.3f submit_wait_p50=%.3f submit_wait_p95=%.3f\n",split?"split+draw+surface":chain==2?"clear+draw+surface":chain?"clear+draw+unpack":"draw",n,size,mode,gpu.size(),quantile(gpu,.5),quantile(gpu,.95),quantile(gpu,1),quantile(wall,.5),quantile(wall,.95));fflush(stdout);
    }};
    run(256,1,0,2);run(256,3,0,2);run(256,4,0,2);
    run(256,3,0,2,nullptr,2);run(256,3,0,2,nullptr,2,true);
    if(auto path=getenv("BAMBU_TEST_PLY")){auto xyz=read_xyz(path);run(xyz.size(),3,3,33,xyz.data());run(xyz.size(),3,3,33,xyz.data(),true);run(xyz.size(),3,3,33,xyz.data(),2);run(xyz.size(),3,3,33,xyz.data(),2,true);}
    if(!getenv("BAMBU_TEST_LOCAL_ONLY")){
    run(364610,3,4,6);run(411027,4,0,6,nullptr,2);
    run(364610,3,0,13);run(411027,3,0,13);run(1000003,1,0,33);run(1000003,3,0,63);
    run(1000003,3,2,33);run(1000003,1,1,13);run(2000003,3,0,33);
    run(1000003,3,0,63,nullptr,true);run(2000003,3,0,33,nullptr,true);
    run(1000003,3,0,63,nullptr,2);run(2000003,3,0,33,nullptr,2);
    run(1000003,3,0,63,nullptr,2,true);run(2000003,3,0,33,nullptr,2,true);
    }
    printf("PASS draw: %d complete frame comparisons (%dx%d), prior layer + guards\n",count,W,H);
}}
