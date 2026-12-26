// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "collision_geometry.hpp"
namespace bf {
// PCOPredicator's normal restricted-exit query. Roots are the viewer's
// already-created objects, not a replacement for ObjectManager's segment
// cullers. Only the existence of an obstruction is returned; nearest-hit
// ordering, material output and other predicator branches are not exposed.
// Collision mesh selection is read live and is never changed by this query.
bool restrictedExitLineBlocked(simd::float3 start,simd::float3 end,
    const std::vector<ObjectNode*>& roots,ObjectNode* excludedRoot,CollisionTraversalContext&);
// Scratch storage for one synchronous event in an unchanged hierarchy.
// Resolve each geometry binding on first use. The face interface reads its
// live LOD, and the pose, radius and intersection are queried on every line.
struct ObjectLineBatch {
    struct Entry {
        ObjectNode* node;
        GeometryBinding* binding=nullptr;
        bool resolved=false;
    };
    bool prepared=false;
    std::vector<Entry> ordered;
};
// ExplosionPredicator 0x401a70 has the same predicate as PCOPredicator.
// Preserve its already-computed direction without an endpoint round trip.
bool originalExplosionObjectBlocked(simd::float3 start,simd::float3 direction,
    const std::vector<ObjectNode*>& roots,ObjectNode* excludedRoot,CollisionTraversalContext&,ObjectLineBatch* batch=nullptr);
}
