// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai/perception/tactical_context.hpp"
#include <string_view>

namespace bf::tactics {
// These are multipliers for the existing urgency generators. They cannot
// create a target, replace the mod's plan or revive a zero/inhibited weight.
struct TacticalWeights {
    float move=1,fire=1,cover=1,scout=1,idle=1,assist=1,change=1;
    float forGenerator(std::string_view name)const{
        if(name=="BBMoveTo")return move;
        if(name=="BBFireInfantery"||name=="BBFire"||name=="BBFireLargeBore")return fire;
        if(name=="BBTakeCoverInfantry"||name=="BBTakeCover")return cover;
        if(name=="BBIdle")return idle;
        if(name=="BBScout")return scout;
        if(name=="BBMedicAssist")return assist;
        if(name=="BBChange")return change;
        return 1.f;
    }
};
inline TacticalWeights tacticalWeights(const TacticalContext& v){
    TacticalWeights w;
    const auto unit=[](float f){return std::clamp(f,0.f,1.f);};
    const float loss=unit(1.f-v.health);
    const float support=unit((float(v.nearFriends)+v.advancing*.65f)/5.f);
    const float outnumbered=unit((float(v.seen)-float(v.nearFriends)-1.f)/3.f);
    const bool pressure=v.incoming||v.direct;
    const bool threatened=pressure||v.seen;
    const float exposed=v.sheltered?0.f:v.hasScreen?.55f:1.f;
    const float risk=unit((v.direct?.42f:pressure?.23f:0.f)+.30f*loss+
        (v.flanked?.18f:0.f)+.32f*outnumbered+.14f*exposed-.12f*support);
    const bool canEngage=v.loaded&&v.effectiveness>0;
    const bool opening=v.seen&&v.armed&&v.loaded&&!canEngage;
    if(threatened){
        // Take cover under direct pressure. A clear close shot or an ally
        // already holding the line makes returning fire more attractive.
        if(v.seen&&canEngage)
            w.fire+=v.effectiveness*(.09f+.12f*support+(v.protectedPoint?.12f:0.f)
                                      +(v.range<18.f?.16f:0.f)+(v.sheltered?.08f:0.f));
        if(v.armed&&!v.loaded)w.fire=.78f;
        if(pressure||v.flanked||outnumbered>0)
            w.cover+=risk*(v.hasScreen?.42f:.33f)+(v.direct&&v.sheltered?.07f:0.f);
        else if(v.assault&&!v.protectedPoint&&canEngage)w.cover-=.08f*support;
        if(v.vehicle&&v.critical){
            w.cover=std::max(w.cover,1.32f);
            w.change=1.20f;
        }
        if(!v.protectedPoint){
            // Fall back only along an actual retreat order or through
            // the native cover plan. Never make a second waypoint here.
            if(v.escapeAlignment>.45f&&pressure)
                w.move+=.32f*risk;
            else if(pressure&&v.escapeAlignment<-.30f)
                w.move-=.34f*risk;
            else if(v.assault&&!pressure&&!v.flanked)
                w.move+=opening?.15f:.07f*support;
            if(v.critical&&v.vehicle&&v.escapeAlignment<-.3f)w.move=std::min(w.move,.78f);
        }
        w.idle=.76f;
        if(!v.vehicle&&pressure&&v.health<.55f)w.change=.9f;
    }else{
        // Auditory memory may invite a look, never a firing solution.
        if(v.heard&&!v.congested){
            w.scout=v.protectedPoint?1.19f:1.07f;
            w.idle=.92f;
        }
        if(v.transit&&!v.protectedPoint){
            if(v.assault)w.move+=.08f*support+(v.closeToGoal?.06f:0.f);
            if(v.congested&&v.vehicle){w.scout=.78f;w.idle=.72f;}
            else if(v.assault)w.idle=.9f;
        }
    }
    if(v.wounded&&!v.vehicle)
        w.assist+=unit(.12f*float(v.wounded))*(v.direct?.12f:.65f);
    if(v.slope>.45f&&v.vehicle&&!pressure)w.scout*=.90f;
    return w;
}
inline float preferenceFor(const TacticalContext& v,const TacticalWeights& w,
                           std::string_view generator,int id,unsigned now){
    if(!v.fresh(now))return 1.f;
    float score=w.forGenerator(generator);
    // Brief continuity only for ordinary movement and observation. Leave
    // scarce seats, combat, medical help and urgent changes to the engine.
    if(v.current==id&&now<v.stableUntil&&!v.danger()&&!v.congested&&
       ((generator=="BBMoveTo"&&v.transit)||(generator=="BBScout"&&v.protectedPoint)))
        score*=1.045f;
    return std::clamp(score,.65f,1.50f);
}
}
