// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Fixed per-bot slots. Polling never waits for a task. Only offline tests use drain().
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace bf::bfnav::mesh {
template<class Request,class Result>
class RouteTasks {
public:
    using Run=std::function<Result(size_t,const Request&)>;
    struct Ticket {size_t slot;uint64_t generation;};
private:
    struct Slot {
        uint64_t generation=0;
        bool queued=false;
        std::optional<Request> input;
        std::optional<Result> result;
    };
    std::vector<Slot> slots_;
    std::vector<std::thread> workers_;
    Run run_;
    std::deque<size_t> queue_;
    struct Background {
        size_t group;
        std::function<void()> task;
    };
    std::deque<Background> background_;
    std::mutex mutex_;
    std::condition_variable wake_,idle_;
    std::exception_ptr error_;
    size_t active_=0;
    bool stop_=false;
    void work(size_t lane){
        for(;;){
            std::unique_lock<std::mutex> guard(mutex_);
            wake_.wait(guard,[&]{return stop_||!queue_.empty()||!background_.empty();});
            if(stop_)return;
            // A tile is the longest indivisible unit of background work.
            // Always check live queries again before claiming another tile.
            if(queue_.empty()){
                auto job=std::move(background_.front().task);background_.pop_front();++active_;
                guard.unlock();
                try{job();}
                catch(...){
                    guard.lock();
                    if(!error_)error_=std::current_exception();
                    guard.unlock();
                }
                // The last tile may own a large staging buffer. Release
                // it outside the producer mutex before accepting more work.
                job={};
                guard.lock();
                --active_;
                if(queue_.empty()&&background_.empty()&&!active_)idle_.notify_all();
                continue;
            }
            const auto index=queue_.front();queue_.pop_front();
            auto& s=slots_[index];
            s.queued=false;
            if(!s.input){idle_.notify_all();continue;}
            const auto generation=s.generation;
            const auto request=std::move(*s.input);s.input.reset();++active_;
            guard.unlock();
            try{
                auto data=run_(lane,request);
                guard.lock();
                if(!stop_&&s.generation==generation)s.result.emplace(std::move(data));
            }catch(...){
                if(!guard.owns_lock())guard.lock();
                if(!error_)error_=std::current_exception();
            }
            --active_;
            if(queue_.empty()&&!active_)idle_.notify_all();
        }
    }
public:
    void shutdown(){
        {std::lock_guard<std::mutex> guard(mutex_);stop_=true;}
        wake_.notify_all();
        for(auto& worker:workers_)if(worker.joinable())worker.join();
    }
    RouteTasks(size_t slots,size_t lanes,Run run):slots_(slots),run_(std::move(run)){
        if(!lanes||!slots||!run_)throw std::invalid_argument("Invalid navigation pool");
        try{
            for(size_t i=0;i<lanes;++i)workers_.emplace_back([this,i]{work(i);});
        }catch(...){shutdown();throw;}
    }
    ~RouteTasks(){shutdown();}
    void background(size_t group,std::function<void()> job){
        std::lock_guard<std::mutex> guard(mutex_);
        if(stop_)return;
        // Complete early requested layers first so they can serve live
        // queries during later builds. FIFO within a layer. A submitted
        // order still preempts all background work at the next tile.
        auto where=std::upper_bound(background_.begin(),background_.end(),group,
            [](size_t id,const Background& queued){return id<queued.group;});
        background_.insert(where,{group,std::move(job)});
        wake_.notify_one();
    }
    // Replacing a pending request does not take a second queue entry.
    Ticket submit(size_t id,const Request& request){
        std::lock_guard<std::mutex> guard(mutex_);
        auto& slot=slots_.at(id);++slot.generation;
        slot.input=request;slot.result.reset();
        if(!slot.queued){queue_.push_back(id);slot.queued=true;wake_.notify_one();}
        return {id,slot.generation};
    }
    void cancel(Ticket id){
        std::lock_guard<std::mutex> guard(mutex_);
        auto& slot=slots_.at(id.slot);
        if(slot.generation!=id.generation)return;
        ++slot.generation;slot.result.reset();slot.input.reset();
    }
    std::optional<Result> poll(Ticket id){
        std::lock_guard<std::mutex> guard(mutex_);
        if(error_)std::rethrow_exception(error_);
        auto& slot=slots_.at(id.slot);
        if(slot.generation!=id.generation||!slot.result)return {};
        auto out=std::move(slot.result);slot.result.reset();return out;
    }
    void drain(){
        std::unique_lock<std::mutex> guard(mutex_);
        idle_.wait(guard,[&]{return queue_.empty()&&background_.empty()&&!active_;});
        if(error_)std::rethrow_exception(error_);
    }
};
}
