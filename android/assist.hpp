// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace mobile {
using namespace bf;
// Signed angular offsets in degrees. Positive X looks right, positive Y down.
inline std::optional<V2> aimError(const M4& camera,V3 point,float reach){
    V3 d=point-camera.columns[3].xyz;
    const float forward=simd_dot(d,camera.columns[2].xyz);
    if(!(forward>.6f&&simd_length_squared(d)<=reach*reach))return {};
    float x=simd_dot(d,camera.columns[0].xyz),y=simd_dot(d,camera.columns[1].xyz);
    return V2{std::atan2(x,forward),-std::atan2(y,std::sqrt(x*x+forward*forward))}*57.29577951f;
}
// Apply to the 30 Hz input sample, never directly to actor poses. Preserve
// intentional flicks and immediately release when the player pulls away.
inline V2 assistedDelta(V2 delta,V2 error,float strength,float radius,bool engaged){
    float drift=simd_length(delta),gap=simd_length(error);
    if(!(strength>0&&gap<radius)||(!engaged&&drift<.025f)||drift>4.f)return delta;
    float toward=simd_dot(delta,error);
    if(toward<-.04f*std::max(.1f,gap))return delta;
    float weight=strength*(1.f-gap*gap/(radius*radius))*std::min(1.f,(4.f-drift)/2.f);
    V2 slowed=delta*(1.f-.42f*weight);
    V2 pull=(error-slowed)*weight*(engaged?.29f:.11f);
    float cap=(engaged?.70f:.27f)*strength;
    float length=simd_length(pull);
    if(length>cap)pull*=cap/length;
    return slowed+pull;
}
}
