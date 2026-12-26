// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/routing/local_repair.hpp"
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "soldier_kit_world.hpp"
#include "ai_bot_construction.hpp"
#include "ai_main_construction.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>
#include "ai_server_bot_movement.hpp"
#include "ai/perception/ai_infantry_encounter_sight.hpp"
#include "animation_state.hpp"

namespace bf {
using namespace tactics;
bool AiTeamTactics::Impl::clearRay(ObjectNode& owner,V3 a,V3 b){
    if(!sight)return true;
    if(!probeBudget)return false;
    --probeBudget;++stats.probes;
    const bool blocked=sight->movementBlocked(a,b,owner.root(),synchronized);
    synchronized=true;
    return !blocked;
}

bool AiTeamTactics::Impl::driveRay(ObjectNode& owner,V3 a,V3 b,int team,ObjectNode* contact){
    if(!sight||!probeBudget)return false;
    --probeBudget;++stats.probes;
    const auto* self=navSnapshot?navSnapshot->find(reinterpret_cast<bfnav::ObjectKey>(&owner)):nullptr;
    auto pass=[&](ObjectNode& root){
        if(root.templateClass==kitTemplateClass&&(root.flags&0x400u))return true;
        if(team&&root.templateClass==0x9493)return true;
        const auto* peer=navSnapshot?navSnapshot->find(reinterpret_cast<bfnav::ObjectKey>(&root)):nullptr;
        if(!peer)return false;
        if(self&&self->sameVehicle(*peer))return true;
        return team&&bfnav::drivePast(team,peer->team,peer->foot,peer->mobileVehicle);
    };
    const bool blocked=sight->movementBlocked(a,b,owner.root(),synchronized,contact,pass);
    synchronized=true;
    return !blocked;
}
bool AiTeamTactics::Impl::stepAround(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info,V3 target,int type,bool water){
    const V3 pos=t.position;
    auto& turn=t.detour;
    const AiMapPoint p{pos.x,pos.z},goal{target.x,target.z};
    auto drive=[&](){
        // Test a shin-height obstacle against the free space at chest
        // height. Send a single ordinary jump pulse only while grounded.
        bool hop=false;
        const auto* soldier=bot.player().getPlayer()->soldier();
        const auto* lower=soldier?soldier->lowerAnimation():nullptr;
        if(now-t.moved>51&&now-t.lastHop>75&&probeBudget>=3&&lower&&!(lower->flags()&0x78u)&&
           soldier->state().support.hasContact()){
            const float d=std::max(.5f,tactics::Detour::distance(p,turn.step));
            const V3 forward={(turn.step[0]-p[0])/d,0,(turn.step[1]-p[1])/d};
            const V3 low=pos+V3{0,.28f,0},chest=pos+V3{0,1.1f,0};
            if(clearRay(*info.object,chest,chest+forward*2.4f)&&
               clearRay(*info.object,chest,chest+V3{0,1.25f,0})&&
               (!clearRay(*info.object,low,low+forward*1.7f)||turn.attempts>=2)){
                hop=true;t.lastHop=now;++stats.hops;
            }
        }
        bot.movement->suggestFootstep(turn.step,water,hop);
        if(turn.meshHeading)bot.movement->bindMeshCorrection(bot.waypoints.revision(),target,meshOrders[bot.id()].gate);
        return true;
    };
    if(turn.active){
        if(turn.meshHeading&&(water||!meshRoutes||meshOrders[bot.id()].seen!=now||
           meshOrders[bot.id()].corridor.empty()||!bot.paths[0].matchesGate(meshOrders[bot.id()].gate)||
           meshOrders[bot.id()].revision!=bot.waypoints.revision())){
            turn.finish(now);
        }else if(tactics::Detour::distance(goal,turn.destination)>38.f)turn.finish(now);
        else if(turn.moving(p,now))return drive();
    }
    if(!turn.active&&(now-t.moved<45||now-turn.finishAt<25||
        (!water&&now-t.moved<150&&std::fabs(bot.movement->sentInput().get(3))<.1f)))return false;
    if(now-turn.lastProbe<12||!probeBudget)return false;
    const auto local=navigation.localVehicle(type);
    const auto& map=local.map->level(local.minimumLevel);
    const float surface=terrain.facetedCollisionSurfaceAt(pos.x,pos.z).height;
    const bool raised=pos.y>surface+1.6f;
    auto passable=[&](AiMapPoint q){
        if(q[0]<0||q[1]<0||q[0]>=terrain.worldSize||q[1]>=terrain.worldSize)return false;
        const auto ground=terrain.facetedCollisionSurfaceAt(q[0],q[1]);
        if(!water){
            if(!originalAiMapTrace(map,p,q)||std::fabs(ground.height-surface)>3.2f||
               ground.height<terrain.waterLevelAt(q[0],q[1])-.2f)return false;
            // A broad vehicle envelope may already contain a foot
            // soldier. Test the actual collision mesh for the exit,
            // while still rejecting entry into other known obstacles.
            if(!raised)for(const auto& c:bot.restrictions){
                const float dx=p[0]-c.x,dz=p[1]-c.z,ex=q[0]-c.x,ez=q[1]-c.z;
                if(dx*dx+dz*dz>=c.radius*c.radius&&ex*ex+ez*ez<c.radius*c.radius)return false;
            }
        }
        // A deck, bridge or roof can be metres above the height map.
        // Probe along the support plane. A deep drop must have a solid
        // landing within stepping distance or a declared water exit.
        const V3 end{q[0],water||raised?pos.y:ground.height,q[1]};
        if(!water&&raised&&pos.y-ground.height>3.f&&
           (!sight||!probeBudget||clearRay(*info.object,end+V3{0,.55f,0},end-V3{0,2.7f,0})))return false;
        const V3 d=end-pos;
        const float length=std::max(1.f,std::hypot(d.x,d.z));
        const V3 shoulder={d.z*.22f/length,0,-d.x*.22f/length};
        const V3 high={0,water?.80f:1.05f,0};
        if(!clearRay(*info.object,pos+high,end+high))return false;
        const bool canStepUp=raised&&turn.attempts>=1&&now-t.lastHop>75;
        if(canStepUp&&probeBudget&&clearRay(*info.object,pos+V3{0,1.22f,0},end+V3{0,1.22f,0}))return true;
        for(float sign:{-1.f,1.f}){
            const V3 offset=shoulder*sign+V3{0,water?.64f:.57f,0};
            if(!clearRay(*info.object,pos+offset,end+offset))return false;
        }
        return true;
    };
    // A stable parked body can sever a legacy path without changing its
    // authored raster. Repair a small local corridor before the existing
    // reactive detour, using a shared per-tactics-pass expansion budget.
    if(!water&&!raised&&!turn.active&&navSnapshot&&navRepairBudget>=96){
        const auto key=reinterpret_cast<bfnav::ObjectKey>(info.object);
        if(const auto* body=navSnapshot->find(key)){
            V3 direction={goal[0]-p[0],0,goal[1]-p[1]};
            const float d=std::hypot(direction.x,direction.z);
            if(d>2.f&&navSnapshot->sweep(*body,direction*(std::min(8.f,d)/d),1.f,.12f,0,true)){
                navRepairBudget-=96;
                auto segment=[&](V3 a,V3 b){
                    if(!(a.x>=0&&a.z>=0&&b.x>=0&&b.z>=0&&a.x<terrain.worldSize&&a.z<terrain.worldSize&&b.x<terrain.worldSize&&b.z<terrain.worldSize))return false;
                    const auto g=terrain.facetedCollisionSurfaceAt(b.x,b.z);
                    return g.normal.y>=.55f&&std::fabs(g.height-surface)<2.f&&
                        (terrain.waterLevel==-1||g.height>=terrain.waterLevelAt(b)-.2f)&&
                        vehicleLaneOpen(map,map,{a.x,a.z},{b.x,b.z},.23f);
                };
                if(auto step=bfnav::repairStep(*navSnapshot,*body,target,96,segment)){
                    const AiMapPoint q{step->x,step->z};
                    if(passable(q)){
                        turn.origin=p;turn.previous=p;turn.step=q;turn.destination=goal;
                        turn.started=turn.lastLeg=turn.lastProbe=turn.progressAt=now;
                        turn.closest=Detour::distance(p,q);turn.legs=1;turn.active=turn.heading=true;
                        turn.meshHeading=false;
                        ++stats.detours;++stats.steps;return drive();
                    }
                }
            }
        }
    }
    std::optional<AiMapPoint> preferred;
    if(!water&&probeBudget>=6){
        if(auto step=meshStep(t,bot,type,5.f))preferred=AiMapPoint{step->x,step->z};
    }
    if(turn.choose(p,goal,now,bot.id(),passable,preferred)){
        if(turn.meshHeading)countMeshStep(bot.id(),false);
        ++stats.steps;
        return drive();
    }
    if(turn.finishAt==now&&turn.legs){
        if(tactics::Detour::distance(turn.origin,p)>5.f)++stats.escaped;
        if(bot.activeCache==0&&!bot.plan.locked){
            // An old path starting behind the blocking object would
            // immediately pull the soldier back. Re-enter the ordinary
            // planner at the new physical position, with the same order.
            if(bot.pathResource!=-1)main.pathfinding().resources().release(bot.pathResource);
            bot.paths[0].reset();
            bot.invalidatePending=true;
        }
    }
    return false;
}
}
