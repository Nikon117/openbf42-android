// SPDX-License-Identifier: GPL-3.0-or-later
#include "emitted_object_world.hpp"
#include "vehicle_weapon_presentation.hpp"
#include "positional_physics.hpp"
#include "passive_vehicle_physics.hpp"
#include "soldier_vehicle_contacts.hpp"
#include <set>
#include <algorithm>
namespace bf {
EmittedObjectDefinition EmittedObjectDefinition::load(const VehicleModel& model,const std::map<std::string,Mesh>& meshes) {
    const auto& node=model.nodes.at(0);
    auto scalar=[&](const char* key,float fallback){
        auto it=node.properties.find(key);
        if(it!=node.properties.end())return node.scalar(key);
        const auto setter=std::string("set")+key;
        return node.properties.count(setter)?node.scalar(setter):fallback;
    };
    // An emitted root can be an intact object. Its lifetime-after-death
    // clock must not begin just because the parent was destroyed.
    EmittedObjectDefinition out;out.name=model.name;out.mesh=node.mesh;out.scale=node.meshScale;
    out.model=model;out.destroyed=scalar("destroyed",0)!=0;
    out.mobile=scalar("hasmobilephysics",0)!=0;
    out.collision=out.mobile&&scalar("hascollisionphysics",0)!=0&&!node.mesh.empty();
    GeometryBounds bounds{};
    if(!node.mesh.empty())bounds=meshes.at(node.mesh).bounds.rescaled(node.meshScale,node.meshScale);
    out.physics={-14.729999542236328f,scalar("gravitymodifier",1),scalar("drag",0),scalar("mass",1),0,
        V3{},node.properties.count("inertiamodifier")?node.vector("inertiamodifier"):V3{1,1,1},bounds,100};
    out.lifetime=scalar("timetoliveafterdeath",10);
    out.fadeStart=scalar("timetostartfadeafterdeath",8);
    out.fade=scalar("fadeattimetoliveafterdeath",1)!=0;
    for(size_t i=0;i<model.nodes.size();++i){
        const auto& part=model.nodes[i];
        if(part.type=="effectbundle"||part.type=="emitter")out.effects.push_back(i);
        if(out.collision&&!part.mesh.empty())out.meshes.try_emplace(part.mesh,meshes.at(part.mesh));
    }
    return out;
}
void EmittedObjectWorld::Object::bindIdentity(ObjectIdentityRegistry* ids){
    if(!ids||!collisionBody||registry)return;
    // These independent physics roots can be queried by a vehicle radar.
    // The visual emission counter is unrelated to the world object ID.
    identity.object=&collisionBody->graph.nodes.front()->object;
    ids->constructIdentity(identity);
    registry=ids;
}
EmittedObjectWorld::Object::~Object(){
    if(registry)registry->unregisterObject(identity);
}
EmittedObjectWorld::EmittedObjectWorld()=default;
EmittedObjectWorld::~EmittedObjectWorld(){clear();}
void EmittedObjectWorld::configureWorld(const Terrain& t,const ContactMaterials& m,VehicleStaticContacts* s,SoldierVehicleContacts* v){
    demand(objects.empty(),"Configure emitted object world before activation");terrain=&t;materials=&m;scenery=s;vehicles=v;
}
void EmittedObjectWorld::bindIdentities(ObjectIdentityRegistry& ids){
    demand(!identities||identities==&ids,"Disconnect emitted objects before changing worlds");
    identities=&ids;
    for(auto& object:objects)object->bindIdentity(identities);
}
void EmittedObjectWorld::disconnectWorld(){
    presentation={};spawnVehicle={};makeSupply={};clear();
    terrain=nullptr;materials=nullptr;scenery=nullptr;vehicles=nullptr;identities=nullptr;
}
void EmittedObjectWorld::remove(Object& object){if(vehicles&&object.collisionBody)vehicles->remove(object.collisionBody->graph);}
void EmittedObjectWorld::clear(){for(auto& object:objects)remove(*object);objects.clear();supplies.clear();}
void EmittedObjectWorld::spawn(const EmittedObjectDefinition& definition,M4 pose,V3 velocity,V3 angular) {
    auto item=std::make_unique<Object>();auto& object=*item;
    object.definition=&definition;object.world=pose;object.remaining=definition.lifetime;object.body.linear.position=pose.columns[3].xyz;
    object.body.linear.velocity=velocity;object.body.angular.velocity=angular;
    if(definition.collision){
        demand(terrain&&materials,"Collidable emitted object requires the shared world contact provider");
        object.model=definition.model;object.model.world=pose;object.model.spawnPlacement.reset();
        // SimpleObjectTemplate inherits mass1. The shared contact registry
        // reads the resolved template mass rather than inventing its own.
        object.model.nodes.front().properties.try_emplace("mass","1");
        object.collisionBody=std::make_unique<PassiveVehiclePhysics>(object.model,definition.meshes,*terrain,*materials);
        auto& body=*object.collisionBody;body.body.linear.velocity=velocity;body.body.angular.velocity=angular;body.sharedScenery=scenery;
        body.soldierContacts=[this,p=&body](size_t node,float seconds){if(vehicles)vehicles->gatherVehicle(*p,node,seconds);};
    }
    object.bindIdentity(identities);
    objects.push_back(std::move(item));
    if(vehicles&&object.collisionBody){
        try{vehicles->add(object.collisionBody->graph,object.collisionBody.get());}
        catch(...){objects.pop_back();throw;}
    }
}
void EmittedObjectWorld::present(Object& obj,bool retiring){
    const auto& def=*obj.definition;
    if(!presentation||def.effects.empty())return;
    const bool first=!obj.firstEffect;
    if(first){
        if(retiring)return;
        obj.firstEffect=nextEffect;nextEffect+=def.effects.size();
    }
    const auto pose=obj.collisionBody?obj.collisionBody->graph.nodes.front()->object.worldTransform():obj.world;
    const auto& body=obj.collisionBody?obj.collisionBody->body:obj.body;
    for(size_t i=0;i<def.effects.size();++i){
        const auto& part=def.model.nodes[def.effects[i]];
        using K=VehicleWeaponEvent::Kind;
        VehicleWeaponEvent event;
        event.kind=retiring?K::ProjectileStop:first?K::ProjectileStart:K::ProjectileMove;
        event.owner=obj.firstEffect+i;
        if(first)event.effect=part.name;
        event.world=originalMatrixMultiply(part.model,pose);
        if(def.mobile)event.velocity=rootTangentSpeed(event.world.columns[3].xyz,pose.columns[3].xyz,
            body.linear.velocity,body.angular.velocity);
        presentation(event);
    }
}
void EmittedObjectWorld::updateNormal(float dt) {
    // SimpleObject::handleUpdate0x194c38, independent of an Armor component.
    // Creation copies destroyed and TTL; first normal visit only arms death.
    for(auto& item:objects){auto& object=*item;
        if(!object.definition->destroyed)continue;
        if(!object.deathObserved){object.deathObserved=true;continue;}
        if(object.remaining<0){object.removed=true;continue;}
        object.remaining-=dt;if(object.remaining<0){object.removed=true;continue;}
        const auto& definition=*object.definition;float span=definition.lifetime-definition.fadeStart;
        if(definition.fade&&object.remaining<span){float fraction=object.remaining/span;
            if(fraction>0)object.alpha=uint8_t(int(255.f*std::min(fraction,1.f))&255);}
    }
    // Emit from the normal-update boundary. Starting a child from spawn()
    // would invalidate the iterator over the parent particle emitters.
    for(auto& object:objects){
        present(*object,object->removed);
        if(object->removed)remove(*object);
    }
    objects.erase(std::remove_if(objects.begin(),objects.end(),[](const auto& object){return object->removed;}),objects.end());
}
void EmittedObjectWorld::integrate(float dt,float gravity,V3 wind) {
    for(auto i=objects.rbegin();i!=objects.rend();++i){auto& object=**i;
        if(object.collisionBody){demand(dt==1.f/30,"Emitted collision physics requires the original fixed world step");
            object.collisionBody->parameters.gravity=gravity;object.collisionBody->parameters.wind=wind;object.collisionBody->integrate(false);continue;}
        if(!object.definition->mobile)continue;
        auto parameters=object.definition->physics;parameters.gravity=gravity;parameters.wind=wind;
        object.body.update({object.world.columns[0].xyz,object.world.columns[1].xyz,object.world.columns[2].xyz},parameters,dt,
            [&](V3 position){object.world.columns[3]={position.x,position.y,position.z,1};},
            [&](simd::float3x3 rotation){for(unsigned axis=0;axis<3;++axis)object.world.columns[axis].xyz=rotation.columns[axis];});
    }
}
std::vector<VehicleDynamics*> EmittedObjectWorld::responseBodies()const{
    std::vector<VehicleDynamics*> out;for(const auto& object:objects)if(object->collisionBody)out.push_back(object->collisionBody.get());return out;
}
void EmittedObjectWorld::gatherWorld(){for(auto* body:responseBodies()){
    if(scenery)scenery->beginVehicle();if(vehicles)vehicles->beginVehicle(*body);body->gatherWorld();
}}
void EmittedObjectWorld::solveWorld(){for(auto* body:responseBodies())body->solveWorld();finishFrame();}
void EmittedObjectWorld::finishFrame(){for(auto* body:responseBodies())body->finishFrame();}
std::vector<EmittedObjectVisual> EmittedObjectWorld::visuals()const {
    std::vector<EmittedObjectVisual> result;result.reserve(objects.size());
    for(const auto& item:objects){const auto& object=*item;
        const auto& parts=object.definition->model.nodes;
        for(size_t i=0;i<parts.size();++i){
            const auto& part=parts[i];if(part.mesh.empty()||!part.initiallyVisible())continue;
            const auto pose=object.collisionBody?object.collisionBody->graph.nodes[i]->object.worldTransform():
                originalMatrixMultiply(part.model,object.world);
            result.push_back({part.mesh,pose,part.meshScale,object.alpha});
        }
    }
    return result;
}
}
