// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/traffic/road_conflict.hpp"
#include "bfnav/traffic/road_progress.hpp"

namespace bf::tactics {
// Recheck the outcome of an elected control packet against the next
// simulation samples. Clearance alone does not imply that a tracked hull
// can generate enough traction to move or swing its tail around a corner.
struct ManeuverFeedback {
    std::array<unsigned,6> blockedUntil{};
    V3 origin{},heading{};
    unsigned since=0,observed=0;
    int active=-1;
    static int arc(float drive,float wheel){
        return (drive<0?3:0)+(wheel<-.24f?0:wheel>.24f?2:1);
    }
    bool allows(unsigned now,float drive,float wheel)const{
        return blockedUntil[arc(drive,wheel)]<=now;
    }
    void start(unsigned now,V3 p,V3 f,float drive,float wheel){
        const auto next=arc(drive,wheel);
        if(active!=next||now-observed>12){
            active=next;origin=p;heading=f;since=now;
        }
        observed=now;
    }
    bool sample(unsigned now,V3 p,V3 f){
        if(active<0)return false;
        if(now-observed>12){active=-1;return false;}
        // On a pivot turn a stationary hull can still make useful progress.
        const auto delta=p-origin;
        const auto gain=RoadHull::dot(delta,heading)*(active<3?1.f:-1.f);
        if(gain>.85f||RoadHull::dot(f,heading)<.956f){
            since=now;origin=p;heading=f;
        }else if(now-since>=36){
            blockedUntil[active]=now+78;
            active=-1;
            return true;
        }
        return false;
    }
};
struct TrafficMemory {
    uint32_t waitingFor=UINT32_MAX;
    unsigned since=0,backUntil=0,turnUntil=0,nextPush=0,pushUntil=0;
    int flank=1;
};
struct TrafficCommand {
    enum Action{Free,Brake,Pass,Reverse,Nudge} action=Free;
    float throttle=0,steer=0;
    uint32_t contact=UINT32_MAX;
};
// Small, per-driver state. Never carry the choice over to a new
// equipment generation or a different strategic waypoint.
struct RoadManeuver {
    V3 goal{},start{};
    int side=0,gear=0;
    unsigned since=0,leg=0,next=0;
    void release(unsigned now){
        side=gear=0;next=now+21;
    }
    template<class Clear>
    TrafficCommand turn(const RoadHull& car,V3 toward,V3 destination,unsigned now,Clear clear){
        const float along=RoadHull::dot(toward,car.forward);
        const float across=RoadHull::dot(toward,car.right());
        const float angle=std::atan2(across,along);
        const float absAngle=std::fabs(angle);
        // If a short first leg leads out of a bay behind us but the
        // actual order is ahead, back along that leg with the nose
        // facing the exit. Bound the duration and verify each rear arc.
        const bool backing=gear<0&&side==0;
        if(backing||(!gear&&now>=next&&car.speed()<3.5f)){
            const float reach=std::hypot(along,across);
            const float limit=std::clamp(1.6f*(car.front+car.rear),6.f,12.f);
            if(along<-.82f*reach&&reach<=limit&&RoadHull::dot(destination-car.position,car.forward)>0&&
               (!backing||(now-since<108&&simd_length_squared(goal-destination)<=36.f&&
                            std::hypot(car.position.x-start.x,car.position.z-start.z)<limit))){
                const float steer=std::clamp(2.f*car.turnRadius*across/std::max(4.f,reach*reach),-.42f,.42f);
                if(clear(-1,steer,std::min(2.7f,reach),UINT32_MAX)){
                    if(!backing){gear=-1;side=0;start=car.position;goal=destination;since=leg=now;}
                    const float motion=RoadHull::dot(car.velocity,car.forward);
                    return {TrafficCommand::Reverse,motion<-3.f?0.f:-.68f,motion>.35f?0.f:steer};
                }
            }
            if(backing){release(now);return {};}
        }
        if(gear&&(now-since>210||simd_length_squared(goal-destination)>36.f||
                  absAngle<.61f||(side*angle<0&&absAngle<1.48f))){
            release(now);return {};
        }
        if(!gear){
            if(now<next||absAngle<(car.stalled?1.06f:1.88f)||car.speed()>3.5f)return {};
            side=angle<0?-1:1;goal=destination;since=now;
        }
        // Maintain the chosen yaw while changing gear: backing with
        // the opposite steering angle rotates the nose the same way.
        const float rolled=std::hypot(car.position.x-start.x,car.position.z-start.z);
        const bool finishLeg=gear&&(now-leg>78||rolled>std::clamp(.78f*car.turnRadius,3.f,7.f));
        int first=gear?gear:1;
        if(finishLeg)first=-first;
        for(int sign:{side,-side}){
            if(sign!=side&&(gear||absAngle<2.55f))break;
            for(int drive:{first,-first}){
                if(gear&&drive!=gear&&now-leg<9)continue;
                const float steer=float(drive*sign)*.94f;
                const float length=drive>0?3.8f:2.7f;
                const bool shortLeg=!clear(float(drive),steer,length,UINT32_MAX);
                if(shortLeg&&(drive>0||!car.stalled||car.speed()>=1.6f||
                   (gear==drive&&rolled>=1.2f)||!clear(-1,steer,1.25f,UINT32_MAX)))continue;
                if(gear!=drive){leg=now;start=car.position;gear=drive;}
                side=sign;
                const float speed=RoadHull::dot(car.velocity,car.forward);
                const bool stopping=speed*drive<-.35f;
                const float power=stopping?.86f:std::fabs(speed)>4.f?0.f:shortLeg?.5f:drive>0?.85f:.68f;
                return {drive>0?TrafficCommand::Pass:TrafficCommand::Reverse,power*drive,
                        stopping?-steer:steer};
            }
        }
        release(now);
        return {};
    }
};
// Test the actual outside corner rather than the track centreline.
// Do not steer merely because a wall happens to be nearby.
template<class Clear>
TrafficCommand avoidWall(const RoadHull& car,float requested,V3 toward,Clear clear){
    if(car.walls.edges.empty()||car.reversing)return {};
    const float speed=std::max(0.f,RoadHull::dot(car.velocity,car.forward));
    const float reach=std::clamp(4.5f+.58f*speed+speed*speed*.043f,5.f,21.f);
    const float room=car.wallRoom(1,requested,reach);
    if(room>=reach)return {};
    const auto front=car.walls.first(car.position,car.forward,car.halfWidth+.48f,
                                    std::max(0.f,car.front-.35f),car.front+reach);
    const int away=front&&std::fabs(front->side)>.2f?(front->side>0?-1:1):
        (RoadHull::dot(toward,car.right())>0?1:-1);
    const float ideal=car.pursuit(car.position+toward).value_or(requested);
    float best=-1.e6f,selected=0.f,bestRoom=room;
    for(float steer:{ideal,0.f,.35f*away,.72f*away,.98f*away,-.35f*away,-.72f*away,-.98f*away}){
        if(std::fabs(steer-requested)<.035f)continue;
        const float span=car.wallRoom(1,steer,reach);
        if(span<room+.45f||span<std::min(2.5f,reach))continue;
        const float value=span-1.35f*std::fabs(steer-ideal)-.42f*std::fabs(steer)+.5f*steer*away;
        if(value<=best||!clear(1,steer,std::min(3.5f,span-.15f),UINT32_MAX))continue;
        best=value;bestRoom=span;selected=steer;
    }
    if(best>-1.e5f){
        const float power=speed>4.f&&bestRoom<reach*.75f?-.6f:speed>7.f?0.f:.82f;
        return {TrafficCommand::Pass,power,selected};
    }
    // With no exit slow down while still moving. At rest the rear
    // checks and the multi-point turn can take over without a brake latch.
    if(speed>1.8f)return {TrafficCommand::Brake,room<reach*.65f?-.8f:0.f,requested};
    return {};
}
template<class Clear>
TrafficCommand negotiateTraffic(const RoadHull& self,const RoadConflict& c,TrafficMemory& m,
                                unsigned now,Clear clear,bool allowContact=true,
                                std::optional<float> laneSteer={},bool proposal=false){
    using Cmd=TrafficCommand;
    if(!c.blocker){
        m.waitingFor=UINT32_MAX;m.pushUntil=0;
        if(m.turnUntil>now&&clear(1,.42f*m.flank,3.f,UINT32_MAX))
            return {Cmd::Pass,.72f,.42f*m.flank};
        m.backUntil=m.turnUntil=0;
        return {};
    }
    const auto& peer=*c.blocker;
    if(m.waitingFor!=peer.key){
        m.waitingFor=peer.key;m.since=now;m.backUntil=m.turnUntil=m.pushUntil=0;
        const auto rate=peer.velocity-self.velocity;
        m.flank=passingSide(c.across,RoadHull::dot(rate,self.right()),1.65f*c.arrival);
    }
    const unsigned elapsed=now-m.since;
    const bool slow=self.speed()<1.7f&&peer.speed()<1.7f;
    const bool close=c.gap<1.5f;
    const bool canPass=(!c.crossing||!c.giveWay||elapsed>=60)&&
        (c.opposite||elapsed>=36||m.turnUntil>now);
    // Forward traffic must not veto a driver's own reverse request.
    // Only back away from a slow blocker ahead, after testing the
    // entire rear lane including pedestrians and opposing traffic.
    if(self.requestedReverse&&slow&&self.stalled&&
       RoadHull::dot(peer.centre()-self.centre(),self.forward)>.25f&&
       clear(-1,0,1.8f,UINT32_MAX)){
        m.backUntil=now+12;m.turnUntil=0;
        return {Cmd::Reverse,-.74f,0};
    }
    if(proposal&&slow){
        // A stalled priority vehicle can also reverse. Previously only
        // the designated follower tried it, even when the leader alone
        // had space to pull back. Use the shorter available corridor.
        const int away=std::fabs(c.across)>.25f?(c.across>0?-1:1):m.flank;
        if(m.backUntil>now&&clear(-1,-.45f*away,1.8f,UINT32_MAX))
            return {Cmd::Reverse,-.55f,-.45f*away};
        // At a merge, there can be room to follow the route but not
        // to swing out on either flank. Only the current priority driver
        // may take this short step. Do not waive any physical contact.
        if(!laneSteer&&c.gap>2.f&&!c.crossing&&!c.opposite&&!self.requestedReverse)
            laneSteer=0.f;
        if(laneSteer&&!self.reversing&&!peer.reversing&&!c.opposite&&m.backUntil<=now){
            float turn=c.across*(*laneSteer)>.08f?0.f:std::clamp(*laneSteer,-.42f,.42f);
            const float distance=std::clamp(c.gap-.5f,1.1f,2.2f);
            bool free=clear(1,turn,distance,UINT32_MAX);
            if(!free&&std::fabs(turn)>.08f){
                turn=0.f;
                free=clear(1,turn,distance,UINT32_MAX);
            }
            if(free){
                m.turnUntil=m.pushUntil=0;
                return {Cmd::Pass,.52f,turn};
            }
        }
        for(int sign:{away,-away}){
            if(!clear(1,.82f*sign,2.8f,UINT32_MAX))continue;
            m.turnUntil=now+30;m.flank=sign;
            return {Cmd::Pass,.82f,.82f*sign};
        }
        if(clear(-1,-.45f*away,1.8f,UINT32_MAX)){
            m.backUntil=now+22;m.turnUntil=now+42;m.flank=away;
            return {Cmd::Reverse,-.55f,-.45f*away};
        }
        // A conservative box can overlap the neighbour even though the
        // physical shapes can roll apart. Exclude only that neighbour
        // from the short ray and keep world collisions and the speed cap.
        if(allowContact&&close&&!peer.foot&&self.team==peer.team&&self.canContact&&peer.canContact&&(!peer.human||peer.speed()<.8f)&&
           (m.pushUntil>now||now>=m.nextPush)&&clear(1,.75f*away,1.3f,peer.key)){
            if(m.pushUntil<=now){m.pushUntil=now+12;m.nextPush=now+60;}
            return {Cmd::Nudge,.36f,.75f*away,peer.key};
        }
    }
    if(self.speed()>5.f&&c.giveWay)return {Cmd::Brake};
    if(c.crossing&&!c.giveWay&&!close&&peer.advancing)return {};
    if(!close&&canPass&&m.backUntil<=now){
        for(int sign:{m.flank,-m.flank}){
            if(!clear(1,.75f*sign,4.8f,UINT32_MAX))continue;
            m.turnUntil=now+24;m.flank=sign;
            return {Cmd::Pass,.84f,.75f*sign};
        }
    }
    // Following traffic backs out in turn when its leader needs room.
    if((m.backUntil>now||(slow&&(c.giveWay||peer.reversing)&&
       (peer.reversing||elapsed>=(c.opposite?12u:42u))))&&clear(-1,0,3.f,UINT32_MAX)){
        if(m.backUntil<=now)m.backUntil=now+30;
        m.turnUntil=now+48;
        return {Cmd::Reverse,-.65f,0};
    }
    if(close&&canPass&&m.backUntil<=now){
        for(int sign:{m.flank,-m.flank}){
            if(!clear(1,.85f*sign,3.25f,UINT32_MAX))continue;
            m.turnUntil=now+24;m.flank=sign;
            return {Cmd::Pass,.72f,.85f*sign};
        }
    }
    // Only one AI driver may gently push a stationary friendly obstacle.
    // Never issue a control packet to the other actor.
    if(allowContact&&slow&&!peer.foot&&!self.human&&self.canContact&&peer.canContact&&self.team==peer.team&&
       (!peer.human||peer.speed()<.8f)&&
       (peer.human||(!c.opposite&&!c.crossing)||!c.giveWay)&&
       close&&std::fabs(c.across)<self.halfWidth+peer.halfWidth&&elapsed>=96&&
       (m.pushUntil>now||now>=m.nextPush)&&!clear(-1,0,2.4f,UINT32_MAX)&&
       clear(1,0,1.5f,peer.key)){
        if(m.pushUntil<=now){m.pushUntil=now+12;m.nextPush=now+84;}
        return {Cmd::Nudge,.32f,.13f*m.flank,peer.key};
    }
    return {Cmd::Brake};
}
}
