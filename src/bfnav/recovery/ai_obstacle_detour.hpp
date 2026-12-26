// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_path_geometry.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace bf::tactics {
// One short manoeuvre, scoped to a single living equipment generation.
// Steering remains with the soldier/driver. No position is written here.
struct Detour {
    AiMapPoint origin{},step{},destination{},previous{};
    struct FailedDirection {AiMapPoint start{},end{};unsigned time=0;};
    std::array<FailedDirection,4> failed{};
    unsigned started=0,lastLeg=0,lastProbe=0,progressAt=0,finishAt=0;
    float closest=0;
    int side=1;
    unsigned attempts=0,legs=0;
    bool active=false,heading=false,meshHeading=false;
    static float distance(AiMapPoint a,AiMapPoint b){
        return std::hypot(a[0]-b[0],a[1]-b[1]);
    }
    void finish(unsigned frame){
        active=heading=meshHeading=false;finishAt=frame;
    }
    bool moving(AiMapPoint p,unsigned frame){
        if(!active||!heading)return false;
        const auto d=distance(p,step);
        if(d<1.15f){heading=false;return false;}
        if(d+.38f<closest){closest=d;progressAt=frame;}
        if(frame-progressAt<34&&frame-lastLeg<84)return true;
        // A body can block a lane after the last probe. Remember which
        // side just failed rather than retrying the same turn every frame.
        failed[attempts%failed.size()]={p,step,frame};
        ++attempts;side=-side;heading=false;
        return false;
    }
    template<class Clear>
    bool choose(AiMapPoint p,AiMapPoint goal,unsigned frame,unsigned slot,Clear clear,std::optional<AiMapPoint> preferred={}){
        meshHeading=false;
        if(distance(p,goal)<2){
            if(active)finish(frame);
            return false;
        }
        if(!active){
            const bool repeat=finishAt&&frame-finishAt<300&&distance(origin,p)<12;
            if(!repeat){side=slot%2?1:-1;attempts=0;}
            else{side=-side;++attempts;}
            origin=p;started=frame;legs=0;previous=p;destination=goal;active=true;
        }
        const float headingAngle=std::atan2(goal[1]-p[1],goal[0]-p[0]);
        const float reach=std::min(6.f,distance(p,goal));
        // Prefer progress towards the order. At a wall stay on one flank
        // across multiple probes. If that flank closes, try the other side
        // and finally retreat into a checked corridor.
        auto pick=[&](float angle,float stride){
            AiMapPoint q={p[0]+stride*std::cos(headingAngle+angle),
                          p[1]+stride*std::sin(headingAngle+angle)};
            if(legs&&distance(previous,q)<1.5f&&attempts==0)return false;
            for(const auto& bad:failed){
                if(!bad.time||frame-bad.time>210||distance(bad.start,p)>2.8f)continue;
                const float dot=(bad.end[0]-bad.start[0])*(q[0]-p[0])+
                                (bad.end[1]-bad.start[1])*(q[1]-p[1]);
                if(dot>.69f*stride*distance(bad.start,bad.end))return false;
            }
            if(!clear(q))return false;
            step=q;previous=p;lastLeg=progressAt=frame;closest=stride;
            ++legs;heading=true;
            if(std::fabs(angle)>.2f)side=angle>0?1:-1;
            return true;
        };
        lastProbe=frame;
        if(legs&&distance(p,origin)>8.f&&distance(p,goal)+8.f<distance(origin,goal)){
            // We reached the forward side of the obstruction. Hand back
            // to navigation only when the corridor ahead has opened.
            const AiMapPoint q={p[0]+reach*std::cos(headingAngle),p[1]+reach*std::sin(headingAngle)};
            if(clear(q)){finish(frame);return false;}
        }
        if(legs>7||frame-started>330){finish(frame);return false;}
        if(preferred){
            const float stride=distance(p,*preferred);
            const float angle=std::atan2((*preferred)[1]-p[1],(*preferred)[0]-p[0])-headingAngle;
            const float delta=std::atan2(std::sin(angle),std::cos(angle));
            if(stride>=1.2f&&stride<=reach+.01f&&std::fabs(delta)>.08f&&pick(delta,stride)){
                meshHeading=true;return true;
            }
        }
        if((!attempts||legs>1)&&pick(0,reach))return true;
        const float sign=float(side);
        for(float angle:{.68f,1.18f,1.62f,-.68f,-1.18f,-1.62f}){
            if(pick(sign*angle,std::min(reach,4.5f)))return true;
        }
        for(float angle:{1.24f,1.87f,-1.24f,-1.87f,2.48f,-2.48f,3.14159f}){
            if(pick(sign*angle,2.5f))return true;
        }
        ++attempts;side=-side;
        return false;
    }
};
}
