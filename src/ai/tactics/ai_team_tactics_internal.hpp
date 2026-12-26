// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai/tactics/ai_team_tactics.hpp"
#include "ai/decision/tactical_utility.hpp"
#include "ai/vehicles/ride_policy.hpp"
#include "ai/tactics/flag_priority.hpp"
#include "bfnav/routing/ai_team_navigation.hpp"
#include "bfnav/routing/area_approach.hpp"
#include <tuple>
#include "bfnav/recovery/ai_obstacle_detour.hpp"
#include "bfnav/recovery/ground_stability.hpp"
#include "bfnav/naval/ai_landing_progress.hpp"
#include "bfnav/traffic/ai_road_traffic.hpp"
#include "bfnav/world/bfnav_world.hpp"
#include "bfnav/routing/bfnav_surface.hpp"
#include "bfnav/traffic/bfnav_traffic.hpp"
#include "ai/strategy/ai_strategic_area_registry.hpp"
#include "conquest.hpp"
#include <unordered_map>

namespace bf {
class AiPathfindingSetup;
struct ObjectNode;
namespace tactics {
using Area=AiStrategicAreaRuntime;
inline float distanceXZ(V3 a,V3 b){
    const auto x=a.x-b.x,z=a.z-b.z;
    return std::sqrt(x*x+z*z);
}
// Reproducible spacing within a squad without taking draws from a weapon,
// spawn point or the mod's strategic random stream.
inline float fraction(uint32_t n){
    return float((n*2654435761u)>>8)*(1.f/16777216.f);
}
struct Task {
    uint32_t equipment=UINT32_MAX;
    unsigned born=0,moved=0,lastOrder=0,blockedUntil=0,approachSince=0;
    int side=0,focus=-1;
    V3 anchor{},position{};
    float routeLength=0;
    uint32_t approaching=UINT32_MAX,blocked=UINT32_MAX;
    uint32_t prior=UINT32_MAX;
    unsigned priorUntil=0,nextVehicle=0;
    size_t previousAircraft=SIZE_MAX;
    unsigned crewUntil=0;
    bool awaitingTransport=false,staged=false,swimming=false,disembarking=false;
    unsigned sampled=0;
    int road=-1;
    TrafficMemory traffic;
    ManeuverFeedback feedback;
    bfnav::GroundStability stability;
    RoadProgress course;
    TacticalContext situation;
    TacticalWeights weights;
    RoadManeuver turn;
    bool rejoinPending=false;
    V3 facing{};
    float traveled=0;
    unsigned nearbyDrivers=0,sailedAt=0;
    const AiLandingZone* landing=nullptr;
    int beach=-1;
    void retryLater(uint32_t h,unsigned until){
        if(blocked!=h&&blockedUntil>priorUntil){prior=blocked;priorUntil=blockedUntil;}
        blocked=h;blockedUntil=until;
    }
    unsigned attempts=0,bankSince=0,lastHop=0;
    tactics::Detour detour;
    unsigned drivePhase=0,driveNext=0,driveSince=0,driveAttempts=0;
    int driveTurn=1;
    V3 driveOrigin{},driveGoal{};
    unsigned driveProgress=0;
    float advanceWeight=1.f;
    bool bridgehead=false,closeThreat=false,leavingHull=false;
    float bestDistance=0;
    bool haveBank=false;
    unsigned bankRetry=0;
    V3 bank{},exitPoint{};
    unsigned exitUntil=0,exitRetry=0,exitAttempt=0;
    int departing=-1;
    unsigned departureUntil=0,checkPerimeter=0;
    bool driver=false,ground=false,push=false,holding=false,contact=false;
    // Traffic and failed steering arcs belong to the active road order,
    // not to a parked vehicle that might subsequently change duties.
    void finishRoadOrder(){
        driveProgress=drivePhase=0;
        course={};turn={};traffic={};feedback={};rejoinPending=false;
    }
    RideContext ride() const {return {push,holding,awaitingTransport,routeLength,nearbyDrivers};}
};
struct Sector {
    Area* area=nullptr;
    size_t point=0;
    FlagForces forces[2]{};
};
const AiBehaviorDeclaration* behavior(AiBotMainOwner&);
bool groundMovement(AiBotMainOwner&,bool infantry);
bool permits(const AiStrategicAreaRegistry::Area&,int group,int equipment);
}

// The hosted round owns this state and all route fields. A task is reset
// whenever its soldier or vehicle Information generation changes.
struct AiTeamTactics::Impl {
    using Area=tactics::Area;
    using Task=tactics::Task;
    using Sector=tactics::Sector;
    using RouteField=tactics::RouteField;
    using Passage=tactics::Passage;
    AiMainConstruction& main;
    const AiStrategicOrderSources& orders;
    const AiStrategicAreaRegistry& areas;
    const ConquestState& game;
    const Terrain& terrain;
    const AiPathfindingSetup& navigation;
    AiInfantryEncounterSight* sight;
    unsigned probeBudget=0,coverBudget=0;
    bool synchronized=false;
    std::vector<Task> tasks;
    std::vector<tactics::RoadHull> traffic;
    std::vector<tactics::RoadConflict> roadConflicts;
    struct Proposal {
        tactics::TrafficCommand command;
        tactics::TrafficMemory memory;
        float span=0;
    };
    std::vector<Proposal> roadMoves;
    std::optional<bfnav::WaitEdge> proposeSlide(size_t,const AiLiveInformation&,int type);
    bfnav::Escape proposeMove(size_t,const AiLiveInformation&,int type);
    ObjectNode* contactObject(uint32_t handle)const;
    std::array<tactics::RoadBatchTiming,3> roadTiming{};
    bfnav::ObstacleTracker navObstacles;
    std::shared_ptr<const bfnav::StaticCollision> staticCollision;
    std::shared_ptr<bfnav::SurfaceNav> navSurface;
    bfnav::TrafficCoordinator navTraffic;
    void prepareRoadTraffic();
    void updateRoadReservations();
    bool clearDrive(const tactics::RoadHull&,const AiLiveInformation&,int type,
                    float drive,float turn,float extent,ObjectNode* contact,bool laneReverse=false);
    std::shared_ptr<const bfnav::Snapshot> navSnapshot;
    unsigned navRepairBudget=0;
    struct MeshOrder {
        uint64_t revision=0;
        uint32_t owner=UINT32_MAX;
        int side=0,type=-1;
        bool driver=false;
        unsigned seen=0,requested=0,retry=0,used=0,firstSeen=0;
        std::optional<AiMapPosition> gate;
        V3 origin{},goal{};
        float targetHeight=0;
        std::optional<bfnav::mesh::AsyncRoutes::Ticket> ticket;
        std::vector<V3> corridor;
        size_t corner=1;
    };
    std::vector<MeshOrder> meshOrders;
    std::unique_ptr<bfnav::mesh::AsyncRoutes> meshRoutes;
    unsigned meshBudget=0;
    void sampleMesh(size_t,const Task&,AiBotMainOwner&,const AiLiveInformation&);
    void invalidateMesh(MeshOrder&);
    std::optional<V3> meshStep(const Task&,const AiBotMainOwner&,int type,float reach);
    void countMeshStep(size_t,bool);
    void expireMeshOrders();
    void refreshNavigation();
    ObjectNode* humanObstacle=nullptr;
    void recordHuman();
    AiServerPlacedSpawnWorld* placed=nullptr;
    AiServerSoldiers* soldiers=nullptr;
    const SoldierSpawnCatalog* spawnCatalog=nullptr;
    struct Vacancy {
        uint32_t handle;unsigned teams;V3 position;
        bool aircraft=false;
        size_t model=SIZE_MAX,owner=0;
        uint32_t pilot=UINT32_MAX;
        int aboard=0;
    };
    bool crewReady(const Vacancy&,int side)const;
    uint32_t stationHandle(uint32_t handle)const;
    struct Pickup {
        unsigned until=0;size_t slot=0;int team=0;unsigned retry=0;
        // Stable instance and station within this round. Side changes
        // can replace both the pilot and passenger Information handles.
        size_t model=SIZE_MAX,owner=0;
    };
    std::vector<Vacancy> availableSeats,crew;
    std::unordered_map<uint32_t,Pickup> pickups;
    std::vector<uint32_t> desired;
    void refreshDrivers();
    void assignDriver(size_t slot,int team,uint32_t handle,unsigned until);
    bool freeDriver(uint32_t handle)const;
    bool changingHulls(const AiBotMainOwner&,const Task&,uint32_t target)const;
    std::vector<tactics::ShoreOrder> shoreOrders;
    std::vector<LandingSample> lastLandings;
    std::unordered_map<uint64_t,tactics::LandingProgress> crossings;
    std::vector<Sector> sectors;
    std::vector<int> sectorByArea,pointByArea;
    std::vector<std::unique_ptr<RouteField>> fields;
    std::vector<std::unique_ptr<Passage>> passages,arrivals;
    unsigned budget=0,localBudget=0,approachBudget=512;
    std::map<std::tuple<int,int,int>,tactics::AreaApproaches> approachOptions;
    bool connectAreas(const AiStrategicMap& map,AiBotPath& path,unsigned& limit);
    bool validateRoute(AiMoveToWaypoints&,const AiLiveInformation&,int side,int type,bool headOnly);
    uint32_t landingUsers=0;
    std::unordered_map<uint64_t,size_t> claims;
    int groundCount[2]{},openObjectives[2]{};
    unsigned now=0;
    bool enabled=false;
    Statistics stats;
    Impl(AiMainConstruction& m,const AiStrategicOrderSources& o,const AiStrategicAreaRegistry& a,
         const ConquestState& c,const Terrain& t,size_t count,AiInfantryEncounterSight* collision);
    const Task* task(const AiBotMainOwner& bot)const;
    uint64_t key(int team,uint32_t handle)const;
    bool available(V3 p,int type)const;
    void guide(AiBotMainOwner& bot,const AiLiveInformation& info,const Task& t);
    void sample(size_t slot,AiBotMainOwner& bot);
    void observeEnvironment(size_t,Task&,AiBotMainOwner&,const AiLiveInformation&);
    bool reachable(const Area* from,const Area& to,int group,int type,size_t si)const;
    bool destination(bool driver,const ConquestControlPointDefinition& point,
                     unsigned seed,int type,V3& out)const;
    bool clearRay(ObjectNode& owner,V3 a,V3 b);
    bool driveRay(ObjectNode& owner,V3 a,V3 b,int team,ObjectNode* contact=nullptr);
    bool stepAround(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info,V3 target,int type,bool water);
    void taxi(Task& t,AiBotMainOwner&,const AiLiveInformation&);
    void recordDriver(Task&,AiBotMainOwner&,const AiLiveInformation&,V3 velocity);
    void maneuver(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info);
    void assault(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info);
    void chooseFooting(size_t slot,Task&,const AiLiveInformation&);
    void findWaterExit(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info,float water);
    bool recoverExit(Task&,AiBotMainOwner&,const AiLiveInformation&);
    bool returnToGround(Task&,AiBotMainOwner&,const AiLiveInformation&,V3 goal,int type);
    void recover(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info);
    void stage(Task& t,AiBotMainOwner& bot,const Area& from,int type,bool idle);
    bool coverApproach(size_t slot,Task&,AiBotMainOwner&,const Sector&,int type);
    void observeOrder(Task&,AiBotMainOwner&,const AiMoveToWaypoints*);
    void assign(size_t slot,AiBotMainOwner& bot);
    void update(unsigned frame);
};
}
