// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_goto_waypoint.hpp"
#include "ai_move_to_object.hpp"
#include "ai_path_smoothing.hpp"
#include "ai_start_avoidance.hpp"
#include "ai_terrain.hpp"
#include "bfnav/infantry/walking.hpp"
#include "bfnav/traffic/drive_forecast.hpp"
#include "bfnav/routing/bfnav_surface.hpp"

namespace bf {
class AiRegisteredBot;
class AiInfantryEncounterSight;
class AiServerSoldierWorld;
class AiServerVehiclePositions;
class AiObjectMobile;
class AiBotMainOwner;
class AiMainConstruction;
class AiStrategicAreaRegistry;
struct AiPlayerCameraServices;
struct AiPlaneFlightFrame;
struct AiInfantryAvoidPlanServices;
// One registered bot's view of its four persistent Path records. All component
// reads resolve its current equipment. The level owns the maps and resource pool.
class AiServerBotMovement {
    AiBotMainOwner& bot_;
    AiServerSoldierWorld& world_;
    const Terrain& terrain_;
    const AiPathfindingSetup& navigation_;
    std::shared_ptr<const bfnav::Snapshot> navSnapshot_;
    std::shared_ptr<bfnav::SurfaceNav> navSurface_;
    bfnav::ObjectKey navKey_=0;
    uint32_t navOwner_=UINT32_MAX;
    V3 navOrigin_{};
    double navTime_=0,navSurfaceRetry_=0,navSurfaceUntil_=0;
    std::optional<V3> navSurfaceStep_;
    V3 navSurfaceTarget_{};
    bool navNear_=false,advancingVehicle_=false,narrowVehicle_=false;
    double navPhysicalUntil_=0,navSideUntil_=0,navConfinedUntil_=0;
    int navSide_=0;
    bfnav::WalkFacing walkFacing_;
    bfnav::LowSpeedStop stoppedBy_;
    std::weak_ptr<AiMoveToFindingPlan> walkRoute_;
    const AiPlayerInput& stabilizeWalk(const AiPlayerInput&);
    bool navEligible()const;
    const AiPlayerInput& applyRecoverySteering();
    const AiPlayerInput& applyNavigationSafety(const AiPlayerInput&,bool maneuver);
    AiInfantryEncounterSight* scenery_=nullptr;
    std::function<AiServerVehiclePositions*(ObjectNode&)> vehicles_;
    struct Steering {
        uint32_t owner=UINT32_MAX;
        double until=0;
        AiMapPoint target{};
        unsigned throttle=55,steer=55;
        bool crossing=false,advance=false,hop=false,grounded=false;
        uint32_t contact=UINT32_MAX;
        bfnav::ObjectKey contactKey=0;
        bool brakeOnly=false;
        uint64_t meshRevision=0;
        V3 meshGoal{};
        std::optional<AiMapPosition> meshGate;
    } recovery_;
    bool currentMeshCorrection()const;
    std::optional<AiPlayerInput> corrected_;
    const AiMoveToFindingPlan* advancedRoute_=nullptr;
    bool groundCandidatesReady_=false;
    struct RouteBounds {V3 offset;float sphere,radius;};
    std::optional<RouteBounds> routeBounds_;
    AiPathProgress progress_;
    AiPathPlanner planner_;
    AiPathPhysicalProviders physical_;
    AiStartAvoidance avoidance_;
    AiPathInitialization initialize_;
    AiPathSmoothing smooth_;
    AiWaypointPoseServices pose_;
    std::function<float()> random_;
    M4 cameraMatrix_;
    const AiLiveInformation& equipment()const;
    AiServerVehiclePositions* vehicle(const AiLiveInformation&)const;
    AiObjectMobile& mobile(const AiLiveInformation&)const;
    template<class F> decltype(auto) withPhysical(const AiLiveInformation&,F)const;
public:
    AiServerBotMovement(AiRegisteredBot&,AiServerSoldierWorld&,AiMainConstruction&,
        const Terrain&,const AiStrategicAreaRegistry&,AiPlayerCameraServices,std::function<float()>,
        std::function<AiServerVehiclePositions*(ObjectNode&)>);
    // A short, physically driven correction for a soldier between navigation
    // cells. The regular plan still owns all weapons and equipment switches.
    void bindScenery(AiInfantryEncounterSight* scene){scenery_=scene;}
    void bindNavigation(std::shared_ptr<const bfnav::Snapshot>,bfnav::ObjectKey,V3 origin,std::shared_ptr<bfnav::SurfaceNav> surface={});
    std::optional<V3> flightAvoidance(const AiPlaneFlightFrame&,V3)const;
    void suggestFootstep(AiMapPoint target,bool crossing=false,bool hop=false);
    struct DriveShape {
        unsigned throttle,steer;
        float width,front,rear,height,speed;
        bool awake,canContact;
        float radius=1;
    };
    std::optional<DriveShape> driving(const AiLiveInformation&,bool aircraft=false)const;
    bool onRunway(const AiLiveInformation&)const;
    bool followsRoad(const AiLiveInformation&)const;
    void suggestAdvance(AiMapPoint target);
    void suggestDrive(const DriveShape&,float throttle,float steer,bool taxi=false,uint32_t contact=UINT32_MAX,bfnav::ObjectKey contactKey=0);
    void suggestBrake(const DriveShape&);
    void bindMeshCorrection(uint64_t revision,V3 goal,std::optional<AiMapPosition> gate){
        recovery_.meshRevision=revision;recovery_.meshGoal=goal;recovery_.meshGate=gate;
    }
    void markConfined(uint32_t equipment);
    void holdRoadPhysics(uint32_t equipment);
    const bfnav::Body* lowSpeedObstacle()const;
    bool physicalCorrection()const;
    bool drivePast(const ObjectNode&)const;
    bool rollingTraffic(const ObjectNode&)const;
    std::function<void()> waypointWork();
    const AiMoveToFindingPlan* advancedRoute()const{return advancedRoute_;}
    void finishWaypoint(){advancedRoute_=nullptr;groundCandidatesReady_=false;routeBounds_.reset();}
    const AiPlayerInput& applySteering();
    const AiPlayerInput& sentInput()const;
    AiPathPlanningResult tick(double budget){return planner_.update(budget);}
    const AiPathProgress& progress()const{return progress_;}
    float maximumRemovalDistance(){return progress_.removalDistance(physical_);}
    std::shared_ptr<AiMoveToFindingPlan> moveToPoint(AiMoveToFindingArguments);
    std::shared_ptr<AiMoveToObjectFindingPlan> moveToObject(AiMoveToObjectFindingArguments,
        const AiPathfindingSetup&,decltype(AiMoveToObjectServices::target));
    void bind(AiGotoWaypointPlanServices&,AiServerVehiclePositions*);
    void bindAvoid(AiInfantryAvoidPlanServices&,const AiPathfindingSetup&);
};
}
