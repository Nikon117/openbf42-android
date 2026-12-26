// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/world/bfnav_world.hpp"
namespace bf::bfnav {
using ObstacleHeight=std::function<float(float,float)>;
struct AirProfile {float speed=0,turnRadius=0,climbAngle=0,clearance=12;};
// Bounded 3-D flight trajectory lattice, excluding takeoff/landing/aiming.
// Returns a flyable short-term waypoint only when a candidate improves on
// the unsafe nominal trajectory. The original flight controller owns axes.
std::optional<V3> airAvoidance(const Snapshot&,const Body&,V3 target,const AirProfile&,
                               const ObstacleHeight&,float age=0);
}
