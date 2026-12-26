// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include <algorithm>
#include <cmath>

namespace bf::bfnav {
// Evaluate the body relative to the ground as well as to gravity. A steep
// road, suspension bounce or a single airborne sample is not a rollover.
struct GroundStability {
    V3 anchor{};
    unsigned since=0,last=0;
    bool settled=false;
    void observe(unsigned tick,V3 position,V3 up,V3 normal,V3 velocity,bool grounded){
        if(!grounded||!(up.y<.55f&&simd_dot(up,normal)<.60f)||
           !(simd_length_squared(velocity)<1.5f*1.5f)){
            *this={};return;
        }
        if(!last||tick<=last||tick-last>6||simd_length_squared(position-anchor)>.85f*.85f){
            anchor=position;since=tick;
        }
        last=tick;
        settled=tick-since>=96;
    }
};

// The hull pivot can lie inside a conservative blocked cell after a
// rollover. Starting at the real exit, find a very short, physically
// unobstructed walk back to the authored infantry grid. No relocation.
template<class Walkable>
bool walkableExit(V3 origin,Walkable canWalk){
    if(canWalk(origin,origin))return true;
    for(float reach:{.75f,1.5f,2.25f,3.f}){
        for(unsigned k=0;k<12;++k){
            const auto angle=float(k)*.5235987756f;
            const auto end=origin+V3{std::cos(angle)*reach,0,std::sin(angle)*reach};
            if(canWalk(origin,end))return true;
        }
    }
    return false;
}

// Approximate the lateral load from speed and the authored turn radius.
// Only a tall, narrow road body at speed needs this correction. It changes
// steering and accelerator input, never traction, mass or physical pose.
struct CornerInput {float throttle,steer;};
inline CornerInput cornerInput(float throttle,float steer,float along,float radius,
                               float halfWidth,float halfHeight){
    const CornerInput original{throttle,steer};
    if(!(halfWidth>.05f&&halfHeight>.1f&&halfWidth<.72f*halfHeight&&
         along>4.f&&radius>=1.f&&std::fabs(steer)>.12f))return original;
    const float acceleration=9.81f*std::clamp(.86f*halfWidth/halfHeight,.30f,.65f);
    const float room=acceleration*radius;
    if(along*along*std::fabs(steer)<=room)return original;
    const float speed=std::sqrt(room/std::fabs(steer));
    const float brake=std::clamp((along-speed)*.22f,0.f,.85f);
    const float limit=std::clamp(room/(along*along),.16f,1.f);
    return {std::min(throttle,-brake),std::clamp(steer,-limit,limit)};
}
}
