// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_path_geometry.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace bf::tactics {
// Small immutable list for a strategic area whose default order position
// is outside the current unit's movement mask. A legal authored order
// never enters this search. Cache the local candidates, not the decision.
class AreaApproaches {
    struct Entry {AiMapPoint point{};float cost=0;bool valid=false;};
    std::array<Entry,16> exits_{};
public:
    AreaApproaches(const AiCellMap& grid,AiMapPoint center,float range){
        const auto& l=grid.layout();
        const float step=float(1u<<l.level);
        const float endX=float(1u<<l.worldXBits),endZ=float(1u<<l.worldZBits);
        if(!(center[0]>=0&&center[1]>=0&&center[0]<endX&&center[1]<endZ&&range>0))return;
        const auto open=[&](float x,float z){
            return x>=0&&z>=0&&x<endX&&z<endZ&&!grid.pixel(uint32_t(x),uint32_t(z));
        };
        const float x0=(std::floor(center[0]/step)+.5f)*step;
        const float z0=(std::floor(center[1]/step)+.5f)*step;
        const int radius=int(std::ceil(std::min(64.f,range)/step));
        for(int dz=-radius;dz<=radius;++dz)for(int dx=-radius;dx<=radius;++dx){
            const float x=x0+dx*step,z=z0+dz*step;
            const float ax=x-center[0],az=z-center[1];
            const float square=ax*ax+az*az;
            if(square>range*range||!open(x,z))continue;
            const int adjacent=int(open(x-step,z))+int(open(x+step,z))+int(open(x,z-step))+int(open(x,z+step));
            if(!adjacent)continue;
            const float distance=std::sqrt(square);
            // Prefer some steering room to the very last open boundary.
            const float cost=distance+float(4-adjacent)*std::min(2.f,1.4f*step);
            const int sector=int((std::atan2(az,ax)+3.14159265f)*2.54647909f)&15;
            auto& best=exits_[size_t(sector)];
            if(!best.valid||cost<best.cost)best={{x,z},cost,true};
        }
    }
    template<class Reachable>
    std::optional<AiMapPoint> select(AiMapPoint from,Reachable reachable)const{
        std::array<std::pair<float,unsigned>,16> ranked{};
        size_t count=0;
        for(unsigned i=0;i<exits_.size();++i){
            const auto& e=exits_[i];
            if(!e.valid)continue;
            const auto d=std::hypot(from[0]-e.point[0],from[1]-e.point[1]);
            ranked[count++]={e.cost+.32f*d,i};
        }
        std::sort(ranked.begin(),ranked.begin()+count);
        for(size_t i=0;i<count;++i){
            const auto candidate=exits_[ranked[i].second].point;
            if(reachable(candidate))return candidate;
        }
        return {};
    }
};
}
