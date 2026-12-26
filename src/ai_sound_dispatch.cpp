// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_sound_dispatch.hpp"
#include "binary.hpp"
#include <cmath>
#include <iterator>
#include <vector>
#include <limits>
#pragma STDC FP_CONTRACT OFF
namespace bf {
AiSoundDispatchResult originalAiDispatchSounds(AiSoundDispatchState& state,double budget,const AiSoundDispatchServices& services){
    demand(services.cpuTime&&services.players,"Sound dispatch requires original CPU timer and PlayerManager list");
    const double deadline=budget+services.cpuTime();const auto& players=services.players();
    demand(players.size()<=std::numeric_limits<uint32_t>::max(),"Original player count exceeds uint32");
    const uint32_t count=uint32_t(players.size());if(state.nextPlayer>=count)state.nextPlayer=0;
    auto next=players.begin();std::advance(next,state.nextPlayer);AiSoundDispatchResult result;
    struct Recipient {
        const AiSoundListener* listener;
        int side;
        std::optional<AiSoundPositionStorage> position;
    };
    std::vector<Recipient> listeners;
    for(uint32_t processed=0;processed<count;++processed){
        if(next==players.end()){next=players.begin();state.nextPlayer=0;}
        const auto* player=*next++;++state.nextPlayer;++result.players;if(!player)continue;
        demand(bool(player->vehicle),"Sound dispatch requires actual BFPlayer vehicle getter");
        auto* vehicle=player->vehicle();if(!vehicle)continue;
        auto& root=vehicle->root();
        demand(bool(services.queryAiObject),"Sound dispatch requires actual root AI component query");
        const auto* source=services.queryAiObject(root);if(!source)continue;
        demand(bool(source->side),"Sound dispatch requires source AIObject side");
        if(source->side()==0)continue;
        demand(source->armament&&source->mobile,"Sound dispatch requires actual Armament/Mobile component queries");
        const auto* armament=source->armament();const auto* mobile=source->mobile();if(!armament&&!mobile)continue;
        const int side=source->side();float weaponRadius=0;
        if(armament){
            demand(bool(armament->lastFiredWeapon),"Sound dispatch requires original last-fired IWeapon query");
            const auto weapon=armament->lastFiredWeapon();
            if(weapon){
                demand(weapon->timeOfFiring&&services.aiTime,"Sound dispatch requires weapon firing and AI timers");
                const float fired=weapon->timeOfFiring();const float age=float(services.aiTime()-double(fired));
                // Original bge skips recent weapon contribution; unordered
                // comparison follows the contribution branch.
                if(!(age>=3.f)){
                    demand(bool(weapon->soundSphereRadius),"Sound dispatch requires authored IWeapon sound sphere");
                    weaponRadius=weapon->soundSphereRadius();
                }
            }
        }
        float radius=0;
        if(mobile){demand(bool(mobile->soundSphereRadius),"Sound dispatch requires original AIObjectMobile radius");radius=mobile->soundSphereRadius();}
        // 717444 bge retains Mobile. This explicit form also preserves NaN.
        if(!(radius>=weaponRadius))radius=weaponRadius;
        const float squaredRadius=radius*radius;if(squaredRadius==0.f)continue;
        demand(bool(source->positionStorage),"Sound dispatch requires actual source position storage");
        const auto sourcePosition=source->positionStorage();demand(bool(sourcePosition),"Missing source position storage");
        demand(bool(services.activeBots),"Sound dispatch requires original active-bot list");
        ++result.emitters;
        auto recipient=[&](unsigned slot){
            demand(bool(services.listener),"Sound dispatch requires manager stable-slot lookup");
            const auto* listener=services.listener(slot);demand(listener&&listener->side,"Missing original active bot/side");
            return Recipient{listener,listener->side(),{}};
        };
        auto deliver=[&](Recipient& target){
            const int listenerSide=target.side;
            if(listenerSide==side)return;
            const auto* listener=target.listener;
            if(!target.position){
                demand(listener->currentEquipment&&services.equipmentPosition,"Sound dispatch requires current-equipment generation/position");
                target.position=services.equipmentPosition(listener->currentEquipment());
                demand(target.position&&bool(*target.position),"Original sound recipient equipment is unavailable");
            }
            const auto own=(*target.position)();const auto emitter=sourcePosition();
            const float y=own.y-emitter.y,x=own.x-emitter.x,z=own.z-emitter.z;
            const float distanceSquared=std::fma(z,z,std::fma(x,x,y*y));
            // Original bgt rejects only ordered greater distances.
            if(distanceSquared>squaredRadius)return;
            demand(bool(source->informationForSide),"Sound dispatch requires actual side-specific Information production");
            const uint32_t information=source->informationForSide(listenerSide);
            demand(listener->hearing&&listener->hearingServices,"Sound dispatch requires concrete original hearing receiver");
            ++result.events;if(listener->hearing->soundEmitter(information,*listener->hearingServices))++result.inserted;
        };
        if(!services.stableListeners){
            for(const auto slot:services.activeBots()){auto target=recipient(slot);deliver(target);}
        }else if(listeners.empty()){
            const auto& active=services.activeBots();
            listeners.reserve(active.size());
            for(const auto slot:active){listeners.push_back(recipient(slot));deliver(listeners.back());}
        }else{
            for(auto& target:listeners)deliver(target);
        }
        if(deadline<services.cpuTime())break;
    }
    return result;
}
}
