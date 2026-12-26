// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "ai_server_soldiers.hpp"
#include "ai_waypoint_orders.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>

namespace bf {
using namespace tactics;
namespace {
void consider(TacticalContext& v,const AiFireWeapon* weapon,bool selected){
    if(!weapon)return;
    const auto& def=weapon->definition();
    if(!def.initialized||def.healing||def.useAimerOnly||def.isThrown||def.indirect)return;
    v.gun(def.minimumRange,def.maximumRange,weapon->ammunition(),selected);
}
uint8_t smallCount(unsigned value){return uint8_t(std::min(value,255u));}
}

void AiTeamTactics::Impl::observeEnvironment(size_t slot,Task& task,AiBotMainOwner& bot,
                                             const AiLiveInformation& own){
    if(!soldiers||!own.object||task.equipment!=own.handle||!task.ground||
       bot.plan.locked||bot.orders().hasDirectedOrder()||task.swimming||task.disembarking){
        task.situation={};task.weights={};return;
    }
    auto& world=soldiers->soldiers;
    const auto previous=task.situation;
    TacticalContext v;
    v.sampled=now;v.vehicle=task.driver;v.assault=task.push;
    v.closeToGoal=task.routeLength>0&&task.routeLength<55.f;
    v.protectedPoint=task.holding;
    const auto* row=behavior(bot);
    v.current=row?row->id:-1;
    v.changedAt=previous.current==v.current&&previous.fresh(now)?previous.changedAt:now;
    v.stableUntil=v.changedAt+24;
    const auto& pos=task.position;
    const auto* way=bot.waypoints.get();
    V3 end{};
    v.transit=way&&way->id()==1&&!way->completed()&&!way->error()&&way->goalPoint(end);
    const V3 leg=v.transit?end-pos:V3{};
    const auto key=reinterpret_cast<bfnav::ObjectKey>(own.object);
    const bool stagger=(now/6)%4==slot%4;
    const bool refresh=stagger||!previous.lastScan||now-previous.lastScan>=24;
    // The spatial index is built once for the whole match tick. No global
    // scan per actor and no enemy locations are taken from that index.
    if(refresh&&navSnapshot){
        const auto near=navSnapshot->support(key,pos,task.side,leg);
        task.nearbyDrivers=std::min(9u,near.drivers);
        v.nearFriends=smallCount(near.soldiers);v.advancing=smallCount(near.advancing);
        v.wounded=smallCount(near.injured);v.waitingVehicles=smallCount(near.queued);
        v.lastScan=now;
    }else if(navSnapshot){
        v.nearFriends=previous.nearFriends;v.advancing=previous.advancing;
        v.wounded=previous.wounded;v.waitingVehicles=previous.waitingVehicles;
        v.lastScan=previous.lastScan;
    }else task.nearbyDrivers=0;
    if(task.driver){
        const auto up=own.transformation().columns[1].y;
        v.slope=std::clamp((1.f-up)*4.f,0.f,1.f);
        v.congested=task.course.struggling(now)||task.course.waiting||
            (task.traffic.waitingFor!=UINT32_MAX&&v.waitingVehicles>0);
        if(placed)if(const auto* armor=placed->directArmor(*own.object)){
            if(armor->maxHitpoints>0)v.health=std::clamp(float(armor->hitpoints)/armor->maxHitpoints,0.f,1.f);
            v.critical=armor->critical||v.health<.28f;
        }
    }else if(own.flags&1u){
        const auto& physical=world.primary().physical(*own.object);
        if(physical.hasInformation(own))
            v.health=std::clamp(physical.health(own.handle),0.f,1.f);
    }
    V3 threat{};
    float nearest=std::numeric_limits<float>::infinity();
    for(const auto* enemy:bot.classifiedVision.enemies){
        if(!enemy||enemy->lost)continue;
        const auto d=enemy->worldPoint-pos;
        const float squared=simd_length_squared(d);
        if(!(squared>.0001f&&std::isfinite(squared)))continue;
        if(v.seen<255)++v.seen;
        if(squared>=nearest)continue;
        nearest=squared;threat=enemy->worldPoint;v.source=enemy->information;
    }
    if(v.seen)v.range=std::sqrt(nearest);
    const double time=world.time();
    if(const auto* recent=bot.incomingFire.mostRecent()){
        const double age=time-recent->time;
        if(age>=-.05&&age<1.8){
            v.incoming=true;v.direct=recent->amplified;
            if(!v.seen)threat=V3{recent->first[0],recent->first[1],recent->first[2]};
        }
    }
    if(!v.incoming&&!v.seen){
        for(const auto* sound:bot.hearing.published()){
            if(!sound||!sound->heard||sound->information==own.handle)continue;
            const double age=time-sound->time;
            if(age>=-.05&&age<2.5&&simd_length_squared(sound->position-pos)<45.f*45.f){
                v.heard=true;break;
            }
        }
    }else{
        const auto delta=threat-pos;
        const float len=std::hypot(delta.x,delta.z);
        if(len>.25f&&std::isfinite(len)){
            const auto forward=own.transformation().columns[2].xyz;
            v.flanked=RoadHull::dot(delta,forward)<-.15f*len;
            const float travel=std::hypot(leg.x,leg.z);
            if(travel>1.f)v.escapeAlignment=std::clamp(-RoadHull::dot(leg,delta)/(len*travel),-1.f,1.f);
            if(!task.driver&&navSurface){
                // A cover observation is specific to a position and bearing.
                // Retain only the two exposure bits, never a borrowed face.
                const auto* actor=bot.player().getPlayer();
                const float px=pos.x-previous.coverX,pz=pos.z-previous.coverZ;
                const float direction=(delta.x*previous.bearingX+delta.z*previous.bearingZ)/len;
                if(stagger||!previous.lastCover||now-previous.lastCover>=24||previous.source!=v.source||
                   px*px+pz*pz>1.f||direction<.94f){
                    if(coverBudget){
                        if(actor&&actor->soldier()){
                            --coverBudget;
                            const V3 feet={pos.x,actor->soldier()->soleHeight(),pos.z};
                            const auto screen=navSurface->screening(feet,threat);
                            v.hasScreen=screen.low;
                            v.sheltered=screen.low&&(screen.standing||actor->soldier()->pose()!=0);
                            v.coverX=pos.x;v.coverZ=pos.z;
                            v.bearingX=delta.x/len;v.bearingZ=delta.z/len;
                            v.lastCover=now;
                        }
                    }
                }else{
                    v.hasScreen=previous.hasScreen;v.sheltered=previous.sheltered;
                    v.coverX=previous.coverX;v.coverZ=previous.coverZ;
                    v.bearingX=previous.bearingX;v.bearingZ=previous.bearingZ;
                    v.lastCover=previous.lastCover;
                }
            }
        }
    }
    // Only an actual current Armament contributes a range estimate.
    // Mod weapons that expose utility or indirect actions retain their
    // own rules instead of being interpreted as an empty direct-fire gun.
    if(v.seen&&(own.flags&16u)){
        if(task.driver){
            auto* station=soldiers->vehicle(*own.object);
            if(station&&station->owns(*own.object))
                for(int i=0;i<8;++i)consider(v,station->fireWeapon(own.handle,i).get(),true);
        }else{
            auto& arm=world.primary().armament(*own.object);
            if(arm.hasInformation(own)){
                const int active=arm.activeWeapon(own.handle);
                for(int i=0;i<8;++i)consider(v,arm.weapon(own.handle,i).get(),i==active);
            }
        }
    }
    task.situation=v;
    task.weights=tacticalWeights(v);
    ++stats.contexts;
    if(v.incoming)++stats.underFire;
    if(v.heard)++stats.heard;
    if(v.lastCover==now)++stats.coverChecks;
    if(v.hasScreen)++stats.screened;
    if(v.effectiveness>0)++stats.inRange;
    if(v.congested)++stats.trafficAware;
    if(v.nearFriends)++stats.supported;
}
}
