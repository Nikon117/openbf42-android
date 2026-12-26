// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "animation_state.hpp"
#include "ai/tactics/order_intent.hpp"
#include "ai/perception/ai_bot_sensing.hpp"
#include "ai_bot_construction.hpp"
#include "ai_server_soldiers.hpp"
#include "ai/perception/ai_infantry_encounter_sight.hpp"
#include "ai_main_construction.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "ai/strategy/ai_strategic_roster.hpp"
#include "ai_waypoint_orders.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <thread>
#include "ai/strategy/ai_strategic_routes.hpp"
#include "ai/vehicles/ai_infantry_change.hpp"
#include "ai_server_bot_movement.hpp"

namespace bf {
using namespace tactics;
namespace tactics {
const AiBehaviorDeclaration* behavior(AiBotMainOwner& bot){
    auto& plan=bot.plan.plan;
    if(!plan||bot.plan.invalid)return nullptr;
    const int id=plan->behaviorId;
    const auto& slots=bot.decisions().behaviors();
    if(id<0||size_t(id)>=slots.size()||!slots[id]||!*slots[id])return nullptr;
    return &(*slots[id])->definition;
}
bool groundMovement(AiBotMainOwner& bot,bool infantry){
    for(const auto& slot:bot.decisions().behaviors()){
        if(!slot||!*slot)continue;
        const auto& d=(*slot)->definition;
        if(d.urgencyGenerator=="BBMoveTo"&&(infantry||d.planGenerator=="BBPGotoWaypoint2d"))return true;
    }
    return false;
}
bool permits(const AiStrategicAreaRegistry::Area& area,int group,int equipment){
    return originalAiLandingZoneUser(area.allowedGroups,group)&&
           !originalAiLandingZoneUser(area.expelledUnits,equipment)&&
           (area.landingZones.empty()||!originalAiLandingZoneUser(area.landingZoneUsers,equipment));
}
}

AiTeamTactics::Impl::Impl(AiMainConstruction& m,const AiStrategicOrderSources& o,const AiStrategicAreaRegistry& a,
     const ConquestState& c,const Terrain& t,size_t count,AiInfantryEncounterSight* collision)
    :main(m),orders(o),areas(a),game(c),terrain(t),navigation(m.pathfinding().setup()),sight(collision),tasks(count),shoreOrders(count),lastLandings(count){
    if(count&&sight&&terrain.side&&!terrain.landscape&&terrain.worldSize<=8192){
        // Keep interactive workers separate from the renderer's frame barrier.
        // A machine with only one online core still uses one asynchronous lane.
        const unsigned cores=std::thread::hardware_concurrency();
        const unsigned lanes=std::clamp(cores/2,1u,4u);
        try{
            staticCollision=std::make_shared<bfnav::StaticCollision>(sight->navigationScene());
            meshOrders.resize(count);
            meshRoutes=std::make_unique<bfnav::mesh::AsyncRoutes>(terrain,sight->navigationScene(),count,lanes,staticCollision);
        }catch(const std::system_error& error){
            std::fprintf(stderr,"BFNav worker creation failed: %s\n",error.what());
        }
    }
    stats.areas=areas.areas().size();stats.points=c.catalog().points.size();
    pointByArea.assign(areas.areas().size(),-1);
    for(auto* area:areas.areas()){
        if(!area)continue;
        const auto& meta=areas.areaFor(*area);
        if(!meta.landingZones.empty())landingUsers|=meta.landingZoneUsers;
        const int pointId=area->controlPointId;
        if(pointId<0||size_t(pointId)>=c.catalog().points.size())continue;
        const auto index=size_t(pointId);
        if(area->objectId)pointByArea.at(size_t(*area->objectId))=pointId;
        ++stats.links;
        const auto& point=c.catalog().points[index];
        if(!point.unableToChangeTeam&&point.radius>0&&std::isfinite(point.radius))
            sectors.push_back({area,index});
    }
    sectorByArea.assign(areas.areas().size(),-1);
    for(size_t j=0;j<sectors.size();++j){
        const auto id=sectors[j].area->objectId;
        if(id&&*id>=0&&size_t(*id)<sectorByArea.size())sectorByArea[*id]=int(j);
    }
}

const tactics::Task* AiTeamTactics::Impl::task(const AiBotMainOwner& bot)const{
    if(!enabled||bot.id()>=tasks.size())return nullptr;
    const auto& t=tasks[bot.id()];
    return t.side==bot.side&&t.equipment==bot.currentEquipment&&t.ground?&t:nullptr;
}

uint32_t AiTeamTactics::Impl::stationHandle(uint32_t h)const{
    // Canonicalize only a live, matching station. Distinct guns on one
    // hull keep separate reservations. No pointer survives this lookup.
    if(h==UINT32_MAX||!soldiers||orders.liveInformation(h))return h;
    const auto* known=soldiers->soldiers.knowledge().world().lookup(h);
    const auto* real=known?soldiers->soldiers.information().information(known->object()):nullptr;
    return real?real->handle:h;
}
uint64_t AiTeamTactics::Impl::key(int team,uint32_t handle)const{return (uint64_t(unsigned(team))<<32)|stationHandle(handle);}

bool AiTeamTactics::Impl::available(V3 p,int type)const{
    return p.x>=0&&p.z>=0&&p.x<terrain.worldSize&&p.z<terrain.worldSize&&
           navigation.isValidPosition(type,{p.x,p.z});
}

void AiTeamTactics::Impl::sample(size_t slot,AiBotMainOwner& bot){
    auto& t=tasks[slot];
    const auto* actor=bot.player().getPlayer();
    if(actor&&actor->player.alive)++stats.alive;
    else shoreOrders[slot]={};
    const auto* info=bot.currentEquipment==UINT32_MAX?nullptr:orders.liveInformation(bot.currentEquipment);
    if(!actor||!actor->player.alive||actor->aiLifecycle.inTransition||!info||
       !info->object||info->object!=actor->controlledObject()||(info->flags&12u)!=12u||
       bot.side<1||bot.side>2){
        t={};return;
    }
    ++stats.eligible;
    const auto p=info->position();const V3 position={p[0],p[1],p[2]};
    const bool infantry=(info->types&0x400000u)!=0;
    if(t.equipment!=info->handle||t.side!=bot.side){
        const bool dismounted=infantry&&t.driver&&t.side==bot.side&&
            t.stability.settled&&now-t.stability.last<=12;
        t={};t.side=bot.side;t.equipment=info->handle;
        if(dismounted){
            t.leavingHull=true;t.nextVehicle=now+120;
        }
        t.anchor=position;t.born=t.moved=now;t.driver=!infantry;
    }
    const auto* animation=infantry&&actor->soldier()?actor->soldier()->lowerAnimation():nullptr;
    // Physics can enter the water one update before the lower-body
    // animation changes. Keep the deployment intent across that transition.
    const bool immersed=infantry&&terrain.waterLevel!=-1&&position.x>=0&&position.z>=0&&
        position.x<terrain.worldSize&&position.z<terrain.worldSize&&
        position.y<terrain.waterLevelAt(position)-.3f;
    t.swimming=immersed||(animation&&(animation->flags()&8u));
    auto& order=shoreOrders[slot];
    if(infantry&&order.until>now&&!order.landed){
        order.landed=true;lastLandings[slot].exit=now;
        t.haveBank=true;t.bankSince=now;
        t.bank={order.point[0],0,order.point[1]};
        t.nextVehicle=now+120;++stats.ashore;
    }
    auto& arrival=lastLandings[slot];
    if(infantry&&!t.swimming&&order.landed&&!arrival.dry&&
       position.x>=0&&position.z>=0&&position.x<terrain.worldSize&&position.z<terrain.worldSize&&
       terrain.facetedCollisionSurfaceAt(position.x,position.z).height>=terrain.waterLevelAt(position)){
        const int type=orders.ground.mobileSearchType(*info);
        if(type>=0&&navigation.hasVehicle(size_t(type))&&navigation.isVehicleUsed(type)&&available(position,type))
            arrival.dry=now;
    }
    const bool sampled=t.sampled&&now-t.sampled==6;
    const auto velocity=sampled?(position-t.position)*5.f:V3{0,0,0};
    t.road=-1;
    t.traveled=sampled?distanceXZ(t.position,position):0;
    t.position=position;t.sampled=now;
    if(infantry)chooseFooting(slot,t,*info);
    if(t.driver){
        t.facing=info->transformation().columns[2].xyz;
        if(distanceXZ(t.driveOrigin,t.position)>15.f)t.driveAttempts=0;
    }
    if(t.detour.active&&now-t.detour.started>342)t.detour.finish(now);
    if(t.drivePhase&&now-t.driveSince>84){t.drivePhase=0;t.driveNext=now+72;}
    // Ships can share the 2-D waypoint generator with tanks. Their
    // water maps, pilot controller and landing zones remain authoritative.
    t.ground=(infantry||(bot.movement&&bot.movement->followsRoad(*info)))&&groundMovement(bot,infantry);
    if(distanceXZ(position,t.anchor)>(t.driver?3.5f:1.8f)){
        t.anchor=position;t.moved=now;
    }
    if(info->types&0x10u){
        t.ground=false;
        if(t.driver&&bot.movement&&!bot.field225)taxi(t,bot,*info);
        return;
    }
    if(!t.ground)return;
    auto* waypoint=bot.waypoints.get();
    if(main.actionState().strategicEnabled&&waypoint&&waypoint->id()==1&&!waypoint->completed()&&
       !bot.plan.locked&&!bot.orders().hasDirectedOrder()&&!t.swimming&&!t.disembarking){
        // A transfer or a native waypoint retry can change movement class
        // after the SAI issued the original route.
        if(auto* move=dynamic_cast<AiMoveToWaypoints*>(waypoint);move&&!move->points().empty()&&
           move->points().front().strategicObject>=0){
            const int type=orders.ground.mobileSearchType(*info);
            if(type>=0&&navigation.hasVehicle(size_t(type))&&navigation.isVehicleUsed(type)&&
               !available(move->points().front().position,type)&&validateRoute(*move,*info,t.side,type,true))
                bot.invalidatePending=true;
        }
    }
    if(main.actionState().strategicEnabled&&!sectors.empty()&&waypoint&&
       (waypoint->id()==1||waypoint->id()==8)){
        observeOrder(t,bot,dynamic_cast<const AiMoveToWaypoints*>(waypoint));
    }else{
        t.focus=-1;t.routeLength=0;t.push=t.holding=t.awaitingTransport=false;
    }
    if(!t.driver){
        guide(bot,*info,t);
    }
    ++stats.walking;
    const auto si=t.side-1;
    ++groundCount[si];
    t.contact=!bot.classifiedVision.enemies.empty()||bot.incomingFire.incomingCount()!=0;
    t.advanceWeight=1.f;t.closeThreat=false;
    // This token belongs to the boat the soldier actually left. A beach
    // exit or crossing may be the next strategic area without being a flag.
    t.bridgehead=infantry&&order.landed&&arrival.dry&&order.until>now&&
        !t.swimming&&!t.disembarking&&!t.holding;
    if(infantry&&(t.bridgehead||t.push)&&!t.swimming&&!t.disembarking&&
       advanceWindow(now,bot.id())&&!bot.plan.locked&&!bot.orders().hasDirectedOrder()){
        const auto* route=dynamic_cast<const AiMoveToWaypoints*>(bot.waypoints.get());
        if(route&&!route->points().empty()&&!route->completed()&&!route->error()&&
           route->points().back().strategicObject>=0){
            t.closeThreat=bot.incomingFire.incomingCount()!=0||
                std::any_of(bot.classifiedVision.enemies.begin(),bot.classifiedVision.enemies.end(),
                    [&](const auto* enemy){return enemy&&!enemy->lost&&
                        simd_length_squared(enemy->worldPoint-t.position)<24.f*24.f;});
            const auto* soldier=actor->soldier();
            if(soldier&&soldier->pose()!=2&&!soldier->seated()&&!soldier->parachuteOpen()&&
               !t.detour.active&&t.approaching==UINT32_MAX){
                t.advanceWeight=advancePriority(now-t.moved,t.bridgehead,t.closeThreat,
                    bot.input.test(8)||bot.input.test(23)||bot.input.test(10));
            }
        }
    }
    {
        auto* change=bot.plan.invalid?nullptr:dynamic_cast<AiChangeInfoPlan*>(bot.plan.plan.get());
        const bool transfer=t.driver&&change&&changingHulls(bot,t,change->target);
        const auto target=change&&(!t.driver||transfer)?stationHandle(change->target):UINT32_MAX;
        if(target!=t.approaching){t.approaching=target;t.approachSince=now;}
        if(target!=UINT32_MAX){
            if((now-t.moved>105&&now-t.approachSince>90)||now-t.approachSince>630){
                if(!bot.plan.locked){
                    t.retryLater(target,now+450);
                    t.nextVehicle=now+90;
                    bot.invalidatePending=true;
                    t.approaching=UINT32_MAX;++stats.abandoned;
                    if(transfer)++stats.abortedTransfers;
                }
            }else{
                auto result=claims.emplace(key(t.side,target),slot);
                if(result.second)++stats.reservations;
                else if(result.first->second!=slot&&!bot.plan.locked){
                    t.retryLater(target,now+120);bot.invalidatePending=true;
                    t.approaching=UINT32_MAX;++stats.conflicts;
                }
            }
        }
    }
    if(t.driver)recordDriver(t,bot,*info,velocity);
    if(meshRoutes)sampleMesh(slot,t,bot,*info);
    if(!t.driver){recover(t,bot,*info);assault(t,bot,*info);}
    observeEnvironment(slot,t,bot,*info);
    for(size_t j=0;j<sectors.size();++j){
        auto& s=sectors[j];
        const auto& f=game.catalog().points[s.point];
        auto& force=s.forces[si];
        if(simd_length_squared(position-f.position)<=f.radius*f.radius){
            ++force.present;
            if(int(j)==t.focus&&!t.driver&&!t.swimming&&!t.disembarking&&
               (t.departing!=int(j)||now>=t.departureUntil))++force.guards;
        }else if(int(j)==t.focus&&!t.awaitingTransport)++force.inbound;
    }
}
void AiTeamTactics::Impl::update(unsigned frame){
    now=frame;
    if(sight)sight->beginNavigationPass();
    ++stats.updates;
    if(main.actionState().strategicEnabled)++stats.online;
    enabled=game.playing();
    if(!enabled){navSnapshot.reset();navObstacles.clear();navTraffic.clear();return;}
    // Publish a coherent physics snapshot before any per-bot planning.
    // Navigation runs at 10 Hz, independent of the 5 Hz tactics pass.
    if(frame%3==0)refreshNavigation();
    if(frame%6)return;
    // Release stale claims before admitting new plans. Keep a soldier
    // already en route even if a lower-numbered slot now wants the seat.
    for(auto i=crossings.begin();i!=crossings.end();){
        if(frame-i->second.seen>600||!orders.liveInformation(uint32_t(i->first)))i=crossings.erase(i);
        else ++i;
    }
    for(auto i=claims.begin();i!=claims.end();){
        auto* bot=orders.bot(int(i->second));
        auto* plan=bot&&!bot->plan.invalid?dynamic_cast<AiChangeInfoPlan*>(bot->plan.plan.get()):nullptr;
        const auto* owner=bot?bot->player().getPlayer():nullptr;
        if(!plan||!owner||!owner->player.alive||owner->aiLifecycle.inTransition||
           key(bot->side,plan->target)!=i->first||bot->invalidatePending)i=claims.erase(i);
        else ++i;
    }
    groundCount[0]=groundCount[1]=openObjectives[0]=openObjectives[1]=0;
    const bool objectives=main.actionState().strategicEnabled&&!sectors.empty();
    for(auto& s:sectors){
        for(auto& force:s.forces)force.beginSample();
        if(!objectives)continue;
        const auto& flag=game.catalog().points[s.point];
        for(int side:{1,2}){
            if(game.points()[s.point].team!=side&&s.area->takeable[side-1]&&
               (!flag.onlyTakeableByTeam||flag.onlyTakeableByTeam==unsigned(side)))++openObjectives[side-1];
            const auto& dirty=s.area->groupDirty[side-1];
            if(std::any_of(dirty.begin(),dirty.end(),[](uint8_t bit){return bit!=0;}))
                originalAiValidateAreaDistances(areas,*s.area,side);
        }
    }
    approachBudget=512;
    coverBudget=std::min(64u,8u+unsigned(tasks.size())/6u);
    budget=384;localBudget=4096;probeBudget=60;navRepairBudget=192;synchronized=false;
    meshBudget=std::clamp(unsigned(tasks.size())/8,8u,64u);
    traffic.clear();
    // Rotate first access to the bounded searches, so a crowd at one
    // spawn cannot monopolize all geometry probes every time.
    for(size_t n=0;n<tasks.size();++n){
        size_t i=(n+(frame/6)*53u)%tasks.size();
        if(auto* agent=orders.bot(int(i)))sample(i,*agent);
    }
    if(meshRoutes)expireMeshOrders();
    if(frame%12==0)refreshDrivers();
    // Everyone must see the current positions, including drivers visited
    // later in the rotating actor list. Keep some rays for vehicle clearance.
    roadConflicts.clear();
    if(!traffic.empty()){
        recordHuman();
        prepareRoadTraffic();
        probeBudget+=std::min(180u,12u*unsigned(traffic.size()));
        updateRoadReservations();
    }else navTraffic.clear();
    for(size_t n=0;n<tasks.size()&&!traffic.empty();++n){
        const size_t i=(n+(frame/6)*53u)%tasks.size();
        auto& task=tasks[i];
        if(task.road<0)continue;
        auto* driver=orders.bot(int(i));
        auto* info=orders.liveInformation(task.equipment);
        if(driver&&info&&driver->currentEquipment==task.equipment)maneuver(task,*driver,*info);
    }
    stats.linksVisited+=384-budget;
    if(!objectives)return;
    for(size_t i=(frame/6)%4;i<tasks.size();i+=4)
        if(auto* agent=orders.bot(int(i)))assign(i,*agent);
}


AiTeamTactics::AiTeamTactics(AiMainConstruction& m,const AiStrategicOrderSources& o,
    const AiStrategicAreaRegistry& a,const ConquestState& c,const Terrain& t,size_t n,AiInfantryEncounterSight* sight)
    :impl_(std::make_unique<Impl>(m,o,a,c,t,n,sight)){}
AiTeamTactics::~AiTeamTactics()=default;
void AiTeamTactics::shutdownNavigation(){impl_->meshRoutes.reset();}
bfnav::mesh::AsyncRoutes::Totals AiTeamTactics::meshTotals()const{
    return impl_->meshRoutes?impl_->meshRoutes->totals():bfnav::mesh::AsyncRoutes::Totals{};
}
void AiTeamTactics::update(unsigned frame){impl_->update(frame);}
const AiTeamTactics::Statistics& AiTeamTactics::statistics()const{return impl_->stats;}
AiTeamTactics::LandingSample AiTeamTactics::lastLanding(size_t slot)const{
    return impl_->lastLandings.at(slot);
}
AiTeamTactics::Assignment AiTeamTactics::assignment(const AiBotMainOwner& bot)const{
    const auto* t=impl_->task(bot);
    if(!t)return {};
    const auto* roster=impl_->main.strategicRoster(t->side);
    const auto driver=requestedDriver(bot);
    V3 goal{};
    if(driver!=UINT32_MAX)if(const auto* info=impl_->orders.liveInformation(driver)){
        const auto p=info->position();
        goal={p[0],p[1],p[2]};
    }
    return {t->focus<0?-1:int(impl_->sectors[t->focus].point),t->routeLength,impl_->now-t->moved,
            t->approaching!=UINT32_MAX,t->contact,t->lastOrder,
            roster?roster->currentObject(int(bot.id())):-1,roster?roster->orderedObject(int(bot.id())):-1,
            t->haveBank,t->holding,t->detour.active,t->detour.heading,t->awaitingTransport,
            t->detour.legs,t->bank.x,t->bank.z,driver,t->traffic.waitingFor,goal.x,goal.z};
}
}
