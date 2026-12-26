// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/routing/local_repair.hpp"
#include "bfnav/world/geometry.hpp"
#include <array>
#include <cmath>
#include <algorithm>
#include <limits>
#include <queue>

namespace bf::bfnav {
using namespace geometry;
std::optional<V3> repairStep(const Snapshot& world,const Body& self,V3 goal,unsigned budget,const std::function<bool(V3,V3)>& mapClear){
    if(!valid(self)||!finite(goal)||!mapClear||!budget)return {};
    constexpr int half=12,width=2*half+1,count=width*width,root=half*width+half;
    constexpr float step=1.f;
    const V3 origin=self.centre;goal.y=origin.y;
    const auto delta=goal-origin;const float distance=lengthXZ(delta);if(distance<1.f)return {};
    goal=origin+delta*(std::min(distance,10.f)/distance);
    auto at=[&](int i){return origin+V3{float(i%width-half)*step,0,float(i/width-half)*step};};
    auto heuristic=[&](int i){return lengthXZ(at(i)-goal);};
    struct Node{float f,g;int id;bool operator<(const Node& other)const{return f==other.f?id>other.id:f>other.f;}};
    std::array<float,count> cost;cost.fill(std::numeric_limits<float>::infinity());
    std::array<int,count> parent;parent.fill(-1);cost[root]=0;
    std::priority_queue<Node> open;open.push({heuristic(root),0,root});
    int best=root;float bestH=heuristic(root);
    while(budget&&!open.empty()){
        const auto current=open.top();open.pop();if(current.g!=cost[current.id])continue;--budget;
        const float h=heuristic(current.id);if(h<bestH){best=current.id;bestH=h;}if(h<.8f)break;
        for(auto offset:std::array<std::array<int,2>,4>{{{1,0},{-1,0},{0,1},{0,-1}}}){
            const int x=current.id%width+offset[0],z=current.id/width+offset[1];
            if(x<0||z<0||x>=width||z>=width)continue;
            const int next=z*width+x;const float g=current.g+step;if(g>=cost[next])continue;
            const auto a=at(current.id),b=at(next);Body probe=self;probe.centre=a;
            if(!mapClear(a,b)||world.sweep(probe,b-a,.25f,.12f,0,true))continue;
            cost[next]=g;parent[next]=current.id;open.push({g+heuristic(next),g,next});
        }
    }
    if(best==root||heuristic(root)-bestH<.75f)return {};
    // Try the furthest directly clear prefix (<= 4m), not an unverified
    // straight line through the wall between grid waypoints.
    std::vector<int> chain;for(int i=best;i!=root;i=parent[i]){if(i<0)return {};chain.push_back(i);}
    for(int i:chain){const auto p=at(i);if(lengthXZ(p-origin)>4.05f)continue;
        if(mapClear(origin,p)&&!world.sweep(self,p-origin,.7f,.12f,0,true))return p;}
    return {};
}
}
