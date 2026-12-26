// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/infantry/walking.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace bf::bfnav { namespace {
float dot(V3 a,V3 b){return a.x*b.x+a.z*b.z;}
float det(V3 a,V3 b){return a.x*b.z-a.z*b.x;}
float len(V3 a){return std::hypot(a.x,a.z);}
V3 norm(V3 a,V3 fallback={1,0,0}){const auto n=len(a);return n>1e-6f?a/n:fallback;}
V3 flat(V3 a){return {a.x,0,a.z};}
V3 clip(V3 a,float r){const float n=len(a);return n>r?a*(r/n):a;}
// Incremental 2-D linear program: intersection of speed disc and velocity
// half planes. If a plane is violated, optimize on its boundary interval.
bool solve(const std::vector<VelocityPlane>& planes,V3 wanted,float radius,V3& out){
    out=clip(wanted,radius);
    for(size_t i=0;i<planes.size();++i){
        const auto& p=planes[i];if(dot(out-p.point,p.normal)>=-1e-5f)continue;
        const float d=dot(p.point,p.normal);
        const float remaining=radius*radius-d*d;if(remaining<0)return false;
        const V3 origin=p.normal*d,tangent={-p.normal.z,0,p.normal.x};
        float lo=-std::sqrt(remaining),hi=-lo;
        for(size_t j=0;j<i;++j){
            const auto& q=planes[j];const float a=dot(tangent,q.normal),b=dot(q.point-origin,q.normal);
            if(std::fabs(a)<1e-6f){if(b>1e-5f)return false;continue;}
            if(a>0)lo=std::max(lo,b/a);else hi=std::min(hi,b/a);
            if(lo>hi+1e-5f)return false;
        }
        out=origin+tangent*std::clamp(dot(wanted-origin,tangent),lo,std::max(lo,hi));
    }return true;
}
}
OrcaResult orcaVelocity(const Snapshot& world,const Body& self,V3 preferred,float speed,float horizon,float dt,float age){
    OrcaResult out;preferred=flat(preferred);
    if(!(speed>0&&speed<=20&&horizon>.05f&&horizon<=2.5f&&dt>.001f&&dt<=horizon)) {out.feasible=false;return out;}
    const auto velocity=flat(self.velocity);
    // Bound the velocity solver only. The final swept SAT sees every body.
    const auto peers=world.neighbors(self,std::min(40.f,speed*horizon+12.f),age,16);
    out.planes.reserve(peers.size());
    for(const Body* b:peers){
        // Foot agents are discs. Vehicle OBBs remain exact in the final
        // sweep; use their conservative enclosing circles for ORCA planes.
        const auto relative=flat(b->centre+b->velocity*age-self.centre);
        const auto rv=velocity-flat(b->velocity);
        const float r=std::max(self.halfWidth,self.halfLength)+ (b->foot?std::max(b->halfWidth,b->halfLength):std::hypot(b->halfWidth,b->halfLength))+.12f;
        const float d2=dot(relative,relative),r2=r*r;
        V3 direction{},u{};
        if(d2>r2){
            const auto w=rv-relative/horizon;const float w2=dot(w,w),projection=dot(w,relative);
            if(projection<0&&projection*projection>r2*w2){
                const V3 n=norm(w,norm(-relative));direction={n.z,0,-n.x};u=n*(r/horizon-std::sqrt(w2));
            }else{
                const float leg=std::sqrt(std::max(0.f,d2-r2));
                if(det(relative,w)>0)direction={(relative.x*leg-relative.z*r)/d2,0,(relative.x*r+relative.z*leg)/d2};
                else direction={-(relative.x*leg+relative.z*r)/d2,0,-(-relative.x*r+relative.z*leg)/d2};
                u=direction*dot(rv,direction)-rv;
            }
        }else{
            const auto w=rv-relative/dt;const float nlen=len(w);
            const V3 n=norm(w,norm(-relative,self.key<b->key?V3{-1,0,0}:V3{1,0,0}));
            direction={n.z,0,-n.x};u=n*(r/dt-nlen);
        }
        const float responsibility=(self.cooperative&&b->cooperative&&b->foot)?.5f:1.f;
        out.planes.push_back({velocity+u*responsibility,{-direction.z,0,direction.x}});
    }
    out.feasible=solve(out.planes,preferred,speed,out.velocity);
    if(!out.feasible)out.velocity=V3{}; // do not claim an impossible velocity is safe
    return out;
}
}
