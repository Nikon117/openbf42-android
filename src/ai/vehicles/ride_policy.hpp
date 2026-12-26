// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bf::tactics {
// Planning a ride and executing an existing booking are different actions.
// A ticket is for a single live control station, including secondary seats.
inline bool bookedSeat(uint32_t requested,uint32_t candidate) {
    return requested!=UINT32_MAX&&candidate==requested;
}
inline float bookedChange(float ageFactor) {
    // Preserve the original full-strength Change priority for a positive,
    // reachable booked seat. The original row weight, order and inhibition
    // still apply. A short reevaluation never scans the entire vehicle grid.
    return 2.25f*std::max(.75f,ageFactor);
}
struct RideContext {
    bool attacking,holding,landing;
    float remaining;
    unsigned drivers;
    bool onApproach()const{return attacking&&remaining<65.f;}
    bool canDivert(float walk)const{return !holding&&(!onApproach()||walk<=12.f);}
    float searchRadius()const{return !holding&&(remaining>130.f||landing)?68.f:50.f;}
    float stationWeight(bool driver,float walk,float after)const {
        if(holding)return 0;
        float value=1;
        if(attacking){
            const float excess=walk+after-remaining;
            value/=1.f+std::max(0.f,excess-22.f)/(driver?110.f:60.f);
            if(onApproach()&&walk>12.f)value*=.5f;
        }
        if(driver){
            const float saturation=std::clamp((float(drivers)-3.f)/6.f,0.f,1.f);
            const float base=remaining>100.f?1.85f:1.32f;
            value*=base+(.91f-base)*saturation;
        }
        if(walk>35.f)value*=std::max(.50f,1.f-.013f*(walk-35.f));
        return value;
    }
};
}
