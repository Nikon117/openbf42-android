// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_server_spawn_behaviors.hpp"
#include "ai/tactics/ai_team_tactics.hpp"
#include "ai/vehicles/ai_infantry_change.hpp"
#include "ai_server_vehicle_positions.hpp"
#include "ai_server_bot_movement.hpp"
#include "terrain.hpp"
#include "ai_cover_selection.hpp"
#include "ai_infantry_ground.hpp"
#include "ai/perception/ai_soldier_vision.hpp"
#include "ai/vehicles/ai_server_vehicle_score.hpp"
#include "ai_main_construction.hpp"
#include "ai/strategy/ai_strategic_side.hpp"
#include "ai_server_spawn_selection.hpp"
#include "server_soldier_actor.hpp"
#include "bfnav/recovery/ground_stability.hpp"
#include "ai_server_infantry_frame.hpp"
#include "vehicle_seat.hpp"

namespace bf {
namespace {
bool hasGroundExit(const AiServerPlacedSpawnWorld& placed,SoldierPlayerOwner& owner,
                   const Terrain& terrain,const AiPathfindingSetup& map,int footType){
    auto* local=placed.localWorld();
    if(!local||footType<0||!map.hasVehicle(size_t(footType))||!map.isVehicleUsed(footType))return false;
    const auto station=placed.occupiedStation(owner);
    auto& graph=station.graph;
    const size_t node=station.position.owner;
    if(node!=0||graph.nodes.empty()||!graph.nodes.front()->mobile)return false;
    auto& root=graph.nodes.front()->object;
    if(root.parent||root.destroyed||owner.controlledObject()!=&root)return false;
    const auto blocked=[&](V3 from,V3 to){
        return AiServerInfantryFrame::blockedExit(*local,root,from,to);
    };
    const auto pose=VehicleExit::load(graph.model.nodes[node]).resolve(root.worldTransform(),blocked);
    if(!pose)return false;
    const auto origin=pose->columns[3].xyz;
    const auto inside=[&](V3 p){
        return p.x>=0&&p.z>=0&&p.x<terrain.worldSize&&p.z<terrain.worldSize;
    };
    if(!inside(origin))return false;
    const float height=terrain.facetedCollisionSurfaceAt(origin.x,origin.z).height;
    if(std::fabs(origin.y-height)>2.f||
       (terrain.waterLevel!=-1&&height<terrain.waterLevelAt(origin)-.1f))return false;
    return bfnav::walkableExit(origin,[&](V3 start,V3 end){
        if(!inside(end)||!map.isValidPosition(footType,{end.x,end.z}))return false;
        const auto floor=terrain.facetedCollisionSurfaceAt(end.x,end.z);
        if(floor.normal.y<.60f||std::fabs(floor.height-height)>1.f||
           (terrain.waterLevel!=-1&&floor.height<terrain.waterLevelAt(end)-.1f))return false;
        if(start.x==end.x&&start.z==end.z)return true;
        start.y=height+.8f;end.y=floor.height+.8f;
        return !blocked(start,end);
    });
}

V3 stationPosition(const AiChangeInformation& station){
    const auto p=station.real?station.real->position():station.known->position();
    return {p[0],p[1],p[2]};
}
std::function<bool(V3&)> stationValidPosition(AiServerVehiclePositions& vehicle,const AiChangeInformation& station){
    if(!((station.real?station.real->flags:station.known->flags())&4u))return {};
    if(station.real)return [&vehicle,h=station.real->handle](V3& p){return vehicle.mobile().validPosition(h,p);};
    return [&vehicle,h=station.knownHandle](V3& p){return vehicle.knownValidPosition(h,p);};
}
}
std::function<std::optional<AiMoveToObjectTarget>(uint32_t)> originalAiServerMovementTargets(
        AiServerSoldierWorld& world,AiChangeObjects resolve,AiServerVehicleResolver vehicles,int side){
    return [resolve,vehicles,&world,side](uint32_t h)->std::optional<AiMoveToObjectTarget>{
        const auto* station=resolve(h);if(!station)return {};
        auto& object=station->real?*station->real->object:station->known->object();
        auto* vehicle=vehicles(object);
        AiMoveToObjectTarget target;
        target.position=[station]{return stationPosition(*station);};
        target.radius=station->radius;
        target.isPrimary=station->isPrimary;
        if(!vehicle){
            demand(world.primary().identity(object),"Change lost its target's Mobile component owner");
            if((station->real?station->real->flags:station->known->flags())&4u){
                target.mobileValidPosition=[station,h,&world,&object](V3& p){
                    return station->real?world.primary().mobile(object).validPosition(h,p):world.knowledge().mobile(h).validPosition(p);
                };
            }
            return target; // soldier Information is primary
        }
        target.mobileValidPosition=stationValidPosition(*vehicle,*station);
        target.primaryMobile=[resolve,vehicle,station,side]()->std::function<bool(V3&)>{
            const auto* hull=resolve(station->primaryInformation(side));
            return hull?stationValidPosition(*vehicle,*hull):std::function<bool(V3&)>{};
        };
        return target;
    };
}
std::shared_ptr<AiDecisionBehavior> AiServerSpawnBehaviorCatalog::ordinaryChange(
        const AiBehaviorDeclaration& d,AiRegisteredBot& registered,AiServerSoldierWorld& world,
        const AiServerVehicleResolver& vehicles,const AiBehaviorRegistry& registry){
    auto& bot=registered.bot();
    auto& player=registered.lifecycle().player();
    auto resolve=originalAiServerStationInformation(world,*actors_,*placements_,vehicles);
    AiInfantryChangePlanServices plan;
    plan.current=[resolve,&bot]{return resolve(bot.currentEquipment);};
    plan.resolve=resolve;
    plan.currentHandle=[&bot]{return bot.currentEquipment;};
    plan.side=[&bot]{return bot.side;};
    plan.clearContext=[&bot]{bot.clearScriptContext();};
    auto& own=player.soldier()->state().object;
    auto* passenger=player.soldier()->seated()?vehicles(*player.controlledObject()):nullptr;
    if(passenger){
        auto& control=passenger->control(*player.controlledObject());
        plan.vehicleControls=[&control](uint32_t h)->const auto&{return control.property(h);};
    }else{
        plan.control=&world.primary().control(own);
        plan.mobile=&world.primary().mobile(own);
    }
    plan.input=&bot.input;
    plan.isDead=registered.lifecycle().schedule().isDead;
    plan.conditions=[resolve](uint32_t h)->std::optional<AiConditionObject>{
        const auto* v=resolve(h);if(!v)return {};
        return AiConditionObject{[v]{return stationPosition(*v);},{},{}};
    };
    demand(navigation_.has_value(),"Infantry Change requires the level navigation");
    plan.navigation=&navigation_->pathfinding;
    plan.createMovement=[&bot](AiMoveToFindingArguments args){
        demand(bool(bot.movement),"Rear station approach lost its active movement");
        return bot.movement->moveToPoint(std::move(args));
    };
    plan.createMoveToObject=[this,&world,&bot,resolve,vehicles](AiMoveToObjectFindingArguments arguments){
        demand(bot.movement&&navigation_,"Infantry Change requires the bot's active navigation");
        return bot.movement->moveToObject(std::move(arguments),navigation_->pathfinding,
            originalAiServerMovementTargets(world,resolve,vehicles,bot.side));
    };
    AiOnFootChangeServices change;
    change.missingEntryProvider=[this,resolve,vehicles,&registry,&bot](uint32_t h)->const char*{
        const auto* station=resolve(h);
        if(!station)return "Selected equipment Information has expired";
        auto& object=station->real?*station->real->object:station->known->object();
        auto* vehicle=vehicles?vehicles(object):nullptr;
        if(!vehicle)return "Selected equipment requires a vehicle station";
        const auto& graph=vehicle->graph();
        const auto pco=graph.modelIndex.controlOwner(graph.index(object));
        if(!pco)return "Selected station has no controllable ancestor";
        auto& controller=graph.nodes[*pco]->object;
        if(auto missing=placements_->missingBotStationProvider(controller,bot.side))return missing;
        if(!supportsMountedChange(*vehicle,controller,registry))
            return "Selected vehicle needs its mounted AI behaviors";
        return nullptr;
    };
    auto search=[this,&world,&registered,&bot,&player,resolve,vehicles,passenger,check=change.missingEntryProvider](bool full){
        auto* actor=player.soldier();
        demand(actor&&actors_->crewPlayer(actor->state().object)==&player&&
            (passenger?actor->seated():player.controlledObject()==&actor->state().object),
            "Change lost the registered soldier or passenger station");
        // Only primary Unit records can enter these two grids. PrimaryShared
        // publishes to grid 0 during init. Neutral PrimaryReal publishes only
        // after a side lookup, observation or team transition. The corresponding
        // server paths validate that source when they execute.
        const auto& templates=world.primary().declarations();
        const auto pickup=tactics&&!passenger?tactics->requestedDriver(bot):UINT32_MAX;
        if(full&&pickup==UINT32_MAX)placements_->visitEntryUnits(templates,[&](VehicleCollisionGraph& graph,size_t i){
            auto& object=graph.nodes[i]->object;
            if(world.information().initialized(object))return;
            const auto& n=graph.model.nodes[i];
            // A shared, non-enterable structure has no mobile Unit to
            // publish. Only a live owner can be a change target.
            if(world.information().attached(object)||
                (n.type=="playercontrolobject"&&placements_->occupyingPlayer(object)))
                throw std::runtime_error("Infantry Change requires published Unit grid registration for "+n.name);
        });
        auto* grids=world.sources().grids();demand(grids,"Change requires the registered BFEnvironment grids");
        auto* side=actorMain_->strategicSide(bot.side);
        demand(side&&navigation_,"Infantry Change lost its strategic side and pathfinding");
        const auto& strengths=side->strengths();
        auto scores=originalAiServerVehicleUrgency(registered,world,vehicles,*placements_,*actorMain_,navigation_->areas,resolve,
            strengths.enemyBattle,strengths.enemyCategories);
        auto weights=originalAiChangeWeights(bot.inclinations.fire,bot.inclinations.movement);
        AiOnFootHardwareServices hardware;
        hardware.score=[this,&scores,weights,passenger,&bot,resolve](uint32_t h,bool other){
            const auto score=originalAiVehicleUrgency(h,other,weights.first,weights.second,scores);
            if(!tactics||!other||!(score>0))return score;
            if(passenger)return tactics->mayApproach(bot,h)?score:0.f;
            auto* target=resolve(h);
            if(!target)return 0.f;
            const auto flags=target->real?target->real->flags:target->known->flags();
            const auto p=stationPosition(*target);
            const bool primary=target->isPrimary();
            const auto primaryId=primary?h:target->primaryInformation(bot.side);
            auto* hull=primary?target:resolve(primaryId);
            const int type=hull&&hull->unitProperty?hull->unitProperty().equipmentType:-1;
            return tactics->stationValue(bot,{h,primaryId,p.x,p.z,type,primary&&(flags&4u)},score);
        };
        if(tactics&&!passenger){
            hardware.searchRadius=tactics->searchRadius(bot);
            hardware.requestedDriver=pickup;
            hardware.admissible=[&bot,&check](uint32_t h){
                // An unusable high scorer must not obscure a reachable seat.
                if(const auto* reason=check(h)){
                    if(auto& report=bot.decisions().reportDeferredPlan)report("Change",reason);
                    return false;
                }
                return true;
            };
        }
        auto soldier=world.knowledge().world().getInformation(actor->state().object,bot.side);
        hardware.soldierPathType=[&]{return world.primary().mobile(actor->state().object).searchType(soldier);};
        hardware.validPosition=[this](int type,V3 p){return navigation_->pathfinding.isValidPosition(type,{p.x,p.z});};
        hardware.traceValidPoint=[this](int type,AiMapPoint from,AiMapPoint to){
            AiMapPoint found;
            return originalAiCoverTraceValidPoint(navigation_->pathfinding,type,from,to,found);
        };
        hardware.radioStrength=[this,&bot](unsigned channel){
            auto* radio=navigation_->capacity.radio();demand(radio,"Infantry Change requires the registered radio");
            return radio->strength(channel,bot.id());
        };
        hardware.runwayClear=[&world,grids,&vehicles](const AiChangeInformation& aircraft,int side){
            auto& object=aircraft.real?*aircraft.real->object:aircraft.known->object();
            auto* vehicle=vehicles(object);
            demand(vehicle,"Runway check requires the aircraft's Physical component");
            const auto bounds=aircraft.real?vehicle->physical(object).localBounds(aircraft.real->handle):
                vehicle->knownLocalBounds(aircraft.knownHandle);
            const auto& matrix=aircraft.real?aircraft.real->transformation():aircraft.known->transformation();
            auto volume=originalAiRunwayFrustum(matrix,bounds.maximum-bounds.minimum);
            auto blocks=[&](void* token){
                if(token==aircraft.real||token==aircraft.known)return false;
                uint32_t types;
                // A neutral plane may have a real record and one observation
                // per side. Never mistake another view of this hull or a
                // station under it for a second aircraft on the runway.
                if(auto* real=world.information().identify(token)){
                    if(real->object&& &real->object->root()==&object.root())return false;
                    types=real->types;
                }
                else{
                    auto* known=world.knowledge().world().identify(token);
                    demand(known,"Runway grid contains an unknown generation");
                    if(&known->object().root()==&object.root())return false;
                    types=known->types();
                }
                return (types&0x4000u)&&!(types&(0x400000u|0x40u));
            };
            std::vector<uint32_t> obstacles;
            for(int gridSide:{0,side})grids->grid(gridSide,true).withinFrustum(volume,obstacles,blocks);
            return obstacles.empty();
        };
        hardware.terrainNormal=[this](float x,float z){return actorTerrain_->facetedCollisionSurfaceAt(x,z).normal;};
        hardware.equipmentPathType=[&world,&vehicles](const AiChangeInformation& candidate){
            auto& node=candidate.real?*candidate.real->object:candidate.known->object();
            if(auto* vehicle=vehicles(node))return vehicle->mobile().objectProperty().vehicleNumber;
            return world.primary().mobile(node).objectProperty().vehicleNumber;
        };
        if(passenger){
            auto choice=originalAiCheckMountedHardware(world.information(),world.knowledge(),*grids,
                bot.currentEquipment,soldier,bot.side,full,resolve,hardware);
            if(tactics&&!choice.unavailable&&choice.best.handle!=choice.current&&
               tactics->keepAircraftStation(bot,choice.best.handle)){
                choice.best={choice.current,choice.ownScore};
                choice.choseSoldier=false;
            }
            return choice;
        }
        return originalAiCheckOnFootHardware(world.information(),world.knowledge(),*grids,bot.currentEquipment,bot.side,resolve,&hardware);
    };
    change.search=[search]{return search(true);};
    change.mayApproach=[this,&bot](uint32_t h){return !tactics||tactics->mayApproach(bot,h);};
    if(!passenger){
        change.reserve=[this,&bot](uint32_t h){if(tactics)tactics->reserve(bot,h);};
        change.assignedDriver=[this,&bot]{return tactics?tactics->requestedDriver(bot):UINT32_MAX;};
    }
    if(passenger)change.cheapPassengerSearch=[search]{return search(false);};
    change.equipmentAge=[&bot,&world]{
        demand(bot.refreshedAt.has_value(),"Change requires BotMain's last equipment update time");
        return float(world.time()-*bot.refreshedAt);
    };
    change.orderFactor=[&bot,id=d.id]{
        return bot.orders().isOrderedBehavior(id)&&bot.morale().takingOrders()&&bot.orders().targets(id).empty()?
            bot.memory().orderedFactor:1.f;
    };
    change.bailAllowed=[this,&bot,&world,&player,resolve]{
        auto* actor=player.soldier();
        demand(actor,"Change lost its soldier");
        auto& soldier=actor->state().object;
        const auto h=world.knowledge().world().getInformation(soldier,bot.side);
        if(h==UINT32_MAX)return false;
        const auto* own=world.information().lookup(bot.currentEquipment);
        demand(own&&own->object==player.controlledObject()&&navigation_,"Change lost the controlled equipment generation");
        auto& mobile=world.primary().mobile(soldier);
        const auto p=own->position();
        if(navigation_->pathfinding.isValidPosition(mobile.objectProperty().vehicleNumber,{p[0],p[2]}))
            mobile.setValidPosition({p[0],p[1],p[2]});
        else if(!resolve(own->handle)->unitProperty().useNoPathfindingToGetToObject){
            // Preserve the normal map rule for every other Change. Only
            // a settled rollover can use an independently verified exit.
            if(!tactics||!tactics->strandedDriver(bot)||!placements_||!actorTerrain_||
               !hasGroundExit(*placements_,player,*actorTerrain_,navigation_->pathfinding,
                              mobile.objectProperty().vehicleNumber))return false;
        }
        auto radius=[&]{return resolve(own->handle)->radius();};
        for(uint32_t object:originalAiObjectsBelow(bot,world,*own,radius)){
            const auto* under=resolve(object);
            if(under&&((under->real?under->real->types:under->known->types())&0x08000000u))return false;
        }
        return true;
    };
    if(passenger){
        change.strandedSoldier=[this,&bot,&world,&player]{
            if(!tactics||!tactics->strandedDriver(bot))return UINT32_MAX;
            return world.knowledge().world().getInformation(player.soldier()->state().object,bot.side);
        };
        auto switchSeat=seatSwitchAdmission(registered,world,vehicles,registry);
        change.missingEntryProvider=[resolve,&bot,switchSeat](uint32_t h)->const char*{
            const auto* seat=resolve(bot.currentEquipment);const auto* target=resolve(h);
            if(!seat||!target)return "Selected passenger equipment has expired";
            if(seat->primaryInformation(bot.side)==target->primaryInformation(bot.side))return switchSeat(h);
            if((seat->real->flags&4u)&&(seat->real->types&0x10u))return "Airborne Change requires its aircraft approach";
            // A non-Mobile passenger uses the standard exit before approaching another hull.
            return nullptr;
        };
    }
    return originalAiOnFootCurrentEquipmentChange(d,std::move(change),std::move(plan),&bot.decisions().updateEquipmentRequested);
}
}
