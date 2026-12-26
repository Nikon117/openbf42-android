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

bool AiTeamTactics::strandedDriver(const AiBotMainOwner& bot)const{
    const auto& a=*impl_;
    const auto* t=a.task(bot);
    if(!t||!t->driver||!t->stability.settled||a.now-t->stability.last>6||
       bot.plan.locked||bot.orders().hasDirectedOrder()||!bot.input.admits(10)||
       bot.input.test(8)||bot.input.test(23))return false;
    const auto* player=bot.player().getPlayer();
    const auto* info=a.orders.liveInformation(t->equipment);
    if(!player||!player->player.alive||player->aiLifecycle.inTransition||
       !player->soldier()||!player->soldier()->seated()||!info||!info->object||
       info->object!=player->controlledObject()||info->object->parent||
       info->object->destroyed||(info->types&(0x10u|0x40u)))return false;
    return info->object->worldTransform().columns[1].y<.55f&&
           simd_length_squared(info->object->worldPosition()-t->stability.anchor)<1.f;
}

bool AiTeamTactics::keepAircraftStation(const AiBotMainOwner& bot,uint32_t candidate)const{
    const auto& a=*impl_;
    if(!a.enabled||!a.placed||!a.soldiers||bot.id()>=a.tasks.size()||
       bot.orders().hasDirectedOrder()||bot.plan.locked||bot.requestedPco!=UINT32_MAX)return false;
    const auto* own=a.orders.liveInformation(bot.currentEquipment);
    if(!own||!own->object||!own->object->parent)return false;
    auto* plane=a.soldiers->vehicle(*own->object);
    if(!plane)return false;
    auto& root=plane->graph().nodes.front()->object;
    const auto* hull=a.soldiers->soldiers.information().information(root);
    if(!hull||!(hull->types&0x10u)||hull->side!=bot.side||!plane->mobile().hasInformation(*hull))return false;
    const auto* armor=a.placed->directArmor(root);
    if(!armor||root.destroyed||armor->destroyed||armor->critical||
       armor->hitpoints<.45f*armor->maxHitpoints)return false;
    // Preserve normal changes between guns on this aircraft. The pilot
    // seat is reserved separately, including when another crew member
    // was the first to enter and changed the plane's team.
    const auto* other=a.orders.liveInformation(a.stationHandle(candidate));
    if(other&&other->object&&other->object!=&root&&a.soldiers->vehicle(*other->object)==plane)return false;
    const auto* pilot=a.placed->occupyingPlayer(root);
    const auto ticket=a.pickups.find(hull->handle);
    if(!pilot){
        if(ticket!=a.pickups.end()&&ticket->second.team==bot.side&&ticket->second.until>a.now)return true;
        const auto* local=a.placed->localWorld();
        const auto id=local?local->modelForObject(root):std::optional<size_t>{};
        if(!id)return false;
        return std::any_of(a.pickups.begin(),a.pickups.end(),[&](const auto& entry){
            const auto& p=entry.second;
            return p.model==*id&&!p.owner&&p.team==bot.side&&p.until>a.now;
        });
    }
    if(!pilot->player.alive||pilot->player.team!=bot.side)return false;
    const auto& t=a.tasks[bot.id()];
    // Let a landed or abandoned crew resume ordinary station selection.
    // A skyborne crew must not exit to collect a passing ground vehicle.
    const auto p=root.worldPosition();
    if(p.x<0||p.z<0||p.x>=a.terrain.worldSize||p.z>=a.terrain.worldSize)return false;
    const auto ground=a.terrain.facetedCollisionSurfaceAt(p.x,p.z).height;
    return (t.equipment==bot.currentEquipment&&a.now-t.born<540u)||
        plane->mobile().speedMagnitude(hull->handle)>5.f||p.y>std::max(ground,a.terrain.waterLevelAt(p))+10.f;
}

uint32_t AiTeamTactics::requestedDriver(const AiBotMainOwner& bot)const{
    auto& a=*impl_;
    if(!a.enabled||bot.id()>=a.desired.size()||bot.orders().hasDirectedOrder())return UINT32_MAX;
    const auto handle=a.desired[bot.id()];
    if(handle==UINT32_MAX)return handle;
    const auto it=a.pickups.find(handle);
    if(it==a.pickups.end()||it->second.until<=a.now||it->second.team!=bot.side||
       it->second.slot!=bot.id()||!a.orders.liveInformation(handle))return UINT32_MAX;
    return handle;
}
uint32_t AiTeamTactics::driverUse(AiBotMainOwner& bot){
    auto& a=*impl_;
    if(bot.id()>=a.desired.size()||a.desired[bot.id()]==UINT32_MAX)return UINT32_MAX;
    const auto h=requestedDriver(bot);
    if(h==UINT32_MAX||!bot.input.admits(10)||bot.input.test(10)||bot.input.test(8)||bot.input.test(23)||
       bot.plan.locked||bot.orders().hasDirectedOrder())return UINT32_MAX;
    auto& ticket=a.pickups.at(h);
    if(ticket.retry>a.now)return UINT32_MAX;
    const auto* player=bot.player().getPlayer();
    if(!player||!player->player.alive||!player->soldier()||player->soldier()->seated()||
       player->aiLifecycle.inTransition||player->soldier()->parachuteOpen())return UINT32_MAX;
    const auto* op=behavior(bot);
    if(op&&op->urgencyGenerator!="BBMoveTo"&&op->urgencyGenerator!="BBIdle"&&
       op->urgencyGenerator!="BBScout"&&op->urgencyGenerator!="BBChange")return UINT32_MAX;
    const auto* target=a.orders.liveInformation(h);
    const auto* own=a.orders.liveInformation(bot.currentEquipment);
    if(!target||!target->object||!own||!(own->types&0x400000u)||own->object!=player->controlledObject()||
       (!ticket.owner&&target->object->parent)||target->object->destroyed)return UINT32_MAX;
    const auto p=own->object->worldPosition(),q=target->object->worldPosition();
    if(simd_length_squared(q-p)>12.375f*12.375f)return UINT32_MAX;
    auto* vehicle=a.soldiers->vehicle(*target->object);
    if(!vehicle||a.placed->pcoOccupied(*target->object))return UINT32_MAX;
    const auto& unit=vehicle->position(*target->object).definition.plugins[3];
    if(!unit||!unit->unit||unit->unit->useNoPathfindingToGetToObject)return UINT32_MAX;
    if(ticket.owner){
        auto* body=a.placed->dynamics(vehicle->graph());
        auto* local=a.placed->localWorld();
        if(!body||!local||local->modelForObject(*target->object)!=ticket.model||
           body->graph.findIndex(*target->object)!=ticket.owner||
           !a.placed->availableStation(body->graph,ticket.owner,bot.side))return UINT32_MAX;
        auto& root=body->graph.nodes.front()->object;
        const auto* pilot=a.placed->occupyingPlayer(root);
        const auto* hull=a.soldiers->soldiers.information().information(root);
        if(!hull||!(hull->types&0x10u))return UINT32_MAX;
        const auto flight=a.pickups.find(hull->handle);
        const bool expected=flight!=a.pickups.end()&&flight->second.model==ticket.model&&
            flight->second.team==bot.side&&flight->second.until>a.now;
        if((pilot?(pilot->player.team!=bot.side||!pilot->player.alive):!expected)||
           !vehicle->mobile().hasInformation(*hull)||vehicle->mobile().speedMagnitude(hull->handle)>5.f)
            return UINT32_MAX;
    }else if(target->types&0x10u){
        auto* body=a.placed->dynamics(vehicle->graph());
        if(!body||!a.placed->availableDriver(body->graph,bot.side)||
           !vehicle->mobile().hasInformation(*target)||vehicle->mobile().speedMagnitude(h)>2.5f)return UINT32_MAX;
    }
    // No special rear-entry or script-disabled shortcut. A nearby
    // driver uses the same input and distance as a completed Change plan.
    const auto& rows=bot.decisions().behaviors();
    bool enabled=false;
    for(size_t i=0;i<rows.size();++i){
        if(rows[i]&&*rows[i]&&(*rows[i])->definition.urgencyGenerator=="BBChange"&&
           bot.decisions().weightStorage().get(unsigned(i))>0){enabled=true;break;}
    }
    if(!enabled)return UINT32_MAX;
    ticket.retry=a.now+16;
    return h;
}
}
