// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/world/geometry.hpp"
#include "bfnav/routing/bfnav_surface.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace bf::bfnav { namespace {
using namespace geometry;
float radius(const Body& b,V3 axis){return b.halfWidth*std::fabs(dot(b.right(),axis))+b.halfLength*std::fabs(dot(b.forward,axis))+b.halfHeight*std::fabs(axis.y);}
float bound(const Body& b){return std::hypot(b.halfWidth,b.halfLength);}
uint64_t cellKey(int x,int z){return (uint64_t(uint32_t(x))<<32)|uint32_t(z);}
struct Cells{int x0,x1,z0,z1;};
Cells cells(const Body& b,V3 travel,float size,float margin=0){
    const float r=bound(b)+margin;
    auto c=[&](float x){return int(std::floor(double(x)/size));};
    return {c(std::min(b.centre.x,b.centre.x+travel.x)-r),c(std::max(b.centre.x,b.centre.x+travel.x)+r),
            c(std::min(b.centre.z,b.centre.z+travel.z)-r),c(std::max(b.centre.z,b.centre.z+travel.z)+r)};
}
V3 rotated(V3 f,float angle){float c=std::cos(angle),s=std::sin(angle);return {f.x*c+f.z*s,0,f.z*c-f.x*s};}
// The start is in the snapshot's time domain, not the current wall clock.
std::optional<float> swept(const Body& a,const Body& b,V3 travel,float dt,float margin,float start){
    const V3 delta=b.centre+b.velocity*start-a.centre;
    const V3 relative=b.velocity*dt-travel;
    float enter=0,leave=1,shallow=std::numeric_limits<float>::infinity();
    bool separating=false,overlap=true,tangent=false;
    for(V3 axis:{a.forward,a.right(),b.forward,b.right(),V3{0,1,0}}){
        const float span=radius(a,axis)+radius(b,axis)+(axis.y==0?margin:0.f);
        const float at=dot(delta,axis),v=dot(relative,axis),depth=span-std::fabs(at);
        if(depth<0)overlap=false;
        // A horizontal escape cannot increase the vertical gap. Use the
        // nearest horizontal face even on a low vehicle or a prone actor.
        if(axis.y==0&&depth<=shallow+1.e-4f){
            if(depth<shallow-1.e-4f)separating=tangent=false;
            shallow=std::min(shallow,depth);
            if(at*v>=0&&std::fabs(v)>1.e-4f)separating=true;
            if(std::fabs(v)<=1.e-4f)tangent=true;
        }
        if(std::fabs(v)<1.e-6f){if(depth<0)return {};continue;}
        const float t0=(-span-at)/v,t1=(span-at)/v;
        enter=std::max(enter,std::min(t0,t1));leave=std::min(leave,std::max(t0,t1));
        if(enter>leave)return {};
    }
    if(overlap){
        // A flanking body already abreast of the rear axle need not
        // brake a departure parallel to the nearest face. Never allow a
        // closing move across that face or through the other centre.
        const float apart=delta.x*relative.x+delta.z*relative.z;
        if(separating||(tangent&&apart>.001f))return {};
        // Interlocked corners can close on a lateral box axis even as
        // one vehicle pulls away along its longitudinal axis. Only allow
        // this low-speed separation for already touching friendly hulls.
        if(a.mobileVehicle&&b.mobileVehicle&&a.team&&a.team==b.team&&
           !a.air&&!b.air&&!a.naval&&!b.naval&&apart>.001f&&
           lengthXZ(a.velocity)<1.7f&&lengthXZ(b.velocity)<1.7f){
            const float along=dot(delta,a.forward),motion=dot(travel,a.forward);
            if(std::fabs(along)>.5f*lengthXZ(delta)&&along*motion<-.001f&&
               along*dot(relative,a.forward)>.001f&&std::fabs(dot(travel,a.right()))<.12f*std::fabs(motion))
                return {};
        }
        if(delta.y*relative.y>0&&std::fabs(relative.y)>.001f&&
           a.halfHeight+b.halfHeight-std::fabs(delta.y)<=shallow)return {};
    }
    return enter*dt;
}
}
Snapshot::Snapshot(std::vector<Body> bodies){
    bodies_.reserve(bodies.size());first_.reserve(bodies.size());byKey_.reserve(bodies.size());
    for(auto body:bodies){
        if(!valid(body)||byKey_.count(body.key))continue;
        const float len=lengthXZ(body.forward);
        body.forward=len>.001f?V3{body.forward.x/len,0,body.forward.z/len}:V3{0,0,1};
        const auto index=bodies_.size();byKey_.emplace(body.key,index);bodies_.push_back(body);
        if(body.assembly&&body.assembly!=body.key)loads_[body.assembly].push_back(index);
        const auto c=cells(body,body.velocity*prediction,cellSize,.5f);
        first_.push_back({c.x0,c.z0});
        if(int64_t(c.x1-c.x0+1)*(c.z1-c.z0+1)>256){wide_.push_back(index);continue;}
        for(int x=c.x0;x<=c.x1;++x)for(int z=c.z0;z<=c.z1;++z)grid_[cellKey(x,z)].push_back(index);
    }
    for(const auto& [key,loads]:loads_)if(const auto* carrier=find(key)){
        for(auto i:loads){
            bodies_[i].team=carrier->team;
            bodies_[i].mobileVehicle=carrier->mobileVehicle;
            bodies_[i].occupied|=carrier->occupied;
        }
    }
}
const Body* Snapshot::find(ObjectKey key) const{
    const auto i=byKey_.find(key);return i==byKey_.end()?nullptr:&bodies_[i->second];
}
template<class Visitor> bool Snapshot::visit(const Body& b,V3 displacement,Visitor&& visitBody) const{
    const auto c=cells(b,displacement,cellSize,2.f);
    if(int64_t(c.x1-c.x0+1)*(c.z1-c.z0+1)>256){
        for(const auto& body:bodies_)if(visitBody(body))return true;
        return false;
    }
    for(auto i:wide_)if(visitBody(bodies_[i]))return true;
    // Both memberships are integer rectangles. Their intersection has
    // exactly one lower-left cell, even across the world origin. Visiting
    // only that cell requires neither scratch allocations nor mutable marks.
    for(int x=c.x0;x<=c.x1;++x)for(int z=c.z0;z<=c.z1;++z){
        auto it=grid_.find(cellKey(x,z));
        if(it==grid_.end())continue;
        for(auto i:it->second){
            if(x!=std::max(c.x0,first_[i].x)||z!=std::max(c.z0,first_[i].z))continue;
            if(visitBody(bodies_[i]))return true;
        }
    }
    return false;
}
// Share the published spatial index. Count physical driver seats only,
// excluding neutral vehicles, mounts, aircraft, ships and deck cargo.
unsigned Snapshot::friendlyDrivers(V3 pos,int side,float range,unsigned limit) const {
    if(!limit||side<=0||!finite(pos)||!(range>0&&range<=200))return 0;
    Body search;
    search.centre=pos;
    search.halfWidth=search.halfLength=range;
    unsigned n=0;
    visit(search,{},[&](const Body& p){
        if(p.occupied&&p.team==side&&p.mobileVehicle&&!p.air&&!p.naval&&
           (!p.assembly||p.assembly==p.key)&&simd_length_squared(p.centre-pos)<range*range)++n;
        return n>=limit;
    });
    return n;
}
Snapshot::Support Snapshot::support(ObjectKey owner,V3 position,int team,V3 towards)const{
    Support s;
    if(!owner||team<=0||!finite(position)||!finite(towards))return s;
    const auto* own=find(owner);
    if(!own||own->team!=team)return s;
    constexpr float outer=42.f,inner=22.f;
    Body search;
    search.centre=position;search.halfWidth=search.halfLength=outer;
    const float axis=lengthXZ(towards);
    visit(search,{},[&](const Body& p){
        if(p.team!=team||own->sameVehicle(p)||p.air||p.naval)return false;
        const auto d=p.centre-position;
        const float r2=simd_length_squared(d);
        if(p.foot){
            if(r2>=inner*inner||std::fabs(d.y)>3.f)return false;
            ++s.soldiers;
            if(p.wounded)++s.injured;
            if(axis>1.f&&p.cooperative&&
               p.velocity.x*towards.x+p.velocity.z*towards.z>.6f*axis)++s.advancing;
        }else if(p.occupied&&p.mobileVehicle&&(!p.assembly||p.assembly==p.key)&&r2<outer*outer){
            ++s.drivers;
            if(p.cooperative&&p.settled&&std::fabs(d.y)<3.5f)++s.queued;
        }
        return false;
    });
    return s;
}
std::optional<Hit> Snapshot::sweep(const Body& self,V3 displacement,float duration,float margin,float startTime,bool settledOnly,ObjectKey contact) const{
    if(!valid(self)||!finite(displacement)||simd_length_squared(displacement)>1.e8f||!(duration>=0&&duration<=prediction&&startTime>=0&&startTime+duration<=prediction+.001f)||!(margin>=0&&margin<=2.f))return {};
    std::optional<Hit> best;
    visit(self,displacement,[&](const Body& peer){
        if(self.sameVehicle(peer)||self.pass(peer)||peer.key==contact||(self.foot&&peer.walkableDeck)||(settledOnly&&!peer.settled))return false;
        auto t=swept(self,peer,displacement,duration,margin,startTime);
        if(t&&(!best||*t<best->time||(*t==best->time&&peer.key<best->key)))best=Hit{peer.key,*t,peer.settled};
        return false;
    });
    return best;
}
void Snapshot::parkedEdges(const Body& self,float reach,RoadWalls& walls)const{
    if(!valid(self)||self.foot||!(reach>0&&reach<=64.f))return;
    Body search=self;search.halfLength+=reach;
    visit(search,{},[&](const Body& other){
        if(other.foot||other.occupied||other.cooperative||!other.settled||
           self.sameVehicle(other)||self.pass(other))return false;
        const auto d=other.centre-self.centre;
        if(std::fabs(d.y)>=self.halfHeight+other.halfHeight||lengthXZ(d)>reach+bound(other))return false;
        // An overlapping pair needs the separating-axis escape rules in
        // sweep(). A solid outline around the driver would block departure.
        if(swept(self,other,{},0,.08f,0))return false;
        const auto f=other.forward*other.halfLength,r=other.right()*other.halfWidth;
        const auto a=other.centre+f,b=other.centre-f;
        walls.edges.push_back({a-r,a+r});walls.edges.push_back({a+r,b+r});
        walls.edges.push_back({b+r,b-r});walls.edges.push_back({b-r,a-r});
        return false;
    });
}
bool Snapshot::nearby(const Body& b,float radius) const{
    if(!valid(b)||!(radius>=0&&radius<=100))return false;
    Body search=b;search.halfWidth+=radius;search.halfLength+=radius;
    return visit(search,{},[&](const Body& peer){
        if(b.sameVehicle(peer)||(b.foot&&peer.walkableDeck))return false;
        if(std::fabs(peer.centre.y-b.centre.y)>=peer.halfHeight+b.halfHeight+.15f)return false;
        const V3 delta=peer.centre-b.centre,relative=peer.velocity-b.velocity;
        const float speed2=relative.x*relative.x+relative.z*relative.z;
        const float when=speed2>.01f?std::clamp(-(delta.x*relative.x+delta.z*relative.z)/speed2,0.f,1.2f):0.f;
        return lengthXZ(delta+relative*when)<=radius+bound(b)+bound(peer);
    });
}
std::vector<const Body*> Snapshot::neighbors(const Body& b,float range,float age,size_t limit) const{
    std::vector<const Body*> result;
    if(!limit||!valid(b)||!(range>=0&&range<=200&&age>=0&&age<=prediction))return result;
    struct Neighbor {float distance;const Body* body;};
    std::vector<Neighbor> ranked;
    ranked.reserve(std::min<size_t>(limit,32));
    Body search=b;search.halfWidth+=range;search.halfLength+=range;
    const float radius=range+bound(b);
    auto nearer=[](const Neighbor& a,const Neighbor& c){
        return a.distance!=c.distance?a.distance<c.distance:a.body->key<c.body->key;
    };
    visit(search,{},[&](const Body& p){
        if(b.sameVehicle(p)||(b.foot&&p.walkableDeck))return false;
        const auto d=p.centre+p.velocity*age-b.centre;
        if(std::fabs(d.y)>p.halfHeight+b.halfHeight+.2f)return false;
        const float distance=lengthXZ(d);
        if(distance>radius+bound(p))return false;
        const Neighbor item{distance,&p};
        if(ranked.size()<limit){
            ranked.push_back(item);
            if(ranked.size()==limit)std::make_heap(ranked.begin(),ranked.end(),nearer);
        }else if(nearer(item,ranked.front())){
            std::pop_heap(ranked.begin(),ranked.end(),nearer);
            ranked.back()=item;
            std::push_heap(ranked.begin(),ranked.end(),nearer);
        }
        return false;
    });
    std::sort(ranked.begin(),ranked.end(),nearer);
    result.reserve(ranked.size());
    for(const auto& p:ranked)result.push_back(p.body);
    return result;
}
std::optional<Hit> Snapshot::vehicleRisk(const Body& b,float speed,float turnRate,float horizon,float margin,float snapshotAge,ObjectKey contact) const{
    if(!valid(b)||!std::isfinite(speed)||!std::isfinite(turnRate)||!(horizon>0&&snapshotAge>=0&&snapshotAge+horizon<=prediction))return {};
    const unsigned count=std::max(1u,unsigned(std::ceil(horizon/.18f)));
    const float dt=horizon/count;
    Body here=b;
    const auto loads=loads_.find(b.key);
    const auto* original=loads!=loads_.end()?find(b.key):nullptr;
    for(unsigned i=0;i<count;++i){
        const float angle=turnRate*dt;const V3 travel=rotated(here.forward,angle*.5f)*(speed*dt);
        const float rotationMargin=std::min(2.f,margin+bound(here)*std::fabs(angle));
        auto hit=sweep(here,travel,dt,rotationMargin,snapshotAge+i*dt,false,contact);
        if(hit&&rotationMargin-margin>.09f){
            // A coarse angular bound can touch a neighbouring lane even
            // on an arc turning away. Refine only that interval, retaining
            // a conservative swept margin for each shorter subarc.
            const int steps=std::clamp(int(std::ceil((rotationMargin-margin)/.09f)),2,6);
            Body sub=here;
            const float step=dt/steps,angleStep=angle/steps;
            const float pad=margin+(rotationMargin-margin)/steps;
            hit.reset();
            for(int n=0;n<steps;++n){
                const V3 delta=rotated(sub.forward,.5f*angleStep)*(speed*step);
                if(auto refined=sweep(sub,delta,step,pad,snapshotAge+i*dt+n*step,false,contact)){
                    hit=refined;hit->time+=n*step;
                    break;
                }
                sub.centre+=delta;sub.forward=rotated(sub.forward,angleStep);
            }
        }
        if(original){
            // Held loads follow the carrier arc, including the swept
            // outer corner. They are still obstacles to other actors.
            for(auto idx:loads->second){
                auto part=bodies_[idx];part.advancing=here.advancing;part.team=here.team;
                const V3 offset=part.centre-original->centre;
                const float yaw=std::atan2(original->forward.z*here.forward.x-original->forward.x*here.forward.z,
                    dot(original->forward,here.forward));
                const V3 arm=rotated(offset,yaw);
                part.forward=rotated(part.forward,yaw);
                part.centre=here.centre+arm;
                const auto step=travel+rotated(arm,angle)-arm;
                const float pad=std::min(2.f,margin+bound(part)*std::fabs(angle));
                auto risk=sweep(part,step,dt,pad,snapshotAge+i*dt,false,contact);
                if(risk&&(!hit||risk->time<hit->time))hit=risk;
            }
        }
        if(hit){hit->time+=i*dt;return hit;}
        here.centre+=travel;here.forward=rotated(here.forward,angle);
    }return {};
}
std::vector<Body> ObstacleTracker::update(std::vector<Body> bodies,float now){
    // Map entries survive only adjacent snapshots; a destroyed/reused object
    // never leaves a permanent obstacle behind. Unknown generation IDs are
    // never trusted for long-lived settle state.
    std::unordered_map<ObjectKey,State> next;
    next.reserve(bodies.size());
    for(auto& b:bodies){
        if(!valid(b)||b.foot||b.generation==UINT32_MAX)continue;
        State state{b.centre,b.forward,b.generation,now,now};
        const auto old=records_.find(b.key);
        const bool slow=lengthXZ(b.velocity)<.25f&&std::fabs(b.velocity.y)<.25f;
        if(slow&&old!=records_.end()&&old->second.generation==b.generation&&now>=old->second.last&&now-old->second.last<.35f&&
           simd_length_squared(b.centre-old->second.centre)<.04f&&dot(b.forward,old->second.forward)>.995f){
            state.since=old->second.since;state.centre=old->second.centre;state.forward=old->second.forward;
        }
        b.settled=slow&&now-state.since>=2.f;
        next.emplace(b.key,state);
    }records_=std::move(next);return bodies;
}
}
