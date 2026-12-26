// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bfnav/world/bfnav_world.hpp"

namespace bf::bfnav {
// Optimal reciprocal collision avoidance, in the horizontal velocity plane.
// Non-cooperating objects contribute full (rather than half) correction.
struct VelocityPlane {V3 point{},normal{};};
struct OrcaResult {V3 velocity{};bool feasible=true;std::vector<VelocityPlane> planes;};
OrcaResult orcaVelocity(const Snapshot&,const Body&,V3 preferred,float maxSpeed,
                        float horizon=1.5f,float dt=.1f,float snapshotAge=0);
struct FootCommand {float forward=0,strafe=0;bool changed=false;};
// Input-space (digital) velocity sampling, not arbitrary sideways velocity.
// The unchanged preferred command is returned without expensive geometry probes.
// clear() verifies alternative local walk segments against map + collision scene.
FootCommand footCommand(const Snapshot&,const Body&,float forward,float strafe,
                        float speed,int preferredSide,
                        const std::function<bool(V3 displacement)>& clear,float snapshotAge=0.f,int heldSide=0,bool maneuver=false);
// Limit the magnitude of an existing movement look request. Shared by
// ordinary route following and short physical detours, never weapon aim.
float walkingYaw(float request,V3 forward,V3 toward);
struct WalkFacing {
    V3 last{};
    double sampled=-1;
    // The path solver can alternate adjacent cells straddling a straight
    // line. Filter the two headings, never the path positions or the up axis.
    void follow(M4& pose,double now);
};
}
