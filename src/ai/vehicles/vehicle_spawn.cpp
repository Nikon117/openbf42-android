// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "ai_server_soldiers.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "ai_waypoint_orders.hpp"
#include "ai_path_geometry.hpp"
#include "terrain.hpp"
#include <algorithm>

namespace bf {
using namespace tactics;

int AiTeamTactics::availableDrivers(int side,float x,float z,float radius)const{
    int count=0;
    for(const auto& v:impl_->availableSeats){
        const float dx=v.position.x-x,dz=v.position.z-z;
        if((v.teams&(1u<<side))&&dx*dx+dz*dz<=radius*radius&&impl_->freeDriver(v.handle))++count;
    }
    return count;
}

std::optional<size_t> AiTeamTactics::driverSpawn(size_t slot,int team,int& group){
    auto& a=*impl_;
    if(!a.enabled||slot>=a.desired.size()||team<1||team>2||group<=0||!a.spawnCatalog)return {};
    const auto& catalog=*a.spawnCatalog;
    const auto assigned=catalog.groups.find(group);
    if(assigned==catalog.groups.end()||assigned->second.team!=team)return {};
    auto ordinary=[](const SoldierSpawnPoint& p){
        return p.vehicle<0&&!p.parachute&&!p.enterOnSpawn&&!p.aiEnterOnSpawn;
    };
    for(auto i:assigned->second.points)if(!ordinary(catalog.points.at(i)))return {};
    const auto previous=a.desired[slot];
    if(previous!=UINT32_MAX){a.pickups.erase(previous);a.desired[slot]=UINT32_MAX;}
    uint32_t preferred=UINT32_MAX;
    size_t marker=0;
    float best=92.f;
    for(const auto& car:a.availableSeats){
        if(!(car.teams&(1u<<team))||!a.freeDriver(car.handle))continue;
        const auto* info=a.orders.liveInformation(car.handle);
        if(!info||!info->object||a.placed->pcoOccupied(*info->object))continue;
        for(const auto& [id,g]:catalog.groups){
            if(id<=0||g.team!=team||!g.active||g.disableBots)continue;
            for(size_t i:g.points){
                const auto& p=catalog.points.at(i);
                if(!p.active||!ordinary(p))continue;
                const auto pos=p.authoredWorld.columns[3].xyz;
                const float distance=distanceXZ(pos,car.position)+(id==group?0.f:5.f);
                if(distance>=best||(!car.aircraft&&distance>=76.f)||std::fabs(pos.y-car.position.y)>9.f)continue;
                if(!originalSpawnPointActive(p,a.placed->inputs(p,team),true))continue;
                marker=i;preferred=car.handle;best=distance;
            }
        }
    }
    // Only ordinary active spawns in the assigned group can supply
    // extra crew. Six metres of walking cost breaks close choices.
    const bool selectingPilot=std::any_of(a.availableSeats.begin(),a.availableSeats.end(),
        [&](const auto& seat){return seat.aircraft&&seat.handle==preferred;});
    if(!selectingPilot&&(preferred==UINT32_MAX||best>12.5f)){
        for(const auto& seat:a.crew){
            if(!a.crewReady(seat,team)||!a.freeDriver(seat.handle))continue;
            for(auto i:assigned->second.points){
                const auto& p=catalog.points.at(i);
                if(!p.active||!ordinary(p))continue;
                const auto pos=p.authoredWorld.columns[3].xyz;
                const float d=distanceXZ(pos,seat.position);
                if(d>58.f||d-6.f>=best||std::fabs(pos.y-seat.position.y)>8.f||
                   !originalSpawnPointActive(p,a.placed->inputs(p,team),true))continue;
                best=d-6.f;marker=i;preferred=seat.handle;
            }
        }
    }
    if(preferred==UINT32_MAX)return {};
    const int selected=catalog.points[marker].group;
    ++a.stats.offers;
    if(selected!=group)++a.stats.changedGroup;
    group=selected;
    a.assignDriver(slot,team,preferred,a.now+420);
    return marker;
}
}
