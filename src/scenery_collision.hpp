// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "collision_geometry.hpp"
#include "scene.hpp"
#include <algorithm>
#include <memory>

namespace bf {
// Scene placements split the rendered matrix into a rigid object pose and
// mesh scale. Keep that split for .tm and .sm alike. Feeding a scaled matrix
// to the rigid inverse would multiply by the scale on the way into the mesh.
inline std::unique_ptr<MeshCollisionBinding> bindSceneryCollision(
        const Mesh& mesh,uint32_t& selection,V3 scale){
    auto binding=std::make_unique<MeshCollisionBinding>(mesh.collisionLods,selection);
    binding->standardScale=scale;
    binding->geometry.queryScale=[scale]()->std::optional<V3>{return scale;};

    // Some proxies extend well beyond the visual geometry. Broad-phase
    // rejection must enclose every selectable collision level. The render
    // and ladder bounds still describe the authored visual geometry.
    auto radius=[scale](const GeometryBounds& bounds){
        return GeometryBounds{bounds.minimum*scale,bounds.maximum*scale}.originRadius();
    };
    float extent=radius(mesh.bounds);
    for(const auto& lod:mesh.collisionLods)
        if(!lod.faces.empty()||!lod.bspFaces.empty())
            extent=std::max(extent,radius({lod.minimum,lod.maximum}));
    binding->geometry.radius=[extent]{return extent;};
    return binding;
}
}
