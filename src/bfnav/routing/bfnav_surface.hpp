// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include "bfnav/world/static_collision.hpp"
#include <functional>
#include <unordered_map>
namespace bf::bfnav {
// A local slice through available fixed collision meshes at chassis
// height. These edges only inform steering, never world collision or LOS.
struct RoadWalls {
    struct Edge {V3 a,b;};
    struct Hit {float distance,side;};
    std::vector<Edge> edges;
    std::optional<Hit> first(V3 origin,V3 forward,float halfWidth,float from,float to)const{
        return query(origin,forward,halfWidth,from,to,false);
    }
    bool blocked(V3 origin,V3 forward,float halfWidth,float from,float to)const{
        return query(origin,forward,halfWidth,from,to,true).has_value();
    }
private:
    friend class SurfaceNav;
    struct Block {size_t end;float x0,z0,x1,z1;};
    std::vector<Block> blocks_;
    std::optional<Hit> query(V3 origin,V3 forward,float halfWidth,float from,float to,bool any)const;
};
// Sparse, layered walkable-surface graph. Cells retain every accessible
// height, not merely the topmost surface. Static geometry only; the live
// collision scene and dynamic snapshot remain authoritative.
class SurfaceNav {
public:
    struct Ground {float height;float normalY;float water;};
    struct RoadSupport {float height;V3 normal;};
    struct Screen {bool low=false,standing=false;};
    // Local hard cover along a perceived bearing. Neither visibility nor
    // ballistic penetration is decided by this query.
    Screen screening(V3 feet,V3 source,uint32_t groups=0)const;
    using SampleGround=std::function<Ground(float,float)>;
    SurfaceNav(const Scene&,float worldSize,SampleGround,std::shared_ptr<const StaticCollision> shared={});
    void beginFrame(unsigned columnBudget=256,unsigned expansionBudget=512);
    bool nearStructure(V3,float radius=2.f) const;
    RoadWalls roadWalls(V3 centre,float reach,float bottom,float top,uint32_t groups=0,bool detailed=false)const;
    // Called on the simulation owner, after the read-only waypoint batch.
    std::optional<RoadSupport> roadSupport(V3 previous,V3 destination,uint32_t groups,bool detailed=false) const;
    // Continuous wheel support may finish on the bank or on a bridge.
    std::optional<RoadSupport> roadTrace(V3 previous,V3 destination,uint32_t groups,bool detailed) const;
    std::vector<float> layers(float x,float z) const;
    std::optional<V3> trace(V3 from,V3 to,float stepHeight=.56f) const;
    std::optional<V3> nextStep(V3 from,V3 goal,const std::function<bool(V3,V3)>& clear={},unsigned maxExpanded=160);
private:
    const Scene& scene_;
    std::shared_ptr<const StaticCollision> collision_;
    float size_;SampleGround ground_;
    static constexpr float spacing=.5f,tile=12.f;
    std::unordered_map<uint64_t,std::vector<size_t>> index_;
    std::vector<size_t> wide_;
    std::unordered_map<uint64_t,std::vector<float>> columns_;
    unsigned columnBudget_=256,expansionBudget_=512;
    uint64_t sceneRevision_=0;
    std::vector<size_t> candidates(float x,float z,float radius)const;
    bool active(size_t)const;
    // Entries contain indices into static scene meshes, never sampled
    // heights or decisions. Every exact query still uses its own (x,z).
    struct Face {uint32_t collider,triangle;};
    mutable std::unordered_map<uint64_t,std::vector<Face>> patches_;
    mutable size_t cachedFaces_=0;
    const std::vector<Face>& patch(float x,float z,bool detailed=true)const;
    bool canStand(float x,float z,float y,const std::vector<Face>&)const;
    const std::vector<float>* column(int x,int z);
};
}
