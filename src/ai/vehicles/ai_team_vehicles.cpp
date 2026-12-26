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

void AiTeamTactics::bindVehicles(AiServerPlacedSpawnWorld& p,AiServerSoldiers& soldiers,
                                const SoldierSpawnCatalog& spawns){
    impl_->placed=&p;impl_->soldiers=&soldiers;impl_->spawnCatalog=&spawns;
    impl_->desired.assign(impl_->tasks.size(),UINT32_MAX);
}

bool AiTeamTactics::Impl::changingHulls(const AiBotMainOwner& bot,const Task& t,uint32_t target)const{
    if(!t.driver||!t.ground||!t.driveProgress||!soldiers||!placed||target==UINT32_MAX||
       bot.plan.locked||bot.orders().hasDirectedOrder()||bot.requestedPco!=UINT32_MAX)return false;
    const auto* own=orders.liveInformation(t.equipment);
    if(!own||!own->object||own->object->parent)return false;
    const auto* armor=placed->directArmor(*own->object);
    if(!armor||armor->critical||armor->destroyed||armor->hitpoints<.45f*armor->maxHitpoints||
       own->transformation().columns[1].y<.7f)return false;
    // Switching guns on the same root and bailing to the soldier have
    // their own entry rules. Only time out a pursuit of another vehicle.
    const auto* real=orders.liveInformation(target);
    const auto* seen=real?nullptr:soldiers->soldiers.knowledge().world().lookup(target);
    auto* object=real?real->object:(seen?&seen->object():nullptr);
    if(!object)return false;
    const auto* next=soldiers->vehicle(*object);
    return next&&next!=soldiers->vehicle(*own->object);
}

bool AiTeamTactics::Impl::freeDriver(uint32_t handle)const{
    return !pickups.count(handle)&&!claims.count(key(1,handle))&&!claims.count(key(2,handle));
}
bool AiTeamTactics::Impl::crewReady(const Vacancy& seat,int side)const{
    if(!seat.owner||seat.model==SIZE_MAX||!(seat.teams&(1u<<side)))return false;
    if(seat.aboard)return seat.aboard==side;
    const auto pilot=pickups.find(seat.pilot);
    return pilot!=pickups.end()&&pilot->second.team==side&&pilot->second.until>now&&
        pilot->second.model==seat.model&&!pilot->second.owner;
}
void AiTeamTactics::Impl::assignDriver(size_t slot,int team,uint32_t handle,unsigned until){
    if(desired[slot]!=UINT32_MAX)pickups.erase(desired[slot]);
    desired[slot]=handle;
    auto& booking=pickups[handle];
    booking={until,slot,team};
    if(const auto* info=orders.liveInformation(handle);info&&info->object){
        if(auto* local=placed->localWorld()){
            const auto index=local->modelForObject(*info->object);
            if(index){
                const auto& graph=local->dynamics(*index).graph;
                booking.model=*index;
                booking.owner=graph.index(*info->object);
                if(booking.owner){
                    ++stats.crewOffered;
                    if(tasks[slot].previousAircraft==*index&&tasks[slot].crewUntil>now)++stats.crewReassigned;
                }else if(info->types&0x10u){
                    tasks[slot].previousAircraft=*index;
                    tasks[slot].crewUntil=until+90;
                }
            }
        }
    }
}

void AiTeamTactics::Impl::refreshDrivers(){
    if(!placed||!soldiers)return;
    availableSeats.clear();
    auto& world=soldiers->soldiers.information();
    // A neutral PrimaryReal can be created after startup and have no grid
    // record yet. Publish its normal Information exactly as entry does.
    // Publish eligible crew positions separately from primary seats.
    // A team can reserve one only when it already has a pilot or an
    // active pilot booking for this same aircraft.
    crew.clear();
    auto* local=placed->localWorld();
    placed->visitCollisionGraphs([&](VehicleCollisionGraph& graph,const VehicleRootPhysics&){
        if(graph.nodes.empty()||graph.model.nodes.front().type!="playercontrolobject")return;
        auto& root=graph.nodes.front()->object;
        auto* v=soldiers->vehicle(root);
        if(!v||root.parent||root.destroyed)return;
        const bool piloted=placed->seatOccupied(graph,0);
        if(piloted&&!(v->position(root).definition.informationTypes&0x10u))return;
        const auto& definition=v->position(root).definition;
        if(!definition.plugins[2]||!definition.plugins[3]||!definition.plugins[5])return;
        const auto* binding=world.attached(root);
        if(!binding||!world.initialized(root)||!world.isPrimary(root))return;
        const auto& motion=v->mobile().objectProperty();
        if(!(motion.maxSpeed>0))return;
        unsigned teams=0;
        const auto* pilot=piloted?placed->occupyingPlayer(root):nullptr;
        if(piloted){
            if(!pilot||!pilot->player.alive||pilot->player.team<1||pilot->player.team>2)return;
            teams=1u<<pilot->player.team;
        }else for(int team:{1,2}){
            if(binding->side&&binding->side!=team)continue;
            if(placed->availableDriver(graph,team))teams|=1u<<team;
        }
        if(!teams)return;
        const auto& info=world.getOwnInformation(root);
        if((info.flags&0x2du)!=0x2du||!v->mobile().hasInformation(info)||
           v->mobile().speedMagnitude(info.handle)>(piloted?5.f:2.5f))return;
        const auto position=root.worldPosition();
        if(root.worldTransform().columns[1].y<.72f)return;
        const bool air=info.types&0x10u;
        const auto id=air&&local?local->modelForObject(root).value_or(SIZE_MAX):SIZE_MAX;
        if(air&&id!=SIZE_MAX&&!local->modelRemoved(id)){
            for(auto* seat:v->position(root).secondaries){
                auto& station=seat->object;
                if(!seat->definition.plugins[3]||!v->owns(station)||!world.initialized(station))continue;
                const auto node=graph.index(station);
                if(!node||graph.model.nodes[node].type!="playercontrolobject")continue;
                const auto* attached=world.attached(station);
                if(!attached||attached->side!=binding->side)continue;
                unsigned allowed=0;
                for(int team:{1,2})if((teams&(1u<<team))&&placed->availableStation(graph,node,team))
                    allowed|=1u<<team;
                if(!allowed)continue;
                const auto& secondary=world.getOwnInformation(station);
                if(secondary.flags&8u)crew.push_back({secondary.handle,allowed,station.worldPosition(),true,
                    id,node,info.handle,pilot?pilot->player.team:0});
            }
        }
        if(piloted)return;
        if(!(info.types&0x10u)){
            const int type=motion.vehicleNumber;
            if(type<0||!navigation.hasVehicle(size_t(type))||
               !navigation.isVehicleUsed(type)||!available(position,type))return;
        }
        availableSeats.push_back({info.handle,teams,position,air,id});
    });
    // The first occupant can switch neutral records to side-specific
    // records. Rebind only an unchanged physical station on that model.
    auto rebind=[&](const Vacancy& seat){
        if(!seat.aircraft||seat.model==SIZE_MAX||pickups.count(seat.handle))return;
        auto it=std::find_if(pickups.begin(),pickups.end(),[&](const auto& entry){
            const auto& old=entry.second;
            return old.owner==seat.owner&&old.model==seat.model&&(seat.teams&(1u<<old.team))&&old.until>now;
        });
        if(it==pickups.end())return;
        const auto prior=it->first;
        const auto ticket=it->second;
        auto& t=tasks[ticket.slot];
        if(t.approaching==prior){
            t.approaching=seat.handle;
            if(auto* bot=orders.bot(int(ticket.slot));bot&&!bot->plan.locked)bot->invalidatePending=true;
        }
        claims.erase(key(ticket.team,prior));
        pickups.erase(it);desired[ticket.slot]=seat.handle;
        pickups.emplace(seat.handle,ticket);
    };
    for(const auto& seat:availableSeats)rebind(seat);
    for(const auto& seat:crew)rebind(seat);
    for(auto it=pickups.begin();it!=pickups.end();){
        const auto& ticket=it->second;
        const auto& task=tasks[ticket.slot];
        auto* bot=orders.bot(int(ticket.slot));
        auto* owner=bot?bot->player().getPlayer():nullptr;
        const auto* info=world.lookup(it->first);
        auto* current=owner&&owner->player.alive?owner->controlledObject():nullptr;
        bool boarded=current&&info&&current==info->object;
        if(!boarded&&current&&local&&ticket.model!=SIZE_MAX){
            const auto id=local->modelForObject(*current);
            boarded=id&&*id==ticket.model&&local->dynamics(*id).graph.findIndex(*current)==ticket.owner;
        }
        const auto& candidates=ticket.owner?crew:availableSeats;
        const bool keep=!boarded&&owner&&owner->player.alive&&ticket.until>now&&task.side==ticket.team&&
            !task.driver&&!task.swimming&&!bot->orders().hasDirectedOrder()&&
            !(task.blocked==it->first&&task.blockedUntil>now)&&
            (task.approaching==UINT32_MAX||task.approaching==it->first)&&
            std::any_of(candidates.begin(),candidates.end(),[&](const auto& v){
                return v.handle==it->first&&(v.teams&(1u<<ticket.team))&&
                    (!ticket.owner||crewReady(v,ticket.team))&&distanceXZ(v.position,task.position)<95.f;
            });
        if(keep){++it;continue;}
        if(boarded){
            if(ticket.owner)++stats.crewBoarded;
            else ++stats.assignedDriver;
        }else if(task.approaching==it->first&&bot&&!bot->plan.locked&&
                 !bot->orders().hasDirectedOrder()){
            // Takeoff, expiry, respawn, or somebody else taking the seat ends
            // this specific approach without touching the pilot's plan.
            bot->invalidatePending=true;
            claims.erase(key(ticket.team,it->first));
        }
        if(ticket.until<=now){
            tasks[ticket.slot].retryLater(it->first,now+300);
            ++stats.expired;
        }
        desired[ticket.slot]=UINT32_MAX;
        it=pickups.erase(it);
    }
    // Replenished vehicles also need a driver between respawn waves.
    // A driver still needs a usable entry and compatible equipment.
    // Assigned pilots may board while runway traffic clears.
    for(const auto& car:availableSeats){
        const auto previous=pickups.find(car.handle);
        const bool reserved=previous!=pickups.end();
        if(!reserved&&!freeDriver(car.handle))continue;
        size_t selected=tasks.size();
        float best=car.aircraft?90.f:52.f;
        if(reserved){
            const auto incumbent=previous->second.slot;
            const auto& t=tasks[incumbent];
            auto* owner=orders.bot(int(incumbent));
            if(!owner||!t.ground||t.driver||owner->plan.locked||
               owner->orders().hasDirectedOrder()||owner->input.test(10))continue;
            const float d=distanceXZ(t.position,car.position);
            if(d<=12.5f&&now-t.moved<90)continue;
            // Avoid flipping a claim between two runners on every scan.
            best=std::min(best,d-std::max(3.f,.16f*d));
            if(best<=0)continue;
        }
        for(size_t i=0;i<tasks.size();++i){
            const auto& t=tasks[i];
            if(!t.ground||t.driver||t.holding||t.swimming||t.disembarking||
               !(car.teams&(1u<<t.side))||t.nextVehicle>now||desired[i]!=UINT32_MAX||
               t.approaching!=UINT32_MAX||t.detour.active||
               (t.blocked==car.handle&&t.blockedUntil>now)||(t.prior==car.handle&&t.priorUntil>now))continue;
            if(reserved&&(i==previous->second.slot||t.side!=previous->second.team))continue;
            const auto d=distanceXZ(t.position,car.position);
            if(d>=best||std::fabs(t.position.y-car.position.y)>9.f||
               !t.ride().canDivert(d))continue;
            auto* bot=orders.bot(int(i));
            if(!bot||bot->plan.locked||bot->orders().hasDirectedOrder()||
               !bot->classifiedVision.enemies.empty()||bot->input.test(8)||bot->input.test(23))continue;
            const auto* row=behavior(*bot);
            if(row&&row->urgencyGenerator!="BBIdle"&&row->urgencyGenerator!="BBMoveTo"&&
               row->urgencyGenerator!="BBScout")continue;
            // A close aircraft with a pilot gets a modest head start
            // over a similar walk to a car. Never divert a pilot or
            // someone who can already board the vehicle beside them.
            if(!car.aircraft&&d>12.5f&&std::any_of(crew.begin(),crew.end(),[&](const auto& s){
                const bool returning=t.previousAircraft==s.model&&t.crewUntil>now;
                return crewReady(s,t.side)&&freeDriver(s.handle)&&std::fabs(s.position.y-t.position.y)<6.f&&
                    distanceXZ(s.position,t.position)<std::min(48.f,d+(returning?12.f:6.f));
            }))continue;
            if(reserved){
                // Replace a running driver only with a demonstrably reachable
                // shortcut. A closer bot on the far side of a wall loses.
                const auto* self=orders.liveInformation(t.equipment);
                if(!self||!self->object)continue;
                const int type=orders.ground.mobileSearchType(*self);
                if(type<0||!navigation.hasVehicle(size_t(type))||!navigation.isVehicleUsed(type))continue;
                const auto map=navigation.localVehicle(type);
                const auto start=t.position;
                const auto to=start+(car.position-start)*std::max(0.f,1.f-2.f/std::max(2.f,d));
                if(!available(to,type)||!originalAiMapTrace(map.map->level(map.minimumLevel),
                    {start.x,start.z},{to.x,to.z}))continue;
            }
            best=d;selected=i;
        }
        if(selected!=tasks.size()){
            if(reserved){
                const auto old=previous->second.slot;
                auto& prior=tasks[old];
                auto* owner=orders.bot(int(old));
                const auto claim=claims.find(key(prior.side,car.handle));
                if(claim!=claims.end()&&claim->second!=old)continue;
                if(claim!=claims.end())claims.erase(claim);
                if(prior.approaching==car.handle){
                    prior.approaching=UINT32_MAX;
                    owner->invalidatePending=true;
                }
                if(car.aircraft){prior.previousAircraft=car.model;prior.crewUntil=now+330;}
                prior.retryLater(car.handle,now+90);
                desired[old]=UINT32_MAX;
                pickups.erase(previous);
            }
            assignDriver(selected,tasks[selected].side,car.handle,now+(car.aircraft?540u:330u));
            ++stats.onFoot;
        }
    }
    // Form the crew while the pilot is approaching. Prefer a displaced pilot candidate
    // within running distance, then any nearby available squad member.
    // There is no wait-for-crew condition in the takeoff controller.
    for(const auto& seat:crew){
        if(!freeDriver(seat.handle))continue;
        size_t chosen=tasks.size();
        float best=48.f;
        for(size_t i=0;i<tasks.size();++i){
            const auto& t=tasks[i];
            if(!t.ground||t.driver||t.side<1||t.side>2||!crewReady(seat,t.side)||
               t.swimming||t.disembarking||t.contact||t.detour.active||
               desired[i]!=UINT32_MAX||t.approaching!=UINT32_MAX||
               (t.blocked==seat.handle&&t.blockedUntil>now)||
               (t.prior==seat.handle&&t.priorUntil>now))continue;
            const bool returning=t.previousAircraft==seat.model&&now<t.crewUntil;
            const float distance=distanceXZ(t.position,seat.position);
            if(!returning&&(t.nextVehicle>now||!t.ride().canDivert(distance)))continue;
            if(distance>48.f||std::fabs(t.position.y-seat.position.y)>6.f)continue;
            const float cost=distance-(returning?7.f:0.f);
            if(cost>=best)continue;
            auto* bot=orders.bot(int(i));
            if(!bot||bot->plan.locked||bot->orders().hasDirectedOrder()||
                bot->input.test(8)||bot->input.test(23)||bot->input.test(10))continue;
            const auto* row=behavior(*bot);
            if(row&&row->urgencyGenerator!="BBIdle"&&row->urgencyGenerator!="BBMoveTo"&&
               row->urgencyGenerator!="BBScout"&&!(returning&&row->urgencyGenerator=="BBChange"))continue;
            chosen=i;best=cost;
        }
        if(chosen!=tasks.size()){
            auto& t=tasks[chosen];
            assignDriver(chosen,t.side,seat.handle,now+(seat.aboard?150u:420u));
        }
    }
}
}
