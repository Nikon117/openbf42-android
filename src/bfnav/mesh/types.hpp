// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include <vector>

namespace bf::bfnav::mesh {
struct Profile {
    float radius,height,climb,slope,depth;
    bool vehicle;
    bool smallHull=false;
    bool detailed()const{return !vehicle||smallHull;}
};
struct Request {V3 from,to;bool horizontalGoal=false;};
enum class State : int {NoStart,NoGoal,Partial,Exhausted,CrossedMask,WithinMask};
struct Answer {
    State status=State::NoStart;
    int polys=0,corners=0;
    uint64_t trace=0;
    bool rerouted=false,selectedLayer=false;
    std::vector<V3> route;
    bool operator==(const Answer& x)const{
        if(selectedLayer!=x.selectedLayer||rerouted!=x.rerouted||status!=x.status||trace!=x.trace||polys!=x.polys||corners!=x.corners||route.size()!=x.route.size())return false;
        for(size_t i=0;i<route.size();++i)
            if(simd_length_squared(route[i]-x.route[i])!=0)return false;
        return true;
    }
};
}
