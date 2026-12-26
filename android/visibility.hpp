// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include <cmath>
#include <algorithm>
namespace mobile {
using namespace bf;
// Draw geometry, not the root origin or physics hull, determines visibility.
// The same box is valid for an instance at any rotation or nonuniform scale.
struct VisualBox {
    V3 low{},high{};
    float billboard=0;
    bool valid=false;
    explicit VisualBox(const Mesh& mesh){
        for(auto& part:mesh.parts)for(auto& v:part.vertices){
            if(!simd::all(simd::isfinite(v.position))||!simd::all(simd::isfinite(v.spriteOffset))){
                valid=false;return;
            }
            if(!valid){low=high=v.position;valid=true;}
            else{low=simd_min(low,v.position);high=simd_max(high,v.position);}
            billboard=std::max(billboard,simd_length(v.spriteOffset));
        }
    }
};
struct ViewVolume {
    V3 eye{};
    struct Plane{V3 normal;float offset,length;};
    std::array<Plane,6> planes{};
    void set(const M4& camera,float tanX,float tanY,float limit){
        eye=camera.columns[3].xyz;
        V3 x=camera.columns[0].xyz,y=camera.columns[1].xyz,z=camera.columns[2].xyz;
        auto plane=[](V3 n,float offset=0){return Plane{n,offset,simd_length(n)};};
        planes={plane(z),plane(-z,limit),plane(z*tanX+x),plane(z*tanX-x),
            plane(z*tanY+y),plane(z*tanY-y)};
    }
    bool intersects(V3 pos,float radius) const{
        auto d=pos-eye;
        for(auto& p:planes)if(simd_dot(p.normal,d)+p.offset+radius*p.length<-.05f)return false;
        return true;
    }
    bool intersects(const VisualBox& box,const M4& pose,V3 scale) const{
        if(!box.valid)return true;
        auto local=(box.high+box.low)*.5f*scale;
        V3 center=(pose*simd_make_float4(local,1)).xyz-eye;
        auto half=(box.high-box.low)*.5f*scale;
        auto a=pose.columns[0].xyz*half.x,b=pose.columns[1].xyz*half.y,c=pose.columns[2].xyz*half.z;
        for(const auto& p:planes){
            float dist=simd_dot(p.normal,center)+p.offset;
            if(dist>=0)continue;
            float projected=std::abs(simd_dot(a,p.normal))+std::abs(simd_dot(b,p.normal))+
                std::abs(simd_dot(c,p.normal))+box.billboard*p.length;
            if(dist+projected<-.05f)return false;
        }
        return true;
    }
};
}