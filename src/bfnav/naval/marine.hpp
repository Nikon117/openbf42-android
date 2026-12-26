// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/world/bfnav_world.hpp"
namespace bf::bfnav {
using WaterDepth=std::function<float(float,float)>;
struct MarineCommand {float throttle=0,steer=0;bool changed=false;};
// Local water-route rollout. Does not replace authored landing or docking.
MarineCommand marineCommand(const Snapshot&,const Body&,float throttle,float steer,float speed,
                            float turnRadius,float draft,const WaterDepth&,float age=0);
}
