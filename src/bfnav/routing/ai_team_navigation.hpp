// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_path_geometry.hpp"
#include "ai_path_progress.hpp"
#include "ai_path_smoothing.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <unordered_map>

namespace bf::tactics {
// A moving vehicle turning either way is still following an arc. Keep
// stationary pivots and tiny yaw fluctuations out of the progress test.
inline bool roadTurnProgress(float speed,float yawRate){
    return speed>=1.f&&std::fabs(yawRate)>=.1f;
}
// Trace the actual fractional line used by a hull. Truncating two
// endpoints before rasterisation can skip a corner on the inside of a
// bend. Compare crossing distances by cross-multiplication, including
// both neighbours at exact ties. Only inspect a coarse cell once.
inline bool roadGridTrace(const AiCellMap& map,AiMapPoint a,AiMapPoint b){
    const auto& layout=map.layout();
    for(const auto& p:{a,b})
        if(!(p[0]>=0&&p[1]>=0&&p[0]<float(1u<<layout.worldXBits)&&p[1]<float(1u<<layout.worldZBits)))return false;
    const int step=int(1u<<layout.level);
    int x=int(a[0])/step,z=int(a[1])/step;
    const int tx=int(b[0])/step,tz=int(b[1])/step;
    auto open=[&](int u,int v){return map.pixel(uint32_t(u*step),uint32_t(v*step))==0;};
    if(!open(x,z))return false;
    const int sx=x<tx?1:-1,sz=z<tz?1:-1;
    const double dx=std::fabs(double(b[0])-a[0]),dz=std::fabs(double(b[1])-a[1]);
    double nextX=std::fabs(double((x+(sx>0))*step)-a[0])*dz;
    double nextZ=std::fabs(double((z+(sz>0))*step)-a[1])*dx;
    while(x!=tx||z!=tz){
        const bool crossX=x!=tx&&(z==tz||nextX<=nextZ);
        const bool crossZ=z!=tz&&(x==tx||nextZ<=nextX);
        if(crossX&&crossZ&&(!open(x+sx,z)||!open(x,z+sz)))return false;
        if(crossX){x+=sx;nextX+=step*dz;}
        if(crossZ){z+=sz;nextZ+=step*dx;}
        if(!open(x,z))return false;
    }
    return true;
}
// A physics step may leave the pivot a few centimetres beyond the
// edge of a one-pixel lane. Accept only a return to an adjacent open
// cell. The entire remainder must be clear. Never skip a blocked pixel
// between legal endpoints or change the actual world-space position.
inline bool reverseGridTrace(const AiCellMap& map,AiMapPoint from,AiMapPoint to){
    if(roadGridTrace(map,from,to))return true;
    const auto& layout=map.layout();
    for(const auto& p:{from,to})
        if(!(p[0]>=0&&p[1]>=0&&p[0]<float(1u<<layout.worldXBits)&&p[1]<float(1u<<layout.worldZBits)))return false;
    if(!map.pixel(uint32_t(from[0]),uint32_t(from[1]))||map.pixel(uint32_t(to[0]),uint32_t(to[1])))return false;
    const float step=float(1u<<layout.level);
    for(int axis:{0,1}){
        const float edge=std::floor(from[axis]/step)*step;
        const float entry=to[axis]<from[axis]?std::nextafter(edge,-1.f):edge+step;
        if(std::fabs(entry-from[axis])>.20f||(entry-to[axis])*(entry-from[axis])>0.f)continue;
        auto adjacent=from;adjacent[axis]=entry;
        if(roadGridTrace(map,adjacent,to))return true;
    }
    return false;
}
// A route for a vehicle must also clear its shoulders. Test both the
// finest authored mask and the resolution used by the steering controller.
inline bool vehicleLaneOpen(const AiCellMap& fine,const AiCellMap& smooth,
                            AiMapPoint a,AiMapPoint b,float halfWidth){
    if(halfWidth<=0)return originalAiMapTrace(fine,a,b)&&(&fine==&smooth||originalAiMapTrace(smooth,a,b));
    const auto trace=[&](AiMapPoint p,AiMapPoint q){
        return roadGridTrace(fine,p,q)&&(&fine==&smooth||roadGridTrace(smooth,p,q));
    };
    if(!trace(a,b)||!originalAiMapTrace(fine,a,b)||(&fine!=&smooth&&!originalAiMapTrace(smooth,a,b)))return false;
    const float dx=b[0]-a[0],dz=b[1]-a[1],length=std::hypot(dx,dz);
    if(length<.1f)return true;
    for(float side:{-halfWidth,halfWidth}){
        const float x=side*dz/length,z=-side*dx/length;
        if(!trace({a[0]+x,a[1]+z},{b[0]+x,b[1]+z}))return false;
    }
    return true;
}
// After yielding, the old head can be behind the hull while a following
// leg is still clear. Rejoin only the current local path, without changing
// the destination, the strategic layer or an outstanding path search.
inline bool rejoinLane(AiBotPath& path,V3 position,V3 forward,float halfWidth,
                       const AiCellMap& fine,const AiCellMap& smooth,
                       const std::vector<AiLocalRestriction>& restrictions,
                       float minimumAlignment=.25f,const std::function<bool(V3)>& admit={}){
    if((path.phase!=AiBotPathPhase::Local&&path.phase!=AiBotPathPhase::Ready)||
       path.local.size()<2||(path.flags&4u)||halfWidth<=0)return false;
    const AiMapPoint from{position.x,position.z};
    const float minimum=std::max(3.f,2.f*halfWidth);
    float best=-1.f;
    size_t selected=0;
    for(size_t j=1;j<std::min<size_t>(24,path.local.size());++j){
        const auto node=path.local[j];
        const float x=float(node.x)-position.x,z=float(node.z)-position.z;
        const float distance=std::hypot(x,z);
        if(distance<minimum||distance>32.f)continue;
        const float alignment=(x*forward.x+z*forward.z)/distance;
        if(alignment<minimumAlignment)continue;
        const float score=alignment*12.f+std::min(12.f,distance)+float(j)*.25f;
        if(score<=best)continue;
        const AiMapPoint to{float(node.x),float(node.z)};
        if(!vehicleLaneOpen(fine,smooth,from,to,halfWidth)||
           originalAiSmoothingCorridorBlocked(from,to,restrictions))continue;
        selected=j;best=score;
    }
    if(!selected)return false;
    const auto point=path.local[selected];
    if(admit&&!admit(V3{float(point.x),position.y,float(point.z)}))return false;
    const AiMapPosition start{uint32_t(position.x),fine.layout().level,uint32_t(position.z)};
    path.local.erase(path.local.begin(),path.local.begin()+selected);
    path.local.push_front(start);
    path.previous=start;path.advanceOffset=1;path.reached=0;
    return true;
}
// A strategic cell can have up to four disconnected layers. Work backwards
// over the map's actual links, reusing only the *strategic* suffix for units
// with the same destination layer. Local obstacles remain per soldier.
class RouteField {
    struct Node {
        int cost=0;
        AiMapPosition next{};
        bool closed=false;
    };
    struct Open {
        int cost;
        AiMapPosition p;
        bool operator<(const Open& b)const{return cost>b.cost;}
    };
    static uint64_t id(AiMapPosition p){
        return (uint64_t(p.z>>6)<<32)|(uint64_t(p.x>>6)<<2)|p.layer;
    }
    const AiStrategicMap* map;
    AiStrategicSearch edges;
    std::unordered_map<uint64_t,Node> nodes;
    std::priority_queue<Open> queue;
public:
    unsigned last=0;
    RouteField(const AiStrategicMap& m,AiMapPosition goal):map(&m),edges(m,goal,goal,.01f){
        nodes.emplace(id(goal),Node{0,edges.goal()});
        queue.push({0,edges.goal()});
    }
    bool matches(const AiStrategicMap& m,AiMapPosition goal)const{
        return map==&m&&id(edges.goal())==id(goal);
    }
    bool find(AiBotPath& path,unsigned& budget){
        const auto first=id(*path.encodedStart);
        const auto lastCell=id(*path.encodedGoal);
        if(first==lastCell)return false;
        auto start=nodes.find(first);
        while(start==nodes.end()||!start->second.closed){
            if(!budget||queue.empty()||nodes.size()>=2048)return false;
            --budget;
            const auto top=queue.top();queue.pop();
            auto& current=nodes.at(id(top.p));
            if(current.closed||top.cost!=current.cost)continue;
            current.closed=true;
            for(unsigned n=0;n<16;++n){
                const auto s=edges.successor(top.p,n);
                if(!s||s->cost<=0||!originalAiSameStrategicArea(*map,s->position,s->position))continue;
                // Do not invert an asymmetric or disabled mod connection.
                const auto back=edges.successor(s->position,((n&12u)^8u)|top.p.layer);
                if(!back||id(back->position)!=id(top.p))continue;
                const int cost=top.cost+back->cost;
                auto [it,fresh]=nodes.try_emplace(id(s->position));
                auto& to=it->second;
                if(!fresh&&(to.closed||to.cost<=cost))continue;
                to={cost,top.p};queue.push({cost,s->position});
            }
            start=nodes.find(first);
        }
        // Match the local planner's convention. Drop the starting cell and
        // let it navigate directly when the goal is the only remaining cell.
        auto p=start->second.next;
        if(id(p)!=lastCell){
            for(;;){
                path.strategic.push_back(p);
                if(id(p)==lastCell)break;
                p=nodes.at(id(p)).next;
            }
        }
        path.phase=AiBotPathPhase::Local;
        return true;
    }
};
// Share a reverse flood around each frequently used strategic exit.
// Every node is a real walkable pixel in BOTH of the supplied navigation
// maps. Cardinal links preserve one-cell doorways and cannot cut corners.
// Keep one byte of predecessor data per pixel, and only the open frontier.
class Passage {
    const AiCellMap *fine_,*smooth_;
    AiMapPoint goal_;
    int step_,half_,width_,center_;
    std::vector<uint8_t> parent_;
    std::deque<int> front_;
    std::array<int,4> offsets_;
    static constexpr uint8_t wall=255,root=254;
    AiMapPoint point(int index)const{
        return {goal_[0]+float((index%width_-half_)*step_),
                goal_[1]+float((index/width_-half_)*step_)};
    }
    bool legal(AiMapPoint p)const{
        const auto& l=fine_->layout();
        if(!(p[0]>=0&&p[1]>=0&&p[0]<float(1u<<l.worldXBits)&&p[1]<float(1u<<l.worldZBits)))return false;
        const auto x=uint32_t(p[0]),z=uint32_t(p[1]);
        return fine_->pixel(x,z)==0&&(fine_==smooth_||smooth_->pixel(x,z)==0);
    }
    bool clear(AiMapPoint a,AiMapPoint b)const{
        return originalAiMapTrace(*fine_,a,b)&&(fine_==smooth_||originalAiMapTrace(*smooth_,a,b));
    }
    bool expand(int index,unsigned& budget){
        unsigned limit=std::min(budget,768u);
        while(!parent_[index]&&limit&&!front_.empty()){
            --limit;--budget;
            const auto here=front_.front();front_.pop_front();
            for(int j=0;j<4;++j){
                int next=here+offsets_[j];
                if(parent_[next])continue; // Includes the permanent border.
                if(!legal(point(next))){parent_[next]=wall;continue;}
                parent_[next]=uint8_t(j+1);front_.push_back(next);
            }
        }
        return parent_[index]&&parent_[index]!=wall;
    }
public:
    unsigned last=0;
    Passage(AiMapPoint to,const AiCellMap& m,const AiCellMap& s)
        :fine_(&m),smooth_(&s),goal_(to),step_(1<<std::min(m.layout().level,s.layout().level)),
         half_(1+144/step_),width_(2*half_+1),center_(width_*width_/2),
         parent_(size_t(width_)*width_),offsets_{1,width_,-1,-width_}{
        for(int i=0;i<width_;++i){
            parent_[i]=parent_[(width_-1)*width_+i]=wall;
            parent_[i*width_]=parent_[(i+1)*width_-1]=wall;
        }
        if(legal(to)){parent_[center_]=root;front_.push_back(center_);}
    }
    bool matches(AiMapPoint to,const AiCellMap& m,const AiCellMap& s,bool nearby=false)const{
        if(fine_!=&m||smooth_!=&s)return false;
        return goal_==to||(nearby&&std::fabs(to[0]-goal_[0])<9.f&&std::fabs(to[1]-goal_[1])<9.f&&clear(goal_,to));
    }
    // Construct in scratch storage. A failed or unfinished query leaves
    // the caller's current path, A* allocation and destination intact.
    bool route(AiMapPoint from,unsigned& budget,std::deque<AiMapPosition>& points) {
        if(!legal(from))return false;
        const auto x=int(from[0])/step_-int(goal_[0])/step_+half_;
        const auto z=int(from[1])/step_-int(goal_[1])/step_+half_;
        if(x<1||z<1||x>=width_-1||z>=width_-1)return false;
        int k=z*width_+x;
        if(!expand(k,budget))return false;
        // Compact the cardinal chain into short, fully traced pieces.
        // The local controller still checks the live obstacle corridors.
        std::array<int,321> chain;
        int size=0;
        for(;;){
            if(size==int(chain.size()))return false;
            chain[size++]=k;
            if(k==center_)break;
            const unsigned d=parent_[k];
            if(d<1||d>4)return false;
            k-=offsets_[d-1];
        }
        std::array<AiMapPosition,321> result;
        int count=0;
        for(int i=0;i<size;){
            int next=std::min(i+9,size-1);
            while(next>=i&&!clear(from,point(chain[next])))--next;
            if(next<i)return false;
            from=point(chain[next]);
            result[count++]={uint32_t(from[0]),fine_->layout().level,uint32_t(from[1])};
            i=next+1;
        }
        points.insert(points.end(),result.begin(),result.begin()+count);
        return true;
    }
};

}
