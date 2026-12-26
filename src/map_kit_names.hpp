// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_model.hpp"
#include <set>
namespace bf {
// Both the local player and the hosted item factories need the same roots.
// A Kit may be placed directly, spawned later, or selected after a flag changes
// team. Preloading a definition must never create another world instance.
inline void appendMapKitNames(std::vector<std::string>& names,const VehicleModels& placements){
    std::set<std::string> seen;
    for(const auto& id:names)seen.insert(canonical(id));
    auto add=[&](const VehicleModel& model){
        if(model.nodes.empty()||model.nodes.front().type!="kit")return;
        if(seen.insert(canonical(model.name)).second)names.push_back(model.name);
    };
    for(const auto& [name,model]:placements.spawnTemplates)add(model);
    for(const auto& model:placements.vehicles)add(model);
}
}