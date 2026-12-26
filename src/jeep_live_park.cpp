// SPDX-License-Identifier: GPL-3.0-or-later
#include "jeep_live.hpp"
#include "conquest_object.hpp"
#include "soldier_terrain.hpp"
#include <sstream>
#include <set>

namespace bf {
void JeepLiveWorld::configureVehiclePark(const std::string& manifest){
    demand(ticks==0&&inspectionBays.empty()&&!hostedPlacements,"Vehicle park requires a fresh local round");
    std::map<std::string,size_t> bySpawner;
    for(size_t i=0;i<modelCount();++i){
        const auto& m=modelDefinition(i);
        if(m.spawnPlacement&&!m.spawnPlacement->parent)
            bySpawner.emplace(m.spawner,i);
    }
    std::istringstream text(manifest);
    std::string row;
    std::getline(text,row);
    if(!row.empty()&&row.back()=='\r')row.pop_back();
    demand(row=="id\tvehicle\tlabel\tmap\tx\ty\tz","Unknown vehicle park columns");
    while(std::getline(text,row)){
        if(row.empty()||row=="\r")continue;
        std::istringstream fields(row);ParkBay bay{};
        float x,y,z;
        demand(bool(fields>>bay.code>>bay.vehicle>>bay.label>>bay.source>>x>>y>>z),"Incomplete vehicle park row");
        demand(bay.code.size()<=12&&bay.label.size()<=128&&bay.source.size()<=128&&
               std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z),"Invalid vehicle park fields");
        const auto found=bySpawner.find("park"+canonical(bay.code));
        if(found==bySpawner.end()){
            // The installed mod can be a different revision. Retain the
            // catalogue record so the picker can explain the absent entry.
            bay.initial=SIZE_MAX;
        }else{
            bay.initial=found->second;
            auto& model=modelDefinition(bay.initial);
            if(model.name!=canonical(bay.vehicle))bay.initial=SIZE_MAX;
            else parkingRoots.emplace(model.spawnPlacement.get(),bay.initial);
            bySpawner.erase(found);
        }
        bay.airStart=y>terrain.heightAt(x,z)+100&&y>terrain.waterLevel+100;
        inspectionBays.push_back(std::move(bay));
    }
    demand(!inspectionBays.empty(),"Empty vehicle park manifest");
    // A donor can reuse the airfield's deployment group. Its shipboard
    // positions would move the map marker offshore and receive random
    // airfield spawns. Give the fixed starts a separate local identity.
    // Vehicle groups, their declarations and subsequent spawns stay intact.
    std::set<int> reserved,occupied;
    for(auto& [id,g]:spawns.groups)reserved.insert(id);
    for(auto& [id,g]:spawns.emptyGroups)reserved.insert(id);
    for(const auto& point:spawns.points)if(point.vehicle>=0)occupied.insert(point.group);
    for(const auto& item:vehicleCatalog.spawnTemplates)
        for(const auto& node:item.second.nodes)if(node.type=="spawnpoint"){
            auto group=node.properties.find("setgroup");
            if(group!=node.properties.end()){
                int value=0;
                if(std::istringstream(group->second)>>value)occupied.insert(value);
            }
        }
    int next=1;
    for(int id:occupied){
        auto it=spawns.groups.find(id);
        if(it==spawns.groups.end())continue;
        auto& source=it->second;
        SoldierSpawnGroup ground=source;ground.points.clear();
        auto& list=source.points;
        for(auto n:list)if(spawns.points.at(n).vehicle<0)ground.points.push_back(n);
        if(ground.points.empty())continue;
        while(reserved.count(next)||occupied.count(next))++next;
        ground.id=next;reserved.insert(next);
        for(auto n:ground.points)spawns.points.at(n).group=next;
        list.erase(std::remove_if(list.begin(),list.end(),[&](auto n){
            return spawns.points.at(n).vehicle<0;
        }),list.end());
        ++source.membershipRevision;++ground.membershipRevision;
        spawns.groups.emplace(next,std::move(ground));
        if(list.empty())spawns.emptyGroups.insert(spawns.groups.extract(it));
    }
    parkingGroup.reserve(bodies.size());
    for(size_t i=0;i<bodies.size();++i)bindParkVehicle(i);
}

std::optional<int> JeepLiveWorld::parkDeployment(int team)const{
    if(inspectionBays.empty())return {};
    for(const auto& item:spawns.groups){
        const auto& group=item.second;
        if(group.team!=team||!group.active||group.disableHumans)continue;
        for(auto index:group.points){
            const auto& point=spawns.points.at(index);
            if(point.vehicle<0&&originalSpawnPointActive(point,spawnInputs(point)))return group.id;
        }
    }
    return {};
}

void JeepLiveWorld::bindParkVehicle(size_t i){
    const auto& m=modelDefinition(i);
    const auto* p=m.spawnPlacement.get();
    parkingGroup.resize(i+1,SIZE_MAX);
    if(!p)return;
    auto root=p;
    while(root->parent)root=root->parent.get();
    auto it=parkingRoots.find(root);
    if(it==parkingRoots.end())return;
    if(p==root)it->second=i;
    parkingGroup[i]=it->second;
    if(!parkedForInspection(i)||p!=root)return;
    // A parked body starts at its settled height. Initialise the suspension
    // using exactly the collision vertices, terrain gate and spring correction
    // used in VehicleDynamics::gatherNode. Never move the bay or apply a
    // synthetic impulse to an occupied vehicle. Attached deck loads retain
    // their own authored parent poses.
    auto& body=*bodies[i];auto& graph=body.graph;
    for(const auto& item:body.springs){
        const auto index=item.first;
        const auto& node=m.nodes[index];
        if((node.collisionGroups&1u)||!graph.nodes[index]->hasResponse)continue;
        auto* points=graph.vertices(index);auto* mesh=graph.resolvedMesh(index);
        if(!points||points->vertices.empty()||!mesh)continue;
        auto& wheel=graph.nodes[index]->object;
        const auto pose=wheel.worldTransform();
        TerrainBroadPhaseGeometry box{mesh->bounds.minimum,mesh->bounds.maximum,pose.columns[2].xyz};
        const auto gate=soldierTerrainPointGate(0,true,points->vertices.size(),wheel.worldPosition(),box,
            [&](float x,float z){return terrain.facetedCollisionSurfaceAt(x,z).height;});
        VehicleResponse response(VehicleSpring::initialGrip(node));
        const simd::float3x3 basis{pose.columns[0].xyz,pose.columns[1].xyz,pose.columns[2].xyz};
        visitVehicleTerrainAndWater(terrain,points->vertices,basis,wheel.worldPosition(),gate,
            [](V3){return V3{};},[&](const SoldierTerrainContact& hit){
                response.accumulate(hit.relativePoint,hit.velocity,hit.normal,contactMaterials.lookup(hit.bodyMaterial).values,
                                    contactMaterials.lookup(hit.terrainMaterial).values,hit.penetration);
            });
        auto correction=response.springCorrection();
        if(simd::any(correction!=V3{}))wheel.setPhysicsPosition(wheel.worldPosition()+correction);
    }
}
void JeepLiveWorld::releaseParkVehicle(size_t i){
    if(!parkedForInspection(i))return;
    // The initial pose is a parking stand, including carried boats/aircraft.
    // Release the whole group on first entry or destruction. The ordinary
    // rigid-body simulation then owns the vehicle until the original spawner
    // creates a replacement. No runtime changes to templates or pose offsets.
    parkingGroup[parkingGroup[i]]=SIZE_MAX;
}
std::optional<size_t> JeepLiveWorld::parkVehicle(size_t bay)const{
    if(bay>=inspectionBays.size()||inspectionBays[bay].initial==SIZE_MAX)return {};
    auto model=latestVehicleForPlacement(inspectionBays[bay].initial);
    if(!model||*model>=modelCount()||modelRemoved(*model)||modelDestroyed(*model))return {};
    return model;
}

bool JeepLiveWorld::visitParkBay(size_t bay){
    if(!currentSoldier||currentSoldier->dead()||!player.alive||hostedPlacements||
       (conquest&&!conquest->playing())||player.returnVehicleId!=UINT32_MAX)return false;
    const auto id=parkVehicle(bay);
    if(!id)return false;
    if(driving()&&drivenModel()==id)return true;
    auto& body=*bodies[*id];auto& graph=body.graph;
    if(!vehicleEntryTeamPermits(player.team,vehicleRootTeam(body)))return false;
    // Resolve a real entry before vacating the current vehicle. Reuse the
    // normal station attach, seat animation and camera path. Only proximity
    // to the pad is waived on a local map with an explicit catalogue.
    auto board=[&](const auto& list,int kind){
        for(size_t at=0;at<list.size();++at){
            if(list[at]->modelIndex!=*id)continue;
            for(const auto& station:list[at]->positions){
                const auto owner=station.definition.owner;
                const auto entry=vehicleEntryPoint(graph,owner);
                if(!entry)continue;
                const auto position=graph.nodes[*entry]->object.worldPosition();
                auto target=validateVehicleEntry(graph,*entry,position,15.f,false,{false,
                    [&](size_t n){return reservedVehicleStation(graph,n);},
                    [&](size_t n)->std::optional<bool>{
                        const auto a=body.armorFor(n);
                        if(a)return a->destroyed;
                        // The inspection stand can display a separate weapon
                        // station that normally shares its parent's armour.
                        // At the root there is no further parent to query.
                        // Use the stand's actual lifetime, without giving it
                        // armour or relaxing ordinary activation in the field.
                        if(n==0&&!graph.nodes.front()->mobile)
                            return body.removed()||body.destroyed();
                        return {};
                    }});
                if(!target||*target!=owner)continue;
                if(driving())forcedExit(*currentSoldier,false);
                boardLocalStation(*currentSoldier,kind,at,owner);
                lastUse=0;
                return true;
            }
        }
        return false;
    };
    return board(jeeps,0)||board(planes,1)||board(mounts,2);
}
}
