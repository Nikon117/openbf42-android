// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai/perception/ai_bot_sense.hpp"
#include "ai_server_vehicle_sight.hpp"
namespace bf {
struct Terrain;
struct AiMediumSoldierGround;
class AiTemplateRegistry;
class AiServerPlacedSpawnWorld;
class AiServerVehiclePositions;
class SoldierPlayerOwner;
class SoldierPlayerOwners;
class ServerSoldierActors;
class AiLiveInformationWorld;
class AiSoldierPrimaryWorld;
class AiSoldierKnowledge;
class AiBotObjectMap;
class AiBotRuntime;
struct AiBotRuntimeEntry;
struct AiSenseDirectionsState;
class AiEnvironmentGrids;
struct AiLiveInformation;
struct AiCoverSelectionInformation;
struct AiSightQueryWorld;
struct AiInfantryTakeCoverPlanServices;
struct AiEncounterSightContact {
    SoldierPlayerOwner* owner;
    uint32_t information;
    AiSoldierSensePoint point;
};
// Sight for the staged, on-foot encounter. The caller owns the actual
// observer-side Information generation and publishes the returned bone sample.
class AiInfantryEncounterSight {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool checkLine(V3 start,V3 end,const std::array<ObjectNode*,3>& excluded,
        bool coarse,float scale,bool checkCover,bool actorsSynchronized,
        const std::function<bool(ObjectNode&)>& skipRoot={});
public:
    AiInfantryEncounterSight(Vfs&,const Terrain&,const Scene&,std::function<float()> sharedUniform,const AiTemplateRegistry* shared=nullptr);
    ~AiInfantryEncounterSight();
    AiInfantryEncounterSight(const AiInfantryEncounterSight&)=delete;
    void bindLocalPlayer(SoldierPlayerOwner*);
    void bindActors(SoldierPlayerOwners&,ServerSoldierActors&,AiLiveInformationWorld&,AiSoldierPrimaryWorld&,
        AiSoldierKnowledge&,AiBotObjectMap&,AiBotRuntime&,std::function<double()> aiTime);
    // First-sight scan over the registered, on-foot combatants at their live poses.
    std::vector<AiEncounterSightContact> discover(SoldierPlayerOwner& observer,const M4& camera,float viewDistance,AiBotVisionMemory&,
        double budget=std::numeric_limits<double>::max(),std::function<double()> budgetClock={});
    const AiTemplateRegistry& templates() const;
    const Scene& navigationScene() const;
    // Only for the synchronous movement phase between the tactics pass
    // and application of player input to the world.
    void beginNavigationPass();
    void navigationMoved(ObjectNode&);
    bool navigationBlocked(V3 start,V3 end,ObjectNode& own);
    void bindPlacedVehicles(AiServerPlacedSpawnWorld&,std::function<AiServerVehiclePositions*(ObjectNode&)>,
        const std::vector<AiServerVehicleSight::Registration>* ordered=nullptr);
    void addPlacedVehicle(VehicleCollisionGraph&,AiServerVehiclePositions*);
    void removePlacedVehicle(VehicleCollisionGraph&);
    void refreshPlacedVehicle(VehicleCollisionGraph&);
    // Use the scheduler's observer, camera, budget and retained state with the
    // same map and live soldier queries as the playable encounter.
    void scan(AiBotSenseState&,double,AiBotVisionMemory&,AiSenseCandidateSortState&,AiBotSenseServices,
        std::vector<AiEncounterSightContact>* contacts=nullptr);
    void bindObserverMemory(AiBotRuntimeEntry&,AiBotVisionMemory&);
    void configureCovers(const SceneAiHierarchies& hierarchy,AiLiveInformationWorld&,AiEnvironmentGrids&,const std::function<double()>& time);
    const AiCoverSelectionInformation* coverInfo(const AiLiveInformation&);
    void bindCoverSampling(AiInfantryTakeCoverPlanServices&);
    AiSightQueryWorld& queryWorld();
    const void* objectIdentity(ObjectNode&)const;
    AiSenseDirectionsState& directions(SoldierPlayerOwner&);
    AiVisionMemoryPassServices memoryPass(SoldierPlayerOwner&,AiBotVisionMemory&,std::function<double()> budgetClock,const AiBotSenseState* retained=nullptr,
        std::function<const AiLiveInformation*()> currentEquipment={},std::function<M4()> playerCamera={},
        AiBotRuntimeEntry* registered=nullptr);
    bool blocked(V3 start,V3 end,const std::array<ObjectNode*,3>& excluded,
        bool coarse,float scale,bool checkCover);
    void supportAt(V3 feet,float x,float z,AiMediumSoldierGround&);
    // A synchronous set of nearby collision probes reads the same actor
    // poses. Only the first probe in a batch needs to publish those poses.
    bool movementBlocked(V3 start,V3 end,ObjectNode& own,bool sameFrame,ObjectNode* contact=nullptr,
                         const std::function<bool(ObjectNode&)>& skipRoot={}){
        return checkLine(start,end,{&own,contact,nullptr},false,1.f,false,sameFrame,skipRoot);
    }
    AiSenseTargetResult sample(SoldierPreview& observer,SoldierPreview& target,const M4& camera,
        float viewDistance,uint32_t observerTypes,uint32_t targetTypes,int observerSide,std::optional<int> targetLod);
    AiSoldierVisionResult revisit(SoldierPreview& observer,SoldierPreview& target,const M4& camera,
        float viewDistance,uint32_t observerTypes,uint32_t targetTypes,std::optional<int> targetLod,AiSpottedObject&);
};
}
