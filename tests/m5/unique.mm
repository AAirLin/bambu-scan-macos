#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include <fstream>
#include <cassert>
static void submit(id<MTLCommandBuffer> cb) {
    [cb commit]; [cb waitUntilCompleted];
    if(cb.status!=MTLCommandBufferStatusCompleted){ NSLog(@"%@",cb.error); exit(2); }
}
int main(int argc,char**argv){ @autoreleasepool {
    BsMetalContext c{}; pthread_mutex_init(&c.lock,NULL); c.device=MTLCreateSystemDefaultDevice(); c.default_queue=[c.device newCommandQueue];
    c.streams[0].queue=c.default_queue; c.next_cmd_buf_tag=1;
    NSLog(@"device %@",c.device.name); assert(bs_unique_ready(&c)); int tests=0,ref=0;
    auto add=[&](int idx,size_t length){ BsSlab &s=c.slabs[idx]; s.mtl_buf=[c.device newBufferWithLength:length options:MTLResourceStorageModeShared]; assert(s.mtl_buf); s.gpu_va=s.mtl_buf.gpuAddress; s.size_bytes=length; return s.mtl_buf; };
    auto a=add(1,34000000), b=add(2,34000000), total=add(3,4096), tile=add(4,131072), dummy=add(5,65536);
    for(auto &t:bs_unique_types) {
        BsKernel k{}; k.name=t.name; k.param_total_bytes=64;
        std::vector<id<MTLComputePipelineState>> refs;
        for(int j=1;j<argc;j++) { @autoreleasepool {
            std::ifstream in(argv[j]); std::string src((std::istreambuf_iterator<char>(in)),{});
            if(src.find(k.name)==std::string::npos) continue;
            ParsedMslModule pm; assert(bs_parse_msl_module(src,pm)); auto unit=bs_build_unit_msl(pm,{k.name});
            NSError *err=nil; MTLCompileOptions *opts=[MTLCompileOptions new]; opts.languageVersion=MTLLanguageVersion3_2;
            auto lib=[c.device newLibraryWithSource:[NSString stringWithUTF8String:unit.c_str()] options:opts error:&err];
            auto f=[lib newFunctionWithName:[NSString stringWithUTF8String:t.name]];
            auto pso=f?[c.device newComputePipelineStateWithFunction:f error:&err]:nil;
            if(!pso){ NSLog(@"%@",err);return 3; } refs.push_back(pso);
        }}
        printf("stride=%u tile=%u reference libraries=%zu\n",4*t.words,t.tile,refs.size()); fflush(stdout);
        for(unsigned n:{1u,31u,32u,33u,97u,127u,128u,129u,191u,192u,193u,1023u,1024u,1025u,16385u,364610u,410144u,411027u,1000003u,2000003u})
        for(int mode:{0,1,2}) for(int alias:{0,1}) { @autoreleasepool {
            std::vector<unsigned> data(n*t.words),gold;
            for(unsigned i=0;i<n;i++) {
                unsigned *x=data.data()+i*t.words; unsigned key=mode==0?0:mode==1?i:(i/7)%13;
                x[0]=key/8; x[1]=key%8/4; x[2]=key%4; if(t.words==4)x[3]=~i;
                if(i==0||memcmp(x,x-t.words,12)) gold.insert(gold.end(),x,x+t.words);
            }
            auto dst=alias?a:b; unsigned len=n*t.words*4; unsigned nt=(n+t.tile-1)/t.tile;
            uint64_t args[]={a.gpuAddress+16,dst.gpuAddress+16,0,total.gpuAddress+4,n,tile.gpuAddress,nt,0};
            auto reset=[&](){memcpy((char*)a.contents+16,data.data(),len); memset(b.contents,0xa5,len+32); memset(total.contents,0xff,16);};
            auto check=[&](const char *what){unsigned count=((unsigned*)total.contents)[1];
                if(count!=gold.size()/t.words||memcmp((char*)dst.contents+16,gold.data(),gold.size()*4)) {
                    fprintf(stderr,"%s mismatch n=%u mode=%d alias=%d count=%u expected=%zu\n",what,n,mode,alias,count,gold.size()/t.words); exit(4);}
                assert(((unsigned*)total.contents)[0]==UINT_MAX&&((unsigned*)total.contents)[2]==UINT_MAX);
            };
            if(nt==1 && (n==97 || n==t.tile || n==1)) for(auto pso:refs){
                reset();auto cb=[c.default_queue commandBuffer]; auto e=[cb computeCommandEncoder];
                [e setComputePipelineState:pso]; [e setBytes:args length:64 atIndex:0];
                for(int i=1;i<6;i++) [e setBuffer:dummy offset:0 atIndex:i];
                for(auto &kv:c.slabs) [e useResource:kv.second.mtl_buf usage:MTLResourceUsageRead|MTLResourceUsageWrite];
                [e setThreadgroupMemoryLength:16384 atIndex:0];[e dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)]; [e endEncoding];submit(cb);check("original"); ++ref;
            }
            reset(); auto cb=[c.default_queue commandBuffer]; BsBatchLaunchOp op{}; op.grid_x=nt; op.block_x=64; op.grid_y=op.grid_z=op.block_y=op.block_z=1;op.param_bytes_len=64;
            assert(bs_encode_unique(&c,cb,k,&op,(uint8_t*)args)); submit(cb); check("native"); ++tests;
            if(n>1000000&&mode==2) printf("  n=%u alias=%d GPU=%.3fms\n",n,alias,(cb.GPUEndTime-cb.GPUStartTime)*1000);
            if(n==16385) {
                reset(); c.kernels[42]=k; op.kernel_handle=42; op.kind=BS_BATCH_OP_LAUNCH;
                struct Batch { BsBatchHeader h; BsBatchLaunchOp op; uint64_t p[8]; } batch={};
                batch.h.op_count=1; batch.h.sync_after=1; batch.op=op; memcpy(batch.p,args,64);
                BsMsgHeader h={},out={};h.cmd=BS_CMD_LAUNCH_BATCH;uint8_t* payload=nullptr; int fd=-1;
                uint64_t hits=c.unique_hits;
                assert(!bs_metal_handle_request(&c,&h,(uint8_t*)&batch,sizeof(batch),&out,&payload,&fd));
                assert(out.status==BS_OK && c.unique_hits==hits+1);check("batch");
            }
            op.grid_x++;assert(!bs_encode_unique(&c,nil,k,&op,(uint8_t*)args));
        }}
    }
    printf("PASS native=%d original=%d\n",tests,ref); return 0;
}}
