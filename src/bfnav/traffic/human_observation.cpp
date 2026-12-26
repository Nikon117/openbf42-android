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

void AiTeamTactics::Impl::recordHuman(){
    humanObstacle=nullptr;
    auto* local=placed?placed->localWorld():nullptr;
    if(!local||!soldiers)return;
    auto& player=local->localPlayerOwner();
    auto* actor=player.soldier();
    auto* object=player.controlledObject();
    if(!player.player.alive||!actor||actor->dead()||!object)return;
    RoadHull human;
    // Generation handles have a non-zero low word. Zero is the local player.
    human.key=0;human.team=player.player.team;human.human=true;human.canContact=true;
    human.foot=!actor->seated();
    if(human.foot){
        if(object!=&actor->state().object||actor->parachuteOpen())return;
        human.halfWidth=human.front=human.rear=.42f;
        human.velocity=actor->state().physics.velocity;
    }else{
        auto model=local->modelForObject(*object);
        if(!model)return;
        auto& body=local->dynamics(*model);
        object=&body.graph.nodes.front()->object;
        auto* v=soldiers->vehicle(*object);
        if(!v||!v->position(*object).definition.plugins[2]||object->parent||
           (v->position(*object).definition.informationTypes&(0x10u|0x40u)))return;
        auto* driver=placed->occupyingPlayer(*object);
        if(driver&&driver->bot)return; // Already represented by the AI driver.
        const auto bounds=v->physical().objectLocalBounds();
        human.halfWidth=std::max(std::fabs(bounds.minimum.x),std::fabs(bounds.maximum.x));
        human.front=std::max(.5f,float(bounds.maximum.z));human.rear=std::max(.5f,-float(bounds.minimum.z));
        human.velocity=body.body.linear.velocity;
    }
    const auto direction=object->worldTransform().columns[2].xyz;
    const float len=std::hypot(direction.x,direction.z);
    human.forward=len>.1f?V3{direction.x/len,0,direction.z/len}:V3{0,0,1};
    human.position=object->worldPosition();
    if(navSnapshot)if(const auto* body=navSnapshot->find(reinterpret_cast<bfnav::ObjectKey>(object)))
        {human.assembly=body->assembly;human.snapshotKey=body->key;}
    humanObstacle=object;
    traffic.push_back(human);
}
}
