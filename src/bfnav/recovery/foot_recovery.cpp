// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "soldier_kit_world.hpp"
#include "ai_bot_construction.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include "ai_server_bot_movement.hpp"

namespace bf {
using namespace tactics;
// A soldier can be pushed off the navigation mask by a hull or by
// another soldier at a doorway. Only the approach up to the first legal
// cell may be outside the mask. The whole move must have physical support.
bool AiTeamTactics::Impl::returnToGround(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info,
                                          V3 goal,int type){
    if(!navSurface||!navSnapshot||!sight||!probeBudget)return false;
    const auto* body=navSnapshot->find(reinterpret_cast<bfnav::ObjectKey>(info.object));
    if(!body||!body->foot||body->generation!=info.handle)return false;
    const V3 feet{t.position.x,body->centre.y-body->halfHeight,t.position.z};
    const auto map=navigation.localVehicle(type);
    const auto& fine=map.map->level(map.minimumLevel);
    auto validStep=[&](V3 point)->std::optional<V3>{
        const float length=distanceXZ(point,feet);
        if(probeBudget<3||length<.65f||length>9.f||!available(point,type))return {};
        auto end=navSurface->trace(feet,point);
        if(!end)return {};
        const V3 delta=*end-feet;
        const V3 side{.21f*delta.z/length,0,-.21f*delta.x/length};
        for(float d=.20f;d<length;d+=.20f){
            const auto p=feet+delta*(d/length);
            if(!available(p,type))continue;
            if(!roadGridTrace(fine,{p.x,p.z},{point.x,point.z}))return {};
            break;
        }
        if(navSnapshot->sweep(*body,delta*(std::min(1.2f,length)/length),.32f,.04f,0,true))return {};
        for(float offset:{0.f,-1.f,1.f}){
            const auto shift=side*offset+V3{0,offset==0?1.2f:.58f,0};
            if(!clearRay(*info.object,feet+shift,*end+shift))return {};
        }
        return end;
    };
    if(t.haveBank&&now-t.bankSince<39&&validStep(t.bank)){
        bot.movement->suggestFootstep({t.bank.x,t.bank.z});return true;
    }
    const auto prior=t.bank;
    const bool failed=t.haveBank&&now-t.bankSince>=39&&distanceXZ(t.bank,feet)>1.2f;
    t.haveBank=false;
    if(now<t.bankRetry||probeBudget<3)return false;
    t.bankRetry=now+12;
    const auto bearing=std::atan2(goal.z-feet.z,goal.x-feet.x);
    const float step=float(1u<<map.minimumLevel);
    struct Entry{float score;V3 pos;};
    std::array<Entry,24> options;
    unsigned n=0;
    for(int k=0;k<24;++k){
        const float angle=(k%2?-1.f:1.f)*float((k+1)/2)*.26179939f;
        const auto dir=V3{std::cos(bearing+angle),0,std::sin(bearing+angle)};
        for(float d=1.35f;d<=9.f;d+=.75f){
            const auto p=feet+dir*d;
            const auto q=V3{(std::floor(p.x/step)+.5f)*step,p.y,(std::floor(p.z/step)+.5f)*step};
            if(!available(q,type))continue;
            if(failed&&distanceXZ(q,prior)<1.4f)continue;
            if(std::none_of(options.begin(),options.begin()+n,[&](const auto& entry){
                return q.x==entry.pos.x&&q.z==entry.pos.z;
            }))options[n++]={distanceXZ(feet,q)+.9f*std::fabs(angle),q};
            break;
        }
    }
    std::sort(options.begin(),options.begin()+n,[](const auto& a,const auto& b){return a.score<b.score;});
    for(unsigned i=0;i<n&&probeBudget>=3&&navRepairBudget>=3;++i){
        navRepairBudget-=3;
        if(auto end=validStep(options[i].pos)){
            t.bank=*end;t.haveBank=true;t.bankSince=now;
            bot.movement->suggestFootstep({end->x,end->z});
            return true;
        }
    }
    return false;
}
void AiTeamTactics::Impl::recover(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info){
    if(t.driver||!bot.movement||bot.plan.locked||
       bot.orders().hasDirectedOrder()||t.approaching!=UINT32_MAX)return;
    const auto* actor=bot.player().getPlayer();
    auto* soldier=actor?actor->soldier():nullptr;
    if(!soldier||soldier->seated()||soldier->parachuteOpen())return;
    const bool swimming=t.swimming;
    const auto* running=behavior(bot);
    if(running){
        const auto& task=running->urgencyGenerator;
        if(task!="BBMoveTo"&&task!="BBIdle"&&task!="BBScout"&&
           !((swimming||t.disembarking)&&(task=="BBFireInfantery"||task=="BBTakeCoverInfantry")))return;
    }
    if(t.leavingHull&&!swimming&&!t.disembarking&&recoverExit(t,bot,info))return;
    auto* wp=bot.waypoints.get();
    V3 target;
    if(t.disembarking&&t.haveBank){
        const int footMap=orders.ground.mobileSearchType(info);
        if(footMap>=0&&navigation.hasVehicle(size_t(footMap))&&navigation.isVehicleUsed(footMap)){
            const V3 point={t.bank.x,t.position.y,t.bank.z};
            if(!stepAround(t,bot,info,point,footMap,true))
                bot.movement->suggestFootstep({point.x,point.z},true);
            return;
        }
    }
    if(!wp||wp->id()!=1||!wp->goalPoint(target))return;
    if(t.holding||now-t.born<24)return;
    const auto pos=t.position;
    if(!(pos.x>=0&&pos.z>=0&&pos.x<terrain.worldSize&&pos.z<terrain.worldSize))return;
    const auto water=terrain.waterLevelAt(pos);
    const bool aboveWater=water!=-1&&pos.y>=water&&pos.y-water<(t.haveBank?8.f:6.4f)&&
         terrain.facetedCollisionSurfaceAt(pos.x,pos.z).height<water-.3f;
    // Beach assaults can start on a stationary hull over water. The
    // water below a deck has no infantry cells. Wait for the authored
    // landing assignment and an actual shore within swimming distance.
    const bool embark=aboveWater&&(t.push||t.haveBank)&&!t.awaitingTransport&&now-t.born>=60;
    // Seeing an enemy is not the same as firing. The live behaviour and
    // action-packet checks already protect cover, aid, fire and seat changes.
    // A marching soldier still needs a way past the blocking object.
    if(t.detour.active&&now-t.detour.lastProbe>120)t.detour.finish(now);
    // A failed or blocked route can leave the movement axes at zero.
    // A distant soldier uses direct transforms and has no throttle at all.
    // Let either try a short collision-checked walk after sustained failure.
    const bool stalled=!swimming&&!embark&&!wp->completed()&&
        (t.detour.active||now-t.moved>=150)&&distanceXZ(pos,target)>std::max(8.f,wp->radius());
    if(!swimming&&!embark&&bot.lod!=0&&!stalled)return;
    if(!swimming&&!embark&&!t.detour.active&&now-t.moved<45)return;
    const int type=orders.ground.mobileSearchType(info);
    if(type<0||!navigation.hasVehicle(size_t(type))||!navigation.isVehicleUsed(type))return;
    const bool valid=available(pos,type);
    if(valid&&!swimming&&!stalled&&(!running||running->urgencyGenerator!="BBMoveTo"||wp->completed()||
        distanceXZ(pos,target)<std::max(6.f,wp->radius())))return;
    // Swimmers can spawn or disembark outside all infantry cells. Walk
    // the bank using the real player input and stop assisting as soon as
    // the soldier is back on land. No soldier or vehicle is repositioned.
    if(!valid||swimming){
        const bool crossing=swimming||embark;
        if(!crossing){
            if(now-t.moved>=60&&returnToGround(t,bot,info,target,type))++stats.banks;
            return;
        }
        if(!t.haveBank&&t.bankRetry>now)return;
        if(!t.haveBank||now-t.bankSince>120||distanceXZ(t.bank,pos)<1.f){
            t.haveBank=false;
            const float bearing=std::atan2(target.z-pos.z,target.x-pos.x);
            t.bankRetry=now+45;
            const float reach=std::min(225.f,std::max(140.f,distanceXZ(pos,target)+12.f));
            float best=std::numeric_limits<float>::infinity();
            for(int n=0;n<24;++n){
                const int k=(n+1)/2;
                const float delta=(n&1?-1.f:1.f)*(k<6?k*.12f:.72f+.40f*(k-6));
                const float angle=bearing+delta;
                const V3 dir={std::cos(angle),0,std::sin(angle)};
                for(float d=2;d<=reach&&d<best;d+=4.f){
                    auto p=pos+dir*d;
                    if(!available(p,type))continue;
                    const auto ground=terrain.facetedCollisionSurfaceAt(p.x,p.z);
                    if(ground.height<terrain.waterLevelAt(p)-.1f||ground.normal.y<.60f)continue;
                    const float score=d+std::fabs(delta)*30.f;
                    if(score<best){
                        t.bank=p;t.haveBank=true;t.bankSince=now;best=score;
                    }
                    break;
                }
            }
        }
        if(t.haveBank){
            if(swimming)t.exitUntil=0;
            if(embark&&!swimming&&t.exitUntil<=now)findWaterExit(t,bot,info,water);
            const auto immediate=t.exitUntil>now?t.exitPoint:t.bank;
            if(!stepAround(t,bot,info,immediate,type,true))
                bot.movement->suggestFootstep({immediate.x,immediate.z},crossing);
            ++stats.banks;
        }
        return;
    }
    t.haveBank=false;t.exitUntil=0;
    stepAround(t,bot,info,target,type,false);
}
}
