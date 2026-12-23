// Original translation vs thread-local stack, through BS_CMD_LAUNCH_BATCH.
// The SDK order is do_rsi -> deleteOutliers -> filter on one result table.
#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include <cassert>
#include <cmath>
#include <fstream>
#include <random>
struct F4 {float x,y,z,w;};
struct Node {float split;uint32_t offset;uint16_t count,dim;};
struct Box {F4 lo,hi;};
struct Tree {Box box;uint64_t nodes,ids,points;int32_t prims,count;};
static_assert(sizeof(Node)==12 && sizeof(Tree)==64);
static float axis(const F4 &p,int d){return d==0?p.x:d==1?p.y:p.z;}
static double quantile(std::vector<double> v,double p){std::sort(v.begin(),v.end());return v.at(size_t(ceil(v.size()*p))-1);}
static void build(std::vector<Node> &nodes,std::vector<uint32_t> &ids,const F4 *p,uint32_t at,uint32_t begin,uint32_t end){
    if(end-begin<=8){nodes[at]={0,begin,uint16_t(end-begin),0};return;}
    float lo[3]={INFINITY,INFINITY,INFINITY},hi[3]={-INFINITY,-INFINITY,-INFINITY};
    for(auto i=begin;i<end;i++)for(int d=0;d<3;d++){lo[d]=std::min(lo[d],axis(p[ids[i]],d));hi[d]=std::max(hi[d],axis(p[ids[i]],d));}
    int d=0;for(int j=1;j<3;j++)if(hi[j]-lo[j]>hi[d]-lo[d])d=j;
    auto mid=(begin+end)/2;
    std::nth_element(&ids[begin],&ids[mid],ids.data()+end,[&](auto a,auto b){return axis(p[a],d)<axis(p[b],d);});
    auto child=uint32_t(nodes.size());nodes.push_back({});nodes.push_back({});
    nodes[at]={axis(p[ids[mid]],d),child,0,uint16_t(d)};
    build(nodes,ids,p,child,begin,mid);build(nodes,ids,p,child+1,mid,end);
}
int main(int argc,char **argv){@autoreleasepool {
    assert(argc==4);BsMetalContext c{};pthread_mutex_init(&c.lock,nullptr);
    c.device=MTLCreateSystemDefaultDevice();assert(c.device);c.default_queue=[c.device newCommandQueue];
    c.streams[0].queue=c.default_queue;c.next_cmd_buf_tag=1;
    unsigned slab=0;
    auto add=[&](size_t len){auto &s=c.slabs[++slab];s.mtl_buf=[c.device newBufferWithLength:len options:MTLResourceStorageModeShared];
        assert(s.mtl_buf);s.gpu_va=s.mtl_buf.gpuAddress;s.size_bytes=len;return s.mtl_buf;};
    c.dummy_const_buf=c.dummy_surfaces_buf=add(65536);c.locks_buf=add(65536);
    // --- source, ABI and structure gates
    for(int f=0;f<3;f++){
        std::ifstream in(argv[f+1],std::ios::binary);assert(in);
        std::string source((std::istreambuf_iterator<char>(in)),{});
        const auto &m=bs_stack_modules[f];std::vector<BsKernel> ks(m.kernels);
        for(unsigned i=0;i<m.count;i++){auto &k=ks[i];auto &a=m.abi[i];k={};k.name=k.msl_name=a.name;k.compile_ok=1;
            k.param_total_bytes=a.params;k.static_shared_bytes=a.shared;k.local_bytes=a.local;}
        assert(bs_stack_match(c.device,source,ks)==&m);
        source.back()^=1;assert(!bs_stack_match(c.device,source,ks));source.back()^=1;
        setenv("BAMBUSCAN_DISABLE_KD_STACK","1",1);assert(!bs_stack_match(c.device,source,ks));unsetenv("BAMBUSCAN_DISABLE_KD_STACK");
        ks[0].param_total_bytes--;assert(!bs_stack_match(c.device,source,ks));ks[0].param_total_bytes++;
        ks[0].local_bytes+=16;assert(!bs_stack_match(c.device,source,ks));ks[0].local_bytes-=16;
        ks[0].uses_dyn_shared=1;assert(!bs_stack_match(c.device,source,ks));ks[0].uses_dyn_shared=0;
        ParsedMslModule pm;assert(bs_parse_msl_module(source,pm));
        for(unsigned i=0;i<m.count;i++){
            const auto &a=m.abi[i];auto unit=bs_build_unit_msl(pm,{a.name});
            for(auto drift:{"_ptx_ld_generic<uint>(x,y);","_ptx_atom32_gen(x,y);","helper(_ptx_ctx, 1);","x=_ptx_ctx.lmem;",
                            "x=_ptx_read_bytes_dev<uint>(_ptx_ctx.lmem + 4);","y=_cparams;"}){
                auto bad=unit+"\n"+drift+"\n";auto same=bad;assert(!bs_stack_rewrite(bad,a) && bad==same);
            }
            auto fast=unit;assert(bs_stack_rewrite(fast,a));
            auto start=fast.find("kernel void ");
            assert(fast.compare(0,start,unit,0,start)==0);
            for(auto token:{"_ptx_gtid * ","_ptx_ctx.lmem +"})assert(fast.find(token,start)==std::string::npos);
            // Undo the substitution: every other byte is the original program.
            auto undo=fast;auto sub=[&](const std::string &x,const std::string &y){for(size_t j=start;(j=undo.find(x,j))!=std::string::npos;j+=y.size())undo.replace(j,x.size(),y);};
            sub("_bytes_thr<","_bytes_dev<");sub("bs_stack +","_ptx_ctx.lmem +");
            sub("_ptx_lmem = _ptx_lmem_pool;\n    alignas(16) thread uchar bs_stack["+std::to_string(a.local)+"];",
                "_ptx_lmem = _ptx_lmem_pool + _ptx_gtid * "+std::to_string(a.local)+"ul;");
            assert(undo==unit);assert(!bs_stack_rewrite(fast,a));
            // Second step, for the radius search only: the spatial order.
            const bool order=bs_order_rewrite(fast,a.name);assert(order==(f==0 && i==0));
            if(order){auto same=fast;assert(!bs_order_rewrite(fast,a.name) && same==fast);
                auto bad=unit+"\nx=_ptx_ctx.lid;";same=bad;assert(!bs_order_rewrite(bad,a.name) && bad==same);}
            // Same compile path as the engine. Handles: 10*module+2*kernel+variant.
            for(int v=0;v<2;v++){
                BsKernel k=ks[i];k.fusion_stack=k.kd_stack=v;k.kd_order=v&&order;k.handle=1+10*f+2*i+v;
                BsCompileUnit u{};u.msl_source=v?fast:unit;if(v)u.fallback_msl=unit;
                bool hit=true,dirty=false;std::string err;std::vector<BsKernel*> ptr{&k};
                bs_compile_unit_psos(c.device,u,{},ptr,nil,false,false,hit,dirty,err);
                if(!k.pso){fprintf(stderr,"%s\n",err.c_str());return 3;}
                assert(k.kd_stack==bool(v) && k.pso.maxTotalThreadsPerThreadgroup>=256);
                c.kernels[k.handle]=k;
            }
        }
    }
    // --- the order is a permutation for ordinary, clustered, NaN and infinite points
    for(int kind=0;kind<4;kind++){
        const unsigned n=70001+kind*1024,start=kind*3;auto pts=add((n+start)*16);auto P=(F4*)pts.contents;std::mt19937 rng(kind);std::uniform_real_distribution<float> u(-50,50);
        for(unsigned i=0;i<n+start;i++){P[i]={u(rng),u(rng),kind==1?0:u(rng),NAN};if(kind==2 && i%3==0)P[i].y=i%2?NAN:INFINITY;if(kind==3)P[i]={7,7,7,0};}
        std::vector<uint8_t> a(128);const uint64_t va=pts.gpuAddress;memcpy(a.data(),&start,4);memcpy(a.data()+16,&va,8);memcpy(a.data()+116,&n,4);
        BsBatchLaunchOp op={BS_BATCH_OP_LAUNCH,(n+255)/256,1,1,256,1,1,0,0,128,9};uint32_t count=0;
        auto cb=[c.default_queue commandBuffer];auto key=bs_encode_order(&c,cb,&op,a.data(),count);assert(key && count==n);
        auto out=[c.device newBufferWithLength:n*8 options:MTLResourceStorageModeShared];auto e=[cb blitCommandEncoder];
        [e copyFromBuffer:key sourceOffset:0 toBuffer:out destinationOffset:0 size:n*8];[e endEncoding];[cb commit];[cb waitUntilCompleted];assert(cb.status==MTLCommandBufferStatusCompleted);
        std::vector<uint8_t> seen(n);auto q=(uint32_t*)out.contents;double step=0,before=0;
        for(unsigned i=0;i<n;i++){assert(q[2*i]<n && !seen[q[2*i]]++);assert(!i || q[2*i-1]<=q[2*i+1]);
            if(i && kind<2){auto d=[&](unsigned x,unsigned y){auto A=P[start+x],B=P[start+y];return hypotf(hypotf(A.x-B.x,A.y-B.y),A.z-B.z);};step+=d(q[2*i],q[2*i-2]);before+=d(i,i-1);}}
        if(kind<2)assert(step*8<before);                                      // and it is spatially coherent
        op.grid_x--;assert(!bs_encode_order(&c,cb,&op,a.data(),count));op.grid_x++;                  // slots must cover all points
        const unsigned big=n+1;memcpy(a.data()+116,&big,4);assert(!bs_encode_order(&c,cb,&op,a.data(),count)); // outside the allocation
        c.slabs.erase(slab--);
    }
    // --- execution
    auto run=[&](uint64_t handle,unsigned n,const std::vector<uint8_t> &p,double *gpu){@autoreleasepool {
        std::vector<uint8_t> b(sizeof(BsBatchHeader)+sizeof(BsBatchLaunchOp)+p.size());
        BsBatchHeader h={0,1,0};BsBatchLaunchOp op={BS_BATCH_OP_LAUNCH,(n+255)/256,1,1,256,1,1,0,handle,uint32_t(p.size()),9};
        memcpy(b.data(),&h,sizeof h);memcpy(b.data()+sizeof h,&op,sizeof op);memcpy(b.data()+sizeof h+sizeof op,p.data(),p.size());
        BsMsgHeader q={},r={};q.cmd=BS_CMD_LAUNCH_BATCH;uint8_t *reply=nullptr;int fd=-1;
        double t=bs_now_ms();
        assert(!bs_metal_handle_request(&c,&q,b.data(),b.size(),&r,&reply,&fd));assert(r.status==BS_OK);
        id<MTLCommandBuffer> cb=c.streams[0].last_cmd_buf;[cb waitUntilCompleted];
        if(cb.status!=MTLCommandBufferStatusCompleted){NSLog(@"%@",cb.error);exit(2);}
        *gpu=1000*(cb.GPUEndTime-cb.GPUStartTime);return bs_now_ms()-t;
    }};
    auto pack=[](std::vector<uint8_t> &p,size_t off,auto v){memcpy(p.data()+off,&v,sizeof v);};
    unsigned compared=0;
    auto scene=[&](unsigned n,int K,float reach,bool flagA,bool flagB,int rounds,int kind){
        // A thread updates its own normal.w and reads w of its neighbours. That
        // race is in the SDK kernel. Query [0,n) and index only [n,2n) so both
        // translations have one defined answer and can be compared exactly.
        const unsigned total=2*n;std::mt19937 rng(41+n+K+kind);std::uniform_real_distribution<float> u(0,1);
        std::normal_distribution<float> noise(0,1);
        auto pts=add(total*16),nrm=add(total*16),ids=add(n*4+16);auto P=(F4*)pts.contents,N=(F4*)nrm.contents;
        const float R=100,gap=R*sqrtf(4*float(M_PI)/n);
        for(unsigned i=0;i<total;i++){
            float z=2*u(rng)-1,a=2*float(M_PI)*u(rng),s=sqrtf(1-z*z),r=R*(1+.04f*sinf(5*a)*s)+noise(rng)*gap*.12f;
            if(kind==1 && i%50==0)r+=gap*(4+8*u(rng)); // isolated points to be rejected
            P[i]={r*s*cosf(a),r*s*sinf(a),r*z,0};
            F4 d={s*cosf(a)+.05f*noise(rng),s*sinf(a)+.05f*noise(rng),z+.05f*noise(rng),gap*reach*(.8f+.4f*u(rng))};
            float l=1/sqrtf(d.x*d.x+d.y*d.y+d.z*d.z);N[i]={d.x*l,d.y*l,d.z*l,d.w};
            if(kind==1 && i%97==0)N[i].w=0; // deleted earlier
            if(kind==1 && i%89==0){N[i].x*=-1;N[i].y*=-1;N[i].z*=-1;}
        }
        std::vector<uint32_t> order(n);for(unsigned i=0;i<n;i++)order[i]=n+i;
        std::vector<Node> nodes(1);nodes.reserve(n);build(nodes,order,P,0,0,n);
        memcpy(ids.contents,order.data(),n*4);auto tree=add(nodes.size()*12+16);memcpy(tree.contents,nodes.data(),nodes.size()*12);
        Tree t{};t.box.lo={INFINITY,INFINITY,INFINITY,0};t.box.hi={-INFINITY,-INFINITY,-INFINITY,0};
        for(unsigned i=n;i<total;i++){auto &l=t.box.lo,&h=t.box.hi;l.x=std::min(l.x,P[i].x);l.y=std::min(l.y,P[i].y);l.z=std::min(l.z,P[i].z);
            h.x=std::max(h.x,P[i].x);h.y=std::max(h.y,P[i].y);h.z=std::max(h.z,P[i].z);}
        t.nodes=tree.gpuAddress;t.ids=ids.gpuAddress;t.points=pts.gpuAddress;t.prims=n;t.count=int(nodes.size());
        auto table=add(size_t(n)*K*8+64),counts=add(n*4+64),out1=add(n*16+64),out2=add(n*16+64);
        std::vector<F4> normals(N,N+total);
        std::vector<uint8_t> rsi(128),del(48),fil(80);
        pack(rsi,0,0);pack(rsi,8,uint64_t(table.gpuAddress));pack(rsi,16,uint64_t(pts.gpuAddress));pack(rsi,24,uint64_t(nrm.gpuAddress));
        pack(rsi,32,uint64_t(counts.gpuAddress));pack(rsi,48,t);pack(rsi,112,K);pack(rsi,116,int(n));rsi[120]=flagA;rsi[121]=flagB;
        pack(del,0,0);pack(del,4,int(n));pack(del,8,uint64_t(counts.gpuAddress));pack(del,16,uint64_t(pts.gpuAddress));pack(del,24,uint64_t(nrm.gpuAddress));
        pack(del,32,uint64_t(table.gpuAddress));pack(del,40,K);del[44]=flagA;
        pack(fil,0,0);pack(fil,4,int(n));pack(fil,8,uint64_t(counts.gpuAddress));pack(fil,16,uint64_t(pts.gpuAddress));pack(fil,24,uint64_t(nrm.gpuAddress));
        pack(fil,32,uint64_t(table.gpuAddress));pack(fil,40,K);pack(fil,48,uint64_t(out1.gpuAddress));pack(fil,56,uint64_t(out2.gpuAddress));fil[64]=flagA;
        const std::vector<uint8_t> *args[]={&rsi,&del,&fil};id<MTLBuffer> watch[]={table,counts,nrm,pts,out1,out2};
        std::vector<std::vector<uint8_t>> gold[3];std::vector<double> gpu[3][2],wall[3][2];
        const char *names[]={"do_rsi","deleteOutliers","filter"};
        for(int r=0;r<rounds;r++)for(int side=0;side<2;side++){
            const int v=r%2?1-side:side; // alternate the order, thermals and caches
            memcpy(nrm.contents,normals.data(),total*16);
            for(auto b:{table,counts,out1,out2})memset(b.contents,0xa5,b.length);
            for(int s=0;s<3;s++){
                double g;double w=run(1+2*s+v,n,*args[s],&g);
                if(r){gpu[s][v].push_back(g);wall[s][v].push_back(w);}
                if(!r && !side){for(auto b:watch)gold[s].emplace_back((uint8_t*)b.contents,(uint8_t*)b.contents+b.length);continue;}
                for(int b=0;b<6;b++)if(memcmp(watch[b].contents,gold[s][b].data(),watch[b].length)){
                    size_t at=0;while(((uint8_t*)watch[b].contents)[at]==gold[s][b][at])at++;
                    fprintf(stderr,"FAIL %s n=%u K=%d kind=%d round=%d %s buffer=%d byte=%zu\n",names[s],n,K,kind,r,v?"stack":"original",b,at);exit(4);
                }
                compared++;
            }
        }
        // A smaller table makes the SDK call the same kernels in several chunks:
        // "start" moves, table and counts are reused. Must equal the single pass.
        for(int v=0;v<2;v++){
            memcpy(nrm.contents,normals.data(),total*16);for(auto b:{out1,out2})memset(b.contents,0xa5,b.length);
            const unsigned step=n/3+1;
            for(unsigned at=0;at<n;at+=step){
                const unsigned m=std::min(step,n-at);double g;auto a=rsi,b=del,f=fil;
                memset(table.contents,0,size_t(step)*K*8);memset(counts.contents,0,step*4);
                pack(a,0,int(at));pack(a,116,int(m));for(auto x:{&b,&f}){pack(*x,0,int(at));pack(*x,4,int(m));}
                pack(f,48,uint64_t(out1.gpuAddress+at*16));pack(f,56,uint64_t(out2.gpuAddress+at*16));
                run(1+v,m,a,&g);run(3+v,m,b,&g);run(5+v,m,f,&g);
            }
            for(int b:{2,4,5})if(memcmp(watch[b].contents,gold[2][b].data(),watch[b].length)){fprintf(stderr,"FAIL chunked n=%u K=%d kind=%d buffer=%d\n",n,K,kind,b);exit(4);}
            compared++;
        }
        // Reject a vacuous pass: the workload must search, delete and filter.
        auto cnt=(int*)gold[0][1].data();size_t found=0,many=0,moved=0,killed=0;
        for(unsigned i=0;i<n;i++){if(cnt[i]>0)found+=cnt[i];many+=cnt[i]>=21;
            killed+=((F4*)gold[2][2].data())[i].w!=normals[i].w;moved+=((uint32_t*)gold[2][4].data())[4*i]!=0xa5a5a5a5u;}
        printf("scene n=%u K=%d kind=%d mean_neighbours=%.1f over20=%.2f rejected=%zu moved=%zu\n",n,K,kind,double(found)/n,double(many)/n,killed,moved);
        assert(found && many>n/2 && moved>n/2);
        if(rounds>2)for(int s=0;s<3;s++)printf("  %-15s gpu P50 %8.2f -> %8.2f ms   submit+wait P50 %8.2f -> %8.2f ms\n",names[s],
            quantile(gpu[s][0],.5),quantile(gpu[s][1],.5),quantile(wall[s][0],.5),quantile(wall[s][1],.5));
        fflush(stdout);
        for(unsigned i=0;i<9;i++)c.slabs.erase(slab--);
    };
    // do_knn has its own module: same tree, fitted normals as output.
    auto knn=[&](unsigned n,int K,float reach,int rounds){
        const unsigned total=2*n;std::mt19937 rng(7+n+K);std::uniform_real_distribution<float> u(0,1);std::normal_distribution<float> noise(0,1);
        auto pts=add(total*16),query=add(n*16),nrm=add(total*12+16),flag=add(total+64),ids=add(n*4+16),table=add(size_t(n)*K*8+64),counts=add(n*4+64);
        auto P=(F4*)pts.contents,Q=(F4*)query.contents;auto N=(float*)nrm.contents;const float gap=100*sqrtf(4*float(M_PI)/n);
        for(unsigned i=0;i<total;i++){
            float z=2*u(rng)-1,a=2*float(M_PI)*u(rng),q=sqrtf(1-z*z),r=100+noise(rng)*gap*.12f;
            P[i]={r*q*cosf(a),r*q*sinf(a),r*z,1};N[3*i]=q*cosf(a);N[3*i+1]=q*sinf(a);N[3*i+2]=z;
            // Points whose neighbourhood agrees (>80%) are left alone. Disturb
            // some patches so the kernel refits, flips and rejects as well.
            if(z>.2f && i%5<3){float zz=2*u(rng)-1,b=2*float(M_PI)*u(rng),e=sqrtf(1-zz*zz);N[3*i]=e*cosf(b);N[3*i+1]=e*sinf(b);N[3*i+2]=zz;}
            if(i<n)Q[i]={P[i].x,P[i].y,P[i].z,gap*reach};
        }
        std::vector<uint32_t> order(n);for(unsigned i=0;i<n;i++)order[i]=n+i;
        std::vector<Node> nodes(1);nodes.reserve(n);build(nodes,order,P,0,0,n);
        memcpy(ids.contents,order.data(),n*4);auto tree=add(nodes.size()*12+16);memcpy(tree.contents,nodes.data(),nodes.size()*12);
        Tree t{};t.box.lo={-200,-200,-200,0};t.box.hi={200,200,200,0};
        t.nodes=tree.gpuAddress;t.ids=ids.gpuAddress;t.points=pts.gpuAddress;t.prims=n;t.count=int(nodes.size());
        std::vector<uint8_t> a(144);pack(a,0,uint64_t(table.gpuAddress));pack(a,16,t);pack(a,80,uint64_t(query.gpuAddress));pack(a,88,uint64_t(pts.gpuAddress));
        pack(a,96,uint64_t(nrm.gpuAddress));pack(a,104,uint64_t(counts.gpuAddress));pack(a,112,uint64_t(flag.gpuAddress));pack(a,120,K);pack(a,124,0);pack(a,128,int(n));
        std::vector<uint8_t> p0((uint8_t*)P,(uint8_t*)P+pts.length),n0((uint8_t*)N,(uint8_t*)N+nrm.length);
        id<MTLBuffer> watch[]={table,counts,pts,nrm,flag};std::vector<std::vector<uint8_t>> gold;std::vector<double> gpu[2],wall[2];
        for(int r=0;r<rounds;r++)for(int side=0;side<2;side++){
            const int v=r%2?1-side:side;memcpy(P,p0.data(),p0.size());memcpy(N,n0.data(),n0.size());
            memset(flag.contents,50,flag.length);for(auto b:{table,counts})memset(b.contents,0xa5,b.length);
            double g,w=run(11+v,n,a,&g);if(r){gpu[v].push_back(g);wall[v].push_back(w);}
            if(gold.empty()){for(auto b:watch)gold.emplace_back((uint8_t*)b.contents,(uint8_t*)b.contents+b.length);continue;}
            for(int b=0;b<5;b++)if(memcmp(watch[b].contents,gold[b].data(),watch[b].length)){fprintf(stderr,"FAIL do_knn n=%u K=%d buffer=%d\n",n,K,b);exit(4);}
            compared++;
        }
        double found=0;unsigned changed=0,rejected=0;for(unsigned i=0;i<n;i++){found+=std::max(0,((int*)gold[1].data())[i]);changed+=memcmp(&gold[3][i*12],&n0[i*12],12)||memcmp(&gold[2][i*16],&p0[i*16],16);rejected+=((F4*)gold[2].data())[i].w==-1;}
        printf("do_knn n=%u K=%d mean_neighbours=%.1f changed=%u rejected=%u\n",n,K,found/n,changed,rejected);assert(found>n*5. && changed>n/10 && rejected && rejected<changed);
        if(rounds>2)printf("  %-15s gpu P50 %8.2f -> %8.2f ms   submit+wait P50 %8.2f -> %8.2f ms\n","do_knn",quantile(gpu[0],.5),quantile(gpu[1],.5),quantile(wall[0],.5),quantile(wall[1],.5));
        fflush(stdout);for(unsigned i=0;i<8;i++)c.slabs.erase(slab--);
    };
    scene(4099,64,1,false,false,2,0);scene(4099,64,1,true,false,2,1);scene(4099,200,1,false,true,2,1);scene(4099,200,.5f,true,true,2,0);scene(70001,64,1,true,true,2,1);
    // Mesh smoothing: read-only vertices and CSR neighbours, one output each.
    auto smooth=[&](unsigned n,int rounds){
        const unsigned total=n+17;std::mt19937 rng(n);std::uniform_real_distribution<float> u(0,1);std::normal_distribution<float> noise(0,1);
        const unsigned side=unsigned(ceilf(sqrtf(float(total))));
        auto start=add(16),num=add(16),limit=add(16),cnt=add(n*4),pos=add(total*16),nrm=add(total*16),off=add(n*4),scale=add(n*4),out=add(n*16+64);
        auto P=(F4*)pos.contents,N=(F4*)nrm.contents;
        for(unsigned i=0;i<total;i++){float x=i%side,y=i/side,h=.9f;
            P[i]={x,y,3*sinf(x*.05f)*cosf(y*.04f)+.1f*noise(rng),1};F4 d={-3*.05f*cosf(x*.05f)+.1f*noise(rng),.1f*noise(rng),h,0};
            float l=1/sqrtf(d.x*d.x+d.y*d.y+d.z*d.z);N[i]={d.x*l,d.y*l,d.z*l,0};}
        std::vector<int> adj;
        for(unsigned i=0;i<n;i++){
            ((int*)off.contents)[i]=int(adj.size());const int v=int(i+17),x=v%side,y=v/side,reach=i%7==0?2:1;
            for(int dy=-reach;dy<=reach;dy++)for(int dx=-reach;dx<=reach;dx++){int X=x+dx,Y=y+dy,j=Y*int(side)+X;
                if((dx||dy)&&X>=0&&Y>=0&&X<int(side)&&j<int(total)&&(i%31||adj.size()-((int*)off.contents)[i]<4))adj.push_back(j);}
            ((int*)cnt.contents)[i]=int(adj.size())-((int*)off.contents)[i];((float*)scale.contents)[i]=1+.5f*u(rng);
        }
        auto list=add(adj.size()*4);memcpy(list.contents,adj.data(),adj.size()*4);
        *(int*)start.contents=17;*(int*)num.contents=int(n);*(float*)limit.contents=5;
        for(int level=0;level<=5;level++){
            std::vector<uint8_t> a(96),gold;id<MTLBuffer> b[]={start,num,limit,cnt,pos,nrm,off,list,scale,out};
            for(int i=0;i<10;i++)pack(a,i*8,uint64_t(b[i].gpuAddress));pack(a,80,level);
            std::vector<double> gpu[2],wall[2];
            for(int r=0;r<rounds;r++)for(int side=0;side<2;side++){
                const int v=r%2?1-side:side;memset(out.contents,0xa5,out.length);double g,w=run(21+v,n,a,&g);
                if(r){gpu[v].push_back(g);wall[v].push_back(w);}
                if(gold.empty()){gold.assign((uint8_t*)out.contents,(uint8_t*)out.contents+out.length);continue;}
                if(memcmp(out.contents,gold.data(),gold.size())){fprintf(stderr,"FAIL filterKernel n=%u level=%d\n",n,level);exit(4);}
                compared++;
            }
            unsigned moved=0;for(unsigned i=0;i<n;i++){auto q=(F4*)gold.data()+i;moved+=((uint32_t*)q)[0]!=0xa5a5a5a5u && std::isfinite(q->x);}
            if(level==0 || rounds>2)printf("filterKernel n=%u level=%d moved=%u\n",n,level,moved);
            assert(moved>n/2 && moved<n);
            if(rounds>2){printf("  %-15s gpu P50 %8.2f -> %8.2f ms   submit+wait P50 %8.2f -> %8.2f ms\n","filterKernel",quantile(gpu[0],.5),quantile(gpu[1],.5),quantile(wall[0],.5),quantile(wall[1],.5));fflush(stdout);break;}
        }
        for(unsigned i=0;i<10;i++)c.slabs.erase(slab--);
    };
    knn(4099,64,1,2);knn(4099,30,2,2);smooth(4099,2);
    if(!getenv("BAMBU_TEST_QUICK")){scene(300000,200,1,false,false,6,1);scene(300000,200,2,false,false,6,1);knn(300000,64,1,6);smooth(300000,6);}
    printf("PASS stack: %u byte-exact stage comparisons, source/ABI/structure gates, reversible rewrite and spatial order\n",compared);
}}
