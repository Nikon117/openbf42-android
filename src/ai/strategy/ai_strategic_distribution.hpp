// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_waypoint_orders.hpp"

namespace bf {
class AiStrategicSide;
class AiBotMainOwner;
struct AiStrategicTurnWorld;
struct AiStrategicAreaRuntime;
enum class AiAreaRole : uint8_t { Transit, Capture, Protected };
struct AiStrategicOrderSources {
    std::function<AiBotMainOwner*(int)> bot;
    // Resolves actual per-side own soldier Information through the bound AIPlayer.
    std::function<uint32_t(AiBotMainOwner&,int)> soldierHandle;
    std::function<const AiLiveInformation*(uint32_t)> liveInformation;
    std::function<const std::array<float,2>*(const AiLiveInformation&)> unitStrengths;
    std::function<int(int)> vehicleGroup;
    std::function<size_t()> searchMapCount;
    AiGroundOrderServices ground;
    std::function<bool(AiBotMainOwner&,const AiLiveInformation&,AiGroundOrderResult&)> planLanding;
    std::function<void(AiBotMainOwner&,const AiLiveInformation&,AiMoveToWaypoints&)> refineGroundOrder;
    // Optional observations for the existing SAI. These providers can
    // neither nominate a new area nor issue a second competing command.
    std::function<float(int area,int side,bool attack)> objectiveWeight;
    std::function<AiAreaRole(int area,int side)> areaRole;
    std::function<bool(AiBotMainOwner&,int from,int to)> releaseGuard;
};
void originalAiUpdateBotPositions(AiStrategicSide&,const AiStrategicTurnWorld&);
void originalAiUpdateResourceDistribution(AiStrategicSide&,const AiStrategicTurnWorld&);
void originalAiDistributeStrategicResources(AiStrategicSide&,const AiStrategicTurnWorld&);
void originalAiDistributeDefence(AiStrategicSide&,const AiStrategicTurnWorld&);
void originalAiDistributeAttack(AiStrategicSide&,const AiStrategicTurnWorld&);
void originalAiDistributeWithNoAreas(AiStrategicSide&,const AiStrategicTurnWorld&);
void originalAiOrderStrategicBot(AiStrategicSide&,AiStrategicAreaRuntime&,int stableSlot,
    const std::vector<const AiStrategicAreaRuntime*>& path,const AiStrategicTurnWorld&,bool interim=false);
void finishGroundAllocation(AiStrategicSide&,const AiStrategicTurnWorld&);
}
