// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/aviation/flight.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
namespace bf::bfnav {namespace {
float dot(V3 a,V3 b){return simd_dot(a,b);}
float flat(V3 a){return std::hypot(a.x,a.z);}
float norm(V3 a){return std::sqrt(dot(a,a));}
V3 yaw(V3 f,float a){const float c=std::cos(a),s=std::sin(a);return {f.x*c+f.z*s,0,f.z*c-f.x*s};}
float angle(V3 a,V3 b){return std::atan2(a.z*b.x-a.x*b.z,dot(a,b));}
bool finite(V3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
}
std::optional<V3> airAvoidance(const Snapshot& world,const Body& body,V3 target,const AirProfile& profile,const ObstacleHeight& height,float age){
    if(!height||!finite(target)||!finite(body.velocity)||!std::isfinite(profile.speed)||profile.speed<8||profile.speed>300||!std::isfinite(profile.turnRadius)||!std::isfinite(profile.climbAngle)||!std::isfinite(profile.clearance)||age<0||age>.24f)return {};
    const float speed=profile.speed,horizon=4.5f,dt=.25f;
    const float maxTurn=std::clamp(speed/std::max(20.f,profile.turnRadius),.04f,.55f);
    const float maxClimb=std::clamp(profile.climbAngle,.05f,.65f);
    V3 heading={body.velocity.x,0,body.velocity.z};if(flat(heading)<1)heading=body.forward;heading/=std::max(.001f,flat(heading));
    const float initialPitch=std::clamp(std::atan2(body.velocity.y,std::max(1.f,flat(body.velocity))),-.8f,.8f);
    const auto offset=target-body.centre;V3 desired={offset.x,0,offset.z};if(flat(desired)<1)desired=heading;desired/=std::max(.001f,flat(desired));
    const float targetTurn=std::clamp(angle(heading,desired)/horizon,-maxTurn,maxTurn);
    const float targetPitch=std::clamp(std::atan2(offset.y,std::max(1.f,flat(offset))),-maxClimb,maxClimb);
    auto rollout=[&](float turn,float pitch)->std::optional<V3>{
        Body b=body;b.forward=heading;float p=initialPitch;
        for(unsigned step=0;step<unsigned(horizon/dt);++step){
            // Rate-limited pitch, constant bounded yaw, no instantaneous
            // reversal. Keep vertical motion in the continuous SAT sweep.
            p+=std::clamp(pitch-p,-.16f*dt,.16f*dt);const auto f=yaw(b.forward,turn*dt*.5f);
            const V3 travel=(f*std::cos(p)+V3{0,std::sin(p),0})*(speed*dt);
            const float margin=std::min(2.f,.4f+std::hypot(b.halfWidth,b.halfLength)*std::fabs(turn*dt));
            if(world.sweep(b,travel,dt,margin,age+step*dt))return {};
            b.centre+=travel;b.forward=yaw(b.forward,turn*dt);
            for(float lateral:{-1.f,0.f,1.f}){const auto q=b.centre+b.right()*(lateral*b.halfWidth);const float floor=height(q.x,q.z);
                if(!std::isfinite(floor)||q.y-b.halfHeight<floor+profile.clearance)return {};}
        }return b.centre;
    };
    if(rollout(targetTurn,targetPitch))return {}; // leave original controller intact
    std::optional<V3> best;float cost=std::numeric_limits<float>::infinity();
    for(float turn:{targetTurn,0.f,maxTurn*.5f,-maxTurn*.5f,maxTurn,-maxTurn})for(float p:{targetPitch,0.f,maxClimb*.5f,maxClimb,-maxClimb*.5f}){
        auto end=rollout(turn,p);if(!end)continue;
        const float score=norm(*end-target)/(speed*horizon)+std::fabs(turn-targetTurn)*2.f+std::fabs(p-targetPitch)*.7f+(turn<0?.015f:0.f);
        if(score>=cost)continue;cost=score;
        // Guidance waypoint is tangent to the early feasible arc. Sending
        // the endpoint of a curved trajectory would command a chord turn.
        const auto f=yaw(heading,turn*1.4f);best=body.centre+(f*std::cos(p)+V3{0,std::sin(p),0})*std::max(50.f,speed*2.5f);
    }
    return best;
}
}
