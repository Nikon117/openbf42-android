// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/world/bfnav_world.hpp"

namespace bf::bfnav {
// Bounded local repair around stable blockers. The caller supplies the real
// map's segment predicate and verifies the returned step against live physics.
// This is not a substitute for the original global A* or a 3-D NavMesh.
std::optional<V3> repairStep(const Snapshot&,const Body&,V3 goal,unsigned maxExpanded,
                            const std::function<bool(V3,V3)>& mapClear);
}
