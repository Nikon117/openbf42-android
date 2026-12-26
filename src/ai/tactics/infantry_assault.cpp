// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "soldier_kit_world.hpp"
#include "ai_bot_construction.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "ai_waypoint_orders.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include "ai_server_bot_movement.hpp"
#include "animation_state.hpp"
#include "ai/tactics/order_intent.hpp"

namespace bf {
using namespace tactics;
bool AiTeamTactics::Impl::coverApproach(size_t slot,Task& t,AiBotMainOwner& bot,const Sector& home,int type){
    // With no reachable attack, hold the approaches instead of piling up
    // on the pole. Use only public objective positions and the infantry map.
    if(now<t.checkPerimeter||!available(t.position,type))return false;
    t.checkPerimeter=now+60;
    const auto& f=game.catalog().points[home.point];
    const auto centre=f.position;
    float nearest=std::numeric_limits<float>::infinity(),bearing=0;
    for(size_t i=0;i<game.points().size();++i){
        if(game.points()[i].team!=3-t.side)continue;
        const auto enemy=game.catalog().points[i].position;
        const float distance=distanceXZ(centre,enemy);
        if(distance<nearest){nearest=distance;bearing=std::atan2(enemy.z-centre.z,enemy.x-centre.x);}
    }
    const auto vehicle=navigation.localVehicle(size_t(type));
    const auto& cells=vehicle.map->level(vehicle.minimumLevel);
    const unsigned seed=unsigned(slot)*79u+unsigned(home.point)*67u+now/450;
    const float arc=std::isfinite(nearest)?2.5f:6.28318530718f;
    const auto start=AiMapPoint{t.position.x,t.position.z};
    for(unsigned n=0;n<20;++n){
        const float angle=bearing+(fraction(seed+n*17u)-.5f)*(n<10?arc:6.28318530718f);
        const float radius=f.radius+12.f+fraction(seed*13u+n*7u)*18.f;
        auto end=centre+V3{std::cos(angle)*radius,0,std::sin(angle)*radius};
        if(!available(end,type))continue;
        const auto floor=terrain.facetedCollisionSurfaceAt(end.x,end.z);
        if(floor.normal.y<.78f||std::fabs(floor.height-t.position.y)>9.f||
           (terrain.waterLevel!=-1&&floor.height<terrain.waterLevelAt(end)))continue;
        const auto goal=AiMapPoint{end.x,end.z};
        if(!originalAiMapTrace(cells,start,goal)||
           originalAiSmoothingCorridorBlocked(start,goal,bot.restrictions))continue;
        end.y=floor.height+AiMoveToWaypoint::terrainLift;
        bot.waypoints.replace(std::make_unique<AiMoveToWaypoints>(5.f,2,std::vector<AiMoveToWaypoint>{{end,-1,true}}));
        bot.invalidatePending=true;
        t.lastOrder=now;
        ++stats.perimeter;
        return true;
    }
    return false;
}

void AiTeamTactics::Impl::assault(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info){
    // Neighbouring groups alternate short advances between volleys.
    // Only use an existing assault order and a clear, walkable corridor;
    // aiming, target selection, weapon timing and pose stay with Fire.
    if(t.driver||t.swimming||!bot.movement||bot.plan.locked||bot.orders().hasDirectedOrder()||
       t.approaching!=UINT32_MAX||t.detour.active||!probeBudget||
       !advanceWindow(now,bot.id()))return;
    const auto* op=behavior(bot);
    if(!op||op->urgencyGenerator!="BBFireInfantery")return;
    const auto* wp=dynamic_cast<const AiMoveToWaypoints*>(bot.waypoints.get());
    if(!wp||wp->points().empty()||wp->error()||wp->completed())return;
    const bool terminal=wp->hasFlag()&&wp->points().size()==1&&t.push&&t.focus>=0;
    const bool landingLeg=t.bridgehead&&wp->points().back().strategicObject>=0&&!t.closeThreat;
    if(!terminal&&!landingLeg)return;
    const auto* soldier=bot.player().getPlayer()->soldier();
    if(!soldier||soldier->pose()==2||soldier->seated()||soldier->parachuteOpen())return;
    const auto* lower=soldier->lowerAnimation();
    if(!lower||(lower->flags()&0x18u))return;
    const auto goal=wp->points().front().position;
    const auto pos=t.position;
    if(terminal){
        const auto& point=game.catalog().points[sectors[t.focus].point];
        if(distanceXZ(goal,point.position)>=point.radius)return;
    }
    const float d=distanceXZ(pos,goal);
    if(d<2||(!landingLeg&&d>95))return;
    const int type=orders.ground.mobileSearchType(info);
    if(type<0||!navigation.hasVehicle(size_t(type))||!navigation.isVehicleUsed(type)||!available(pos,type))return;
    auto end=pos+(goal-pos)*(std::min(d,4.f)/d);
    const auto v=navigation.localVehicle(type);
    if(!available(end,type)||!originalAiMapTrace(v.map->level(v.minimumLevel),{pos.x,pos.z},{end.x,end.z})||
       originalAiSmoothingCorridorBlocked({pos.x,pos.z},{end.x,end.z},bot.restrictions))return;
    end.y=terrain.facetedCollisionSurfaceAt(end.x,end.z).height;
    if(std::fabs(end.y-pos.y)>2.2f||end.y<terrain.waterLevelAt(end)-.2f)return;
    const V3 height={0,.84f,0};
    if(!clearRay(*info.object,pos+height,end+height))return;
    bot.movement->suggestAdvance({end.x,end.z});++stats.bounds;
}
}
