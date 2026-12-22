#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include <cassert>
#include <random>
#include <numeric>
using Vec=std::vector<uint64_t>;
static double median(std::vector<double> v){std::sort(v.begin(),v.end());return v.at(v.size()/2);}
int main(){ @autoreleasepool {
    BsMetalContext c{}; pthread_mutex_init(&c.lock,NULL); c.device=MTLCreateSystemDefaultDevice();
    c.default_queue=[c.device newCommandQueue];c.streams[0].queue=c.default_queue;c.next_cmd_buf_tag=1;
    NSLog(@"%@",c.device.name);assert(bs_radix_ready(&c));
    auto add=[&](unsigned index,size_t len){auto &s=c.slabs[index];s.mtl_buf=[c.device newBufferWithLength:len options:MTLResourceStorageModeShared];
        assert(s.mtl_buf);s.gpu_va=s.mtl_buf.gpuAddress;s.size_bytes=len;return s.mtl_buf;};
    const uint32_t lengths[]={32,16,80}, blocks[]={128,256,384}, nargs[]={6,1,12};
    for(int i=0;i<3;++i){auto &k=c.kernels[i+1]; k.param_total_bytes=lengths[i]; k.name=bs_radix_names[i];assert(bs_radix_kind(k.name)==i);assert(bs_radix_kind(k.name+"X")==-1);}
    const size_t cap=2000100*8;
    auto a=add(1,cap*2), b=add(2,cap), temp=add(3,1024*1024);
    std::mt19937_64 rnd(123);unsigned total=0,checks=0;
    auto run=[&](unsigned n, unsigned begin, unsigned end, unsigned mode, bool bench, unsigned tile=3840){ @autoreleasepool {
        const unsigned passes=(end-begin+7)/8, grid=(n+tile-1)/tile;
        bool together=(mode%2==1); uint64_t addr[]={a.gpuAddress+16,(together?a.gpuAddress+cap:b.gpuAddress)+16};
        uint64_t *mem[]={(uint64_t*)a.contents+2,(together?(uint64_t*)a.contents+cap/8:(uint64_t*)b.contents)+2};
        uint64_t bins=temp.gpuAddress+32,ctr=bins+8192+32,flags=ctr+64;
        Vec data(n);for(unsigned i=0;i<n;++i){uint64_t x=rnd();data[i]=mode==0?x:mode==1?~0ull:mode==2?((x&0xffffffff00000000ull)|(i%3)):mode==3?n-i:((x%17)<<begin);}
        auto gold=data;uint64_t mask=(~0ull)>>(64-(end-begin));
        std::stable_sort(gold.begin(),gold.end(),[&](uint64_t x,uint64_t y){return ((x>>begin)&mask)<((y>>begin)&mask);});
        std::vector<uint32_t> expected(256*passes);
        for(unsigned j=0;j<passes;j++){
            unsigned bit=begin+j*8,bits=std::min(8u,end-bit);auto *h=expected.data()+256*j;
            for(uint64_t x:data) ++h[(x>>bit)&((1u<<bits)-1)];
            std::exclusive_scan(h,h+256,h,0u);
        }
        std::vector<uint8_t> batch(sizeof(BsBatchHeader));unsigned ops=0;
        auto push=[&](const void* p,size_t n){ auto *s=(const uint8_t*)p; batch.insert(batch.end(),s,s+n); };
        auto clear=[&](uint64_t addr,uint64_t len){ BsBatchMemsetOp op={BS_BATCH_OP_MEMSET,0,addr,len};push(&op,sizeof(op));ops++;};
        auto launch=[&](int kind,unsigned g,const void *p){BsBatchLaunchOp op={BS_BATCH_OP_LAUNCH,g,1,1,blocks[kind],1,1,0,(uint64_t)kind+1,lengths[kind],nargs[kind]};push(&op,sizeof(op));push(p,lengths[kind]);ops++;};
        clear(ctr,passes*4);clear(bins,1024*passes);
        BsRadixHist hist={bins,addr[0],n,begin,end,0};launch(0,10,&hist);
        uint64_t sum[]={bins,0};launch(1,passes,sum);
        for(unsigned j=0;j<passes;++j) {
            clear(flags,1024*grid);
            unsigned bit=begin+8*j,bits=std::min(8u,end-bit);
            BsRadixPass p={flags,ctr+4*j,0,bins+1024*j,addr[!(j&1)],addr[j&1],0,0,n,bit,bits,0};
            launch(2,grid,&p);
        }
        BsBatchHeader header={0,ops,0};memcpy(batch.data(),&header,sizeof(header));
        if(passes==4) assert(batch.size()==816);
        std::vector<double> gpu[2],wall[2];
        for(int turn=0;turn<(bench?48:1);++turn) { @autoreleasepool {
            unsigned direct=turn%2;
            for(auto p:mem) memset(p-2,0xa5,n*8+32);
            memcpy(mem[0],data.data(),n*8);memset(temp.contents,0xff,1024*1024);
            double t0=bs_now_ms();auto hits=c.radix_hits;
            id<MTLCommandBuffer> cb=nil;
            if(!direct){
                BsMsgHeader h={},out={};h.cmd=BS_CMD_LAUNCH_BATCH;uint8_t* reply=nullptr;int fd=-1;
                assert(!bs_metal_handle_request(&c,&h,batch.data(),batch.size(),&out,&reply,&fd));
                assert(out.status==BS_OK); cb=c.streams[0].last_cmd_buf;
            } else {
                // Direct Metal encoding of exactly the same operations, without batch dispatch.
                cb=[c.default_queue commandBuffer];id<MTLBuffer> scratch=nil;size_t off=sizeof(header);
                id<MTLBlitCommandEncoder> blit=nil;
                while(off<batch.size()){
                    auto *buf=batch.data()+off;uint32_t kind;memcpy(&kind,buf,4);
                    if(kind==BS_BATCH_OP_MEMSET){
                        BsBatchMemsetOp op;memcpy(&op,buf,sizeof(op));off+=sizeof(op);
                        if(!blit) blit=[cb blitCommandEncoder];
                        [blit fillBuffer:temp range:NSMakeRange(op.dst_gpu_va-temp.gpuAddress,op.count_bytes) value:0];
                    }else{
                        if(blit){[blit endEncoding];blit=nil;}
                        BsBatchLaunchOp op;memcpy(&op,buf,sizeof(op));off+=sizeof(op);
                        assert(bs_encode_radix(&c,cb,0,op.kernel_handle-1,c.kernels[op.kernel_handle],&op,batch.data()+off,scratch)==BS_OK);
                        off+=op.param_bytes_len;
                    }
                }
                [cb commit];
            }
            assert(c.radix_hits==hits+passes);[cb waitUntilCompleted];
            double ms=bs_now_ms()-t0;
            if(cb.status!=MTLCommandBufferStatusCompleted){NSLog(@"%@",cb.error);exit(3);}
            if(turn>=6){gpu[direct].push_back((cb.GPUEndTime-cb.GPUStartTime)*1000);wall[direct].push_back(ms);}
            auto *binsOut=(uint32_t*)temp.contents+8;
            assert(!memcmp(binsOut,expected.data(),passes*1024));
            assert(binsOut[-1]==UINT32_MAX && binsOut[passes*256]==UINT32_MAX);
            for(unsigned j=0;j<passes;++j)assert(((uint32_t*)temp.contents)[(ctr-temp.gpuAddress)/4+j]==grid);
            for(auto p:mem)assert(p[-1]==0xa5a5a5a5a5a5a5a5ull && p[n]==p[-1]);
            auto got=mem[passes%2];
            if(memcmp(got,gold.data(),8*n)){
                auto idx=std::mismatch(gold.begin(),gold.end(),got).first-gold.begin();
                fprintf(stderr,"mismatch n=%u mode=%u range=%u:%u at %ld expected=%llx got=%llx\n",n,mode,begin,end,idx,gold[idx],got[idx]);exit(4);
            }
            checks++;
        }}
        if(bench)printf("n=%u grid=%u bits=[%u,%u) bytes=%zu median21 batch_gpu=%.4fms direct_gpu=%.4fms batch_wall=%.4fms direct_wall=%.4fms\n",n,grid,begin,end,batch.size(),median(gpu[0]),median(gpu[1]),median(wall[0]),median(wall[1]));
        total++;
    }};
    run(64001,0,30,0,true);
    for(unsigned n:{1u,31u,32u,33u,127u,128u,129u,255u,256u,257u,1023u,1024u,1025u,3839u,3840u,3841u,32768u,32769u,61441u,65280u})
        for(int mode=0;mode<5;mode++){
            run(n,0,32,mode,false);run(n,27,42,mode,false);run(n,63,64,mode,false);
        }
    // Windows SDK host tiling, observed 112501 keys in 20 x 384 threads.
    for(unsigned n:{5759u,5760u,5761u,92161u,97920u,109441u,115200u,364610u,410144u,411027u,1000003u,2000003u}){
        run(n,32,64,0,false,5760);run(n,32,64,1,false,5760);
    }
    run(93739,32,64,0,true,5760);run(112501,32,64,0,true,5760);
    run(112474,32,64,0,true,5760);run(41129,32,64,0,true,5760);
    run(64001,0,32,2,true);run(1000003,0,64,0,true);
    run(411027,32,64,0,true,5760);run(1000003,32,64,0,true,5760);run(2000003,32,64,0,true,5760);
    // Invalid dimensions, overlaps, unsupported portion, cross-client references must never dispatch.
    BsBatchLaunchOp op={BS_BATCH_OP_LAUNCH,1,1,1,384,1,1,0,3,80,12};
    BsRadixPass p={0,temp.gpuAddress,0,temp.gpuAddress+32,b.gpuAddress,a.gpuAddress,99,0,1,0,8,0};
    id<MTLBuffer> scratch=nil;
    auto reject=[&](uint64_t client=0){assert(bs_encode_radix(&c,nil,client,2,c.kernels[3],&op,(uint8_t*)&p,scratch)==BS_ERR_INVALID_ARGUMENT);};
    reject(1);op.block_x=128;reject();op.block_x=384;op.grid_x=2;reject();op.grid_x=1;
    p.bits=9;reject();p.bits=8;p.next=p.bins;reject();p.next=0;p.dst=p.src;reject();p.dst=b.gpuAddress+b.length;reject();
    printf("PASS radix cases=%u verified_submissions=%u passes=%llu negative=7\n",total,checks,c.radix_hits);
    return 0;
}}
