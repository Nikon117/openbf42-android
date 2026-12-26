// SPDX-License-Identifier: GPL-3.0-or-later
#include "frame_workers.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>
#include <system_error>
#ifdef __ANDROID__
#include <cstdio>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#endif

namespace bf {
namespace {
thread_local FrameWorkers* framePool=nullptr;
using Clock=std::chrono::steady_clock;
}
struct FrameWorkers::Impl {
    static constexpr unsigned maximum=maxHelpers;
    struct Lane {
        std::condition_variable ready;
        std::thread thread;
        bool requested=false;
    };
    std::array<Lane,maximum> lanes;
    std::mutex lock;
    std::condition_variable done;
    unsigned available=0,pending=0;
    bool closing=false,active=false,initialized=false;
    size_t count=0,grain=1;
    std::atomic<size_t> next{0};
    Task execute;
    std::exception_ptr failure;
    Stats* record=nullptr;

#ifdef __ANDROID__
    struct Placement {
        int tid=0;
        cpu_set_t original{},selected{};
        bool applied()const{
            cpu_set_t mask{};
            return tid>0&&!sched_getaffinity(tid,sizeof(mask),&mask)&&CPU_EQUAL(&mask,&selected);
        }
        bool select(int id,const cpu_set_t& fast){
            if(id<=0||sched_getaffinity(id,sizeof(original),&original)!=0)return false;
            for(int i=0;i<CPU_SETSIZE;++i)
                if(CPU_ISSET(i,&fast)&&!CPU_ISSET(i,&original))return false;
            if(sched_setaffinity(id,sizeof(fast),&fast)!=0)return false;
            tid=id;selected=fast;
            return true;
        }
        void release(){
            // Restore only the mask we actually installed. A more recent
            // Android restriction takes precedence.
            if(applied())sched_setaffinity(tid,sizeof(original),&original);
            tid=0;
        }
    } renderer,lead;
    bool interactive=false;
    unsigned highCount=0,untilCheck=0;
    cpu_set_t previousSet{},performanceSet{};
#endif
    uint64_t batchCores=0;
    size_t consume(uint64_t& core)noexcept{
        size_t taken=0;
        try{
            for(;;){
                const auto start=next.fetch_add(grain,std::memory_order_relaxed);
                if(start>=count)break;
                const auto end=std::min(start+grain,count);
#ifdef __ANDROID__
                if(record&&!taken){
                    const auto id=sched_getcpu();
                    if(id>=0&&id<64)core=uint64_t(1)<<unsigned(id);
                }
#endif
                execute(start,end);
                taken+=end-start;
            }
        }catch(...){
            std::lock_guard<std::mutex> guard(lock);
            if(!failure)failure=std::current_exception();
            next.store(count,std::memory_order_relaxed);
        }
        return taken;
    }
    void worker(Lane& lane){
#ifdef __ANDROID__
        pthread_setname_np(pthread_self(),"BF42-Worker");
#endif
        std::unique_lock<std::mutex> guard(lock);
        for(;;){
            lane.ready.wait(guard,[&]{return lane.requested||closing;});
            if(closing)return;
            lane.requested=false;
            guard.unlock();
            uint64_t core=0;
            const size_t n=consume(core);
            guard.lock();
            if(record){
                batchCores|=core;
                record->offloaded+=n;
                record->helpers+=n!=0;
            }
            if(!--pending)done.notify_one();
        }
    }
    void initialize(unsigned limit){
        initialized=true;
        unsigned cpus=std::thread::hardware_concurrency();
#ifdef __ANDROID__
        cpu_set_t allowed{};CPU_ZERO(&allowed);
        if(sched_getaffinity(0,sizeof(allowed),&allowed)==0)cpus=CPU_COUNT(&allowed);
#endif
        // Create all helpers with the original CPU set, before the two
        // critical participants may select a performance cluster.
        const auto n=std::min({limit,maximum,cpus>2?cpus-2:0u});
        for(unsigned i=0;i<n;++i){
            try{lanes[i].thread=std::thread([this,i]{worker(lanes[i]);});}
            catch(const std::system_error&){break;}
            ++available;
        }
    }
    ~Impl(){
        {std::lock_guard<std::mutex> guard(lock);closing=true;}
        for(unsigned i=0;i<available;++i)lanes[i].ready.notify_one();
        for(unsigned i=0;i<available;++i)lanes[i].thread.join();
    }
};
FrameWorkers::FrameWorkers():impl(std::make_unique<Impl>()){}
FrameWorkers::~FrameWorkers(){
    if(impl->active)finish(false);
#ifdef __ANDROID__
    setInteractive(false);
#endif
}
FrameWorkers::Scope::Scope(FrameWorkers& pool):prior(framePool){framePool=&pool;}
FrameWorkers::Scope::~Scope(){framePool=prior;}
FrameWorkers* FrameWorkers::current(){return framePool;}
unsigned FrameWorkers::capacity(){
    if(!enabled||!limit)return 0;
    if(!impl->initialized)impl->initialize(limit);
    return std::min(limit,impl->available);
}
#ifdef __ANDROID__
unsigned FrameWorkers::performanceFloor(const unsigned* scores,size_t count){
    if(count<4)return 0;
    unsigned highest=0,second=0,lowest=~0u;
    for(size_t i=0;i<count;++i){
        unsigned v=scores[i];
        if(!v)return 0;
        if(v>=highest){second=highest;highest=v;}
        else second=std::max(second,v);
        lowest=std::min(lowest,v);
    }
    // A single prime core is not a cluster. Include the next tier only
    // when it is measurably stronger than the efficiency cores.
    if(uint64_t(second)*100<uint64_t(lowest)*108)return 0;
    size_t high=0;
    for(size_t i=0;i<count;++i)high+=scores[i]>=second;
    return high>=2&&high<=count-2?second:0;
}
unsigned FrameWorkers::setInteractive(bool playing){
    auto& state=*impl;
    if(!playing){
        state.renderer.release();state.lead.release();state.highCount=0;
        state.interactive=false;
        return 0;
    }
    // Foreground cpusets can lag an Activity resume. Check again shortly
    // after resuming, then once every 60 frames, never from a worker.
    if(state.interactive&&state.untilCheck){--state.untilCheck;return state.highCount;}
    state.untilCheck=state.interactive?59:7;
    state.interactive=true;
    if(state.highCount){
        if(state.renderer.applied()&&state.lead.applied())return state.highCount;
        state.renderer.release();state.lead.release();state.highCount=0;
    }
    if(!capacity())return 0;
    cpu_set_t allowed{};
    if(sched_getaffinity(0,sizeof(allowed),&allowed)!=0||CPU_COUNT(&allowed)<4)return 0;
    if(!CPU_EQUAL(&allowed,&state.previousSet)){
        state.previousSet=allowed;
        CPU_ZERO(&state.performanceSet);
        unsigned scores[CPU_SETSIZE]{};
        for(const char* metric:{"cpu_capacity","cpufreq/cpuinfo_max_freq"}){
            size_t n=0;
            for(int i=0;i<CPU_SETSIZE;++i)if(CPU_ISSET(i,&allowed)){
                char path[128];
                std::snprintf(path,sizeof(path),"/sys/devices/system/cpu/cpu%d/%s",i,metric);
                unsigned value=0;
                if(auto* file=std::fopen(path,"r")){
                    if(std::fscanf(file,"%u",&value)!=1)value=0;
                    std::fclose(file);
                }
                scores[n++]=value;
            }
            const unsigned floor=performanceFloor(scores,n);
            if(!floor)continue;
            n=0;
            for(int i=0;i<CPU_SETSIZE;++i)
                if(CPU_ISSET(i,&allowed)&&scores[n++]>=floor)CPU_SET(i,&state.performanceSet);
            break;
        }
    }
    const auto& fast=state.performanceSet;
    const unsigned width=CPU_COUNT(&fast);
    if(width<2)return 0;
    // The owner and the first pool participant may migrate
    // between the faster cores. All remaining helpers retain the full set.
    const int helper=pthread_gettid_np(state.lanes.front().thread.native_handle());
    if(!state.lead.select(helper,fast))return 0;
    if(!state.renderer.select(gettid(),fast)){state.lead.release();return 0;}
    return state.highCount=width;
}
std::array<int,FrameWorkers::maxHelpers+1> FrameWorkers::threadIds(){
    capacity();
    std::array<int,maxHelpers+1> ids{gettid()};
    unsigned n=1;
    for(unsigned i=0;i<impl->available;++i)
        ids[n++]=pthread_gettid_np(impl->lanes[i].thread.native_handle());
    return ids;
}
#endif
FrameWorkers::Batch FrameWorkers::start(Stage phase,size_t count,size_t grain,unsigned helpers,Task task){
    if(!count)return {};
    auto& state=*impl;
    if(!grain)grain=1;
    helpers=std::min<unsigned>(helpers,unsigned((count-1)/grain+1));
    if(!helpers||state.active||!allows(phase)||!(helpers=std::min(helpers,capacity()))){
        task(0,count);
        return {};
    }
    {
        std::lock_guard<std::mutex> guard(state.lock);
        state.execute=std::move(task);
        state.next.store(0,std::memory_order_relaxed);
        state.active=true;state.grain=grain;state.count=count;
        state.pending=helpers;state.failure=nullptr;
        state.record=measure?&stats[size_t(phase)]:nullptr;
        if(state.record){++state.record->batches;state.record->items+=count;state.batchCores=0;}
        for(unsigned i=0;i<helpers;++i)state.lanes[i].requested=true;
    }
    for(unsigned i=0;i<helpers;++i)state.lanes[i].ready.notify_one();
    return Batch(this);
}
void FrameWorkers::finish(bool propagate){
    auto& state=*impl;
    uint64_t core=0;
    if(state.next.load(std::memory_order_relaxed)<state.count)state.consume(core);
    std::exception_ptr failure;
    {
        std::unique_lock<std::mutex> guard(state.lock);
        // Once the owner has drained the queue, a lane that hasn't yet
        // acquired the lock would only wake to find an empty queue. Revoke
        // that request. Running lanes must still publish their results.
        if(state.pending)for(auto& lane:state.lanes)if(lane.requested){
            lane.requested=false;
            --state.pending;
        }
        if(state.pending){
            const auto before=state.record?Clock::now():Clock::time_point{};
            state.done.wait(guard,[&]{return !state.pending;});
            if(state.record)state.record->waitNs+=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-before).count();
        }
        if(auto* s=state.record){
            state.batchCores|=core;
            s->coreMask|=state.batchCores;
            const auto n=unsigned(__builtin_popcountll(state.batchCores));
            s->peakCores=std::max(s->peakCores,n);
            s->sharedBatches+=n>1;
        }
        state.active=false;
        failure=std::move(state.failure);
    }
    state.execute={};
    if(propagate&&failure)std::rethrow_exception(failure);
}
void FrameWorkers::Batch::join(){
    if(auto* p=std::exchange(pool,nullptr))p->finish(true);
}
FrameWorkers::Batch::~Batch(){
    if(pool)pool->finish(false);
}
}
