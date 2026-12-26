// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace bf::tactics {
// Values are copied from this bot's own sensors and equipment. No pointers
// to memory, weapon slots, scenery or other actors survive a sample.
struct TacticalContext {
    unsigned sampled=0, lastScan=0, lastCover=0, changedAt=0;
    int current=-1;
    uint32_t source=UINT32_MAX;
    float coverX=0,coverZ=0,bearingX=0,bearingZ=0;
    float health=1, range=0, effectiveness=0, escapeAlignment=0, slope=0;
    uint8_t seen=0, nearFriends=0, advancing=0, waitingVehicles=0, wounded=0;
    bool heard=false,incoming=false,direct=false,flanked=false,armed=false,loaded=false;
    bool hasScreen=false,sheltered=false,vehicle=false,congested=false,critical=false;
    bool protectedPoint=false,assault=false,closeToGoal=false,transit=false;
    unsigned stableUntil=0;
    // Range and ammunition of actual combat slots, including secondary
    // fire. An absent definition carries no negative evidence.
    void gun(float minimum,float maximum,int ammunition,bool selected){
        if(!(maximum>0&&minimum>=0&&minimum<=maximum&&std::isfinite(maximum)))return;
        armed=true;
        if(ammunition==0)return;
        loaded=true;
        if(!seen||range<minimum||range>maximum)return;
        const float nearEnd=(range-minimum)/std::max(1.f,maximum-minimum);
        effectiveness=std::max(effectiveness,(selected?1.f:.90f)*(1.f-.24f*nearEnd));
    }
    bool fresh(unsigned now)const{return sampled&&now>=sampled&&now-sampled<=12;}
    bool danger()const{return direct||incoming||(seen&&range<18.f);}
};
}
