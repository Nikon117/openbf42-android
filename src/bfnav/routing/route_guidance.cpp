// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "ai_main_construction.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include <algorithm>
#include <cmath>

namespace bf {
using namespace tactics;
bool AiTeamTactics::Impl::connectAreas(const AiStrategicMap& map,AiBotPath& path,unsigned& limit){
    const auto goal=*path.encodedGoal;
    auto field=std::find_if(fields.begin(),fields.end(),[&](auto& f){return f->matches(map,goal);});
    if(field==fields.end()){
        if(!limit)return false;
        if(fields.size()<32){fields.emplace_back();field=fields.end()-1;}
        else field=std::min_element(fields.begin(),fields.end(),[](auto& a,auto& b){return a->last<b->last;});
        *field=std::make_unique<RouteField>(map,goal);
    }
    (*field)->last=now;
    return (*field)->find(path,limit);
}
void AiTeamTactics::Impl::guide(AiBotMainOwner& bot,const AiLiveInformation& info,const Task& t){
    // Share unoccupied segments only. A pending A* owns its resource
    // until a replacement path to the same segment is fully validated.
    if((t.driver&&(t.road<0||bot.activeCache!=0||t.drivePhase))||
       bot.plan.locked||bot.smoothing.bypassState||bot.obstaclesChanged||
       (bot.activeCache!=0&&bot.activeCache!=2)||!bot.waypoints.get()||
       bot.waypoints.get()->id()!=1)return;
    auto& path=bot.paths.at(bot.activePath);
    if((path.phase!=AiBotPathPhase::Strategic&&path.phase!=AiBotPathPhase::Local)||
       path.local.size()!=1||!path.encodedGoal||!path.encodedStart||!path.target||(path.flags&4u))return;
    const auto* op=behavior(bot);
    if(!op||!((bot.activeCache==0&&op->urgencyGenerator=="BBMoveTo")||
              (bot.activeCache==2&&op->urgencyGenerator=="BBChange")))return;
    if(bot.pathResource!=-1&&now-t.moved<21)return;
    const int type=orders.ground.mobileSearchType(info);
    if(type<0||!navigation.hasVehicle(size_t(type))||!navigation.isVehicleUsed(type))return;
    const auto v=navigation.localVehicle(type);
    ++stats.waiting;
    if(path.phase==AiBotPathPhase::Strategic){
        const auto& map=*v.strategicMap;
        const auto start=*path.encodedStart,goal=*path.encodedGoal;
        if(!originalAiSameStrategicArea(map,start,start)||!originalAiSameStrategicArea(map,goal,goal))return;
        if(originalAiSameStrategicArea(map,start,goal))path.phase=AiBotPathPhase::Local;
        else{
            if(!connectAreas(map,path,budget))return;
        }
        if(bot.pathResource!=-1)main.pathfinding().resources().release(bot.pathResource);
        ++stats.routed;
        if(t.driver)++stats.vehicleRoutes;
    }
    // Unresolved obstacle owners still belong to the ordinary pathfinder.
    if(!bot.potentialObstacles.empty()&&bot.restrictions.empty())return;
    const bool final=path.strategic.empty();
    const auto dest=final?*path.target:originalAiStrategicPosition(*v.strategicMap,path.strategic.front());
    const AiMapPoint from{t.position.x,t.position.z}, to{float(dest.x),float(dest.z)};
    const auto& fine=v.map->level(v.minimumLevel);
    const auto& smooth=v.map->level(navigation.vehicleSettings(type).smoothingLevel);
    if(std::fabs(from[0]-to[0])>140||std::fabs(from[1]-to[1])>140||
       !navigation.isValidPosition(type,from)||!navigation.isValidPosition(type,to))return;
    const float width=t.driver?traffic[size_t(t.road)].halfWidth:0.f;
    if(t.driver){
        // Do not shorten a still valid leg just because the next strategic
        // exit has been found. The ordinary controller owns the last corner.
        const auto& head=path.local.front();
        const float remaining=std::hypot(float(head.x)-from[0],float(head.z)-from[1]);
        if(remaining>std::max(8.f,2.f*width))return;
    }
    if(vehicleLaneOpen(fine,smooth,from,to,width)){
        if(!bot.restrictions.empty()&&originalAiSmoothingCorridorBlocked(from,to,bot.restrictions))return;
        path.local.push_back({dest.x,v.minimumLevel,dest.z});
        ++stats.clear;
    }else{
        if(now-t.moved<(final?60u:30u))return;
        auto& collection=final?arrivals:passages;
        auto p=std::find_if(collection.begin(),collection.end(),[&](auto& q){return q->matches(to,fine,smooth,final);});
        if(p==collection.end()){
            if(!localBudget)return;
            if(collection.size()<(final?16u:40u)){collection.emplace_back();p=collection.end()-1;}
            else p=std::min_element(collection.begin(),collection.end(),[](auto& a,auto& b){return a->last<b->last;});
            *p=std::make_unique<Passage>(to,fine,smooth);
        }
        (*p)->last=now;
        std::deque<AiMapPosition> candidate;
        if(!(*p)->route(from,localBudget,candidate))return;
        if(candidate.back().x!=dest.x||candidate.back().z!=dest.z)
            candidate.push_back({dest.x,v.minimumLevel,dest.z});
        auto cursor=from;
        if(t.driver||!bot.restrictions.empty())for(const auto& step:candidate){
            const AiMapPoint q{float(step.x),float(step.z)};
            if(t.driver&&!vehicleLaneOpen(fine,smooth,cursor,q,width))return;
            if(originalAiSmoothingCorridorBlocked(cursor,q,bot.restrictions))return;
            cursor=q;
        }
        path.local.insert(path.local.end(),candidate.begin(),candidate.end());
        ++stats.detours;
    }
    if(bot.pathResource!=-1)main.pathfinding().resources().release(bot.pathResource);
    if(t.driver)++stats.vehicleSegments;
    if(final)path.phase=AiBotPathPhase::Ready;
    else{
        path.completedStrategicPoint=path.strategic.front();
        path.flags|=2u;path.strategic.pop_front();
    }
}
}
