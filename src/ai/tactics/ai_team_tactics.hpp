// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include "bfnav/mesh/async_routes.hpp"
namespace bf {
class AiMainConstruction;
class AiInfantryEncounterSight;
class AiServerVehiclePositions;
class AiServerPlacedSpawnWorld;
class AiServerSoldiers;
struct SoldierSpawnCatalog;
class AiMoveToWaypoints;
struct AiLiveInformation;
class AiBotMainOwner;
struct AiBehaviorDeclaration;
class AiStrategicAreaRegistry;
struct AiStrategicOrderSources;
enum class AiAreaRole : uint8_t;
struct AiGroundOrderResult;
class ConquestState;
struct Terrain;

// One coordinator per local hosted round. Orders and the path interpreter
// remain the owners of navigation. Only public objectives, friendly intent
// and the bot's own observations are available for scoring.
class AiTeamTactics {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    struct MeshStatistics {
        uint64_t submitted=0,stale=0,complete=0,noStart=0,noGoal=0,partial=0;
        uint64_t exhausted=0,maskConflict=0,projected=0,checked=0,adopted=0,orders=0;
        uint64_t changed=0,switched=0,unavailable=0,displaced=0,expired=0,segment=0,layerTargets=0;
    };
    struct Statistics {
        MeshStatistics footMesh,roadMesh;
        uint64_t validatedApproaches=0,unavailableApproaches=0;
        uint64_t contexts=0,underFire=0,heard=0,coverChecks=0,screened=0,inRange=0,trafficAware=0,supported=0;
        uint64_t updates=0,online=0,areas=0,links=0,points=0,alive=0,eligible=0,walking=0,review=0;
        uint64_t considered=0,issued=0,redirected=0,approaches=0,holds=0,reinforced=0;
        uint64_t relieved=0,perimeter=0;
        uint64_t vehicleRoutes=0,vehicleSegments=0,replans=0;
        uint64_t slides=0,parallelMoves=0,disengaged=0,failedArcs=0,queueMoves=0,encounters=0,remote=0,multiple=0,passes=0,pushes=0,cleared=0;
        uint64_t offers=0,changedGroup=0,onFoot=0,assignedDriver=0,expired=0,abortedTransfers=0;
        uint64_t crewOffered=0,crewBoarded=0,crewReassigned=0;
        uint64_t recoveries=0,abandoned=0,reservations=0,conflicts=0;
        uint64_t beached=0,unload=0,ashore=0;
        uint64_t taxi=0,armoured=0,approachesByWater=0,retainedLandings=0,exits=0,hops=0,bounds=0,staged=0,yielding=0,probes=0,escaped=0,reverse=0;
        uint64_t targeted=0,routed=0,clear=0,waiting=0,linksVisited=0,detours=0,steps=0,banks=0;
    };
    AiTeamTactics(AiMainConstruction&,const AiStrategicOrderSources&,
                  const AiStrategicAreaRegistry&,const ConquestState&,const Terrain&,size_t,AiInfantryEncounterSight*);
    ~AiTeamTactics();
    void shutdownNavigation();
    bfnav::mesh::AsyncRoutes::Totals meshTotals()const;
    void update(unsigned frame);
    void bindVehicles(AiServerPlacedSpawnWorld&,AiServerSoldiers&,const SoldierSpawnCatalog&);
    int availableDrivers(int side,float x,float z,float radius)const;
    std::optional<size_t> driverSpawn(size_t slot,int team,int& group);
    uint32_t requestedDriver(const AiBotMainOwner&)const;
    uint32_t driverUse(AiBotMainOwner&);
    bool keepAircraftStation(const AiBotMainOwner&,uint32_t candidate)const;
    bool strandedDriver(const AiBotMainOwner&)const;
    bool exitLandingCraft(AiBotMainOwner&)const;
    bool landingReady(AiBotMainOwner&,const AiLiveInformation& hull,const AiServerVehiclePositions&,int footMap,
                      float bow,float stern,float beam,bool touching,float speed,bool nativeLanding);
    bool planLanding(AiBotMainOwner&,const AiLiveInformation&,AiGroundOrderResult&);
    void refineGroundOrder(AiBotMainOwner&,const AiLiveInformation&,AiMoveToWaypoints&);
    AiAreaRole areaRole(int area,int side)const;
    float objectiveWeight(int area,int side,bool attack)const;
    bool releaseGuard(AiBotMainOwner&,int home,int destination);
    float preference(const AiBotMainOwner&,const AiBehaviorDeclaration&)const;
    float searchRadius(const AiBotMainOwner&)const;
    bool mayApproach(const AiBotMainOwner&,uint32_t handle)const;
    void reserve(const AiBotMainOwner&,uint32_t handle);
    struct Station {
        uint32_t handle,primary;
        float x,z;
        int hullType;
        bool driver;
    };
    float stationValue(const AiBotMainOwner&,Station,float original)const;
    const Statistics& statistics()const;
    struct Assignment {
        int point=-1;
        float distance=0;
        unsigned noProgress=0;
        bool entering=false,enemy=false;
        unsigned issued=0;
        int area=-1,destination=-1;
        bool hasBank=false,holding=false,detouring=false,steering=false,staging=false;
        unsigned legs=0;
        float bankX=0,bankZ=0;
        uint32_t driverTarget=UINT32_MAX,blocking=UINT32_MAX;
        float vehicleX=0,vehicleZ=0;
    };
    Assignment assignment(const AiBotMainOwner&)const;
    // Read-only observation of a published traffic sample. Test runners
    // can compare the proposed maneuver, its grant and the actual packet.
    struct RoadObservation {
        uint32_t blocker=UINT32_MAX;
        int decision=0,candidate=0;
        float dx=0,dz=0,speed=0,front=0,rear=0,width=0,gap=0,across=0;
        float turn=0,power=0,frontRoom=0,rearRoom=0;
        unsigned lanes=0,wallMask=0,cellMask=0;
        unsigned motion=0,advanced=0;
        float legX=0,legZ=0;uint32_t yieldingTo=UINT32_MAX;
        bool stalled=false,contact=false,backing=false;
    };
    std::optional<RoadObservation> roadObservation(const AiBotMainOwner&)const;
    struct LandingSample {
        uint32_t hull=UINT32_MAX;
        unsigned signal=0,exit=0,dry=0;
        float depth=0,speed=0,distance=0;
        bool contact=false,inZone=false;
    };
    LandingSample lastLanding(size_t slot)const;
};
}
