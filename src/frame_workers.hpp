// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

namespace bf {
// A match owns one pool. A batch reads stable inputs and writes disjoint
// results. The caller may do independent work until the scoped join.
class FrameWorkers {
public:
    static constexpr unsigned maxHelpers=6;
    enum class Stage : unsigned { Body, Animation, Vehicle, Scenery, Archive, Texture, Grid, Particles, Layers, Plans, Count };
    struct Stats {
        uint64_t batches=0,items=0,offloaded=0,helpers=0,waitNs=0;
        // Diagnostic samples at each participant's first nonempty range.
        uint64_t sharedBatches=0,coreMask=0;
        unsigned peakCores=0;
    };
    using Task=std::function<void(size_t,size_t)>;
    class Batch {
        friend class FrameWorkers;
        FrameWorkers* pool=nullptr;
        explicit Batch(FrameWorkers* p):pool(p){}
    public:
        Batch()=default;
        Batch(const Batch&)=delete;
        Batch& operator=(const Batch&)=delete;
        Batch(Batch&& b)noexcept:pool(std::exchange(b.pool,nullptr)){}
        ~Batch();
        void join();
        explicit operator bool()const{return pool!=nullptr;}
    };
    // Only the simulation owner has a current pool. Nested calls from a
    // worker run inline and cannot wait on their own batch.
    class Scope {
        FrameWorkers* prior;
    public:
        explicit Scope(FrameWorkers&);
        Scope(const Scope&)=delete;
        Scope& operator=(const Scope&)=delete;
        ~Scope();
    };
    FrameWorkers();
    ~FrameWorkers();
    FrameWorkers(const FrameWorkers&)=delete;
    FrameWorkers& operator=(const FrameWorkers&)=delete;
    static FrameWorkers* current();
    unsigned capacity();
#ifdef __ANDROID__
    // Call between frames on the context owner. IDs remain valid for the
    // match lifetime, across pauses and surface recreation.
    std::array<int,maxHelpers+1> threadIds();
    // Return the width of the selected performance cluster, or zero when
    // keeping Android's scheduling. Does not change global CPU settings.
    unsigned setInteractive(bool playing);
    static unsigned performanceFloor(const unsigned* values,size_t count);
#endif
    [[nodiscard]] Batch start(Stage,size_t count,size_t grain,unsigned helpers,Task);
    void run(Stage stage,size_t count,size_t grain,unsigned helpers,Task task){
        auto batch=start(stage,count,grain,helpers,std::move(task));
        batch.join();
    }
    // The standalone benchmark can put the exact same code in serial mode.
    bool enabled=true,measure=false;
    unsigned limit=maxHelpers;
    unsigned stages=(1u<<unsigned(Stage::Count))-1;
    bool allows(Stage s)const{return enabled&&limit&&(stages&(1u<<unsigned(s)));}
    std::array<Stats,size_t(Stage::Count)> stats{};
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    void finish(bool propagate);
};
}
