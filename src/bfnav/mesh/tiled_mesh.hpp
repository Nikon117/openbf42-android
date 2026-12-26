// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/mesh/types.hpp"
#include "bfnav/world/static_collision.hpp"
#include "ai_navigation.hpp"
#include "bfnav/routing/ai_team_navigation.hpp"
#include "terrain.hpp"
#include "DetourCommon.h"
#include "DetourNavMeshBuilder.h"
#include "DetourNavMeshQuery.h"
#include "Recast.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace bf::bfnav::mesh {
struct Source {
    const Terrain& ground;
    const std::shared_ptr<const StaticCollision> collision;
    const Profile agent;
    const AiCellMap* const mask;
    const float cs,ch=.15f;
    const int width;
    const float size=width*cs;
    const int across;
    const int radius,border;
    std::vector<std::vector<unsigned>> colliders;
    float bottom=0,top=0;
    Source(const Terrain& terrain,const Scene& geometry,Profile profile,bool fine,const AiCellMap* authored=nullptr,bool coarse=false,
           std::shared_ptr<const StaticCollision> shared={})
        :ground(terrain),collision(shared?std::move(shared):std::make_shared<StaticCollision>(geometry)),
         agent(profile),mask(authored),cs(fine||(!coarse&&agent.radius<.5f)?.25f:.50f),
         width(int(64.f/cs)),across(int(std::ceil(ground.worldSize/size))),
         radius(int(std::ceil(agent.radius/cs))),border(radius+3){
        demand(across>0&&across<=128&&ground.side&&ground.side<=4096&&
               !ground.landscape&&ground.heightSamples.size()==size_t(ground.side)*ground.side,
               "Nav test requires a regular heightfield within tile limits");
        demand(agent.radius>0&&agent.radius<=8&&agent.height>.5f&&agent.height<12&&agent.climb>=0&&
               agent.climb<agent.height&&agent.slope>0&&agent.slope<85&&agent.depth>=0,"Invalid agent");
        colliders.resize(size_t(across)*across);
        auto limits=std::minmax_element(ground.heightSamples.begin(),ground.heightSamples.end());
        bottom=std::min(ground.seaFloorLevel,*limits.first*(ground.yScale/256.f));
        top=std::max(ground.seaFloorLevel,*limits.second*(ground.yScale/256.f));
        const float pad=border*cs;
        for(unsigned i=0;i<collision->size();++i){
            const auto* selected=collision->faces(i,agent.detailed());
            if(!selected)continue;
            const auto& c=*selected;
            if(c.sceneInstance<geometry.instances.size()){
                const auto& inst=geometry.instances[c.sceneInstance];
                if(inst.moving||inst.type=="obstacle")continue;
            }
            if(c.high.x<0||c.high.z<0||c.low.x>ground.worldSize||c.low.z>ground.worldSize||c.triangles.empty())continue;
            bottom=std::min(float(c.low.y),bottom);top=std::max(float(c.high.y),top);
            const auto tile=[&](float v){return std::clamp(int(std::floor(v/size)),0,across-1);};
            for(int z=tile(c.low.z-pad);z<=tile(c.high.z+pad);++z)
              for(int x=tile(c.low.x-pad);x<=tile(c.high.x+pad);++x)
                colliders[z*across+x].push_back(i);
        }
        bottom=std::floor(bottom)-2;top=std::ceil(top)+2;
        demand((top-bottom)/ch<RC_SPAN_MAX_HEIGHT,"Vertical field too large for the chosen precision");
    }
};
struct FreeTile {void operator()(unsigned char* p)const{dtFree(p);}};
struct Tile {
    std::unique_ptr<unsigned char,FreeTile> buffer;
    int bytes=0,polygons=0,layers=0;
};
Tile buildOne(const Source&,int x,int z);

// An isolated roof must be rejected before a query visits every polygon
// in the lower component. Connectivity can only rule a path out; the
// ordered Detour links and the original grid still validate the route.
class Connectivity {
    const dtNavMesh& mesh_;
    std::vector<size_t> base_,labels_;
    size_t index(dtPolyRef ref)const{
        return base_[mesh_.decodePolyIdTile(ref)]+mesh_.decodePolyIdPoly(ref);
    }
public:
    explicit Connectivity(const dtNavMesh& mesh):mesh_(mesh),base_(mesh.getMaxTiles()){
        size_t count=0;
        for(int i=0;i<mesh.getMaxTiles();++i){
            const auto* t=mesh.getTile(i);base_[i]=count;
            if(t&&t->header)count+=t->header->polyCount;
        }
        labels_.resize(count);
        for(size_t i=0;i<count;++i)labels_[i]=i;
        auto root=[&](size_t i){
            while(labels_[i]!=i){
                labels_[i]=labels_[labels_[i]];i=labels_[i];
            }
            return i;
        };
        for(int i=0;i<mesh.getMaxTiles();++i){
            const auto* t=mesh.getTile(i);
            if(!t||!t->header)continue;
            for(int k=0;k<t->header->polyCount;++k){
                const auto& p=t->polys[k];
                for(unsigned j=p.firstLink;j!=DT_NULL_LINK;j=t->links[j].next){
                    const auto peer=t->links[j].ref;
                    if(!peer)continue;
                    demand(mesh.isValidPolyRef(peer),"Invalid tile neighbour");
                    labels_[root(base_[i]+k)]=root(index(peer));
                }
            }
        }
        for(size_t i=0;i<count;++i)labels_[i]=root(i);
    }
    bool joined(dtPolyRef a,dtPolyRef b)const{return labels_[index(a)]==labels_[index(b)];}
};

class Query {
    static constexpr int cap=8192;
    dtNavMeshQuery nav_;
    dtQueryFilter filter_;
    const dtNavMesh* mesh_=nullptr;
    const Connectivity* components_=nullptr;
    bool enforce_;
    const AiCellMap* authored_=nullptr;
    bool clearLeg(V3 a,V3 b)const{
        return tactics::roadGridTrace(*authored_,{a.x,a.z},{b.x,b.z});
    }
    // Funnel corners can lie exactly on the forbidden side of an integer
    // cell boundary. Reconstruct the same polygon corridor through the
    // interior of each traversable portal, then revalidate every leg.
    bool interior(std::vector<V3>& result,int count,const float* from,const float* to)const{
        std::vector<V3> route{{from[0],from[1],from[2]}};
        for(int i=0;i<count-1;++i){
            const dtMeshTile* tile=nullptr;const dtPoly* p=nullptr;
            if(!dtStatusSucceed(mesh_->getTileAndPolyByRef(path_[i],&tile,&p)))return false;
            bool crossed=false;
            for(unsigned j=p->firstLink;j!=DT_NULL_LINK;j=tile->links[j].next){
                const auto& edge=tile->links[j];
                if(edge.ref!=path_[i+1]||edge.edge>=p->vertCount)continue;
                const auto* u=&tile->verts[3*p->verts[edge.edge]];
                const auto* v=&tile->verts[3*p->verts[(edge.edge+1)%p->vertCount]];
                const float t=edge.side==0xff?.5f:(edge.bmin+edge.bmax)/510.f;
                const V3 a{u[0],u[1],u[2]},b{v[0],v[1],v[2]};
                const auto q=a+(b-a)*t;
                if(!clearLeg(route.back(),q))continue;
                route.push_back(q);crossed=true;break;
            }
            if(!crossed)return false;
        }
        const V3 end{to[0],to[1],to[2]};
        if(!clearLeg(route.back(),end))return false;
        route.push_back(end);
        result.swap(route);
        return true;
    }

    dtPolyRef path_[cap]{};
    float route_[3*cap]{};
public:
    Query(const dtNavMesh& mesh,const AiCellMap& mask,const Connectivity& components,bool enforce){
        bind(mesh,mask,components,enforce);
    }
    void bind(const dtNavMesh& mesh,const AiCellMap& mask,const Connectivity& components,bool enforce){
        if(mesh_!=&mesh)
            demand(dtStatusSucceed(nav_.init(&mesh,65535)),"Detour node allocation failed");
        mesh_=&mesh;components_=&components;enforce_=enforce;authored_=&mask;
    }
    dtPolyRef snap(V3 point,float horizontal,float vertical,float* found)const{
        dtPolyRef ref=0;
        const float p[]={point.x,point.y,point.z},ext[]={horizontal,vertical,horizontal};
        const auto status=nav_.findNearestPoly(p,ext,&filter_,&ref,found);
        if(!dtStatusSucceed(status)||!ref||std::fabs(found[1]-point.y)>vertical||
           std::hypot(found[0]-point.x,found[2]-point.z)>horizontal)return 0;
        return ref;
    }
    // Ground orders and intermediate strategic gates can supply only
    // XZ. Terrain height is a hint there, and may be the riverbed. Look
    // through the column at this exact XZ, requiring a connected surface.
    // No graph edge or link between decks is synthesized here.
    dtPolyRef planarTarget(dtPolyRef start,const float* from,V3 target,
                           dtPolyRef original,float* dest)const{
        const bool usable=original&&components_->joined(start,original);
        if(usable&&std::fabs(dest[1]-from[1])<=1.5f)return original;
        const float center[]={target.x,target.y,target.z};
        constexpr float range=RC_SPAN_MAX_HEIGHT*.15f;
        const float extents[]={.5f,range,.5f};
        dtPolyRef refs[128]{};
        int count=0;
        const auto status=nav_.queryPolygons(center,extents,&filter_,refs,&count,128);
        if(!dtStatusSucceed(status)||dtStatusDetail(status,DT_BUFFER_TOO_SMALL))return original;
        dtPolyRef best=0;
        float point[3]{},bestDistance=1.e9f;
        bool ambiguous=false;
        for(int i=0;i<count;++i){
            const auto ref=refs[i];
            if(!components_->joined(start,ref))continue;
            float q[3]{};
            if(!dtStatusSucceed(nav_.closestPointOnPoly(ref,center,q,nullptr)))continue;
            const float dx=q[0]-target.x,dz=q[2]-target.z;
            const float distance=dx*dx+dz*dz;
            if(distance>.25f||!clearLeg(target,{q[0],q[1],q[2]}))continue;
            const bool sameFloor=std::fabs(q[1]-from[1])<=1.5f;
            if(usable&&!sameFloor)continue;
            if(best&&std::fabs(point[1]-q[1])>1.f){
                const bool priorFloor=std::fabs(point[1]-from[1])<=1.5f;
                if(priorFloor&&!sameFloor)continue;
                if(priorFloor==sameFloor){ambiguous=true;continue;}
                ambiguous=false;bestDistance=1.e9f;
            }
            if(distance<bestDistance||(distance==bestDistance&&ref<best)){
                dtVcopy(point,q);best=ref;bestDistance=distance;
            }
        }
        if(!best||ambiguous)return original;
        dtVcopy(dest,point);
        return best;
    }
    Answer solve(const Request& r){
        float from[3]{},to[3]{};
        const auto a=snap(r.from,3.f,2.8f,from);
        if(!a)return {};
        const auto original=snap(r.to,4.f,2.8f,to);
        const auto b=r.horizontalGoal?planarTarget(a,from,r.to,original,to):original;
        if(!b)return {State::NoGoal};
        if(!components_->joined(a,b))return {State::Partial};
        int n=0;
        auto s=nav_.findPath(a,b,from,to,&filter_,path_,&n,cap);
        if(dtStatusDetail(s,DT_BUFFER_TOO_SMALL)||dtStatusDetail(s,DT_OUT_OF_NODES))return {State::Exhausted};
        if(!dtStatusSucceed(s)||dtStatusDetail(s,DT_PARTIAL_RESULT)||!n||path_[n-1]!=b)
            return {State::Partial,n};
        int corners=0;
        s=nav_.findStraightPath(from,to,path_,n,route_,nullptr,nullptr,&corners,cap);
        if(!dtStatusSucceed(s)||dtStatusDetail(s,DT_BUFFER_TOO_SMALL)||!corners)
            return {State::Exhausted,n};
        uint64_t digest=0;
        for(int i=0;i<n;++i)digest=digest*65599u+path_[i];
        bool clear=true;
        for(int i=1;i<corners;++i){
            const auto* fromStep=route_+3*(i-1);const auto* toStep=route_+3*i;
            if(!tactics::roadGridTrace(*authored_,{fromStep[0],fromStep[2]},{toStep[0],toStep[2]}))
                clear=false;
        }
        Answer result{clear?State::WithinMask:State::CrossedMask,n,corners,digest};
        result.selectedLayer=b!=original;
        result.route.reserve(size_t(corners));
        for(int i=0;i<corners;++i)result.route.push_back(V3{route_[i*3],route_[i*3+1],route_[i*3+2]});
        if(!clear&&enforce_&&interior(result.route,n,from,to)){
            result.corners=int(result.route.size());result.rerouted=true;
            result.status=State::WithinMask;
        }
        return result;
    }
};

}
