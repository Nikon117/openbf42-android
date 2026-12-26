// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/infantry/walking.hpp"
#include "bfnav/world/geometry.hpp"
#include <array>
#include <cmath>
#include <algorithm>
#include <limits>

namespace bf::bfnav {
using namespace geometry;
void WalkFacing::follow(M4& pose,double now){
    const auto forward=pose.columns[2].xyz;
    const auto previous=last;
    const auto elapsed=now-sampled;
    last=forward;sampled=now;
    if(elapsed<=0||elapsed>.125||dot(previous,forward)<.60f)return;
    const auto up=pose.columns[1].xyz;
    const auto right=simd_cross(up,previous+forward);
    const float d=simd_length_squared(right);
    if(!(d>.01f))return;
    pose.columns[0].xyz=right/std::sqrt(d);
    pose.columns[2].xyz=simd_cross(pose.columns[0].xyz,up);
}
float walkingYaw(float request,V3 forward,V3 toward){
    if(!std::isfinite(request)||!finite(forward)||!finite(toward))return request;
    if(lengthXZ(forward)<.05f||lengthXZ(toward)<.08f)return 0;
    const float cross=forward.z*toward.x-forward.x*toward.z;
    const float along=forward.x*toward.x+forward.z*toward.z;
    const float angle=std::atan2(cross,along);
    // During locomotion the body can receive both the 3-degree turn
    // and the 3-degree head recentering for each mouse unit. A plan can
    // supply consecutive packets. Leave room for the next observation.
    if(std::fabs(angle)<.014f||(angle*request<0&&std::fabs(angle)<1.5f))return 0;
    return std::copysign(std::min(std::fabs(request),std::fabs(angle)*3.5f),request);
}
FootCommand footCommand(const Snapshot& world,const Body& self,float forward,float strafe,float speed,int side,
                        const std::function<bool(V3)>& clear,float snapshotAge,int heldSide,bool maneuver){
    FootCommand original{forward,strafe,false};
    if(!valid(self)||!std::isfinite(speed)||speed<=0||(!forward&&!strafe))return original;
    const float horizon=std::clamp(2.f/speed,.32f,.60f);
    auto velocity=[&](float f,float s){V3 v=self.forward*f+self.right()*s;const float len=lengthXZ(v);return len>0?v*(speed/len):V3{};};
    const auto wanted=velocity(forward,strafe);
    // Respect the existing path follower, but look beyond the immediate
    // sweep so the reciprocal velocity solver can react early.
    const float lookAhead=1.35f;
    const auto hazard=world.sweep(self,wanted*lookAhead,lookAhead,.10f,snapshotAge);
    if(!hazard)return original;
    const auto* peer=world.find(hazard->key);
    const auto orca=orcaVelocity(world,self,wanted,speed,1.5f,.1f,snapshotAge);
    struct Option{float f,s,cost;V3 move;};std::array<Option,8> options{};unsigned n=0;
    // Another actor can occupy the far end of an otherwise usable step.
    // Price that future conflict but commit only to a swept prefix. The
    // snapshot is refreshed every 100 ms, and the input is one packet.
    // Two nearly stationary teammates can have room for one update but
    // neither can reserve a full stride. Retain the complete sweep and
    // its 50 ms margin. Commit only through the next 100 ms snapshot.
    const bool queued=peer&&peer->foot&&self.cooperative&&peer->cooperative&&
        self.team>0&&self.team==peer->team&&lengthXZ(self.velocity)<.75f&&
        lengthXZ(peer->velocity)<.75f;
    const float minimum=queued?.11f:.20f;
    const bool alongside=peer&&!peer->foot&&hazard->time<.7f;
    for(float f:{1.f,0.f,-1.f})for(float s:{1.f,0.f,-1.f}){
        if(!f&&!s)continue;
        const auto v=velocity(f,s);
        const float progress=dot(v,wanted)/(speed*speed);
        // Keep a committed doorway or recovery step on its selected
        // heading. Safety can shorten it to a stop or use a safe diagonal.
        if(maneuver&&progress<.5f&&!alongside)continue;
        if(progress<-.15f&&!alongside)continue;
        const auto hit=world.sweep(self,v*horizon,horizon,.04f,snapshotAge);
        const float safe=hit?std::max(0.f,hit->time-.05f):horizon;
        if(safe<minimum)continue;
        const float bias=s*side>0?.055f:0.f;
        const float deviation=lengthXZ(v-orca.velocity)/speed;
        float cost=1.f-progress-bias+(orca.feasible?.52f*deviation:0.f);
        if(hit)cost+=1.3f*(1.f-safe/horizon);
        // Prefer staying on the chosen shoulder while it remains safe.
        // No unsafe move is retained and the opposite side is still
        // eligible when the path has closed.
        if(heldSide&&s*heldSide>0)cost-=.25f;
        // Leave the swept lane of a vehicle on the nearer shoulder.
        if(alongside){
            const V3 diff=self.centre-peer->centre-peer->velocity*snapshotAge;
            const float across=dot(diff,peer->right());
            const float gain=std::fabs(across+dot(v,peer->right())*safe)-std::fabs(across);
            cost-=.55f*std::clamp(gain,-1.f,1.f);
        }
        options[n++]={f,s,cost,v*safe};
    }
    const auto end=options.begin()+n;
    const bool retain=heldSide&&std::any_of(options.begin(),end,[&](const auto& o){return o.s*heldSide>0;});
    if(retain)for(unsigned i=0;i<n;++i)if(options[i].s*heldSide<0)options[i].cost+=1.55f;
    std::sort(options.begin(),end,[](const auto& a,const auto& b){return a.cost<b.cost;});
    for(unsigned i=0;i<n;++i){
        const auto& c=options[i];
        // A still-safe original movement already went through its
        // path follower. A distant prediction should not stop it solely
        // because an unrelated alternate footstep failed a wall probe.
        if(c.f==forward&&c.s==strafe&&hazard->time>horizon)return original;
        if(clear&&clear(c.move))return {c.f,c.s,true};
    }
    return {0,0,true}; // never choose a known colliding fallback
}
}
