// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "soldier_kit_world.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "ai_server_bot_movement.hpp"
#include "terrain.hpp"
#include <cmath>

namespace bf {
using namespace tactics;

// An actor can be pushed aside by the chassis after a perfectly valid
// server exit. Observe the actual feet and walk into the interior of a
// reachable cell before resuming the same strategic route.
bool AiTeamTactics::Impl::recoverExit(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info){
    const auto pos=t.position;
    const int type=orders.ground.mobileSearchType(info);
    if(now-t.born>300||!sight||type<0||!navigation.hasVehicle(size_t(type))||
       !navigation.isVehicleUsed(type)){
        t.leavingHull=false;
        return false;
    }
    if(available(pos,type)&&(!t.haveBank||distanceXZ(t.bank,pos)<1.f)){
        t.leavingHull=t.haveBank=false;
        if(bot.activeCache==0&&bot.pathResource==-1){
            bot.paths[0].reset();bot.invalidatePending=true;
        }
        return false;
    }
    if(!t.haveBank||now-t.bankSince>48){
        t.haveBank=false;
        if(now<t.bankRetry||probeBudget<3)return false;
        t.bankRetry=now+12;
        const auto offset=unsigned(bot.id()+t.exitAttempt++*5u);
        for(float d:{3.f,4.5f,2.25f}){
            for(unsigned i=0;i<16;++i){
                const float angle=.3926990817f*float((offset+i)%16);
                const V3 dir={std::cos(angle),0,std::sin(angle)};
                const V3 side={dir.z*.25f,0,-dir.x*.25f};
                auto end=pos+dir*d;
                if(!available(end,type)||!available(end-dir*1.1f,type)||
                   !available(end+side,type)||!available(end-side,type))continue;
                const auto g=terrain.facetedCollisionSurfaceAt(end.x,end.z);
                if(g.normal.y<.60f||std::fabs(g.height-pos.y)>1.8f||
                   (terrain.waterLevel!=-1&&g.height<terrain.waterLevelAt(end)-.1f))continue;
                end.y=g.height;
                const V3 h={0,1.05f,0};
                if(probeBudget<3)return false;
                if(!clearRay(*info.object,pos+h,end+h)||
                   !clearRay(*info.object,pos+h+side,end+h+side)||
                   !clearRay(*info.object,pos+h-side,end+h-side))continue;
                t.bank=end;t.haveBank=true;t.bankSince=now;
                break;
            }
            if(t.haveBank)break;
        }
    }
    if(!t.haveBank)return false;
    const auto* actor=bot.player().getPlayer();
    const bool hop=actor&&actor->soldier()&&actor->soldier()->state().support.hasContact()&&
        now-t.moved>18&&now-t.lastHop>60&&probeBudget&&
        clearRay(*info.object,pos+V3{0,1.15f,0},pos+V3{0,2.25f,0});
    if(hop)t.lastHop=now;
    bot.movement->suggestFootstep({t.bank.x,t.bank.z},false,hop);
    return true;
}
}
