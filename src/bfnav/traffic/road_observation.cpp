// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>
#include "ai_server_bot_movement.hpp"
#include "frame_workers.hpp"
#include <chrono>

namespace bf {
using namespace tactics;
void AiTeamTactics::Impl::recordDriver(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info,V3 velocity){
    if(!bot.movement||!t.ground||!t.driver)return;
    const auto shape=bot.movement->driving(info);
    if(!shape||shape->width>8||shape->front+shape->rear>35){t.finishRoadOrder();t.stability={};return;}
    const auto up=info.transformation().columns[1].xyz;
    const auto p=t.position;
    if(up.y<.55f&&!(info.types&(0x10u|0x40u))&&p.x>=0&&p.z>=0&&
       p.x<terrain.worldSize&&p.z<terrain.worldSize&&info.object&&!info.object->parent){
        const auto ground=terrain.facetedCollisionSurfaceAt(p.x,p.z);
        const bool dry=terrain.waterLevel==-1||ground.height>=terrain.waterLevelAt(p)-.1f;
        const bool nearGround=std::fabs(p.y-ground.height)<=std::max(2.f,shape->width+shape->height);
        t.stability.observe(now,p,up,ground.normal,velocity,dry&&nearGround);
    }else t.stability={};
    const auto f=t.facing;
    const float len=std::hypot(f.x,f.z);
    if(len<.6f||info.transformation().columns[1].y<.55f){t.finishRoadOrder();return;}
    const V3 forward={f.x/len,0,f.z/len};
    // A distant controller moves the hull directly and can report zero
    // wheel speed and throttle even at road speed. Measure actual travel.
    if(std::hypot(velocity.x,velocity.z)>65.f)velocity=V3{};
    const auto* wp=bot.waypoints.get();
    V3 goal;
    const bool advancing=wp&&wp->id()==1&&!wp->completed()&&wp->goalPoint(goal)&&
        distanceXZ(t.position,goal)>wp->radius()+2.f&&!t.holding;
    if(advancing){
        const float distance=distanceXZ(t.position,goal);
        if(!t.driveProgress||distanceXZ(goal,t.driveGoal)>6.f){
            t.feedback={};
        }
        if(!t.driveProgress||distanceXZ(goal,t.driveGoal)>6.f||distance+4.f<t.bestDistance){
            t.driveGoal=goal;t.bestDistance=distance;t.driveProgress=now;t.rejoinPending=false;
        }

    }else{
        t.finishRoadOrder();
    }
    if(t.feedback.sample(now,t.position,forward)){
        ++stats.failedArcs;
        t.traffic.backUntil=t.traffic.turnUntil=t.traffic.pushUntil=0;
    }
    const bool backing=t.drivePhase==1||t.traffic.backUntil>now||bot.input.get(shape->throttle)<-.05f||
        RoadHull::dot(velocity,forward)<-1.f;
    t.road=int(traffic.size());
    traffic.push_back({t.equipment,t.side,t.position,forward,velocity,shape->width,shape->front,
                       shape->rear,advancing,backing,shape->canContact});
    auto& sample=traffic.back();
    const auto* action=behavior(bot);
    sample.slot=bot.id();
    sample.onRoute=action&&action->urgencyGenerator=="BBMoveTo";
    sample.controllable=action&&!bot.plan.locked&&!bot.orders().hasDirectedOrder()&&now-t.born>=12&&
        (sample.onRoute||action->urgencyGenerator=="BBIdle"||action->urgencyGenerator=="BBScout");
    if(advancing&&sample.controllable&&!t.contact){
        if(sample.onRoute&&bot.activeCache==0){
            const auto& path=bot.paths.at(bot.activePath);
            sample.awaitingRoute=path.local.size()<=1&&bot.pathResource!=-1&&
                (path.phase==AiBotPathPhase::Local||path.phase==AiBotPathPhase::Strategic);
            if(path.phase!=AiBotPathPhase::Failed&&!path.local.empty()&&!sample.awaitingRoute){
                const auto i=std::min(path.local.size()-1,size_t(std::max(0,path.advanceOffset)));
                const auto& point=path.local[i];
                sample.routePoint={float(point.x),p.y,float(point.z)};
                sample.hasLeg=distanceXZ(sample.routePoint,p)>std::max(2.5f,shape->width*1.4f);
            }
        }
        const auto prior=navTraffic.decision(t.equipment);
        const bool yielded=prior.action==bfnav::PassageAction::Wait;
        const bool opposed=prior.action!=bfnav::PassageAction::Free||t.traffic.waitingFor!=UINT32_MAX;
        if(t.course.observe(now,p,forward,goal,shape->front+shape->rear,sample.hasLeg?sample.routePoint:goal,
                            yielded,sample.awaitingRoute,opposed))t.rejoinPending=true;
        sample.oscillating=t.course.struggling(now);
        if(t.course.motion==RoadProgress::Advancing){
            t.driveProgress=now;t.driveAttempts=0;t.rejoinPending=false;
        }
    }else t.course={};
    sample.stalled=(now-t.moved>=96||sample.oscillating)&&now-t.born>=96;
    sample.queued=sample.stalled||(t.traffic.waitingFor!=UINT32_MAX&&
                  now-t.traffic.since>=18&&sample.speed()<1.7f);
    traffic.back().probeHeight=shape->height;traffic.back().turnRadius=shape->radius;
    traffic.back().requestedReverse=bot.input.get(shape->throttle)<-.1f;
    if(navSnapshot)if(const auto* body=navSnapshot->find(reinterpret_cast<bfnav::ObjectKey>(info.object))){
        auto& hull=traffic.back();
        hull.assembly=body->assembly;
        hull.halfWidth=std::max(hull.halfWidth,body->halfWidthFrom(t.position));
        hull.snapshotKey=body->key;
        hull.canMakeRoom=hull.controllable&&hull.onRoute&&hull.advancing&&!t.contact&&
            !bot.input.test(8)&&!bot.input.test(23)&&!navSnapshot->carries(body->key)&&
            (!body->assembly||body->assembly==body->key);
        if(hull.stalled&&hull.canMakeRoom&&hull.speed()<1.f){
            const auto* peer=bot.movement->lowSpeedObstacle();
            hull.noseBlocked=peer&&!peer->occupied&&!body->sameVehicle(*peer)&&
                RoadHull::dot(peer->centre-body->centre,forward)>.25f;
        }
    }
}
void AiTeamTactics::Impl::prepareRoadTraffic(){
    // The table and scene stay fixed for the whole batch. A worker
    // writes only its own wall lists. On the owner, conflict tests read
    // motion and bounds, never a worker's generated geometry.
    roadConflicts.resize(traffic.size());
    const auto* snapshot=navSnapshot.get();
    const auto* scene=navSurface.get();
    auto predict=[&]{
        for(size_t j=0;j<traffic.size();++j)roadConflicts[j]=roadConflict(traffic[j],traffic,true);
    };
    auto work=[&](size_t begin,size_t end){
        for(size_t j=begin;j<end;++j){
            auto& hull=traffic[j];
            if(!snapshot||!hull.snapshotKey||(!hull.advancing&&!hull.reversing))continue;
            const auto* body=snapshot->find(hull.snapshotKey);
            if(!body)continue;
            const float radius=std::min(60.f,std::max(hull.front,hull.rear)+hull.halfWidth+
                std::clamp(9.f+hull.speed()*1.5f,9.f,23.f));
            const float floor=body->centre.y-body->halfHeight+.32f;
            if(scene)hull.walls=scene->roadWalls(hull.position,radius,floor,
                body->centre.y+body->halfHeight,body->collisionGroups,body->detailedContact);
            if(hull.advancing&&!hull.reversing){
                auto host=*body;host.advancing=true;host.team=hull.team;
                snapshot->parkedEdges(host,radius,hull.walls);
            }
        }
    };
#if defined(__ANDROID__) || defined(OPENBF42_HOST_ANDROID_PLAN_TEST)
    if(auto* pool=FrameWorkers::current();pool&&traffic.size()>=32&&
       pool->allows(FrameWorkers::Stage::Plans)&&pool->capacity()){
        const auto moving=std::count_if(traffic.begin(),traffic.end(),[](const RoadHull& car){
            return car.snapshotKey&&(car.advancing||car.reversing);
        });
        if(moving>=24){
            auto& timing=roadTiming[moving<40?0:moving<64?1:2];
            const bool parallel=timing.choose(now);
            using Clock=std::chrono::steady_clock;
            const auto start=timing.sampling()?Clock::now():Clock::time_point{};
            if(parallel){
                const auto helpers=std::min(3u,1u+unsigned(moving/28));
                auto walls=pool->start(FrameWorkers::Stage::Plans,traffic.size(),2,helpers,work);
                predict();
                walls.join();
            }else{
                work(0,traffic.size());
                predict();
            }
            if(timing.sampling()){
                const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
                timing.observe(now,float(ns)/float(moving));
            }
            return;
        }
    }
#endif
    work(0,traffic.size());
    predict();
}
bool AiTeamTactics::Impl::clearDrive(const RoadHull& car,const AiLiveInformation& info,int type,
        float drive,float turn,float length,ObjectNode* obstacle,bool laneReverse){
    if(probeBudget<3||car.wallRoom(drive,turn,length,.06f)<length)return false;
    const auto forward=car.forward,side=car.right(),pos=car.position;
    constexpr float duration=.8f;
    const auto arc=car.motion(drive,turn,length,duration);
    if(navSnapshot){
        const auto key=reinterpret_cast<bfnav::ObjectKey>(info.object);
        if(const auto* hull=navSnapshot->find(key)){
            auto moving=*hull;
            moving.advancing=drive>0&&!car.reversing&&car.advancing;
            moving.team=car.team;
            const auto except=reinterpret_cast<bfnav::ObjectKey>(obstacle);
            const float margin=car.stalled?.05f:.12f;
            if(arc.yaw!=0||navSnapshot->carries(key)){
                if(navSnapshot->vehicleRisk(moving,drive*length/duration,arc.yaw/duration,duration,margin,0,except))return false;
            }else if(navSnapshot->sweep(moving,arc.travel,duration,margin,0,false,except))return false;
        }
    }
    const float bumper=drive>0?car.front:-car.rear;
    const auto start=pos+forward*bumper;
    const auto end=pos+arc.travel+arc.facing*bumper;
    const V3 endSide={arc.facing.z,0,-arc.facing.x};
    if(start.x<0||start.z<0||end.x<0||end.z<0||start.x>=terrain.worldSize||start.z>=terrain.worldSize||
       end.x>=terrain.worldSize||end.z>=terrain.worldSize)return false;
    const auto local=navigation.localVehicle(type);
    // A blocked margin cell must not trap a physically controllable
    // vehicle. Short escape probes still check slope, water, every
    // other hull and the real collision geometry ahead of both sides.
    const bool escape=length<=2.8f&&car.stalled&&
        (obstacle||(!available(start,type)&&available(end,type)));
    if(laneReverse){
        // In a one-cell vehicle corridor the authored mask already
        // describes legal pivots. The real bumper and both corners are
        // still swept above and tested against the terrain and scene below.
        const V3 pivot=pos+arc.travel;
        if(drive>=0||length>3.5f||!available(pivot,type)||
           !reverseGridTrace(local.map->level(local.minimumLevel),{pos.x,pos.z},{pivot.x,pivot.z}))return false;
    }else if(!escape&&(!available(end,type)||!originalAiMapTrace(local.map->level(local.minimumLevel),
                          {start.x,start.z},{end.x,end.z})))return false;
    const auto ground=terrain.facetedCollisionSurfaceAt(end.x,end.z);
    if(ground.height<terrain.waterLevelAt(end)-.3f||ground.normal.y<.57f||
       std::fabs(ground.height-pos.y)>length+2.f){
        // On a bridge the road mask refers to the deck. Verify an
        // uninterrupted support surface from this hull, not the riverbed.
        if(!navSurface||!navSurface->nearStructure(pos,2.f))return false;
        const auto* hull=navSnapshot?navSnapshot->find(car.snapshotKey):nullptr;
        if(!hull||hull->generation!=info.handle)return false;
        const V3 sole{pos.x,hull->centre.y-hull->halfHeight,pos.z};
        const auto support=[&](V3 from,V3 to){
            return navSurface->roadTrace(from,to,hull->collisionGroups,hull->detailedContact);
        };
        auto front=support(sole,start);
        if(!front)return false;
        if(!support(V3{start.x,front->height,start.z},end))return false;
    }
    for(float offset:{0.f,-.87f,.87f}){
        const V3 delta=side*(offset*car.halfWidth)+V3{0,car.probeHeight,0};
        const V3 after=endSide*(offset*car.halfWidth)+V3{0,car.probeHeight,0};
        const int advancingTeam=drive>0&&!car.reversing&&car.advancing?car.team:0;
        if(!driveRay(*info.object,start+delta,end+after,advancingTeam,obstacle?&obstacle->root():nullptr))return false;
    }
    return true;
}

std::optional<AiTeamTactics::RoadObservation> AiTeamTactics::roadObservation(const AiBotMainOwner& bot)const{
    const auto& a=*impl_;
    const auto* t=a.task(bot);
    if(!t||t->road<0||size_t(t->road)>=a.traffic.size())return {};
    const auto i=size_t(t->road);
    const auto& car=a.traffic[i];
    const auto& conflict=a.roadConflicts.at(i);
    if(car.key!=bot.currentEquipment||car.slot!=bot.id())return {};
    const auto& move=a.roadMoves.at(i);
    RoadObservation r;
    if(conflict.blocker)r.blocker=conflict.blocker->key;
    r.decision=int(a.navTraffic.decision(car.key).action);
    r.candidate=int(move.command.action);
    r.motion=t->course.motion;r.advanced=t->course.advanced;
    if(car.hasLeg){r.legX=car.routePoint.x;r.legZ=car.routePoint.z;}
    r.yieldingTo=a.navTraffic.decision(car.key).blocker;
    r.dx=car.forward.x;r.dz=car.forward.z;r.speed=car.speed();
    r.front=car.front;r.rear=car.rear;r.width=car.halfWidth;
    r.gap=conflict.gap;r.across=conflict.across;
    r.turn=move.command.steer;r.power=move.command.throttle;
    r.stalled=car.stalled;r.contact=car.canContact;r.backing=car.reversing;
    r.frontRoom=car.wallRoom(1,0,6);r.rearRoom=car.wallRoom(-1,0,6);
    const auto* info=a.orders.liveInformation(car.key);
    const int type=info?a.orders.ground.mobileSearchType(*info):-1;
    if(car.speed()<1.7f&&type>=0&&a.navigation.hasVehicle(size_t(type))&&a.navigation.isVehicleUsed(type)){
        unsigned bit=1;
        for(float drive:{1.f,-1.f})for(float turn:{0.f,-.8f,.8f}){
            const auto arc=car.motion(drive,turn,1.8f);
            if(roadLane(car,a.traffic,drive,turn,1.8f))r.lanes|=bit;
            if(car.wallRoom(drive,turn,1.8f,.06f)>=1.8f)r.wallMask|=bit;
            if(a.available(car.position+arc.travel+arc.facing*(drive>0?car.front:-car.rear),type))r.cellMask|=bit;
            bit*=2;
        }
    }
    return r;
}
}
