// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include "collision_transform.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace bf {
// Some occupied LODs contain a finite panel in front of the eye. Other LODs
// contain an entire cab, an open windscreen, or just a moving part. Find the
// actual outside edges of a panel in the current camera, not its AABB. Two
// independent apertures in one mesh can be in front of different eye points.
struct VehicleViewFrame {
    const MeshPart* material=nullptr;
    MeshPart sides;
    explicit operator bool() const {return material!=nullptr;}
};
inline VehicleViewFrame vehicleViewFrame(const Mesh& mesh,const M4& eyeSpace,float tanY,float tanX,
        bool allowSleeve=false){
    VehicleViewFrame result;
    if(!(tanY>0&&tanX>0))return result;
    // A row of narrow struts can have the same silhouette as a rail.
    // Intersect the material a little inboard of each rail with a vertical
    // plane through the eye. The projected intervals must cover the height.
    auto solid=[&](const MeshPart& part,float slope,bool inclined=false){
        std::vector<std::pair<float,float>> spans;
        for(size_t i=0;i+2<part.indices.size();i+=3){
            V3 t[3];
            for(int j=0;j<3;++j)t[j]=originalTransformPoint(eyeSpace,part.vertices[part.indices[i+j]].position);
            const auto normal=simd_cross(t[1]-t[0],t[2]-t[0]);
            if(inclined){
                if(!part.twoSided&&simd_dot(normal,t[0])>=0)continue;
            }else if(normal.z>=0||normal.z*normal.z<.5f*simd_dot(normal,normal))continue;
            float low=1,high=-1;
            for(int j=0;j<3;++j){
                const auto a=t[j],b=t[(j+1)%3];
                float left=a.x-a.z*slope,right=b.x-b.z*slope;
                if((left<0)==(right<0))continue;
                auto point=a+(b-a)*(left/(left-right));
                if(point.z<=.05f||point.z>.65f)continue;
                float y=point.y/(tanY*point.z);
                low=std::min(low,y);high=std::max(high,y);
            }
            if(high>low)spans.emplace_back(low,high);
        }
        std::sort(spans.begin(),spans.end());
        float top=-.98f;
        for(auto [lo,hi]:spans){
            if(lo>top+.002f)break;
            top=std::max(top,hi);
        }
        return top>=.98f;
    };
    struct Edge {
        uint32_t start,end;
        float low,high,extent,depth;
    };
    std::array<std::vector<Edge>,2> edges;
    float best=0;
    for(const auto& part:mesh.parts){
        if(part.transparent||!part.depthWrite||part.indices.empty())continue;
        // An entire body surrounding the observer can also have a pair
        // of A-pillars. It must still depth-test with the wheel and seats.
        // An inset dual window can legitimately extend behind the second eye.
        const bool enclosesCab=std::any_of(part.vertices.begin(),part.vertices.end(),[&](const auto& v){
            return originalTransformPoint(eyeSpace,v.position).z<-.98f;
        });
        if(enclosesCab)continue;
        // A flared eyepiece has no exposed vertical rails. The sides extend
        // back to the eye plane. Check their actual angular coverage rather
        // than mistaking an incomplete front ring for a missing overlay.
        if(allowSleeve&&simd_length_squared(eyeSpace.columns[3].xyz)<.0004f){
            float lo=INFINITY,hi=-INFINITY;
            for(const auto& v:part.vertices){
                const float z=originalTransformPoint(eyeSpace,v.position).z;
                lo=std::min(lo,z);hi=std::max(hi,z);
            }
            const auto x=std::max(1.2f*tanY,.97f*tanX);
            if(lo>=-.05f&&lo<.05f&&hi>.05f&&hi<=.65f&&
               solid(part,-x,true)&&solid(part,x,true)&&
               solid(part,-1.15f*tanY,true)&&solid(part,1.15f*tanY,true)){
                result.material=&part;
                return result;
            }
        }
        for(auto& list:edges)list.clear();
        for(size_t k=0;k+2<part.indices.size();k+=3){
            V3 points[3];
            for(int v=0;v<3;++v)
                points[v]=originalTransformPoint(eyeSpace,part.vertices[part.indices[k+v]].position);
            for(int a=0;a<3;++a){
                const int b=(a+1)%3;
                auto u=points[a],v=points[b];
                // An outer rail of an inset panel, within arm's length of
                // the camera. Ignore faces behind this view and far scenery.
                if(std::min(u.z,v.z)<=.05f||std::max(u.z,v.z)>.65f)continue;
                float x0=u.x/(u.z*tanY),x1=v.x/(v.z*tanY);
                float y0=u.y/(u.z*tanY),y1=v.y/(v.z*tanY);
                if(x0*x1<=0||std::min(std::abs(x0),std::abs(x1))<1.30f||
                   std::max(std::abs(x0),std::abs(x1))>5.f||
                   std::abs(y0-y1)<.02f||std::abs(x0-x1)>.08f*std::abs(y0-y1))continue;
                // StandardMesh is front-facing clockwise in the projected
                // view. Left and right borders therefore run opposite ways.
                if((x0>0)==(y1>y0))continue;
                const auto q=points[(b+1)%3];
                if(simd_dot(simd_cross(v-u,q-u),u)>=0)continue;
                edges[x0>0].push_back({part.indices[k+a],part.indices[k+b],
                    std::min(y0,y1),std::max(y0,y1),std::abs((x0+x1)*.5f),(u.z+v.z)*.5f});
            }
        }
        // A vertical edge may be split across several triangles. A dashboard
        // post ending half way up the screen does not close a viewport.
        std::array<std::vector<Edge>,2> rails;
        for(size_t side=0;side<2;++side){
            auto& candidates=edges[side];
            std::sort(candidates.begin(),candidates.end(),[](auto& a,auto& b){return a.extent>b.extent;});
            for(const auto& first:candidates){
                const float limit=first.extent>tanX/tanY+.16f?.92f:.99f;
                if(first.low>-limit||first.high<-limit)continue;
                std::vector<Edge> run{first};
                while(run.back().high<limit){
                    auto next=std::find_if(candidates.begin(),candidates.end(),[&](auto& e){
                        return std::abs(e.extent-first.extent)<.08f&&std::abs(e.depth-first.depth)<.015f&&
                               e.low<=run.back().high+.001f&&e.high>run.back().high+.001f;
                    });
                    if(next==candidates.end())break;
                    run.push_back(*next);
                }
                if(run.back().high>=limit){rails[side]=std::move(run);break;}
            }
            if(rails[side].empty())break;
        }
        if(rails[0].empty()||rails[1].empty())continue;
        const auto& left=rails[0].front();const auto& right=rails[1].front();
        const auto cover=std::min(left.extent,right.extent);
        if(cover<=best||std::abs(left.depth-right.depth)>.08f)continue;
        if(!solid(part,-.90f*left.extent*tanY)||!solid(part,.90f*right.extent*tanY))continue;
        best=cover;
        result.material=&part;
        auto& fill=result.sides;
        fill.vertices.clear();fill.indices.clear();fill.lighting=part.lighting;
        fill.alphaTest=part.alphaTest;fill.alphaTestRef=part.alphaTestRef;
        fill.twoSided=true;
        // Copy only the boundary samples. Side strips continue the edge
        // texel in the original eye plane. Turn the strips at the corners
        // so a rotated camera cannot expose the unmodelled back of a panel.
        auto shifted=[](MeshVertex v,float dx,float dy){
            v.spriteOffset+=V2{dx,dy};return v;
        };
        auto strip=[&](MeshVertex a,MeshVertex b,float dx,float dy){
            const auto start=uint32_t(fill.vertices.size());
            fill.vertices.insert(fill.vertices.end(),{a,b,shifted(b,dx,dy),shifted(a,dx,dy)});
            fill.indices.insert(fill.indices.end(),{start,start+1,start+2,start,start+2,start+3});
        };
        const auto& vertices=part.vertices;
        const float width=.65f*tanX+.04f,height=.65f*tanY+.04f;
        for(size_t side=0;side<2;++side){
            const float dx=side?width:-width;
            for(const auto& edge:rails[side])
                strip(vertices[edge.start],vertices[edge.end],dx,0);
        }
        for(bool upper:{false,true}){
            const auto& l=upper?rails[0].back():rails[0].front();
            const auto& r=upper?rails[1].back():rails[1].front();
            const auto& a=vertices[upper?l.end:l.start];
            const auto& b=vertices[upper?r.start:r.end];
            const float dy=upper?height:-height;
            strip(a,shifted(a,-width,0),0,dy);
            strip(b,shifted(b, width,0),0,dy);
            // Short slanted rails in a deeper cab can end on another
            // surface. Never stretch an edge across its visible interior.
            if(upper?std::min(l.high,r.high)>=1.f:std::max(l.low,r.low)<=-1.f)
                strip(a,b,0,dy);
        }
    }
    // Some guns carry only the optical ring. A centred, shallow model
    // strictly in front of the eye, extending around the sight axis, can
    // display its authored cut-outs without inventing borders for the gaps.
    if(!result&&allowSleeve&&simd_length_squared(eyeSpace.columns[3].xyz)<.0004f){
        V3 lo{INFINITY,INFINITY,INFINITY},hi=-lo;
        const MeshPart* face=nullptr;
        for(const auto& part:mesh.parts)if(!part.indices.empty()){
            if(!face)face=&part;
            for(const auto& v:part.vertices){
                const auto p=originalTransformPoint(eyeSpace,v.position);
                lo=simd_min(lo,p);hi=simd_max(hi,p);
            }
        }
        if(face&&lo.z>=-.05f&&hi.z>.05f&&hi.z<=.65f&&
           lo.x<-.02f&&lo.y<-.02f&&hi.x>.02f&&hi.y>.02f&&
           std::max({hi.x,hi.y,-lo.x,-lo.y})<.85f)result.material=face;
    }
    return result;
}
}