// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_bot_pathfinding.hpp"
#include "binary.hpp"
#include <algorithm>
#pragma STDC FP_CONTRACT OFF
namespace bf {
namespace {template<class F>void require(const F& f,const char* message){demand(bool(f),message);}}
void originalAiBindPathPlanner(AiBotRuntimeEntry& entry,AiPathPlanner& planner){
    entry.updatePathfinding=[&planner](const double& budget,bool& pending,bool* busy){
        pending=false;if(busy)*busy=false;
        const auto result=planner.update(budget);
        pending=result.pending;if(busy)*busy=result.busy;return result.accepted;
    };
}
void AiBotPathfinding::action(AiBotObjectMap& objects,const AiBotScheduleConfig& config,double budget,
    const std::function<double()>& clock,bool interleave){
    require(clock,"Missing original BotManager pathfinding CPU clock");
    const double start=clock(),deadline=budget+start;
    // In a large hosted round the zero-budget admissions alone can use
    // the whole slice. Reserve time for old searches before admitting
    // another wave, then spend any remaining time on the combined FIFO.
    auto resume=[&](double limit){
        auto available=pending_.size();
        while(available--&&!pending_.empty()){
            auto it=pending_.begin();
            auto& entry=**it;
            const double began=clock();
            if(began>=limit)break;
            require(entry.isDead,"Missing pending path owner");
            bool keep=false;
            if(!entry.isDead()){
                require(entry.currentEquipment,"Pending search lost its equipment resolver");
                const auto* equipment=entry.currentEquipment();
                if(equipment&&(equipment->flags&4u)){
                    require(entry.updatePathfinding,"Pending bot needs its path planner");
                    const double remaining=limit-began;
                    const double quantum=pending_.size()<=2?remaining:
                        std::min(remaining,std::clamp(budget*.14,.000065,.00032));
                    bool pending=false;
                    const bool accepted=entry.updatePathfinding(quantum,pending,nullptr);
                    entry.pathfindingRunTime+=clock()-began;
                    keep=accepted&&pending;
                    if(!keep)entry.lastPathfindingSucceeded=accepted;
                }
            }
            if(keep)pending_.splice(pending_.end(),pending_,it);
            else{
                entry.field14=false;entry.pathfindingPriority=0;entry.pathfindingStalled=false;
                pending_.erase(it);
            }
        }
    };
    if(interleave&&budget>0&&!pending_.empty())resume(start+budget*.65);
    // Original drains admissions even when the enclosing budget has expired.
    while(!objects.pathfindingHeap().empty()){
        // An interleaved admission has no search budget. Only the actual
        // resume slices consume the per-entry search timer in this mode.
        auto& entry=*objects.popPathfinding();const double began=interleave?0.:clock();
        require(entry.currentEquipment,"Missing original pathfinding equipment lookup");
        const auto* equipment=entry.currentEquipment();
        if(!equipment||!(equipment->flags&4u))continue;
        require(entry.updatePathfinding,"Missing original BotMain pathfinding update");
        bool pending=false,busy=false;const double zeroBudget=0.;
        if(entry.updatePathfinding(zeroBudget,pending,&busy)){
            if(pending){
                entry.pathfindingRunTime=interleave?0.:clock()-began;entry.field14=true;
                pending_.push_back(&entry);entry.pathfindingPriority=0;continue;
            }
            if(busy){
                entry.pathfindingStalled=true;
                require(entry.lod,"Missing original pathfinding LOD getter");
                const int lod=entry.lod();
                if(lod>=0&&lod<3)entry.pathfindingPriority+=config.lodTicks[unsigned(lod)];
                continue;
            }
        }
        entry.pathfindingPriority=0;entry.field14=false;
    }
    if(pending_.empty())return;
    if(interleave){if(budget>0)resume(deadline);return;}
    double remaining=deadline-clock();
    // fcmpo/blt: unordered does not take the early-return branch.
    if(remaining<0.)return;
    for(auto it=pending_.begin();it!=pending_.end();){
        auto& entry=**it;
        require(entry.isDead,"Missing original pending-path death getter");
        if(entry.isDead()){
            it=pending_.erase(it);entry.field14=false;entry.pathfindingPriority=0;continue;
        }
        const double began=clock();
        require(entry.updatePathfinding,"Missing original retained BotMain pathfinding update");
        bool pending=false;
        const bool accepted=entry.updatePathfinding(remaining,pending,nullptr);
        entry.pathfindingRunTime+=clock()-began;
        if(accepted&&pending){++it;continue;}
        entry.lastPathfindingSucceeded=accepted;
        entry.pathfindingPriority=0;entry.field14=false;it=pending_.erase(it);
        const double now=clock();
        if(deadline<now)return;
        remaining=deadline-now;
    }
}
}
