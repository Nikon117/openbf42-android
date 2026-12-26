// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/world/bfnav_world.hpp"
#include <algorithm>
#include <cmath>

namespace bf::bfnav {
// Both the frame command and the tactical planner must evaluate the same
// initial motion. A long steering probe at cruise speed is insufficient
// to certify a stationary vehicle's first step.
struct DriveForecast {
    float speed,yaw,horizon,margin,brakeAt;
};
inline DriveForecast forecast(float throttle,float steer,float along,float radius){
    const float intended=std::fabs(throttle)>.05f?
        std::copysign(std::max(1.5f,std::fabs(along)),throttle):along;
    const float speed=std::fabs(along)>.8f?along:intended;
    const float horizon=std::clamp(.55f+std::fabs(speed)/5.f,.8f,2.6f);
    const float yaw=std::clamp(steer,-1.f,1.f)*
        std::clamp(std::fabs(speed)/std::max(1.f,radius),0.f,2.f)*(speed>=0?1.f:-1.f);
    const float magnitude=std::fabs(along);
    return {speed,yaw,horizon,std::clamp(.045f+.02f*magnitude,.045f,.22f),
            std::clamp(.20f+magnitude/9.f,.23f,horizon)};
}

// Only retain the identity of a verified low-speed stop. Never store
// pointers into the snapshot, a contact exemption, or a steering command.
struct LowSpeedStop {
    ObjectKey key=0;
    uint32_t generation=UINT32_MAX;
    double first=-1,last=-1;
    bool occupied=false;
    V3 origin{};
    static bool parked(const Body& b){
        return !b.occupied&&b.settled&&!b.foot&&!b.air&&!b.naval&&b.mobileVehicle&&
               (!b.assembly||b.assembly==b.key)&&simd_length_squared(b.velocity)<.25f*.25f;
    }
    void observe(const Body& peer,double now){
        if(!peer.key||peer.foot||peer.air||peer.naval||!peer.mobileVehicle||
           (!peer.occupied&&!parked(peer))||(peer.occupied&&peer.generation==UINT32_MAX)){
            *this={};return;
        }
        if(key!=peer.key||generation!=peer.generation||occupied!=peer.occupied||
           now<last||now-last>.24||(!occupied&&simd_length_squared(peer.centre-origin)>.09f)){
            first=now;origin=peer.centre;
        }
        key=peer.key;generation=peer.generation;last=now;occupied=peer.occupied;
    }
    const Body* obstacle(const Snapshot& world,double now,int side)const{
        if(!key||last-first<.35||now<last||now-last>.36)return nullptr;
        const auto* peer=world.find(key);
        if(!peer||peer->generation!=generation||peer->occupied!=occupied||
           !peer->mobileVehicle||peer->foot||peer->air||peer->naval||
           simd_length_squared(peer->velocity)>1.7f*1.7f)return nullptr;
        if(occupied)return peer->team==side?peer:nullptr;
        // An empty hull may have no AI handle. Its position, occupancy
        // and shape are re-read on every packet. Never grant contact.
        return parked(*peer)&&(!peer->team||peer->team==side)&&
               simd_length_squared(peer->centre-origin)<=.09f?peer:nullptr;
    }
};
}
