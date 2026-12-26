// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_spawn_selection.hpp"
#include <cmath>
#include <algorithm>
#include <limits>
#include <optional>

namespace bf::tactics {
// One record per live boat and side. Compare horizontal travel over
// simulation time: waves and the low-detail controller can both report
// misleading instantaneous hull speeds.
struct LandingProgress {
    AiSpawnPosition departure{},anchor{},shore{};
    unsigned moved=0,seen=0,committed=0,retry=0;
    int infantryType=-1;
    bool underway=false;
    static float range(AiSpawnPosition a,AiSpawnPosition b){
        return std::hypot(a[0]-b[0],a[1]-b[1]);
    }
    void observe(AiSpawnPosition p,unsigned frame){
        if(!seen||frame-seen>600){
            *this={};departure=anchor=p;moved=frame;
        }
        seen=frame;
        if(range(p,departure)>24.f)underway=true;
        if(range(p,anchor)>1.4f){
            anchor=p;moved=frame;
            if(committed&&range(p,shore)>40.f)committed=0;
        }
    }
    bool ready(unsigned now,float speed,float depth,bool touched,bool inZone)const{
        if(!std::isfinite(speed)||!std::isfinite(depth)||speed>=2.f)return false;
        if(!underway&&!inZone)return false;
        // Contact on open water or another vessel is not a beach.
        if(depth>2.f)return false;
        if(committed&&now-committed<240)return true;
        const unsigned delay=(touched||depth<=.35f)?30u:66u;
        return now-moved>=delay;
    }
};
struct ShoreCell {
    float depth,height,normalY;
    bool walkable;
};
// Find a dry approach from the stranded hull. A deep channel between
// a shoal and the beach, a cliff or a non-walkable cell is not an exit.
template<class Sample>
std::optional<AiSpawnPosition> findShore(AiSpawnPosition start,AiSpawnPosition forward,
        float height,float extent,Sample sample,float minimumReach=0){
    const float reach=std::max(std::clamp(extent+24.f,24.f,42.f),std::clamp(minimumReach,0.f,64.f));
    float best=std::numeric_limits<float>::infinity();
    std::optional<AiSpawnPosition> target;
    for(int i=0;i<24;++i){
        const float angle=(i%2?-1:1)*float((i+1)/2)*.26179939f;
        const float c=std::cos(angle),s=std::sin(angle);
        const AiSpawnPosition direction={forward[0]*c-forward[1]*s,forward[1]*c+forward[0]*s};
        for(float d=2;d<=reach&&d<best;d+=2){
            const AiSpawnPosition point={start[0]+direction[0]*d,start[1]+direction[1]*d};
            const auto land=sample(point);
            if(!land)break;
            if(d>extent&&land->depth>2.2f)break;
            if(land->depth>-.08f||!land->walkable)continue;
            if(land->normalY<.58f||land->height>height+2.5f+.4f*d)continue;
            const float score=d+std::fabs(angle)*3.f+(land->depth>-.55f?6.f:0.f);
            if(score<best){best=score;target=point;}
            if(land->depth<=-.55f)break;
        }
    }
    return target;
}

// A stern exit can be farther from the beach than the centre of the
// craft. Clear its beam first, move up the open side and then turn inland.
inline AiSpawnPosition aroundHull(AiSpawnPosition p,AiSpawnPosition boat,AiSpawnPosition goal,
                                 float halfWidth,unsigned slot){
    const float dx=goal[0]-boat[0],dz=goal[1]-boat[1];
    const float d=std::hypot(dx,dz);
    if(d<1)return goal;
    const float x=dx/d,z=dz/d;
    const float along=(p[0]-boat[0])*x+(p[1]-boat[1])*z;
    const float across=(p[0]-boat[0])*z-(p[1]-boat[1])*x;
    const float clearance=std::clamp(halfWidth+2.f,4.f,16.f);
    if(along>=0||std::fabs(across)>clearance*2)return goal;
    const float lateral=std::fabs(across)<.2f?(slot%2?1.f:-1.f):(across>0?1.f:-1.f);
    const float step=std::fabs(across)<clearance*.78f?along:std::min(4.f,d*.45f);
    return {boat[0]+x*step+z*clearance*lateral,boat[1]+z*step-x*clearance*lateral};
}
struct ShoreOrder {
    uint32_t hull=UINT32_MAX;
    unsigned until=0;
    AiSpawnPosition point{};
    bool landed=false;
    AiSpawnPosition boat{};
    unsigned review=0;
    uint32_t seat=UINT32_MAX;
    float halfWidth=0;
};
}

