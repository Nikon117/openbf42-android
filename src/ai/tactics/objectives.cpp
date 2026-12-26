// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai/tactics/order_intent.hpp"
#include "ai_bot_construction.hpp"
#include "ai_main_construction.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "ai/strategy/ai_strategic_roster.hpp"
#include "ai_waypoint_orders.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>
#include "ai_server_bot_movement.hpp"

namespace bf {
using namespace tactics;
// Use the same side-specific area graph as the strategic planner. Its
// connections are indexed at the destination, starting with the origin.
bool AiTeamTactics::Impl::reachable(const Area* from,const Area& to,int group,int type,size_t si)const{
    const auto& target=areas.areaFor(to);
    if(!from||!permits(target,group,type))return false;
    if(from==&to)return true;
    const auto& groups=target.groupConnections[si];
    if(group<0||size_t(group)>=groups.size())return false;
    const auto& routes=groups[group];
    auto r=routes.find(from);
    if(r==routes.end())return false;
    for(auto* leg:r->second)if(!leg||!permits(areas.areaFor(*leg),group,type))return false;
    return true;
}

// Narrow the terminal objective to the real flag radius. Keep large
// vehicles at reachable approach points when a flag is inside a building.
bool AiTeamTactics::Impl::destination(bool driver,const ConquestControlPointDefinition& point,
                 unsigned seed,int type,V3& out)const{
    const float angle=6.28318530718f*fraction(seed);
    for(unsigned n=0;n<16;++n){
        float a=angle+2.39996323f*float(n);
        float radius=point.radius*(.12f+.44f*fraction(seed+n*17));
        if(n==7)radius=0;
        if(n>=8)radius=point.radius*(.66f+.25f*fraction(seed+n*7));
        if(driver&&n>=12)radius=point.radius+4.f*float(n-11);
        auto p=point.position+V3{std::cos(a)*radius,0,std::sin(a)*radius};
        if(!available(p,type))continue;
        const float height=terrain.facetedCollisionSurfaceAt(p.x,p.z).height;
        const float dy=height-point.position.y;
        if(!driver&&radius*radius+dy*dy>point.radius*point.radius)continue;
        p.y=height+AiMoveToWaypoint::terrainLift;out=p;return true;
    }
    return false;
}

// Read the order in force even during a partial decision update, combat or
// a seat search. Never commit a soldier to a second, independently rated flag.
void AiTeamTactics::Impl::observeOrder(Task& t,AiBotMainOwner& bot,const AiMoveToWaypoints* route) {
    const auto* roster=main.strategicRoster(t.side);
    const int assigned=roster?roster->orderedObject(int(bot.id())):-1;
    const int id=orderedArea(route,assigned);
    const bool directed=bot.orders().hasDirectedOrder();
    const int focus=!directed&&id>=0&&size_t(id)<sectorByArea.size()?sectorByArea[id]:-1;
    if(t.focus!=focus){
        t.focus=focus;
        t.attempts=0;
        t.lastOrder=0;
    }
    t.push=t.holding=false;
    t.routeLength=0;
    if(directed)return;
    if(focus<0) {
        // A mountain pass, bridge or airfield can be an objective without
        // being a capturable flag. Retain the real march distance.
        if(route&&!route->points().empty()&&!route->completed()&&!route->error())
            t.routeLength=distanceXZ(t.position,route->points().back().position);
        return;
    }
    const auto& s=sectors[focus];
    const auto& point=game.catalog().points[s.point];
    const auto& flag=game.points()[s.point];
    t.routeLength=distanceXZ(t.position,point.position);
    t.holding=simd_length_squared(t.position-point.position)<=point.radius*point.radius;
    t.push=!t.holding&&flag.team!=t.side&&s.area->takeable[t.side-1]&&
        (!point.onlyTakeableByTeam||point.onlyTakeableByTeam==unsigned(t.side));
    t.awaitingTransport=false;
}

void AiTeamTactics::Impl::assign(size_t slot,AiBotMainOwner& bot) {
    auto& t=tasks[slot];
    if(!t.ground||t.equipment!=bot.currentEquipment||!bot.movement||bot.plan.locked||
       t.detour.active||t.drivePhase||t.approaching!=UINT32_MAX||now-t.born<30||
       bot.orders().hasDirectedOrder())return;
    const auto* running=behavior(bot);
    if(running){
        const auto& op=running->urgencyGenerator;
        if(op!="BBMoveTo"&&op!="BBIdle"&&op!="BBScout")return;
    }
    auto* list=bot.waypoints.get();
    ++stats.review;
    if(!list||(list->id()!=1&&list->id()!=8))return;
    const auto* roster=main.strategicRoster(t.side);
    if(!roster)return;
    const auto* from=areas.areaById(roster->currentObject(int(slot)));
    if(!from)return;
    const auto* info=orders.liveInformation(t.equipment);
    if(!info||!info->object)return;
    const int type=orders.ground.mobileSearchType(*info);
    if(type<0||!navigation.hasVehicle(size_t(type))||!navigation.isVehicleUsed(type))return;
    const int equipment=orders.ground.unitEquipmentType(*info);
    if(equipment<0)return;
    const int group=orders.vehicleGroup(equipment);
    if(group<0)return;
    ++stats.considered;
    const auto si=size_t(t.side-1);
    const bool idle=list->completed()||list->error()||list->id()==8;
    const bool stuck=now-t.moved>(t.driver?225u:150u);
    const bool recovering=stuck&&now-t.lastOrder>300;
    // Amphibious staging is only available when no land route exists. Do
    // not redirect an in-flight move, a beach order or a directed order.
    if(!t.driver&&landingUsers&&((from->objectTypeFlags&(1u<<5))||
                                  !areas.areaFor(*from).landingZones.empty())){
        bool open=false,land=false;
        for(const auto& s:sectors){
            const auto& point=game.catalog().points[s.point];
            if(game.points()[s.point].team==t.side||!s.area->takeable[si]||
               (point.onlyTakeableByTeam&&point.onlyTakeableByTeam!=unsigned(t.side)))continue;
            open=true;
            if(reachable(from,*s.area,group,equipment,si)){land=true;break;}
        }
        t.awaitingTransport=open&&!land;
        if(t.awaitingTransport){stage(t,bot,*from,type,idle);return;}
    }else t.awaitingTransport=false;
    if(t.focus<0)return;
    if(t.holding){
        ++stats.holds;
        // With no remaining offensive objective, cover the perimeter of
        // the assigned area. Never take an actual transit order away.
        auto& home=sectors[t.focus];
        auto& own=home.forces[si];
        if(!t.driver&&!openObjectives[si]&&idle&&now-t.moved>=150&&!t.contact&&!t.swimming&&
           !t.disembarking&&now>=own.dispatchAfter&&now>=t.departureUntil&&
           roster->orderedObject(int(slot))==home.area->objectId&&
           canRelieve(game.catalog().points[home.point],game.points()[home.point],
                      t.side,own.guards,groundCount[si])&&coverApproach(slot,t,bot,home,type)){
            --own.guards;own.dispatchAfter=now+24;
            t.departing=t.focus;t.departureUntil=now+270;t.holding=false;
        }
        return;
    }
    if(!t.push||t.contact||!idle||now-t.lastOrder<90)return;
    const auto& s=sectors[t.focus];
    const auto& area=*s.area;
    const auto& meta=game.catalog().points[s.point];
    const bool landed=shoreOrders[slot].landed&&shoreOrders[slot].until>now;
    if(!area.objectId||roster->orderedObject(int(slot))!=*area.objectId||
       !reachable(from,area,group,equipment,si)||(!recovering&&!landed&&t.routeLength>60.f))return;

    // Recover a failed or prematurely completed order along the SAME
    // authored connections. No independent attack selection or new goal.
    std::vector<AiMoveToWaypoint> points;
    if(from!=&area){
        const auto& route=areas.areaFor(area).groupConnections[si].at(group).at(from);
        for(const auto* leg:route){
            if(leg==from||leg==&area)continue;
            const auto pos=leg->spatial.sidePosition[si];
            V3 p={pos[0],0,pos[1]};
            if(distanceXZ(p,t.position)<25||!available(p,type))continue;
            p.y=terrain.facetedCollisionSurfaceAt(p.x,p.z).height+AiMoveToWaypoint::terrainLift;
            points.push_back({p,leg->objectId.value_or(-1),true});
        }
    }
    const auto& positions=areas.areaFor(area).orderPositions;
    const auto end=size_t(type)<positions.size()?positions[type]:area.spatial.sidePosition[si];
    V3 dest{end[0],0,end[1]};
    if(!available(dest,type)){
        if(t.driver||!destination(false,meta,unsigned(slot)+43u*t.attempts,type,dest))return;
    }else dest.y=terrain.facetedCollisionSurfaceAt(dest.x,dest.z).height+AiMoveToWaypoint::terrainLift;
    points.push_back({dest,*area.objectId,true});
    const float radius=t.driver?std::clamp(meta.radius*.24f,3.f,8.f):std::clamp(meta.radius*.11f,1.f,3.f);
    auto order=std::make_unique<AiMoveToWaypoints>(radius,2,points);
    ++t.attempts;
    if(orders.refineGroundOrder)orders.refineGroundOrder(bot,*info,*order);
    if(t.driver&&!order->hasFlag()&&t.routeLength<=meta.radius+radius)return;
    bot.waypoints.replace(std::move(order));
    bot.invalidatePending=true;
    t.lastOrder=now;
    ++stats.issued;
    ++stats.approaches;
    if(recovering)++stats.recoveries;
}

void AiTeamTactics::refineGroundOrder(AiBotMainOwner& bot,const AiLiveInformation& info,AiMoveToWaypoints& order){
    auto& a=*impl_;
    if(!a.enabled||!a.main.actionState().strategicEnabled||bot.id()>=a.tasks.size()||bot.side<1||bot.side>2||order.points().empty()||
       (info.flags&12u)!=12u||bot.orders().hasDirectedOrder())return;
    const bool driver=(info.types&0x400000u)==0;
    if(driver&&(!bot.movement||!bot.movement->followsRoad(info)||!(info.flags&1u)||!groundMovement(bot,false)))return;
    const int type=a.orders.ground.mobileSearchType(info);
    if(type<0||!a.navigation.hasVehicle(size_t(type))||!a.navigation.isVehicleUsed(type))return;
    a.validateRoute(order,info,bot.side,type,false);
    const auto& last=order.points().back();
    auto& task=a.tasks[bot.id()];
    // The original SAI publishes the roster immediately after issuing this
    // order. Use the real endpoint now, before the next 5 Hz tactics pass.
    if(task.ground&&task.side==bot.side&&task.equipment==bot.currentEquipment)
        a.observeOrder(task,bot,&order);
    if(last.strategicObject<0||size_t(last.strategicObject)>=a.sectorByArea.size())return;
    const int sectorIndex=a.sectorByArea[last.strategicObject];
    if(sectorIndex<0)return;
    const auto& sector=a.sectors[sectorIndex];
    const auto& area=*sector.area;
    if(!area.takeable[bot.side-1])return;
    const auto& point=a.game.catalog().points[sector.point];
    const auto& flag=a.game.points()[sector.point];
    if(flag.team==bot.side||(point.onlyTakeableByTeam&&point.onlyTakeableByTeam!=unsigned(bot.side)))return;
    // A one-element script route can retain the issuing area's ID.
    // Require its actual final point to agree with the declared area.
    if(!originalAiStrategicAreaContains(area.spatial,last.position)&&
       distanceXZ(last.position,point.position)>point.radius)return;
    const int equipment=a.orders.ground.unitEquipmentType(info);
    if(equipment<0||!permits(a.areas.areaFor(area),a.orders.vehicleGroup(equipment),equipment))return;
    const auto seed=unsigned(bot.id())+unsigned(sector.point)*97u+unsigned(bot.side)*269u+43u*task.attempts;
    V3 dest;
    if(!a.destination(driver,point,seed,type,dest))return;
    if(driver){
        // Retain the strategic approach to a narrow or indoor point.
        // A large objective can admit armour if the hull fits and its
        // own ground map connects the original approach to the flag.
        const float clearance=std::max(4.f,a.orders.ground.physicalRadius(info));
        if(point.radius<std::max(14.f,2.5f*clearance)||!a.available(last.position,type)||
           distanceXZ(dest,point.position)+clearance>point.radius)return;
        const auto v=a.navigation.localVehicle(type);
        const auto& mask=v.map->level(v.minimumLevel);
        if(!originalAiMapTrace(mask,{last.position.x,last.position.z},{dest.x,dest.z}))return;
        const auto ground=a.terrain.facetedCollisionSurfaceAt(dest.x,dest.z);
        if(ground.height<a.terrain.waterLevelAt(dest)||ground.normal.y<.83f||
           std::fabs(ground.height-point.position.y)+clearance>point.radius*.6f)return;
        ++a.stats.armoured;
    }
    order.approachFlag(dest,point.position,point.radius,true);
    ++a.stats.targeted;
}
}
