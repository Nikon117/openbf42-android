// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_waypoints.hpp"
#include <algorithm>

namespace bf::tactics {
// An order can cross several authored areas. The first waypoint is the
// steering target. Only its final strategic member can name the objective.
// Explicit movement with no area ID (boarding, staging, local scripts) must
// not inherit a stale flag from the roster.
inline int orderedArea(const AiMoveToWaypoints* route,int assigned) {
    if (route && !route->points().empty()) {
        const int terminal=route->points().back().strategicObject;
        if (!route->completed()&&!route->error()) return terminal;
        if (assigned<0) return terminal;
    }
    return assigned;
}
// Give alternating groups a chance to advance between engagements.
// The input and urgency paths share the same phase and threat checks.
inline bool advanceWindow(unsigned now,unsigned slot) {
    return (now+36u*(slot%3u))%108u<48u;
}
inline float advancePriority(unsigned stationary,bool landed,bool immediateDanger,bool firing){
    if(immediateDanger||firing)return 1.f;
    const float urgency=std::clamp((float(stationary)-60.f)/120.f,0.f,1.f);
    return 1.f+urgency*(landed?2.0f:1.15f);
}
}
