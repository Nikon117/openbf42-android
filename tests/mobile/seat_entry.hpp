// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_entry.hpp"

namespace mobile {
// Test setup only. A driver can be reachable through a different seat.
// The normal Use action still checks proximity, team and current occupancy.
inline std::optional<size_t> testEntryDoor(bf::VehicleCollisionGraph& graph){
    for(const auto& seat:bf::vehiclePositions(graph))
        if(auto door=bf::vehicleEntryPoint(graph,seat.owner))return door;
    return {};
}
}
