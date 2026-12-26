// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "ai_server_bot_movement.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include <algorithm>
#include <cmath>

namespace bf {
using namespace tactics;
// The group allocator asks for an executable action, not just a preference.
// Probe on a copy: a rejected vehicle must not start a reverse/push timer.
bfnav::Escape AiTeamTactics::Impl::proposeMove(size_t j,const AiLiveInformation& info,int type) {
    const auto& car=traffic[j];
    const auto& conflict=roadConflicts[j];
    auto& preview=roadMoves[j];
    const auto& task=tasks.at(car.slot);
    const auto* bot=orders.bot(int(car.slot));
    if(!bot||!conflict.blocker||!car.advancing||(!car.stalled&&!car.yieldRear))return bfnav::Escape::None;
    auto clear=[&](float drive,float turn,float distance,uint32_t contact){
        if(probeBudget<3||!task.feedback.allows(now,drive,turn)||
           !roadLane(car,traffic,drive,turn,distance,contact))return false;
        auto* obstacle=contactObject(contact);
        if(contact!=UINT32_MAX&&(!sight||!obstacle))return false;
        if(!clearDrive(car,info,type,drive,turn,distance,obstacle))return false;
        preview.span=distance;
        return true;
    };
    if(car.yieldRear){
        preview.memory=task.traffic;
        if(!task.contact&&task.feedback.allows(now,-1,0)&&!bot->input.test(8)&&!bot->input.test(23)&&
           navSnapshot&&car.snapshotKey&&!navSnapshot->carries(car.snapshotKey)&&
           (!car.assembly||car.assembly==car.snapshotKey)){
            for(float span:{2.4f,reverseRoom(car,traffic,0.f)}){
                if(span<=0||!roadLane(car,traffic,-1,0,span)||!clearDrive(car,info,type,-1,0,span,nullptr,true))continue;
                preview.command={TrafficCommand::Reverse,-std::min(.55f,.22f+.34f*span),0};
                preview.memory.waitingFor=conflict.blocker->key;
                preview.memory.backUntil=now+9;preview.memory.turnUntil=0;
                preview.span=span;
                return bfnav::Escape::Reverse;
            }
        }
        preview.command={TrafficCommand::Brake};
        return bfnav::Escape::None;
    }
    std::optional<float> steer;
    const RoadDirection direction=car.hasLeg?RoadDirection::to(car,car.routePoint):RoadDirection{};
    if(direction.along>.7f)steer=car.pursuit(car.routePoint);
    preview.memory=task.traffic;
    if(car.hasLeg&&!task.contact&&task.traffic.pushUntil<=now&&car.speed()<1.1f){
        if(auto turn=direction.backTurn(car)){
            const float distance=std::clamp(direction.distance-car.rear,1.35f,2.8f);
            if(clear(-1,*turn,distance,UINT32_MAX)){
                preview.memory.waitingFor=conflict.blocker->key;
                preview.memory.backUntil=now+12;
                preview.memory.turnUntil=0;
                preview.command={TrafficCommand::Reverse,-.60f,*turn};
                return bfnav::Escape::Reverse;
            }
        }
    }
    preview.command=negotiateTraffic(car,conflict,preview.memory,now,clear,car.stalled,steer,true);
    // A narrow reverse along the approved pivot cells can unlock a
    // bumper when a full rear arc is obstructed. Recheck the entire
    // physical footprint, including people, cargo and other vehicles.
    if((preview.command.action==TrafficCommand::Nudge||preview.command.action==TrafficCommand::Brake)&&
       task.feedback.allows(now,-1,0)&&roadLane(car,traffic,-1,0,1.25f)&&
       clearDrive(car,info,type,-1,0,1.25f,nullptr,true)){
        preview.memory=task.traffic;
        preview.memory.waitingFor=conflict.blocker->key;
        preview.memory.backUntil=now+9;
        preview.memory.turnUntil=0;
        preview.command={TrafficCommand::Reverse,-.6f,0};
        preview.span=1.25f;
    }
    switch(preview.command.action){
    case TrafficCommand::Pass: return bfnav::Escape::Advance;
    case TrafficCommand::Reverse: return bfnav::Escape::Reverse;
    case TrafficCommand::Nudge: return bfnav::Escape::Push;
    default: return bfnav::Escape::None;
    }
}

// This is part of the same per-group vote as all other low-speed
// contacts. A side blocker is invisible to the front-only conflict cone.
std::optional<bfnav::WaitEdge> AiTeamTactics::Impl::proposeSlide(
        size_t j,const AiLiveInformation& info,int type){
    const auto& car=traffic[j];
    if(!car.onRoute||!car.stalled||!car.advancing||car.reversing||!sight||
       !navSnapshot||!car.snapshotKey||navSnapshot->carries(car.snapshotKey))return {};
    const auto& task=tasks.at(car.slot);
    if(task.contact||!task.feedback.allows(now,1,0)||
       (task.traffic.pushUntil<=now&&task.traffic.nextPush>now))return {};
    const auto* bot=orders.bot(int(car.slot));
    if(!bot||!bot->movement||bot->input.test(8)||bot->input.test(23))return {};
    const auto* stopped=bot->movement->lowSpeedObstacle();
    if(!stopped||navSnapshot->carries(stopped->key))return {};
    const auto* self=navSnapshot->find(car.snapshotKey);
    if(!self||self->sameVehicle(*stopped))return {};
    const auto peer=std::find_if(traffic.begin(),traffic.end(),[&](const auto& h){
        return h.snapshotKey==stopped->key&&(h.human||h.key==stopped->generation);
    });
    if(peer==traffic.end()||!maySlidePast(car,*peer))return {};
    auto* obstacle=contactObject(peer->key);
    if(!obstacle||reinterpret_cast<bfnav::ObjectKey>(obstacle)!=stopped->key)return {};
    constexpr float step=1.5f;
    const auto end=car.position+car.forward*step;
    const auto path=navigation.localVehicle(type);
    if(!available(end,type)||!originalAiMapTrace(path.map->level(path.minimumLevel),
       {car.position.x,car.position.z},{end.x,end.z})||
       !roadLane(car,traffic,1,0,step,peer->key)||
       !clearDrive(car,info,type,1,0,step,obstacle))return {};
    auto& proposal=roadMoves[j];
    proposal.memory=task.traffic;
    auto& memory=proposal.memory;
    if(memory.waitingFor!=peer->key){memory.waitingFor=peer->key;memory.since=now;}
    if(memory.pushUntil<=now){memory.pushUntil=now+12;memory.nextPush=now+60;}
    memory.turnUntil=memory.backUntil=0;
    proposal.command={TrafficCommand::Nudge,.36f,0.f,peer->key};
    return bfnav::WaitEdge{car.key,peer->key,true,false,bfnav::Escape::Slide,false,true};
}

ObjectNode* AiTeamTactics::Impl::contactObject(uint32_t handle)const{
    if(handle==UINT32_MAX)return nullptr;
    if(!handle)return humanObstacle;
    const auto* peer=orders.liveInformation(handle);
    return peer?peer->object:nullptr;
}

// Include same-direction queues at a narrow exit. A vehicle outside
// cannot commit to the span while the far end lacks one hull of room.
void AiTeamTactics::Impl::updateRoadReservations(){
    std::vector<bfnav::PortalRequest> requests;
    std::vector<bfnav::WaitEdge> edges;
    openRearLane(traffic,roadConflicts);
    roadMoves.assign(traffic.size(),{});
    for(size_t j=0;j<traffic.size();++j){
        const auto& car=traffic[j];
        if(!car.controllable||car.human||car.foot||!car.key||(!car.advancing&&!car.reversing))continue;
        const auto* info=orders.liveInformation(car.key);if(!info)continue;
        const int type=orders.ground.mobileSearchType(*info);
        if(type<0||!navigation.hasVehicle(size_t(type))||!navigation.isVehicleUsed(type))continue;
        auto valid=[&](V3 p){return available(p,type);};
        const auto rear=car.position-car.forward*(car.rear+3.5f);
        const auto& conflict=roadConflicts[j];
        const bool waiting=conflict.blocker&&!conflict.blocker->foot&&car.team>0&&
            car.team==conflict.blocker->team&&(conflict.giveWay||car.stalled)&&
            car.speed()<1.2f&&conflict.blocker->speed()<1.2f;
        // A free map cell alone cannot certify a reverse. A real wall,
        // a pedestrian or a second vehicle must veto the candidate before
        // a cycle orders the other drivers to stop.
        bool checked=false,reverse=false;
        auto canReverse=[&](){
            if(!checked){
                checked=true;
                reverse=tasks[car.slot].feedback.allows(now,-1,0)&&valid(rear)&&roadLane(car,traffic,-1,0,3.f)&&
                    clearDrive(car,*info,type,-1,0,3.f,nullptr);
            }
            return reverse;
        };
        if(waiting){
            const auto move=proposeMove(j,*info,type);
            // Preserve the original verified straight backup for a cycle.
            const bool independent=navSnapshot&&car.snapshotKey&&!navSnapshot->carries(car.snapshotKey)&&
                (!car.assembly||car.assembly==car.snapshotKey);
            const bool verifiedBackup=canReverse();
            RoadEnvelope volume;
            if(independent){
                const auto& choice=roadMoves[j];
                if(move==bfnav::Escape::Advance||move==bfnav::Escape::Reverse)
                    volume=RoadEnvelope::swept(car,move==bfnav::Escape::Reverse?-1.f:1.f,
                                               choice.command.steer,choice.span);
                if(verifiedBackup)volume.include(RoadEnvelope::swept(car,-1,0,3.f));
            }
            edges.push_back({car.key,conflict.blocker->key,true,verifiedBackup,move,
                car.yieldRear||car.requestedReverse||conflict.blocker->reversing,car.yieldRear||car.stalled,volume.centre,volume.radius,
                car.hasLeg?RoadDirection::to(car,car.routePoint).along:0.f,car.oscillating,car.yieldRear});
        }else if(!conflict.blocker){
            if(auto contact=proposeSlide(j,*info,type))edges.push_back(*contact);
        }
        bool approaching=false;
        for(const auto& peer:traffic){
            if(peer.foot||car.team!=peer.team||!nearbyHull(car,peer))continue;
            const auto delta=peer.position-car.position;
            if(std::fabs(RoadHull::dot(delta,car.right()))>=7.f||
                distanceXZ(car.position,peer.position)>=55.f)continue;
            const float alignment=RoadHull::dot(car.forward,peer.forward);
            if(alignment<-.7f||(alignment>.65f&&peer.stalled&&peer.speed()<1.2f&&
                RoadHull::dot(delta,car.forward)>0.f)){approaching=true;break;}
        }
        if(!approaching)continue;
        // Sample 2 m longitudinally. The original mask describes valid
        // centres, so a second vehicle needs at least a full hull width
        // of lateral centre clearance. Never infer a portal from water alone.
        std::array<bool,23> narrow{};const auto side=car.right();const float width=std::clamp(car.halfWidth*2.f+.8f,2.2f,10.f);
        for(int k=0;k<int(narrow.size());++k){const auto p=car.position+car.forward*float((k-8)*2);
            if(!valid(p))continue;
            narrow[size_t(k)]=!valid(p+side*width)&&!valid(p-side*width);
        }
        int bestA=-1,bestB=-1,bestDist=100;
        for(int k=0;k<int(narrow.size());){if(!narrow[size_t(k)]){++k;continue;}int a=k;while(k<int(narrow.size())&&narrow[size_t(k)])++k;int b=k-1;
            if(b-a<2||b<8)continue;const int d=std::max(0,a-8);if(d<bestDist){bestDist=d;bestA=a;bestB=b;}}
        if(bestA<0||bestDist>11)continue;
        const auto a=car.position+car.forward*float((bestA-8)*2-1),b=car.position+car.forward*float((bestB-8)*2+1);
        const bool inside=bestA<=8&&bestB>=8;
        if(waiting)edges.back().reach=0;
        // End of the scan window is not evidence of an exit. Check the
        // width transition, and never stop a vehicle that is already inside.
        const auto downstream=!inside&&bestB+1<int(narrow.size())?
            blockedRoadExit(car,b,traffic):UINT32_MAX;
        requests.push_back({car.key,a,b,car.position,car.forward,inside,
                            inside&&canReverse(),false,car.team,downstream});
        // A human is an uncontrolled occupant, never an object to command.
        for(const auto& peer:traffic)if(peer.human&&!peer.foot&&!car.pass(peer)&&nearbyHull(car,peer)&&std::fabs(RoadHull::dot(peer.position-car.position,side))<width&&RoadHull::dot(peer.forward,car.forward)<-.5f){
            const float t=RoadHull::dot(peer.position-a,car.forward);if(t>=-peer.front&&t<=distanceXZ(a,b)+peer.rear){
                if(std::none_of(requests.begin(),requests.end(),[](const auto& r){return r.human;}))requests.push_back({0,b,a,peer.position,peer.forward,true,false,true,peer.team});
            }
        }
    }
    navTraffic.update(now,requests,edges);
}
}
