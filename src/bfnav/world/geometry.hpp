// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/world/bfnav_world.hpp"

namespace bf::bfnav::geometry {
inline float dot(V3 a,V3 b){return simd_dot(a,b);}
inline float lengthXZ(V3 p){return std::hypot(p.x,p.z);}
inline bool finite(V3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);}
inline bool valid(const Body& b){
    return b.key&&finite(b.centre)&&finite(b.forward)&&finite(b.velocity)&&
           std::fabs(b.centre.x)<1.e6f&&std::fabs(b.centre.z)<1.e6f&&
           std::fabs(b.centre.y)<1.e6f&&simd_length_squared(b.velocity)<1.e6f&&
           std::isfinite(b.halfWidth)&&std::isfinite(b.halfLength)&&std::isfinite(b.halfHeight)&&
           b.halfWidth>0&&b.halfLength>0&&b.halfHeight>0&&
           b.halfWidth<1000&&b.halfLength<1000&&b.halfHeight<1000;
}
}
