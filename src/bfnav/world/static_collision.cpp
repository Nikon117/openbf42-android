// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/world/static_collision.hpp"
#include "collision_transform.hpp"
#include <cmath>

namespace bf::bfnav {
StaticCollision::StaticCollision(const Scene& scene){
    entries_.reserve(scene.colliders.size());
    std::vector<bool> indexed(scene.instances.size());
    auto add=[&](size_t id,const Collider* coarse){
        const Collider* detail=coarse;
        if(id<scene.instances.size()){
            const auto& instance=scene.instances[id];
            if(instance.moving||!instance.collisionEnabled)return;
            const auto found=scene.meshes.find(instance.mesh);
            if(found!=scene.meshes.end()){
                const auto& lods=found->second.collisionLods;
                uint32_t selected=0;
                if(selectResponseCollisionLod(uint32_t(lods.size()),1,selected)&&selected!=0){
                    const auto& data=lods[selected];
                    detail=nullptr;
                    if(!data.faces.empty()){
                        auto& c=projected_.emplace_back();
                        c.sceneInstance=id;
                        c.low={INFINITY,INFINITY,INFINITY};
                        c.high=-c.low;
                        std::vector<V3> points;
                        points.reserve(data.vertices.size());
                        for(const auto& v:data.vertices)
                            points.push_back(originalTransformPoint(instance.matrix,v.position));
                        c.triangles.reserve(data.faces.size());
                        for(const auto& f:data.faces){
                            const auto& ids=f.vertices;
                            const auto a=points.at(ids[0]),b=points.at(ids[1]),d=points.at(ids[2]);
                            c.triangles.push_back({a,b,d,f.material});
                            c.low=simd::min(c.low,simd::min(a,simd::min(b,d)));
                            c.high=simd::max(c.high,simd::max(a,simd::max(b,d)));
                        }
                        detail=&c;
                    }
                }
            }
        }
        if(!coarse&&!detail)return;
        const auto* first=coarse?coarse:detail;
        V3 low=first->low,high=first->high;
        if(detail&&detail!=first){
            low=simd::min(low,detail->low);high=simd::max(high,detail->high);
        }
        entries_.push_back({coarse,detail,low,high,id});
    };
    for(const auto& collider:scene.colliders){
        const auto id=collider.sceneInstance;
        if(id<indexed.size())indexed[id]=true;
        add(id,&collider);
    }
    // An empty first collision entry does not imply an empty second one.
    for(size_t i=0;i<indexed.size();++i)if(!indexed[i])add(i,nullptr);
}
}
