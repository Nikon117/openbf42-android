// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/world/bfnav_world.hpp"
#include "bfnav/routing/bfnav_surface.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace bf::tactics {
// Sample real batches, never execute a second simulation for timing.
// Interleave the trial order across consecutive traffic and seat updates.
// Retain separate measurements for small, medium and large convoys.
struct RoadBatchTiming {
    std::array<float,5> local{},shared{};
    unsigned samples=0,review=0;
    bool parallel=false;
    bool sampling()const{return samples<local.size()*2;}
    bool choose(unsigned now){
        if(!sampling()&&now>=review)samples=0;
        if(!sampling())return parallel;
        return (samples%4==1||samples%4==2);
    }
    void observe(unsigned now,float costPerDriver){
        if(!sampling()||!(costPerDriver>0)||!std::isfinite(costPerDriver))return;
        (choose(now)?shared:local)[samples/2]=costPerDriver;
        ++samples;
        if(!sampling()){
            std::sort(local.begin(),local.end());std::sort(shared.begin(),shared.end());
            parallel=shared[2]<local[2]*.9f;
            review=now+1800;
        }
    }
};
// All drivers read the same sample. Positive steering means local right.
struct RoadHull {
    uint32_t key=UINT32_MAX;
    int team=0;
    V3 position{},forward{},velocity{};
    float halfWidth=0,front=0,rear=0;
    bool advancing=false,reversing=false,canContact=false,human=false,foot=false;
    bool stalled=false;
    uintptr_t assembly=0;
    float probeHeight=.65f,turnRadius=5.f;
    bool requestedReverse=false;
    bfnav::RoadWalls walls;
    bfnav::ObjectKey snapshotKey=0;
    size_t slot=SIZE_MAX;
    bool controllable=false,onRoute=false,queued=false;
    V3 routePoint{};
    bool hasLeg=false,oscillating=false,awaitingRoute=false;
    bool noseBlocked=false,yieldRear=false,canMakeRoom=false;
    struct Arc {V3 travel,facing;float yaw;};
    Arc motion(float drive,float steer,float distance,float seconds=.8f)const{
        const float span=drive*distance;
        const float yaw=std::clamp(steer,-1.f,1.f)*
            std::clamp(span/std::max(1.f,turnRadius),-2.f*seconds,2.f*seconds);
        if(std::fabs(yaw)<1.e-4f)return {forward*span,forward,0};
        const float c=std::cos(yaw),s=std::sin(yaw);
        return {(forward*s+right()*(1.f-c))*(span/yaw),forward*c+right()*s,yaw};
    }
    // Sweep both ends of the chassis along the same circular arc as
    // the steering command. Only a pre-existing contact at the trailing
    // end may slide out of the start box.
    float wallRoom(float drive,float steer,float extent,float margin=.12f)const{
        if(walls.edges.empty())return extent;
        const float nose=drive>0?front:rear,tail=drive>0?rear:front;
        const float width=halfWidth+margin;
        const V3 direction=forward*drive;
        if(std::fabs(steer)<.01f){
            const auto hit=walls.first(position,direction,width,std::max(0.f,nose-.25f),nose+extent);
            return hit?std::max(0.f,hit->distance-nose):extent;
        }
        const bool overlap=walls.blocked(position,direction,width,-tail,nose);
        const float seconds=std::max(.8f,extent/std::max(2.f,speed()));
        const auto arc=motion(drive,steer,extent,seconds);
        const unsigned count=std::max(1u,unsigned(std::ceil(std::max(extent*.65f,std::fabs(arc.yaw)*7.f))));
        for(unsigned i=0;i<count;++i){
            const float t=(i+.5f)/count;
            const auto at=motion(drive,steer,t*extent,t*seconds);
            const float halfStep=.5f*extent/count;
            const float pad=std::min(.24f,.45f*std::max(nose,tail)*std::fabs(arc.yaw)/count);
            if(walls.blocked(position+at.travel,at.facing*drive,width+pad,
                           overlap?.1f:-tail-halfStep,nose+halfStep))return extent*i/count;
        }
        return extent;
    }
    bool pass(const RoadHull& peer,bool forwardTravel=true)const{
        return forwardTravel&&advancing&&!reversing&&bfnav::drivePast(team,peer.team,peer.foot,!peer.foot);
    }
    V3 right()const{return {forward.z,0,-forward.x};}
    // Curvature to a point on the existing local path. Steering is
    // dimensionless and maps to the vehicle template's minimum radius.
    std::optional<float> pursuit(V3 target)const{
        const auto d=target-position;
        const float ahead=dot(d,forward),across=dot(d,right());
        if(ahead<1.f||ahead<.25f*std::fabs(across))return {};
        const float curvature=2.f*across/std::max(4.f,ahead*ahead+across*across);
        return std::clamp(turnRadius*curvature,-.72f,.72f);
    }
    V3 centre()const{return position+forward*(.5f*(front-rear));}
    float speed()const{return std::hypot(velocity.x,velocity.z);}
    static float dot(V3 a,V3 b){return a.x*b.x+a.z*b.z;}
    float radius(V3 axis)const{
        return halfWidth*std::fabs(dot(right(),axis))+.5f*(front+rear)*std::fabs(dot(forward,axis));
    }
    // A narrow bay can fit the vehicle lengthwise but not across the
    // road. Test both sides of the actual body before backing along a
    // rearward route. A wall on only one side still permits a normal turn.
    bool confined()const{
        if(walls.edges.empty())return false;
        const float length=front+rear;
        const float reach=std::min(9.f,std::max(halfWidth+1.5f,.85f*length));
        const float depth=std::max(1.f,.38f*length);
        const auto a=walls.first(centre(),right(),depth,.5f*halfWidth,reach);
        if(!a)return false;
        const auto b=walls.first(centre(),-right(),depth,.5f*halfWidth,reach);
        return b&&a->distance+b->distance<length+std::min(3.f,.4f*turnRadius);
    }
    // A yield normally just releases the controls. Only use active
    // braking if coasting at the measured velocity would carry the
    // chassis into a fixed obstacle. Leave low-speed queue motion alone.
    bool coastingIntoWall()const{
        const float v=speed();
        if(v<3.f||walls.edges.empty())return false;
        const V3 axis={velocity.x/v,0,velocity.z/v};
        const float depth=radius(axis);
        return walls.blocked(centre(),axis,radius({axis.z,0,-axis.x})+.20f,
                             std::max(0.f,depth-.25f),depth+stoppingMargin());
    }
    // Vehicle controls use opposite throttle to brake. Re-evaluate
    // signed longitudinal speed at each packet so this cannot latch
    // reverse or restart a stopped convoy while a yield is in effect.
    static float yieldBrake(float along){
        if(!std::isfinite(along)||std::fabs(along)<=.65f)return 0.f;
        return -std::copysign(std::min(.95f,(std::fabs(along)-.65f)*.24f),along);
    }
    float reversePower()const{
        const float along=dot(velocity,forward);
        // Only issued for an independently cleared reverse arc.
        if(along>1.2f)return -1.f;
        return along< -3.5f?0.f:-.72f;
    }
    std::optional<float> reverseLane(V3 leg)const{
        const float along=dot(leg,forward),across=dot(leg,right());
        if(along> -2.f||std::fabs(across)>-.58f*along||!confined())return {};
        // Reverse pure pursuit uses the same wheel curvature. Reversing
        // the steering as well would push the tail towards the other side.
        const float curvature=2.f*across/(along*along+across*across);
        return std::clamp(turnRadius*curvature,-.35f,.35f);
    }
    // Allow one tactics interval to react and reserve space for the
    // vehicle to slow after an avoidance target. This is a lookahead
    // estimate, never a change to the vehicle's physical braking force.
    float stoppingMargin()const{
        const float v=speed();
        return std::min(15.f,.20f*v+v*v/12.f);
    }
    bool clearEvasion(float drive,float lateral,float distance,V3 direction)const{
        if(walls.edges.empty())return true;
        const float reserve=stoppingMargin();
        if(walls.blocked(position,direction,halfWidth+.1f,0.f,
                         distance+(drive>0?front:rear)+reserve))return false;
        const float turn=std::clamp(2.f*turnRadius*lateral*drive/distance,-1.f,1.f);
        const float approach=std::min(distance,std::max(2.f,reserve));
        return wallRoom(drive,turn,approach)>=approach;
    }
    // The distant controller translates along a leg while its heading
    // is still catching up. A long overhang can sweep a wall even if the
    // centre and both route shoulders are clear. Use ordinary physics
    // for this interval, including the trailing end.
    bool nearRoadContact(V3 toward)const{
        if(walls.edges.empty())return false;
        const float span=std::hypot(toward.x,toward.z);
        if(span<.1f)return false;
        const V3 along={toward.x/span,0,toward.z/span},across={along.z,0,-along.x};
        const float look=std::min(span,std::clamp(1.2f+.38f*speed(),2.5f,8.f));
        const float pad=std::min(.75f,.18f+std::fabs(dot(forward,across))*look*.25f);
        const float extent=radius(along);
        return walls.blocked(centre(),along,radius(across)+pad,-extent-pad,extent+look);
    }
    V3 prediction()const{
        if(reversing)return forward*(-std::max(2.f,-dot(velocity,forward)));
        if(advancing&&speed()<2.f)return forward*3.5f;
        return velocity;
    }
};

// At most half the checked arc length separates any point of a motion
// from its midpoint. Add the rotating hull around its model pivot and
// the same clearance used by the lane test.
struct RoadEnvelope {
    V3 centre{};
    float radius=0;
    static RoadEnvelope swept(const RoadHull& hull,float drive,float steer,float span){
        if(!(span>0&&span<=5.f))return {};
        const auto mid=hull.motion(drive,steer,.5f*span,.4f);
        const float body=std::hypot(hull.halfWidth,std::max(hull.front,hull.rear));
        return {hull.position+mid.travel,body+.5f*span+.5f};
    }
    // A true cycle can select a pre-cleared, straight reverse instead.
    // Bound both possibilities until the coordinator knows the graph.
    void include(const RoadEnvelope& other){
        if(!other.radius)return;
        if(!radius){*this=other;return;}
        const auto offset=other.centre-centre;
        const float distance=std::hypot(offset.x,offset.z);
        if(radius>=distance+other.radius)return;
        if(other.radius>=distance+radius){*this=other;return;}
        const float enclosing=.5f*(distance+radius+other.radius);
        if(distance>1e-5f)centre+=offset*((enclosing-radius)/distance);
        radius=enclosing+1e-4f;
    }
};
}
