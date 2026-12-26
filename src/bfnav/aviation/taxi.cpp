// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "terrain.hpp"
#include <algorithm>
#include "ai_server_bot_movement.hpp"

namespace bf {
using namespace tactics;
void AiTeamTactics::Impl::taxi(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info){
    // A ground contact on the controlled hull or a landing gear is
    // mandatory, both when issuing and when applying the steering packet.
    // The flight controller retains pitch, roll and every airborne input.
    if(!sight||probeBudget<9||now<t.driveNext||now-t.born<24||bot.plan.locked||
       bot.orders().hasDirectedOrder())return;
    const auto* moving=behavior(bot);
    if(!moving||moving->urgencyGenerator!="BBMoveTo")return;
    auto shape=bot.movement->driving(info,true);
    if(!shape||shape->width>24||shape->front>30||bot.input.get(shape->throttle)<.5f)return;
    const auto& matrix=info.transformation();
    if(matrix.columns[1].y<.72f)return;
    const V3 forward={matrix.columns[2].x,0,matrix.columns[2].z};
    const V3 side={forward.z,0,-forward.x};
    const int carTeam=bot.side;
    auto open=[&](float turn,float span){
        const auto displacement=forward*span+side*(span*turn);
        for(float edge:{0.f,-.77f,.77f}){
            const auto start=t.position+side*(shape->width*edge)+V3{0,.2f,0};
            const auto end=start+displacement;
            if(!(end.x>0&&end.z>0&&end.x<terrain.worldSize&&end.z<terrain.worldSize)||
               !driveRay(*info.object,start,end,carTeam))return false;
        }
        return true;
    };
    const float range=shape->front+std::clamp(shape->speed*1.5f,6.f,13.f);
    if(open(0,range)&&now-t.moved<135)return;
    const bool stuck=now-t.moved>99&&shape->speed<1.6f;
    if(!t.drivePhase||now-t.driveSince>50){
        const int sign=t.driveAttempts?-t.driveTurn:(bot.id()%2?-1:1);
        if(open(.65f*sign,range))t.driveTurn=sign;
        else if(open(-.65f*sign,range))t.driveTurn=-sign;
        else{
            // Give a crossing vehicle time to clear before trying again.
            bot.movement->suggestDrive(*shape,0,0,true);++stats.yielding;
            t.drivePhase=0;return;
        }
        ++t.driveAttempts;t.driveOrigin=t.position;t.driveSince=now;t.drivePhase=1;
    }
    const bool safe=open(.5f*t.driveTurn,shape->front+3.f);
    bot.movement->suggestDrive(*shape,safe?(stuck?.89f:.65f):0.f,float(t.driveTurn)*.86f,true);
    ++stats.taxi;
}
}
