// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "soldier_kit_world.hpp"
#include "ai_bot_construction.hpp"
#include "ai_server_bot_movement.hpp"
#include "ai_server_soldiers.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "terrain.hpp"
#include "collision_transform.hpp"
#include "ai/perception/ai_infantry_encounter_sight.hpp"
#include <cmath>
#include <unordered_map>

namespace bf { namespace {
bfnav::ObjectKey bodyKey(const ObjectNode& o){return reinterpret_cast<bfnav::ObjectKey>(&o);}
bfnav::Body footBody(ObjectNode& o,SoldierPreview& s,uint32_t generation){
    const auto& m=o.worldTransform();
    // The soldier origin sits above the floor. Use the same live bottom
    // point as terrain collision, including the animated pose offset.
    const float height=s.pose()==2?.68f:s.pose()==1?1.25f:1.75f;
    const float sole=s.soleHeight();
    const V3 centre={m.columns[3].x,sole+height*.5f,m.columns[3].z};
    return {bodyKey(o),generation,centre,m.columns[2].xyz,
            s.state().physics.velocity,.36f,s.pose()==2?.78f:.36f,height*.5f,true,false};
}
std::optional<bfnav::Body> hullBody(ObjectNode& o,const GeometryBounds& box,V3 velocity,uint32_t generation){
    const auto& m=o.worldTransform();
    const V3 size=(box.maximum-box.minimum)*.5f;
    if(!(size.x>.05f&&size.z>.05f&&size.y>.02f))return {};
    // Large naval decks are walkable moving surfaces, not a single solid
    // OBB. Leave them to authored maps and the collision-scene probes.
    // Retain large hulls for naval collision prediction.
    const auto c=(box.minimum+box.maximum)*.5f;
    const V3 p=(m*simd_make_float4(c,1)).xyz;
    V3 f=m.columns[2].xyz;const float len=std::hypot(f.x,f.z);
    if(len<.1f)return {};
    f={f.x/len,0,f.z/len};const V3 r={f.z,0,-f.x};
    auto extent=[&](V3 axis){return size.x*std::fabs(simd_dot(m.columns[0].xyz,axis))+
        size.y*std::fabs(simd_dot(m.columns[1].xyz,axis))+size.z*std::fabs(simd_dot(m.columns[2].xyz,axis));};
    bfnav::Body hull{bodyKey(o),generation,p,f,velocity,extent(r),extent(f),extent(V3{0,1,0}),false,false};
    hull.localRadius=std::max(std::fabs(box.minimum.x),std::fabs(box.maximum.x));
    hull.localHeight=box.maximum.y-box.minimum.y;
    return hull;
}
}
void AiTeamTactics::Impl::refreshNavigation(){
    if(sight&&!navSurface)navSurface=std::make_shared<bfnav::SurfaceNav>(sight->navigationScene(),terrain.worldSize,[surface=&terrain](float x,float z){
        const auto g=surface->facetedCollisionSurfaceAt(x,z);return bfnav::SurfaceNav::Ground{g.height,g.normal.y,surface->waterLevel==-1?-1.e6f:surface->waterLevelAt(x,z)};
    },staticCollision);
    if(navSurface)navSurface->beginFrame();
    std::vector<bfnav::Body> bodies;
    bodies.reserve(tasks.size()+(traffic.size()+32));
    struct Controller {uint32_t handle;bool enRoute;};
    std::unordered_map<bfnav::ObjectKey,Controller> controlled;
    // Gather the complete actor population BEFORE any unit queries it.
    // Only collision geometry is shared; no enemy positions enter the
    // original information/target/strategic decision machinery.
    for(size_t i=0;i<tasks.size();++i){
        auto* bot=orders.bot(int(i));if(!bot)continue;
        const auto* actor=bot->player().getPlayer();
        if(!actor||!actor->player.alive||actor->aiLifecycle.inTransition||!actor->soldier()||!actor->controlledObject())continue;
        const auto* info=orders.liveInformation(bot->currentEquipment);
        if(!info||info->object!=actor->controlledObject())continue;
        auto& o=*info->object;
        const auto* wp=bot->waypoints.get();
        const auto* action=tactics::behavior(*bot);
        const auto& last=tasks[i];
        const bool parked=last.equipment==info->handle&&last.driver&&now-last.moved>=150&&
            action&&action->urgencyGenerator=="BBIdle";
        const bool active=wp&&wp->id()==1&&!wp->completed()&&!wp->error()&&
            !parked&&!bot->plan.locked&&!bot->orders().hasDirectedOrder();
        controlled.emplace(bodyKey(o),Controller{info->handle,active});
        auto& s=*actor->soldier();
        if(!s.seated()&&!s.parachuteOpen()&&!s.dead()&&o.parent==nullptr&&(info->types&0x400000u)){
            auto b=footBody(o,s,info->handle);
            b.team=bot->side;
            b.wounded=last.equipment==info->handle&&last.side==bot->side&&
                last.situation.fresh(now)&&last.situation.health<.7f;
            b.cooperative=action&&action->urgencyGenerator=="BBMoveTo"&&!bot->plan.locked&&!bot->orders().hasDirectedOrder();
            bodies.push_back(b);
        }
    }
    auto* local=placed?placed->localWorld():nullptr;
    if(local){
        auto& player=local->localPlayerOwner();auto* s=player.soldier();
        if(player.player.alive&&s&&!s->dead()&&!s->seated()&&!s->parachuteOpen()&&player.controlledObject()==&s->state().object){
            auto body=footBody(*player.controlledObject(),*s,0);
            body.team=player.player.team;
            bodies.push_back(body);
        }
    }
    if(placed)placed->visitCollisionGraphs([&](VehicleCollisionGraph& graph,const VehicleRootPhysics& physics){
        if(graph.nodes.empty())return;
        auto& o=graph.nodes.front()->object;
        if(o.parent||(o.flags&0x201u)!=0x200u)return;
        // A dropped kit shares the placement grid but its bounds are
        // for pickup queries. Deployed equipment has its own physical root.
        if(o.templateClass==kitTemplateClass&&(o.flags&0x400u))return;
        if(local){const auto model=local->modelForObject(o);if(model&&local->modelRemoved(*model))return;}
        // The graph list includes occupied, parked and collision-enabled
        // wreck bodies. No AI template is required for the physical overlay.
        // Avoid projecting aircraft high overhead or walkable ship decks as
        // impassable ground; continuous vertical intervals handle height.
        auto bounds=graph.physicsBounds(0);
        auto* v=soldiers?soldiers->vehicle(o):nullptr;
        if(v&&v->position(o).definition.plugins[1]&&v->physical().initialized())bounds=v->physical().objectLocalBounds();
        if(!bounds)return;
        uint32_t generation=UINT32_MAX;
        const auto control=controlled.find(bodyKey(o));
        if(control!=controlled.end())generation=control->second.handle;
        else if(soldiers){
            if(const auto* info=soldiers->soldiers.information().information(o))generation=info->handle;
        }
        if(auto b=hullBody(o,*bounds,physics.linear.velocity,generation)){
            const auto* dynamics=placed->dynamics(graph);
            const auto& root=dynamics?dynamics->contactRoot()->graph:graph;
            if(!root.nodes.empty()){
                auto& vehicle=root.nodes.front()->object;
                b->collisionGroups=root.model.nodes.front().collisionGroups;
                b->assembly=bodyKey(vehicle);
                // Read the actual occupant first. Empty neutral vehicles,
                // wrecks and static objects remain physical obstacles.
                if(&root==&graph&&root.model.nodes.front().type=="playercontrolobject"){
                    const auto* driver=placed->occupyingPlayer(o);
                    const auto* armor=placed->directArmor(o);
                    b->occupied=driver&&driver->player.alive;
                    b->team=b->occupied?driver->player.team:placed->rootTeam(graph);
                    b->mobileVehicle=!o.destroyed&&(!armor||!armor->destroyed)&&root.nodes.front()->mobile;
                }
            }
            // The engine knows sleeping bodies are stable even if a neutral
            // or non-AI object has not allocated an Information handle.
            if(b->mobileVehicle)
                b->detailedContact=objectFaceCollisionLod(o.cachedBoundingRadius.value_or(bounds->originRadius()),false)!=0;
            b->settled=physics.sleeping()&&simd_length_squared(b->velocity)<.0625f;
            if(v){const auto types=v->position(o).definition.informationTypes;b->naval=bool(types&0x40u);b->air=bool(types&0x10u);}
            b->cooperative=b->mobileVehicle&&!b->naval&&!b->air&&control!=controlled.end()&&control->second.enRoute;
            b->walkableDeck=b->naval&&(b->halfWidth>5.f||b->halfLength>12.f);
            bodies.push_back(*b);
        }
    });
    // Medium-distance controllers can move without updating the physical
    // velocity. Derive actual displacement from adjacent snapshots, but
    // reject teleports/new generations and never cache vanished objects.
    if(navSnapshot)for(auto& b:bodies){
        if(const auto* prev=navSnapshot->find(b.key);prev&&prev->generation==b.generation&&b.generation!=UINT32_MAX){
            const auto measured=(b.centre-prev->centre)*10.f;
            if(simd_length_squared(measured)<80.f*80.f&&simd_length_squared(b.velocity)<.25f&&simd_length_squared(measured)>.25f){b.velocity=measured;b.settled=false;}
        }
    }
    navSnapshot=std::make_shared<const bfnav::Snapshot>(navObstacles.update(std::move(bodies),float(now)/30.f));
    for(size_t i=0;i<tasks.size();++i){
        auto* bot=orders.bot(int(i));if(!bot||!bot->movement)continue;
        auto* actor=bot->player().getPlayer();
        auto* object=actor&&actor->player.alive?actor->controlledObject():nullptr;
        if(object&&navSnapshot->find(bodyKey(*object)))bot->movement->bindNavigation(navSnapshot,bodyKey(*object),object->worldPosition(),navSurface);
        else bot->movement->bindNavigation({},0,{});
    }
}
}
