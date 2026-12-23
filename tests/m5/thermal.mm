// Keep-warm must follow the thermal level. With an argument (seconds) it also heats the machine for real.
#include "../../native/metal-runtime/bs_metal_runtime.mm"
#include <cassert>
#include <thread>
#include <atomic>
int main(int argc,char **argv){@autoreleasepool{
    for(int l=0;l<=4;l++){assert(bs_keepwarm_allowed(l,nullptr)==(l==0));assert(bs_keepwarm_allowed(l,"1")==(l==0));assert(bs_keepwarm_allowed(l,"always"));}
    int now=bs_thermal_level();assert(now>=0 && now<=4);
    auto c=bs_metal_context_create();assert(c && c->keepwarm_thread);
    if(argc>1){
        std::atomic<bool> hot{true},quit{false};std::vector<std::thread> t;
        for(int i=0;i<8;i++)t.emplace_back([&]{volatile double x=1;while(!quit){if(hot)for(int k=0;k<1000000;k++)x=x*1.0000001;else usleep(100000);}});
        t.emplace_back([&]{while(!quit){bs_note_gpu_activity(c);usleep(20000);}});
        int last=-1;for(int s=0;s<atoi(argv[1]);s++){int l=bs_thermal_level();if(l!=last)printf("%3d s thermal level %d\n",s,l);fflush(stdout);last=l;if(l>=1 && hot){sleep(4);hot=false;}sleep(1);}
        quit=true;for(auto &x:t)x.join();
    }
    bs_metal_context_destroy(c); // joins the thread, warm or not
    printf("PASS thermal: keep-warm policy, level now %d\n",now);
}}
