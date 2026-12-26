// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/naval/marine.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
namespace bf::bfnav {namespace {
V3 yaw(V3 f,float a){const float c=std::cos(a),s=std::sin(a);return {f.x*c+f.z*s,0,f.z*c-f.x*s};}
}
MarineCommand marineCommand(const Snapshot& w,const Body& self,float throttle,float steer,float speed,float turnRadius,float draft,const WaterDepth& depth,float age){
    MarineCommand unchanged{throttle,steer,false};
    if(!depth||!std::isfinite(speed)||!std::isfinite(turnRadius)||!std::isfinite(draft)||draft<0||!std::isfinite(steer)||!std::isfinite(throttle)||std::fabs(speed)<.6f||age<0||age>.24f)return unchanged;
    const float horizon=std::clamp(2.f+std::fabs(speed)*.16f,2.f,5.5f),radius=std::max(2.f,turnRadius);
    const float maxRate=std::clamp(std::fabs(speed)/radius,0.f,.9f)*(speed>=0?1.f:-1.f);
    auto safe=[&](float steering,float v){
        const float rate=maxRate*steering;
        if(w.vehicleRisk(self,v,rate,horizon,.35f,age))return false;
        // Sample swept hull footprints (bow, centre, stern; both shoulders).
        Body b=self;const unsigned count=std::max(1u,unsigned(std::ceil(horizon/.25f)));const float dt=horizon/count;
        for(unsigned i=0;i<=count;++i){
            for(float x:{-1.f,0.f,1.f})for(float z:{-1.f,0.f,1.f}){
                const auto p=b.centre+b.right()*(x*b.halfWidth)+b.forward*(z*b.halfLength);
                const float d=depth(p.x,p.z);if(!std::isfinite(d)||d<draft+.45f)return false;
            }
            b.centre+=yaw(b.forward,rate*dt*.5f)*(v*dt);b.forward=yaw(b.forward,rate*dt);
        }return true;
    };
    if(safe(steer,speed))return unchanged;
    float best=std::numeric_limits<float>::infinity();MarineCommand result{0,steer,true};
    // Model the present momentum, not instantly reduced speed. If no
    // full-speed arc is feasible, cut power and re-evaluate next tick.
    for(float s:{-1.f,-.65f,-.3f,0.f,.3f,.65f,1.f})if(safe(s,speed)){
        const float score=std::fabs(s-steer)+.1f*std::fabs(s)+(s<0?.015f:0.f);
        if(score<best){best=score;result={throttle,s,true};}
    }
    return result;
}
}
