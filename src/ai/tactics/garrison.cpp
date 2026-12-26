// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "ai_main_construction.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "ai/strategy/ai_strategic_roster.hpp"
#include "ai_waypoints.hpp"
#include "ai_server_soldiers.hpp"

namespace bf {
using namespace tactics;

AiAreaRole AiTeamTactics::areaRole(int id,int side)const{
    const auto& a=*impl_;
    if(!a.enabled||side<1||side>2||id<0||size_t(id)>=a.pointByArea.size())return AiAreaRole::Transit;
    const int index=a.pointByArea[id];
    const auto* area=a.areas.areaById(id);
    if(index<0||!area)return AiAreaRole::Transit;
    const auto& point=a.game.catalog().points[size_t(index)];
    if(!capturePermitted(point,side,area->takeable[side-1]))return AiAreaRole::Protected;
    return a.game.points()[size_t(index)].team!=side?AiAreaRole::Capture:AiAreaRole::Transit;
}

float AiTeamTactics::objectiveWeight(int id,int side,bool attack)const{
    const auto& a=*impl_;
    if(!a.enabled||side<1||side>2||id<0||size_t(id)>=a.sectorByArea.size())return 1;
    const int index=a.sectorByArea[id];
    if(index<0)return 1;
    const auto& s=a.sectors[index];
    return flagPriority(a.game.catalog().points[s.point],a.game.points()[s.point],
        s.forces[side-1],side,a.groundCount[side-1],a.openObjectives[side-1],attack);
}

bool AiTeamTactics::releaseGuard(AiBotMainOwner& bot,int home,int destination){
    auto& a=*impl_;
    if(!a.enabled||!a.main.actionState().strategicEnabled||
       bot.id()>=a.tasks.size()||home<0||destination<0||home==destination||
       size_t(home)>=a.sectorByArea.size()||size_t(destination)>=a.sectorByArea.size())return false;
    const int origin=a.sectorByArea[home],target=a.sectorByArea[destination];
    if(origin<0||target<0||origin==target)return false;
    auto& t=a.tasks[bot.id()];
    if(!t.ground||t.driver||t.side<1||t.side>2||t.side!=bot.side||t.equipment!=bot.currentEquipment||
       t.swimming||t.disembarking||t.detour.active||t.approaching!=UINT32_MAX||
       t.contact||t.awaitingTransport||!t.holding||t.focus!=origin||a.now-t.sampled>6||
       a.now-t.moved<75||a.now<t.departureUntil||bot.plan.locked||bot.orders().hasDirectedOrder()||
       bot.input.test(8)||bot.input.test(23)||bot.input.test(10)||bot.incomingFire.incomingCount()||
       !bot.classifiedVision.enemies.empty()||requestedDriver(bot)!=UINT32_MAX)return false;
    const auto* action=behavior(bot);
    if(action&&action->urgencyGenerator!="BBIdle"&&action->urgencyGenerator!="BBMoveTo"&&
       action->urgencyGenerator!="BBScout")return false;
    const auto* wp=bot.waypoints.get();
    if(!wp||(wp->id()!=1&&wp->id()!=8))return false;
    if(!wp->completed()&&!wp->error()&&wp->id()==1){
        const auto* route=dynamic_cast<const AiMoveToWaypoints*>(wp);
        if(!route||route->points().size()!=1||route->points().back().strategicObject!=home||
           a.now-t.moved<150)return false;
    }
    const auto* info=a.orders.liveInformation(t.equipment);
    if(!info||!info->object||(info->flags&12u)!=12u)return false;
    const auto si=size_t(t.side-1);
    auto& src=a.sectors[origin];
    auto& own=src.forces[si];
    const auto& dst=a.sectors[target];
    const auto& f=a.game.catalog().points[src.point];
    const auto& next=a.game.catalog().points[dst.point];
    if(own.dispatchAfter>a.now||!canRelieve(f,a.game.points()[src.point],t.side,own.guards,a.groundCount[si])||
       src.area->sides[si].enemyCount>0||!dst.area->takeable[si]||a.game.points()[dst.point].team==t.side||
       (next.onlyTakeableByTeam&&next.onlyTakeableByTeam!=unsigned(t.side))||
       simd_length_squared(info->object->worldPosition()-f.position)>f.radius*f.radius)return false;
    const int equipment=a.orders.ground.unitEquipmentType(*info);
    if(equipment<0||!a.reachable(src.area,*dst.area,a.orders.vehicleGroup(equipment),equipment,si))return false;
    --own.guards;
    own.dispatchAfter=a.now+24;
    t.departing=origin;
    t.departureUntil=a.now+270;
    t.holding=false;
    ++a.stats.relieved;
    return true;
}
}
