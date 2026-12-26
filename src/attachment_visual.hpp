// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_weapons.hpp"

namespace bf {
// Cosmetic nodes are not part of the regular hand LOD tree. Both render
// passes must read the specific item's state, not the shared visual model.
template<class Draw>
void visitVisibleAttachments(const VehicleWeaponState& state,const M4& parent,Draw&& draw){
    const auto& def=state.definition();
    const auto& visible=state.dummyVisibility();
    const auto& disabled=state.dummyDisabled();
    for(size_t i=0;i<visible.size();++i){
        if(!visible[i]||disabled[i])continue;
        // The original child inherits the parent orientation and uses
        // only the authored translation of its display slot.
        auto relative=matrix_identity_float4x4;
        if(!def.muzzles.empty())relative.columns[3].xyz=def.muzzles.at(i).position;
        draw(i,def.visibleDummyModel,originalMatrixMultiply(relative,parent));
    }
}
}
