// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include <deque>
#include <memory>

namespace bf::bfnav {
// LOD 0 is already in world space in Scene. Keep one shared projection
// of the alternative contact faces, not one copy per class or per tile.
class StaticCollision {
    struct Entry {
        const Collider* coarse;
        const Collider* detail;
        V3 low,high;
        size_t sceneInstance;
    };
    std::vector<Entry> entries_;
    std::deque<Collider> projected_;
public:
    explicit StaticCollision(const Scene&);
    StaticCollision(const StaticCollision&)=delete;
    StaticCollision& operator=(const StaticCollision&)=delete;
    size_t size()const{return entries_.size();}
    const auto& bounds(size_t i)const{return entries_[i];}
    const Collider* faces(size_t i,bool detailed)const{
        const auto& entry=entries_[i];
        return detailed?entry.detail:entry.coarse;
    }
};
}
