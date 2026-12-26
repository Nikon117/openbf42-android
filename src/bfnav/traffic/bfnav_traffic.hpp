// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include <unordered_map>
#include <vector>

namespace bf::bfnav {
struct PortalRequest {
    uint32_t key;
    V3 begin,end,position,forward;
    bool inside=false,canReverse=false,human=false;
    int team=0;
    uint32_t exitBlocker=UINT32_MAX;
};
// Each edge uses the current live equipment generation. A proposal is a
// short arc already checked against the traffic, authored map and scene.
enum class Escape : uint8_t { None, Push, Reverse, Advance, Slide };
struct WaitEdge {
    uint32_t key,blocker;
    bool stalled=false,canReverse=false;
    Escape proposal=Escape::None;
    bool needsRoom=false,prolonged=false;
    V3 origin{};
    // A disc enclosing the full swept hull. Zero means exclusive access
    // (narrow passage, unknown geometry or a vehicle carrying a load).
    float reach=0;
    float alongRoute=0;
    bool oscillating=false,clearanceRequest=false;
};
enum class PassageAction : uint8_t { Free, Wait, Retreat, Maneuver };
struct PassageDecision {
    PassageAction action=PassageAction::Free;
    uint32_t blocker=UINT32_MAX;
    bool additional=false;
};
class TrafficCoordinator {
    struct Pending {
        uint32_t blocker=UINT32_MAX;
        unsigned since=0,granted=0,lastServed=0;
        bool moving=false;
    };
    std::unordered_map<uint32_t,Pending> waiting_;
    std::unordered_map<uint32_t,unsigned> requested_;
    std::unordered_map<uint32_t,PassageDecision> decisions_;
    void reservePassages(unsigned,const std::vector<PortalRequest>&);
    void releaseQueues(unsigned,const std::vector<WaitEdge>&);
public:
    void update(unsigned tick,const std::vector<PortalRequest>&,const std::vector<WaitEdge>&);
    PassageDecision decision(uint32_t key)const;
    void clear(){waiting_.clear();requested_.clear();decisions_.clear();}
};
}
