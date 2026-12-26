// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "soldier_body_presentation.hpp"
#include "frame_workers.hpp"
#include <algorithm>
#include <vector>

namespace bf {
// Clock, animation selection, mounted IK and any asset misses run on the
// caller. The frame pool evaluates only prepared, independent skeletons.
class SoldierPoseWorkers {
    // Isolated pose tests can also exercise the executor outside a match.
    std::unique_ptr<FrameWorkers> standalone;
    FrameWorkers& executor(){
        if(auto* current=FrameWorkers::current())return *current;
        if(!standalone)standalone=std::make_unique<FrameWorkers>();
        return *standalone;
    }
public:
    std::vector<SoldierBodyPose::Job> jobs;
    std::vector<SoldierPreview*> waiting;
    unsigned lastWorkers=0;
    bool enabled=true;
    bool begin(size_t count){
        lastWorkers=0;jobs.clear();waiting.clear();
        if(!enabled||count<120||!executor().capacity())return false;
        jobs.reserve(count);waiting.reserve(count);
        return true;
    }
    void evaluate(){
        auto& pool=executor();
        lastWorkers=jobs.size()<120?0:std::min<unsigned>(pool.capacity(),1+jobs.size()/80);
        pool.run(FrameWorkers::Stage::Body,jobs.size(),8,lastWorkers,[this](size_t first,size_t end){
            for(size_t i=first;i<end;++i)jobs[i].run();
        });
    }
};
}
