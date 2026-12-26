// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_path_initialization.hpp"
#include "ai_path_geometry.hpp"
#include "ai_navigation_layer.hpp"
#include <cmath>
#pragma STDC FP_CONTRACT OFF
namespace bf {namespace {
AiMapPosition mapPosition(V3 p){
    auto word=[](float f){demand(std::isfinite(f)&&double(f)>=INT32_MIN&&double(f)<2147483648.,
        "Native AI guard: path position outside original signed conversion range");return uint32_t(int32_t(f));};
    return {word(p.x),word(p.y),word(p.z)};
}
V3 position(const AiLiveInformation& info){const auto p=info.position();return {p[0],p[1],p[2]};}
}
AiPathInitialization::AiPathInitialization(AiPathProgress& progress,AiPathfindingSetup& setup,AiAStarPool& pool,
    AiPathPlanner& planner,uint32_t& firstCounter,AiPathInitializationProviders providers)
    :progress_(progress),setup_(setup),pool_(pool),planner_(planner),firstSmoothingCounter_(firstCounter),providers_(std::move(providers)){}
int AiPathInitialization::searchType()const{
    demand(bool(providers_.searchType),"Path initialization requires actual Mobile Information");const auto type=providers_.searchType();
    demand(type&&*type>=0&&setup_.hasVehicle(size_t(*type)),"Native AI guard: missing/invalid Mobile navigation type");return *type;
}
bool AiPathInitialization::valid(int type,AiMapPosition p)const{
    const auto bits=setup_.bits();if(p.x>=(1u<<bits.x)||p.z>=(1u<<bits.z))return false;
    const auto vehicle=setup_.localVehicle(size_t(type));return vehicle.map->level(vehicle.minimumLevel).pixel(p.x,p.z)==0;
}
bool AiPathInitialization::encode(int type,AiMapPosition p,AiMapPosition& out)const{
    const auto vehicle=setup_.localVehicle(size_t(type));
    const auto& map=*vehicle.strategicMap;
    const auto& minimum=vehicle.map->level(vehicle.minimumLevel);
    if(!originalAiEncodeMapPosition(map,minimum,p,out))return false;
    if(providers_.checkInactiveLayers&&!originalAiSameStrategicArea(map,out,out)){
        const int layer=aiConnectedStrategicLayer(map,minimum,p);
        if(layer>=0)out.layer=uint32_t(layer);
    }
    return true;
}
bool AiPathInitialization::validateCachedPath(AiBotPath& path,AiMapPosition goal){
    if(path.phase==AiBotPathPhase::Failed)return false;
    demand(bool(providers_.information),"Cache validation requires current Information generation");const auto* info=providers_.information();
    if(!info)return false;demand(bool(providers_.searchType),"Cache validation requires Mobile presence provider");
    const auto type=providers_.searchType();if(!type)return false;
    demand(*type>=0&&setup_.hasVehicle(size_t(*type)),"Native AI guard: invalid cache Mobile navigation type");
    const bool sameXZ=path.encodedGoal.value().x==goal.x&&path.encodedGoal.value().z==goal.z;
    if(!sameXZ){const auto vehicle=setup_.localVehicle(size_t(*type));if(!originalAiSameStrategicArea(*vehicle.strategicMap,goal,path.encodedGoal.value()))return false;}
    if(providers_.checkInactiveLayers&&!(info->types&(0x400000u|0x10u))&&
       (!(info->types&0x40u)||(info->types&0x20u))){
        if(path.encodedGoal->layer!=goal.layer)return false;
        if(path.phase==AiBotPathPhase::Strategic){
            // While a search was queued the driver may have backed away
            // from the seed point or been pushed clear by another hull.
            if(path.local.empty())return false;
            const auto current=position(*info);
            const auto p=path.local.front();
            const float dx=current.x-float(p.x),dz=current.z-float(p.z);
            if(dx*dx+dz*dz>64.f)return false;
        }
    }
    if(path.phase==AiBotPathPhase::Strategic)return true;
    if(path.phase==AiBotPathPhase::Local&&!sameXZ&&path.strategic.empty())return false;
    if((path.phase==AiBotPathPhase::Local||path.phase==AiBotPathPhase::Ready)&&!sameXZ)return false;
    const auto current=position(*info);if(!setup_.isValidPosition(*type,{current.x,current.z}))return false;
    demand(!path.local.empty(),"Native AI guard: cached local path has no first point");
    const auto first=path.local.front();const float x=float(int32_t(first.x)),z=float(int32_t(first.z));
    const float dx=x-current.x,dz=z-current.z;
    if(!(std::fma(dx,dx,float(dz*dz))<=64.f))return false;
    // This write precedes the trace even when the trace then rejects reuse.
    path.advanceOffset=0;const auto vehicle=setup_.localVehicle(size_t(*type));
    return originalAiMapTrace(vehicle.map->level(vehicle.minimumLevel),{current.x,current.z},{x,z});
}
bool AiPathInitialization::initializeResolved(AiBotPath& path,std::vector<V3>& starts,V3 goal,int cache,float tolerance){
    const int type=searchType();if(!setup_.isValidPosition(type,{goal.x,goal.z}))return false;
    AiMapPosition encodedGoal,encodedStart;if(!encode(type,mapPosition(goal),encodedGoal))return false;
    demand(!starts.empty(),"Path initialization requires actual resolved starting points");
    auto& last=starts.back();
    if(!valid(type,mapPosition(last))){
        demand(bool(providers_.mobileValidPosition),"Invalid start requires actual Mobile retained-valid-position provider");
        if(!providers_.mobileValidPosition(last))return false;
    }
    if(!encode(type,mapPosition(last),encodedStart))return false;
    if(!(path.flags&4u)&&validateCachedPath(path,encodedGoal)){
        progress_.setActiveCache(cache);path.target=mapPosition(goal);path.encodedGoal=encodedGoal;
        path.targetXZ={goal.x,goal.z};path.targetTolerance=tolerance;return true;
    }
    planner_.newIntermediatePoint=true;if(progress_.resource!=-1)pool_.release(progress_.resource);
    firstSmoothingCounter_=0;progress_.setActiveCache(cache);
    path.strategic.clear();path.local.clear();path.phase=AiBotPathPhase::Strategic;path.advanceOffset=0;path.reached=0;
    for(auto p:starts)path.local.push_back(mapPosition(p));
    path.target=mapPosition(goal);path.encodedStart=encodedStart;path.encodedGoal=encodedGoal;
    path.previous=mapPosition(starts.back());path.targetXZ={goal.x,goal.z};path.flags=0;path.targetTolerance=tolerance;return true;
}
bool AiPathInitialization::initialize(V3 goal,int cache,float tolerance){
    if(cache<0||cache>=4)return false;const int selected=cache<2?cache:2;
    demand(providers_.information&&providers_.objectSpawnerHolding,"Path initialization requires actual Information/spawner-holding providers");
    const auto* info=providers_.information();demand(info,"Native AI guard: path initialization has no current Information");
    if(providers_.objectSpawnerHolding()){
        demand(providers_.side&&providers_.spawnerInformation,"Held-object path initialization requires actual side and spawner AIObject");
        const int side=providers_.side();const auto obstacle=providers_.spawnerInformation(side);
        if(obstacle&&*obstacle!=UINT32_MAX){demand(bool(providers_.addPotentialObstacle),"Held spawner requires original addPotentialObstacle consumer");providers_.addPotentialObstacle(*obstacle);}
    }
    // 0x7016d4 reads this before resolveAvoidStartingPoint reads it again.
    (void)position(*info);starts_.clear();info=providers_.information();
    demand(info,"Native AI guard: start resolver lost current Information");starts_.push_back(position(*info));
    if(info->types&0x400000u){
        demand(bool(providers_.retainedObstacleCount),"Start avoidance requires original retained obstacle list");
        if(providers_.retainedObstacleCount()){
            demand(bool(providers_.resolveAvoidance),"Original specialized start avoidance is not bound");
            // The public wrapper deliberately ignores the resolver's result;
            // partially appended start vectors still reach ordinary admission.
            (void)providers_.resolveAvoidance(starts_);
        }
    }
    return initializeResolved(progress_.paths[size_t(selected)],starts_,goal,selected,tolerance);
}
}
