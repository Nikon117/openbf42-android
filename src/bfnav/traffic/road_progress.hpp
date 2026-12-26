// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/traffic/road_hull.hpp"

namespace bf::tactics {
// Measure one anchored stretch of the ordered route. Vehicle input and
// wheel rotation are deliberately not used as evidence of displacement.
struct RoadProgress {
    V3 anchor{},last{},facing{},goal{},leg{};
    float travel=0,turn=0,yawTravel=0,forwardTravel=0,backTravel=0;
    unsigned start=0,sample=0,retry=0,blockedUntil=0,advanced=0,clearSince=0;
    unsigned activeTicks=0,changes=0;
    int gear=0;
    float legTravel=0,clearGain=0;
    bool waiting=false,pending=false;
    enum Motion : unsigned char { Normal, Yield, Search, Rock, Circle, Returned, Advancing };
    Motion motion=Normal;
    static float distance(V3 a,V3 b){return std::hypot(a.x-b.x,a.z-b.z);}
    void restart(unsigned now,V3 p,V3 f,V3 target,V3 toward){
        anchor=last=p;facing=f;goal=target;leg=toward;
        travel=turn=yawTravel=forwardTravel=backTravel=legTravel=0;
        activeTicks=changes=0;gear=0;start=sample=now;
        clearSince=0;clearGain=0;
    }
    bool struggling(unsigned now)const{return now<blockedUntil;}
    bool observe(unsigned now,V3 p,V3 f,V3 target,float length,V3 toward={},
                 bool yielded=false,bool searching=false,bool opposed=false){
        const float step=distance(p,last);
        const float body=std::clamp(length,3.f,11.f);
        if(distance(toward,p)<body||(!toward.x&&!toward.z))toward=target;
        waiting=yielded;
        pending=searching;
        motion=yielded?Yield:searching?Search:Normal;
        if(!sample||now<=sample||now-sample>12||step>24.f||distance(target,goal)>6.f){
            blockedUntil=advanced=clearSince=0;
            restart(now,p,f,target,toward);
            return false;
        }
        const float gain=std::max(distance(anchor,goal)-distance(p,goal),
                                  distance(anchor,leg)-distance(p,leg));
        const float displacement=distance(p,anchor);
        // For a previously blocked driver one successful reverse or pivot
        // is only a manoeuvre. Confirm release on a useful, open leg.
        if(!opposed&&!yielded&&!searching&&gain>=std::max(5.f,body)&&displacement>=.85f*body){
            if(!clearSince){clearSince=now;clearGain=gain;}
        }else clearSince=0;
        if(clearSince&&now-clearSince>=24&&gain>=clearGain+std::max(1.f,.2f*body)){
            advanced=now;blockedUntil=0;motion=Advancing;
            restart(now,p,f,target,toward);return false;
        }
        if(now-start>450){
            restart(now,p,f,target,toward);
            return false;
        }
        const auto dt=now-sample;
        const auto angle=std::atan2(facing.z*f.x-facing.x*f.z,RoadHull::dot(facing,f));
        const float along=RoadHull::dot(p-last,facing);
        last=p;facing=f;sample=now;
        // A waiting driver cannot be blamed for the leader's manoeuvre.
        // A* admission likewise gives no evidence about a steering choice.
        if(yielded||searching)return false;
        activeTicks+=dt;travel+=step;turn+=angle;yawTravel+=std::fabs(angle);
        if(std::fabs(along)>.035f){
            const int direction=along>0?1:-1;
            if(gear&&direction!=gear){
                if(legTravel>=.4f)++changes;
                legTravel=0;
            }
            gear=direction;legTravel+=std::fabs(along);
            if(along>0)forwardTravel+=along;
            else backTravel-=along;
        }
        if(activeTicks<72||distance(p,goal)<std::max(2.f*body,12.f))return false;
        const bool winding=(std::fabs(turn)>4.3f||yawTravel>7.3f)&&gain<3.f&&
            (displacement<.72f*travel||displacement<.5f*body);
        const bool rocking=changes>=2&&std::min(forwardTravel,backTravel)>=1.2f&&
            travel>std::max(4.f,.85f*body)&&displacement<.43f*travel&&gain<.5f*body;
        const bool returned=travel>std::max(22.f,3.5f*body)&&displacement<.24f*travel&&gain<2.f;
        if(!winding&&!rocking&&!returned)return false;
        motion=winding?Circle:rocking?Rock:Returned;
        blockedUntil=now+108;
        restart(now,p,f,target,toward);
        if(now<retry)return false;
        retry=now+240;
        return true;
    }
};

// A vehicle can be facing down the wrong branch of a merge. A reverse
// aligned with a genuine local waypoint may clear both cars at once.
struct RoadDirection {
    float along=0,across=0,distance=0;
    static RoadDirection to(const RoadHull& car,V3 point){
        const auto d=point-car.position;
        const float n=std::hypot(d.x,d.z);
        if(n<std::max(2.5f,car.halfWidth*1.4f))return {};
        return {RoadHull::dot(d,car.forward)/n,RoadHull::dot(d,car.right())/n,n};
    }
    std::optional<float> backTurn(const RoadHull& car)const{
        if(along>-.72f||distance<car.rear+.8f)return {};
        return std::clamp(2.f*car.turnRadius*across/distance,-.48f,.48f);
    }
};
}
