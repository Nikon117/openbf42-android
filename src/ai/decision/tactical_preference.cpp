// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include <algorithm>

namespace bf {
using namespace tactics;
float AiTeamTactics::preference(const AiBotMainOwner& bot,const AiBehaviorDeclaration& row)const{
    const auto* t=impl_->task(bot);
    if(!t||bot.orders().hasDirectedOrder())return 1;
    const auto& type=row.urgencyGenerator;
    if((t->swimming||t->disembarking)&&t->haveBank){
        if(type=="BBMoveTo")return 2.f;
        if(type=="BBFireInfantery"||type=="BBChange"||type=="BBScout"||
           type=="BBTakeCoverInfantry")return .05f;
    }
    // A booked station was already scored by BBChange. Keep the
    // equipment generation and all explicit orders authoritative.
    if(bot.plan.locked||(type=="BBChange"&&!t->driver&&requestedDriver(bot)!=UINT32_MAX))return 1;
    const auto base=[&]()->float{
        if(t->driver&&t->driveProgress&&!t->holding&&!t->contact&&
           impl_->now-t->born>=30){
            if(type=="BBMoveTo")return 1.45f;
            if(type=="BBScout"){
                // Some mounts scan by turning the entire chassis. Finish
                // clearing the passage first unless a threat needs attention.
                if(t->road>=0&&size_t(t->road)<impl_->traffic.size()){
                    const auto& hull=impl_->traffic[size_t(t->road)];
                    if(hull.advancing&&(hull.stalled||!hull.walls.edges.empty()||
                       t->traffic.waitingFor!=UINT32_MAX))return .16f;
                }
                return .68f;
            }
            if(type=="BBIdle")return .68f;
        }
        if(type=="BBChange"&&!t->driver&&!t->contact){
            if(t->holding)return .25f;
            if(t->awaitingTransport)return 1.65f;
            if(t->ride().onApproach())return .65f;
            return t->approaching!=UINT32_MAX?1.35f:1.18f;
        }
        if(!t->driver&&type=="BBMoveTo"&&t->advanceWeight>1.f)
            return std::max(t->push&&!t->contact?1.28f:1.f,t->advanceWeight);
        if(!t->push||t->contact)return 1;
        if(type=="BBMoveTo")return 1.28f;
        if(type=="BBScout")return .70f;
        return 1;
    };
    return base()*preferenceFor(t->situation,t->weights,type,row.id,impl_->now);
}
}
