// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "ai_bot_construction.hpp"
#include "ai_server_bot_movement.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>

namespace bf {
namespace {
using namespace tactics;
using namespace bfnav::mesh;
bool samePoint(V3 a,V3 b){
    return simd_length_squared(a-b)<.01f;
}
std::optional<Profile> profileFor(const AiSearchMapSetup& declaration,
                                  const bfnav::Body& body){
    if(!(declaration.maxSlope>0&&std::isfinite(declaration.maxSlope)&&
         std::isfinite(declaration.waterDepth)))return {};
    // Height and radius are rounded up for sharing. Do not let a change
    // of stance give a walking route permission to enter crawl spaces.
    // Share conservative envelopes within the SAME declared grid.
    // These are capacity bins, not a table of known vehicle names.
    const float radius=body.foot?.36f:body.localRadius<=.5f?.5f:std::ceil(body.localRadius);
    const float height=body.foot?1.8f:std::max(2.f,std::ceil(body.localHeight));
    if(!(radius>0&&radius<=8&&height>.55f&&height<12))return {};
    return Profile{radius,height,.55f,std::min(84.f,declaration.maxSlope),
                   std::max(0.f,declaration.waterDepth),!body.foot,body.detailedContact};
}
}

void AiTeamTactics::Impl::invalidateMesh(MeshOrder& record){
    if(record.ticket){
        meshRoutes->cancel(*record.ticket);
        ++(record.driver?stats.roadMesh:stats.footMesh).stale;
    }
    record={};
}
void AiTeamTactics::Impl::expireMeshOrders(){
    // Covers death, transfer, changed equipment, loss of the order,
    // surrendering control to a player, and a slot no longer populated.
    for(size_t slot=0;slot<meshOrders.size();++slot){
        auto& order=meshOrders[slot];
        if(order.owner==UINT32_MAX||order.seen==now)continue;
        if(order.ticket){
            auto& m=order.driver?stats.roadMesh:stats.footMesh;
            if(tasks[slot].equipment!=order.owner||tasks[slot].side!=order.side)++m.switched;
            else if(const auto* bot=orders.bot(int(slot));bot&&bot->waypoints.revision()!=order.revision)++m.changed;
            else ++m.unavailable;
        }
        invalidateMesh(order);
    }
}
void AiTeamTactics::Impl::sampleMesh(size_t slot,const Task& task,AiBotMainOwner& bot,
                                     const AiLiveInformation& info){
    if(!navSnapshot||!task.ground||task.swimming||task.disembarking||task.holding||
       task.awaitingTransport||task.leavingHull||task.approaching!=UINT32_MAX||
       bot.activeCache!=0||bot.plan.locked||bot.invalidatePending||bot.orders().hasDirectedOrder())return;
    const auto* action=behavior(bot);
    const auto* waypoint=bot.waypoints.get();
    V3 goal;
    if(!action||action->urgencyGenerator!="BBMoveTo"||!waypoint||waypoint->id()!=1||
       waypoint->completed()||waypoint->error()||!waypoint->goalPoint(goal)||
       distanceXZ(task.position,goal)<std::max(6.f,waypoint->radius()))return;
    const auto& path=bot.paths.at(bot.activePath);
    if((path.phase!=AiBotPathPhase::Local&&path.phase!=AiBotPathPhase::Ready)||bot.obstaclesChanged||bot.smoothing.bypassState||
       (path.flags&4u))return;
    const auto inside=[&](V3 p){return p.x>=0&&p.z>=0&&p.x<terrain.worldSize&&
        p.z<terrain.worldSize&&std::isfinite(p.y);};
    if(!inside(goal)||!inside(task.position))return;
    const auto* body=navSnapshot->find(reinterpret_cast<bfnav::ObjectKey>(info.object));
    if(!body||body->generation!=info.handle||body->air||body->naval||body->foot==task.driver||
       (body->assembly&&body->assembly!=body->key))return;
    if(task.driver&&(task.road<0||!traffic[size_t(task.road)].advancing||navSnapshot->carries(body->key)))return;
    const int type=orders.ground.mobileSearchType(info);
    if(type<0)return;
    auto& record=meshOrders[slot];
    auto& metric=task.driver?stats.roadMesh:stats.footMesh;
    const auto gate=path.nextGate();
    const bool gateChanged=!path.matchesGate(record.gate);
    // Route to the current order leg. A change of waypoint or exact
    // equipment invalidates a ticket even if it happens to reuse the goal.
    if(record.owner!=info.handle||record.revision!=bot.waypoints.revision()||
       record.type!=type||record.side!=bot.side||!samePoint(record.goal,goal)||gateChanged){
        if(record.ticket){
            auto& prior=record.driver?stats.roadMesh:stats.footMesh;
            if(record.owner!=info.handle||record.side!=bot.side||record.type!=type)++prior.switched;
            else if(record.revision!=bot.waypoints.revision()||!samePoint(record.goal,goal))++prior.changed;
            else ++prior.segment;
        }
        invalidateMesh(record);
        record.owner=info.handle;record.side=bot.side;record.type=type;record.driver=task.driver;
        record.goal=goal;record.revision=bot.waypoints.revision();
        record.gate=gate;record.firstSeen=now;
    }
    record.seen=now;
    const auto& position=task.position;
    if(record.ticket){
        auto answer=meshRoutes->poll(*record.ticket);
        if(!answer&&now-record.requested<30)return;
        if(!answer)meshRoutes->cancel(*record.ticket);
        record.ticket.reset();
        if(!answer||distanceXZ(position,record.origin)>(task.driver?6.f:3.f)){
            if(answer)++metric.displaced;else ++metric.expired;
            ++metric.stale;record.retry=now+12;return;
        }
        record.retry=now+72;
        switch(answer->status){
        case State::NoStart:++metric.noStart;return;
        case State::NoGoal:++metric.noGoal;return;
        case State::Partial:++metric.partial;return;
        case State::Exhausted:++metric.exhausted;return;
        case State::CrossedMask:++metric.maskConflict;return;
        case State::WithinMask:++metric.complete;break;
        }
        if(answer->route.size()<2||answer->route.size()>512||
           distanceXZ(record.origin,answer->route.front())>(task.driver?1.5f:.85f)||
           std::fabs(body->centre.y-body->halfHeight-answer->route.front().y)>(task.driver?1.65f:.95f)||
           (!answer->selectedLayer&&std::fabs(record.targetHeight-answer->route.back().y)>(task.driver?1.65f:.95f))){
            ++metric.projected;return;
        }
        if(answer->selectedLayer)++metric.layerTargets;
        record.corridor=std::move(answer->route);record.corner=1;record.used=0;
        record.retry=now+120;
        return;
    }
    if(record.retry>now||!meshBudget||now-record.firstSeen<12)return;
    const bool struggling=task.driver&&traffic[size_t(task.road)].oscillating;
    // Active travel does not need a competing path. Confirm the same
    // order for several samples and keep the original queue running.
    if(!struggling&&!task.detour.active&&now-task.moved<(task.driver?24u:30u))return;
    if(task.driver){
        const auto& road=traffic[size_t(task.road)];
        if(road.reversing||road.awaitingRoute||task.drivePhase||
           task.traffic.waitingFor!=UINT32_MAX||navTraffic.decision(task.equipment).action!=bfnav::PassageAction::Free)return;
    }
    const auto* definition=navigation.groundDefinition(type);
    if(!definition)return;
    const auto agent=profileFor(*definition,*body);
    if(!agent)return;
    const auto vehicle=navigation.localVehicle(size_t(type));
    const auto& grid=vehicle.map->level(vehicle.minimumLevel);
    if(!meshRoutes->prepare(grid,*agent)){
        record.retry=now+30;return;
    }
    if(!navigation.isValidPosition(type,{position.x,position.z}))return;
    V3 target=goal;
    bool horizontal=gate.has_value();
    if(const auto* move=dynamic_cast<const AiMoveToWaypoints*>(waypoint);move&&!move->points().empty()){
        target=move->points().front().navigationPosition();
        horizontal|=move->points().front().lifted;
    }
    // Preserve the current tactical waypoint. If the original path still
    // has a strategic gate, use that gate rather than a later objective.
    if(gate){
        const auto p=originalAiStrategicPosition(*vehicle.strategicMap,path.strategic.front());
        target={float(p.x),0,float(p.z)};
        if(!inside(target))return;
        target.y=terrain.facetedCollisionSurfaceAt(target.x,target.z).height;
    }
    if(!navigation.isValidPosition(type,{target.x,target.z})||distanceXZ(position,target)<4.f)return;
    record.origin={position.x,body->centre.y-body->halfHeight,position.z};
    record.targetHeight=target.y;record.requested=now;record.corridor.clear();
    record.ticket=meshRoutes->submit(slot,grid,*agent,{record.origin,target,horizontal});
    if(record.ticket){++metric.submitted;--meshBudget;}
}

std::optional<V3> AiTeamTactics::Impl::meshStep(const Task& task,const AiBotMainOwner& bot,int type,float reach){
    if(!meshRoutes||bot.id()>=meshOrders.size()||bot.invalidatePending||
       (task.driver&&task.contact)||
       bot.activeCache!=0||bot.plan.locked||bot.orders().hasDirectedOrder()||
       bot.input.test(8)||bot.input.test(23)||bot.input.test(10))return {};
    auto& order=meshOrders[bot.id()];
    if(order.seen!=now||order.owner!=bot.currentEquipment||order.type!=type||
       order.revision!=bot.waypoints.revision()||order.corridor.empty()||
       now-order.requested>120||order.corner>=order.corridor.size())return {};
    const auto& path=bot.paths[0];
    if(!path.matchesGate(order.gate)||
       bot.smoothing.bypassState||bot.obstaclesChanged||(path.flags&4u))return {};
    const auto& pts=order.corridor;
    const auto* info=orders.liveInformation(order.owner);
    if(!info||!info->object||!navSnapshot)return {};
    const auto* body=navSnapshot->find(reinterpret_cast<bfnav::ObjectKey>(info->object));
    if(!body||body->generation!=order.owner)return {};
    auto p=task.position;
    p.y=body->centre.y-body->halfHeight;
    const float arrival=task.driver?std::max(1.5f,traffic[size_t(task.road)].halfWidth):.75f;
    while(order.corner<pts.size()&&distanceXZ(p,pts[order.corner])<arrival)++order.corner;
    if(order.corner==pts.size())return {};
    const V3 head=pts[order.corner],last=pts[order.corner-1];
    const V3 d=head-last;
    const float along=std::clamp(((p.x-last.x)*d.x+(p.z-last.z)*d.z)/std::max(.001f,d.x*d.x+d.z*d.z),0.f,1.f);
    const auto closest=last+d*along;
    if(distanceXZ(p,closest)>(task.driver?3.f:1.4f)||
       std::fabs(p.y-closest.y)>(task.driver?1.65f:.95f)){
        order.corridor.clear();order.retry=now+18;return {};
    }
    const auto local=navigation.localVehicle(type);
    const auto& fine=local.map->level(local.minimumLevel);
    const auto& smooth=local.map->level(navigation.vehicleSettings(type).smoothingLevel);
    const AiMapPoint from{p.x,p.z};
    const auto span=distanceXZ(p,head);
    auto aim=p+(head-p)*std::min(1.f,reach/span);
    const AiMapPoint to{aim.x,aim.z};
    // Validate the LIVE start, not only the centreline returned by the
    // worker. The steering caller also tests its actual swept footprint.
    if(!tactics::roadGridTrace(fine,from,to)||
       (&fine!=&smooth&&!tactics::roadGridTrace(smooth,from,to))||
       originalAiSmoothingCorridorBlocked(from,to,bot.restrictions))return {};
    if(!task.driver){
        // Cutting a corner in XZ is legal only when the supporting
        // surface also connects the actor to the selected elevation.
        if(!navSurface)return {};
        const auto support=navSurface->trace(p,aim);
        if(!support||std::fabs(support->y-aim.y)>.6f)return {};
        aim=*support;
    }else{
        const auto& car=traffic[size_t(task.road)];
        const auto direction=aim-p;
        if(car.walls.blocked(p,direction/std::max(.01f,distanceXZ(p,aim)),car.halfWidth,0,distanceXZ(p,aim)))return {};
    }
    ++(task.driver?stats.roadMesh:stats.footMesh).checked;
    return aim;
}
void AiTeamTactics::Impl::countMeshStep(size_t slot,bool driver){
    auto& order=meshOrders[slot];
    auto& metric=driver?stats.roadMesh:stats.footMesh;
    if(!order.used)++metric.orders;
    order.used=now;
    ++metric.adopted;
}
}
