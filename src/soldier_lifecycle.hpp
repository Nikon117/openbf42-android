// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_model.hpp"
#include <functional>
#include <optional>

namespace bf {
struct RespawnPlayer {
    int team=-1,requestedGroup=0;
    bool alive=false;
    float remaining=-1;
    unsigned punishedTeamKills=0;
    // Explicit identity supplied by the native player owner. Original server
    // player-ID allocation/network replication is a separate owner.
    int id=0;
    float lastVehicleToggle=-99999.f; // BFPlayer +a8, including spawn reset and toggle cooldown.
    uint32_t returnVehicleId=UINT32_MAX; // BFPlayer+7c; guided FireArms launch/exit return root.
};
class HostedSpawnQueue;
// GameServer::init and gameStatusPlaying. One instance belongs to the world,
// not to a soldier or a particular life. Menu selection is separate state.
struct RespawnClock {
    using SpawnAttempt=std::function<bool(RespawnPlayer&)>;
    bool spawnPlayers=true,waves=true;
    float fixedDelay=3,waitInterval=20,windowDuration=5;
    float waiting=0,windowRemaining=5,teamKillPenalty=1;
    unsigned pollCountdown=0;
    float joinDelay() const;
    float deathDelay(unsigned punishedTeamKills=0) const;
    void killed(RespawnPlayer&) const;
    // The default poll retains the original cadence. Hosted AI can share
    // a wave with local players without advancing the clock a second time.
    void update(float dt,const std::vector<RespawnPlayer*>&,
        const SpawnAttempt& attempt,HostedSpawnQueue* bots=nullptr);
};

// Per hosted round. Only indices survive a poll, so a corpse or a replaced
// player cannot be held alive by a pending spawn. The local prefix continues
// to use the server's normal input and poll cadence.
class HostedSpawnQueue {
    std::array<std::vector<size_t>,2> ready_;
    std::array<size_t,2> next_{};
    unsigned side_=0;
    uint64_t tick_=0;
    std::vector<uint64_t> used_;
    unsigned spacing_=0;
public:
    size_t localCount=0;
    void poll(const RespawnClock&,float dt,const std::vector<RespawnPlayer*>&,
              const RespawnClock::SpawnAttempt&,bool ordinary);
    std::optional<size_t> point(const std::vector<size_t>& eligible,uint32_t random)const;
    void occupied(size_t index);
};

struct SoldierSpawnPoint {
    std::string name;
    int group=0,spawnId=0;
    M4 authoredWorld=matrix_identity_float4x4;
    int vehicle=-1,node=-1;
    float minimumHeight=-1;
    bool active=true,enterOnSpawn=false,aiEnterOnSpawn=false,parachute=false;
    bool vehicleInstance=false;
    int carrier=-1;
    uint64_t kitOwner=0;
};
struct SoldierSpawnGroup {
    int id=0,team=-1;
    std::string name;
    bool active=true,disableHumans=false,disableBots=false;
    std::vector<size_t> points;
    bool teamCanChange=true; // BFSpawnGroup constructor +0x1d.
    uint64_t membershipRevision=0;
    std::string icon;
};
struct SpawnPointInputs {
    V3 worldPosition={0,0,0};
    V2 boundsMinimum={0,0},boundsMaximum={0,0};
    float terrainHeight=0,waterLevel=0;
    unsigned terrainMaterial=0,deadlyMaterial=7; // GameServer constructor +0x4ac.
    bool active=true,ancestorArmorCritical=false,enterableVehicleAvailable=false;
    // BFfindEntryPoint executes only after the earlier admission gates pass.
    std::function<bool()> queryEnterableVehicle={};
};
bool originalSpawnPointActive(const SoldierSpawnPoint&,const SpawnPointInputs&,bool bot=false);
struct SoldierSpawnCatalog {
    std::vector<SoldierSpawnPoint> points;
    std::map<int,SoldierSpawnGroup> groups;
    std::map<int,V3> preSpawnCameras;
    std::map<int,std::string> soldierTemplates;
    std::map<std::pair<int,int>,std::string> kits;
    // Literal mode script projection, retaining vehicle-node references.
    static SoldierSpawnCatalog load(Vfs&,const std::string& levelPrefix,const VehicleModels&);
    static SoldierSpawnCatalog load(Vfs&,const std::string& levelPrefix,const VehicleModels&,const std::string& modeDirectory);
    // Keep declarations for groups whose last live SpawnPoint was removed.
    std::map<int,SoldierSpawnGroup> emptyGroups;
    void registerVehicle(size_t vehicle,const VehicleModel&,bool instance);
    std::vector<size_t> freeWornPoints;
    size_t registerWorn(int carrier,uint64_t kit,const std::string& name,
                        const std::map<std::string,std::string>& properties,const M4& relative);
    void removePoint(size_t index);
    void assignControlPointGroup(int group,int team);
    std::vector<size_t> eligible(int group,int team,
        const std::function<SpawnPointInputs(const SoldierSpawnPoint&)>&,bool bot=false) const;
    // Original rand()%count. Caller supplies the random value because the
    // retail stream is shared with systems not all implemented by the port.
    std::optional<size_t> choose(int group,int team,uint32_t randomValue,
        const std::function<SpawnPointInputs(const SoldierSpawnPoint&)>&,bool bot=false) const;
};
uint32_t originalSpawnRandom(uint32_t& state);
// Normal human spawnPlayer branch: authored position +1Y and point velocity.
V3 originalSoldierSpawnPosition(const M4& pointWorld);
// spawnPlayer's recovered Mat4 -> yaw/pitch/roll (degrees) extraction.
V3 originalSoldierSpawnAngles(const M4& pointWorld);

// Recovered local death-camera branch with no other players to spectate.
// Both retail camera types use this first three-second rise; thereafter type
// 0 and type 1 without a tracked corpse retain their last transform.
class SoldierDeathCamera {
    M4 view_=matrix_identity_float4x4,death_=matrix_identity_float4x4;
public:
    bool active=false;
    float elapsed=-1;
    void begin(const M4& deathObjectWorld,V3 velocity,V3 preSpawnCamera);
    void preSpawn(V3 position);
    void end(){active=false;}
    void update(float dt,const std::function<float(float,float)>& terrainHeight);
    M4 transformation(float waterLevel,const std::function<float(float,float)>& terrainHeight);
    const M4& objectTransformation()const{return view_;}
};
}
