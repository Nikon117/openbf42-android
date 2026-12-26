// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_player_input.hpp"
#include <functional>
#include <cmath>
#include <vector>
#include <optional>
namespace bf {
struct AiLiveInformation;
class AiObjectMobile;
class AiObjectPhysical;
class AiVehicleControl;
class AiPathfindingSetup;
class AiPlanStatement;
struct AiPlanContext;
struct AiPlanFlow;
// Signed land-vehicle yaw, positive towards the right. At the exact
// rear axis choose a consistent half turn even with negative zero.
inline float groundVehicleYaw(float right,float ahead){
    return std::atan2(right==0.f?0.f:right,ahead);
}
// Three outputs of CommonControls::actionStatusDecision at 0x62cb44..0x62cb54.
struct AiBoatActionDecision {
    float speedSign,steeringAngle,referenceSign;
    float groundSteering(float longitudinal) const {
        // A stationary axle has no opposite direction. Allow a small
        // neutral band for suspension drift when pulling away or backing up.
        const bool opposing=speedSign*referenceSign<0&&std::fabs(longitudinal)>.35f;
        return opposing?-steeringAngle:steeringAngle;
    }
};
// BAPAMoveTo+0x54 and +0x58. The owning statement supplies its current fields.
struct AiBoatSpeedHistory {float previousSpeed=0;std::array<float,2> previousFacing{1,0};};
void originalAiFullBoatSpeedControl(const AiLiveInformation&,const AiObjectMobile&,const AiVehicleControl&,
    const AiPathfindingSetup&,const std::function<void()>& releaseFromSpawner,
    std::array<float,2> direction,AiBoatActionDecision,float requestedSpeed,unsigned actionStatus,
    AiBoatSpeedHistory&,AiPlayerInput&);
struct AiBoatObstacle {std::array<float,2> position;float radius;};
struct AiBoatObstacles {
    std::function<void(std::vector<uint32_t>&)> enumerate;
    // Absent generation or no Physical component.
    std::function<std::optional<AiBoatObstacle>(uint32_t)> lookup;
};
bool originalAiFullBoatCommand(const AiLiveInformation&,const AiObjectMobile&,const AiObjectPhysical&,
    const AiVehicleControl&,const AiPathfindingSetup&,const std::function<void()>& releaseFromSpawner,
    const AiBoatObstacles&,std::array<float,2> direction,unsigned& status,
    AiBoatSpeedHistory&,AiPlayerInput&);
// CommonControls::actionStatusDecision is shared by Car, Tank and Boat.
std::optional<AiBoatActionDecision> originalAiVehicleActionDecision(const AiLiveInformation&,
    const AiObjectMobile&,const AiObjectPhysical&,const AiPathfindingSetup&,const AiBoatObstacles&,
    std::array<float,2> direction,unsigned& status,bool groundVehicle=false);
bool originalAiFullCarPointEntry(AiPlanStatement&,AiPlanContext&,AiPlanFlow&);
bool originalAiFullTrackedPointEntry(AiPlanStatement&,AiPlanContext&,AiPlanFlow&);
bool originalAiFullBoatPointEntry(AiPlanStatement&,AiPlanContext&,AiPlanFlow&);
}
