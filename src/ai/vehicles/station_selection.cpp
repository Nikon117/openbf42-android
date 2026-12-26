// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "ai_waypoint_orders.hpp"
#include "ai_server_soldiers.hpp"
#include <algorithm>
#include <cmath>

namespace bf {
using namespace tactics;
float AiTeamTactics::searchRadius(const AiBotMainOwner& bot)const{
    if(requestedDriver(bot)!=UINT32_MAX)return 95.f;
    const auto* t=impl_->task(bot);
    return t&&!t->driver&&!t->contact?t->ride().searchRadius():50.f;
}
bool AiTeamTactics::mayApproach(const AiBotMainOwner& bot,uint32_t target)const{
    const auto* t=impl_->task(bot);
    const auto* player=bot.player().getPlayer();
    if(player&&player->soldier()&&player->soldier()->seated()){
        // A pickup ticket belongs to a soldier walking to a different
        // vehicle. It cannot veto a direct seat switch or an emergency exit.
        if(!t||!t->driver||!impl_->changingHulls(bot,*t,target))return true;
        if(t->traffic.waitingFor!=UINT32_MAX&&impl_->now-t->moved>60)return false;
        // Do not abandon a healthy advancing hull to chase a moving
        // pickup or a spare gun across the depot. changingHulls already
        // excludes same-vehicle transfers, player requests and emergencies.
        const auto* way=bot.waypoints.get();
        if(!t->holding&&!t->contact&&way&&way->id()==1&&!way->completed()&&!way->error()){
            // An initial idle/scout interval is not a failed drive.
            // Let the first route run before detouring to another seat.
            const bool starting=!t->driveAttempts&&bot.paths[0].phase!=AiBotPathPhase::Failed&&
                impl_->now-t->born<600;
            if(starting||impl_->now-t->driveProgress<240||impl_->now-t->moved<90)return false;
        }
    }
    target=impl_->stationHandle(target);
    if(t&&((t->blocked==target&&t->blockedUntil>impl_->now)||
           (t->prior==target&&t->priorUntil>impl_->now)))return false;
    if(!impl_->enabled)return true;
    const auto pickup=impl_->pickups.find(target);
    if(pickup!=impl_->pickups.end()&&pickup->second.until>impl_->now&&pickup->second.slot!=bot.id())return false;
    const auto claimed=impl_->claims.find(impl_->key(bot.side,target));
    return claimed==impl_->claims.end()||claimed->second==bot.id();
}
void AiTeamTactics::reserve(const AiBotMainOwner& bot,uint32_t target){
    if(impl_->enabled&&target!=UINT32_MAX&&bot.id()<impl_->tasks.size()&&
       impl_->claims.emplace(impl_->key(bot.side,target),bot.id()).second)++impl_->stats.reservations;
}
float AiTeamTactics::stationValue(const AiBotMainOwner& bot,Station seat,float score)const{
    seat.handle=impl_->stationHandle(seat.handle);
    if(!mayApproach(bot,seat.handle))return 0;
    if(bot.id()<impl_->shoreOrders.size()){
        const auto& order=impl_->shoreOrders[bot.id()];
        if(order.until>impl_->now&&order.hull==seat.primary)return 0;
    }
    const auto arrived=impl_->crossings.find(impl_->key(bot.side,seat.primary));
    if(arrived!=impl_->crossings.end()&&arrived->second.committed&&impl_->now-arrived->second.committed<240)return 0;
    const auto* t=impl_->task(bot);
    // A reserved pilot or crew member has one candidate. Preserve the
    // mod's seat score and let BBChange apply commitment exactly once.
    if(bookedSeat(requestedDriver(bot),seat.handle))return score;
    if(!t||t->driver||!(score>0)||t->contact)return score;
    const float dx=seat.x-t->position.x,dz=seat.z-t->position.z;
    const float d=std::hypot(dx,dz);
    if(t->holding||(t->nextVehicle>impl_->now&&d>12.f))return 0;
    if(t->approaching==seat.handle)score*=1.25f;
    else if(t->approaching!=UINT32_MAX&&impl_->now-t->approachSince<90)score*=.72f;
    const bool landing=seat.hullType>=0&&originalAiLandingZoneUser(impl_->landingUsers,seat.hullType);
    if(landing&&t->awaitingTransport)return score*(seat.driver?1.9f:2.1f);
    float after=0;
    if(t->push&&t->focus>=0){
        const auto& p=impl_->game.catalog().points[impl_->sectors[t->focus].point].position;
        after=std::hypot(seat.x-p.x,seat.z-p.z);
    }
    return score*t->ride().stationWeight(seat.driver,d,after);
}
}
