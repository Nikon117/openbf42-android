// SPDX-License-Identifier: GPL-3.0-or-later
#include "frame_workers.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>
#ifdef __ANDROID__
#include <sched.h>
#endif

using Pool=bf::FrameWorkers;
using Stage=Pool::Stage;
static void check(bool ok,const char* why){
    if(!ok)throw std::runtime_error(why);
}
static void stress(){
    Pool pool;
#ifdef __ANDROID__
    const unsigned equal[]={100,100,100,100};
    const unsigned dual[]={100,100,100,100,138,138};
    const unsigned prime[]={140,100,160,100,140,140,100,100};
    const unsigned single[]={100,100,100,150};
    const unsigned unknown[]={0,1,150,150};
    check(!Pool::performanceFloor(equal,4)&&!Pool::performanceFloor(unknown,4),"Homogeneous or unknown CPU set");
    check(!Pool::performanceFloor(single,4)&&Pool::performanceFloor(dual,6)==138&&
          Pool::performanceFloor(prime,8)==140,"Heterogeneous CPU grouping");
#endif
    const auto lanes=pool.capacity();
    pool.measure=true;
#ifdef __ANDROID__
    auto allowed=[](){
        cpu_set_t mask{};
        check(!sched_getaffinity(0,sizeof(mask),&mask),"Reading thread affinity");
        return mask;
    };
    auto original=allowed();
    auto width=pool.setInteractive(true);
    auto chosen=allowed();
    check(!width||int(width)==CPU_COUNT(&chosen),"Performance cluster width");
    const auto ids=pool.threadIds();
    for(unsigned i=1;i<=lanes;++i){
        cpu_set_t mask{};
        check(ids[i]>0&&!sched_getaffinity(ids[i],sizeof(mask),&mask),"Live helper identity");
        check(CPU_EQUAL(&mask,i==1?&chosen:&original),"Wrong helper CPU set");
    }
    if(width){
        // Simulate the system admitting the application to its foreground
        // CPU set after the first active frame. Change only our test process.
        check(!sched_setaffinity(0,sizeof(original),&original),"Simulated CPU set release");
        for(unsigned i=0;i<64;++i)pool.setInteractive(true);
        auto recovered=allowed();
        check(CPU_EQUAL(&chosen,&recovered),"Did not recover the performance cluster");
        cpu_set_t reduced{};
        for(int i=0;i<CPU_SETSIZE;++i)if(CPU_ISSET(i,&original)&&!CPU_ISSET(i,&chosen))CPU_SET(i,&reduced);
        check(!sched_setaffinity(0,sizeof(reduced),&reduced),"Simulated background restriction");
        for(unsigned i=0;i<64;++i)pool.setInteractive(true);
        auto constrained=allowed();
        for(int i=0;i<CPU_SETSIZE;++i)if(CPU_ISSET(i,&constrained))
            check(CPU_ISSET(i,&reduced),"Expanded the allowed CPU set");
        pool.setInteractive(false);
        check(!sched_setaffinity(0,sizeof(original),&original),"Restore simulated CPU set");
        pool.setInteractive(true);
    }
    pool.setInteractive(false);
    auto after=allowed();
    check(CPU_EQUAL(&after,&original),"Failed to restore thread affinity");
    std::printf("AFFINITY allowed=%d fast=%u restored=1\n",CPU_COUNT(&original),width);
#endif
    const auto owner=std::this_thread::get_id();
    check(!Pool::current(),"Leaked frame scope");
    Pool::Scope scope(pool);
    {Pool other;Pool::Scope nested(other);check(Pool::current()==&other,"Nested scope");}
    check(Pool::current()==&pool,"Failed to restore scope");
    std::mt19937 rand(442);
    std::vector<std::atomic<unsigned>> hits(2048);
    uint64_t total=0;
    constexpr unsigned batches=8192;
    for(unsigned k=0;k<batches;++k){
        const size_t count=rand()%(hits.size()+1);
        const auto stage=Stage(rand()%unsigned(Stage::Count));
        const auto grain=rand()%96;
        const auto request=rand()%7;
        pool.limit=k%5;
        pool.enabled=k%17!=1;
        pool.stages=k%11?~0u:0;
        const bool serial=!request||!pool.allows(stage)||!lanes;
        for(size_t j=0;j<count;++j)hits[j]=0;
        std::atomic<unsigned> calls{0};
        auto job=pool.start(stage,count,grain,request,[&](size_t a,size_t b){
            bool host=owner==std::this_thread::get_id();
            check((Pool::current()==&pool)==host,"Worker inherited owner TLS");
            check(host||!serial,"Unexpected dispatch");
            check(a<b&&b<=count,"Invalid range");
            ++calls;
            for(size_t i=a;i<b;++i)++hits[i];
            if(k%41==0)std::this_thread::yield();
        });
        auto moved=std::move(job);
        job.join();
        if(k%43==0)std::this_thread::yield();
        moved.join();moved.join();
        if(!count||serial)check(calls==unsigned(count!=0),"Wrong inline call count");
        for(size_t j=0;j<count;++j)check(hits[j]==1,"Missing or duplicate result");
        total+=count;
    }
    pool.enabled=true;pool.limit=4;pool.stages=~0u;
    std::atomic<unsigned> nested{0};
    pool.run(Stage::Body,400,1,4,[&](size_t a,size_t b){
        const auto self=std::this_thread::get_id();
        pool.run(Stage::Animation,b-a,1,2,[&](size_t start,size_t end){
            check(self==std::this_thread::get_id(),"Nested dispatch");
            nested+=unsigned(end-start);
        });
    });
    check(nested==400,"Bad nested result");
    struct WorkerError{};
    struct OwnerError{};
    if(lanes){
        std::promise<bool> worker;
        auto signal=worker.get_future();
        bool caught=false;
        auto batch=pool.start(Stage::Scenery,1,1,1,[&](size_t,size_t){
            worker.set_value(std::this_thread::get_id()!=owner);
            throw WorkerError{};
        });
        check(signal.wait_for(std::chrono::seconds(5))==std::future_status::ready&&signal.get(),"No asynchronous work");
        try{batch.join();}catch(const WorkerError&){caught=true;}
        check(caught,"Exception lost at join");
    }
    std::atomic<unsigned> completed{0};
    try{
        auto job=pool.start(Stage::Vehicle,256,1,4,[&](size_t a,size_t b){
            std::this_thread::yield();completed+=unsigned(b-a);
        });
        throw OwnerError{};
    }catch(const OwnerError&){}
    check(completed==256,"Early exit left work behind");
    pool.run(Stage::Vehicle,32,2,3,[&](size_t a,size_t b){completed+=unsigned(b-a);});
    check(completed==288,"Failed to reuse pool");
    uint64_t helpers=0;
    for(const auto& entry:pool.stats){
        check(entry.offloaded<=entry.items,"Inconsistent counters");
        helpers+=entry.offloaded;
    }
    std::printf("POOL lanes=%u batches=%u items=%llu helper_items=%llu\n",lanes,batches,
        static_cast<unsigned long long>(total),static_cast<unsigned long long>(helpers));
}
int main(){
    try{
        stress();
        check(!Pool::current(),"Dangling match scope");
        for(unsigned i=0;i<96;++i){
            Pool pool;
            pool.limit=i%5;
            std::atomic<size_t> total{0};
            {auto batch=pool.start(Stage::Body,257,7,4,[&](size_t a,size_t b){total+=b-a;});}
            check(total==257,"Undrained batch at teardown");
        }
        std::puts("PASS range inline nested reuse exceptions teardown");
        return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
