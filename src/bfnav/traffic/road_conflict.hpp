// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/traffic/road_hull.hpp"

namespace bf::tactics {
// All side tests use the travel frame. At a crossing pass behind a
// moving obstacle. Otherwise clear the shoulder it presently occupies.
inline int passingSide(float across,float lateralSpeed,float collisionTime){
    const float predicted=across+lateralSpeed*std::clamp(collisionTime,0.f,2.f);
    if(across*predicted<0&&std::fabs(lateralSpeed)>.2f)return lateralSpeed>0?-1:1;
    const float side=std::fabs(across)>.18f?across:predicted;
    return side>.08f?-1:1;
}
struct RoadConflict {
    const RoadHull* blocker=nullptr;
    unsigned neighbours=0;
    float gap=0,across=0,arrival=0;
    bool opposite=false,crossing=false,giveWay=false,spacing=false;
};

// Swept separating axes of two oriented boxes in the horizontal plane.
// Sampling at the centres alone misses a crossing hull or a long rear deck.
inline bool roadOverlap(const RoadHull& self,const RoadHull& peer,V3 relativeTravel,
                        float clearance,float& arrival){
    const auto separation=peer.centre()-self.centre();
    float enter=0,leave=1;
    for(const auto axis:{self.forward,self.right(),peer.forward,peer.right()}){
        const float span=self.radius(axis)+peer.radius(axis)+clearance;
        const float at=RoadHull::dot(separation,axis),travel=RoadHull::dot(relativeTravel,axis);
        if(std::fabs(travel)<.0001f){
            if(std::fabs(at)>span)return false;
            continue;
        }
        const float a=(-span-at)/travel,b=(span-at)/travel;
        enter=std::max(enter,std::min(a,b));
        leave=std::min(leave,std::max(a,b));
        if(enter>leave)return false;
    }
    arrival=enter;
    return true;
}
inline bool nearbyHull(const RoadHull& self,const RoadHull& peer){
    auto d=peer.position-self.position;
    return self.key!=peer.key&&(!self.assembly||self.assembly!=peer.assembly)&&std::fabs(d.y)<3.5f&&std::fabs(d.x)<64.f&&std::fabs(d.z)<64.f;
}
inline RoadConflict roadConflict(const RoadHull& self,const std::vector<RoadHull>& all,bool allPhysical=false){
    RoadConflict result;
    float best=1.e9f;
    for(const auto& peer:all){
        if(!nearbyHull(self,peer)||self.pass(peer)||(!allPhysical&&self.team!=peer.team))continue;
        const V3 delta=peer.centre()-self.centre();
        const float along=RoadHull::dot(delta,self.forward);
        const float across=RoadHull::dot(delta,self.right());
        const float alignment=RoadHull::dot(self.forward,peer.forward);
        const float gap=along-self.radius(self.forward)-peer.radius(self.forward);
        // A following vehicle is responsible for its own stopping distance.
        if(along<-.1f||(along<=.1f&&alignment>.4f&&peer.key>self.key))continue;
        const bool opposite=alignment<-.45f,crossing=std::fabs(alignment)<=.45f;
        if(along<.2f&&std::fabs(across)>self.halfWidth+peer.radius(self.right()))continue;
        // Preserve space for the stopped leader to disengage. Its
        // nominal cruise prediction cannot be used as actual motion.
        const bool queued=peer.queued&&peer.team==self.team&&!peer.foot&&
            self.advancing&&!self.reversing&&alignment>.65f&&peer.speed()<1.7f;
        const auto predicted=queued?peer.velocity:peer.prediction();
        const auto relative=predicted-self.prediction();
        const float closing=-RoadHull::dot(relative,self.forward);
        float when=0;
        const float slack=std::clamp(1.2f+self.speed()*.22f,1.2f,5.f);
        // Stopping distance belongs along the road. A box in the next
        // lane only matters if its lateral interval can actually cross ours.
        const float sideClearance=std::clamp(.24f+self.speed()*.055f,.24f,1.2f);
        const float lateral=self.halfWidth+peer.radius(self.right())+sideClearance;
        const float endAcross=across+1.65f*RoadHull::dot(relative,self.right());
        if(allPhysical&&std::min(std::fabs(across),std::fabs(endAcross))>lateral&&across*endAcross>0)continue;
        // A 3 m reverse probe requires the full 0.48 m lane margin
        // even for a short hull. The braking distance is additional.
        const float buffer=std::clamp(.55f*(peer.front+peer.rear),3.6f,4.5f);
        const bool spacing=queued&&!self.stalled&&gap>.5f&&
            std::fabs(across)<self.halfWidth+peer.radius(self.right())&&
            gap<buffer+self.stoppingMargin()&&closing>.3f;
        if(!roadOverlap(self,peer,relative*1.65f,slack,when)){
            if(!spacing)continue;
            when=1;
        }
        if(!opposite&&!crossing&&gap>slack&&closing<.1f&&!peer.reversing)continue;
        ++result.neighbours;
        const float hazard=when*36.f+std::max(0.f,gap)+std::fabs(across)*.35f;
        if(hazard>best||(hazard==best&&result.blocker&&peer.key>result.blocker->key))continue;
        best=hazard;
        result.blocker=&peer;result.gap=gap;result.across=across;result.arrival=when;
        result.opposite=opposite;result.crossing=crossing;result.spacing=spacing;
        // A stable right of way breaks symmetry at a junction. A car that
        // is already across the junction should finish crossing first.
        const bool entered=RoadHull::dot(-delta,peer.forward)<0;
        result.giveWay=(allPhysical&&(self.team!=peer.team||peer.human))||!peer.advancing||peer.reversing||(!opposite&&!crossing)||
                        (crossing&&entered)||self.key>peer.key;
    }
    return result;
}
inline bool roadLane(const RoadHull& self,const std::vector<RoadHull>& all,float drive,
                     float turn,float distance,uint32_t contact=UINT32_MAX,float* fraction=nullptr){
    const auto displacement=self.motion(drive,turn,distance).travel;
    bool clear=true;
    if(fraction)*fraction=1.f;
    for(const auto& peer:all){
        if(!nearbyHull(self,peer)||self.pass(peer,drive>0)||peer.key==contact)continue;
        const auto relative=peer.velocity*.45f-displacement;
        float when=0;
        if(!roadOverlap(self,peer,relative,.48f,when))continue;
        // A bumper already touching another vehicle may separate from it.
        const auto delta=peer.centre()-self.centre();
        if(when==0&&RoadHull::dot(delta,relative)>.1f&&RoadHull::dot(delta,displacement)<0)continue;
        if(!fraction)return false;
        *fraction=std::min(*fraction,when);clear=false;
    }
    return clear;
}
// Request only the available portion of a reverse step. The entry time
// already includes the lane margin. A shorter curved step has different
// motion, so callers must still run the complete clearance test on it.
inline float reverseRoom(const RoadHull& car,const std::vector<RoadHull>& traffic,float turn){
    constexpr float desired=1.25f;
    float fraction=1;
    if(roadLane(car,traffic,-1.f,turn,desired,UINT32_MAX,&fraction))return desired;
    if(!car.stalled||car.speed()>.85f)return 0;
    const float room=desired*fraction-.08f;
    return room>=.55f+car.stoppingMargin()?room:0.f;
}
// A driver whose nose is blocked by a parked hull needs rear clearance.
// Propagate only to aligned teammates actually intersecting its reverse
// sweep. Each follower still needs a fresh geometry and traffic grant.
inline void openRearLane(std::vector<RoadHull>& traffic,std::vector<RoadConflict>& conflicts){
    std::vector<size_t> requests;
    for(size_t i=0;i<traffic.size();++i)
        if(traffic[i].noseBlocked&&traffic[i].controllable)requests.push_back(i);
    if(requests.empty())return;
    std::sort(requests.begin(),requests.end(),[&](size_t a,size_t b){return traffic[a].key<traffic[b].key;});
    for(size_t k=0;k<requests.size();++k){
        const auto& lead=traffic[requests[k]];
        for(size_t j=0;j<traffic.size();++j){
            auto& car=traffic[j];
            if(car.yieldRear||car.noseBlocked||!car.canMakeRoom||!car.controllable||car.human||car.foot||
               !car.advancing||!car.onRoute||car.speed()>=1.15f||!nearbyHull(car,lead)||
               car.team!=lead.team||car.team<=0||RoadHull::dot(car.forward,lead.forward)<.68f)continue;
            const auto delta=lead.centre()-car.centre();
            if(RoadHull::dot(delta,lead.forward)<.5f)continue;
            float when=0;
            if(!roadOverlap(lead,car,lead.forward*1.8f,.48f,when))continue;
            auto& c=conflicts[j];
            if(c.blocker&&c.blocker!=&lead&&c.gap<1.5f)continue;
            c.blocker=&lead;
            c.gap=RoadHull::dot(delta,car.forward)-car.radius(car.forward)-lead.radius(car.forward);
            c.across=RoadHull::dot(delta,car.right());
            c.giveWay=true;c.opposite=c.crossing=c.spacing=false;
            car.yieldRear=true;
            requests.push_back(j);
        }
    }
}
// A stopped vehicle can slide lengthwise past a teammate touching the
// trailing half of its flank. Reject approaches into the leading face,
// different heights, moving peers, passengers on the same carrier and
// all non-cooperative traffic. Actual contact remains a physics decision.
inline bool maySlidePast(const RoadHull& self,const RoadHull& other){
    if(!self.stalled||!self.advancing||self.reversing||self.requestedReverse||self.human||
       !self.canContact||!other.canContact||other.foot||self.team<=0||self.team!=other.team||
       self.speed()>=1.f||other.speed()>=.8f||!nearbyHull(self,other))return false;
    const auto d=other.centre()-self.centre();
    const float along=RoadHull::dot(d,self.forward);
    const float side=std::fabs(RoadHull::dot(d,self.right()));
    return along<=.12f&&along>=-self.rear-other.radius(self.forward)&&
           side>=self.halfWidth&&side<=self.halfWidth+other.radius(self.right())+.25f;
}
inline uint32_t blockedRoadExit(const RoadHull& car,V3 end,const std::vector<RoadHull>& all){
    float nearest=car.front+car.rear+1.5f;
    uint32_t key=UINT32_MAX;
    for(const auto& other:all){
        if(other.foot||car.team!=other.team||!nearbyHull(car,other)||other.speed()>1.7f||
           RoadHull::dot(car.forward,other.forward)<.65f)continue;
        const auto d=other.centre()-end;
        const float along=RoadHull::dot(d,car.forward);
        const float half=other.radius(car.forward);
        if(along+half<0||std::fabs(RoadHull::dot(d,car.right()))>
           car.halfWidth+other.radius(car.right())+.25f)continue;
        if(along-half<nearest||(key!=UINT32_MAX&&along-half==nearest&&other.key<key)){
            nearest=along-half;key=other.key;
        }
    }
    return key;
}
}
