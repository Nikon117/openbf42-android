// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ai_hosted_round.hpp"
#include "frame_workers.hpp"
#include "environment.hpp"
#include "weather_particles.hpp"
#include "front_skirmish.hpp"
#include "game_mods.hpp"
#include "compat/registry.hpp"
#include "tracer.hpp"
#include "animation_script.hpp"
#include "camera_shake.hpp"
#include "hud_profile.hpp"
#include "jeep_live.hpp"
#include "materials.hpp"
#include "scene_animation.hpp"
#include "soldier_body_presentation.hpp"
#include "soldier_mounted_ik.hpp"
#include "soldier_inventory.hpp"
#include "handheld_model.hpp"
#include "particle_effects.hpp"
#include "gameplay_audio.hpp"
#include "haptics.hpp"
#include "vehicle_weapons.hpp"
#include "vehicle_tracks.hpp"
#include "object_identity_registry.hpp"
#include "vehicle_hud_state.hpp"
#include "weapon_selection.hpp"
#include "terrain.hpp"
#include <chrono>
#include <android/log.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,"OpenBF42",__VA_ARGS__)
namespace mobile {
using namespace bf;
using Progress = std::function<void(int)>;
// The values are shared with MobileConfig. The occupied PCO determines
// the control map, including passengers seated in aircraft and ships.
enum TouchProfile {Foot=0,Ground=1,Fixed=2,Flight=3,Water=4};
TouchProfile touchProfile(const JeepLiveWorld&);
bool hasVerticalControls(const JeepLiveWorld&);
bool tiltingLift(const JeepLiveWorld&);
struct Controls {
    float strafe=0,forward=0,dx=0,dy=0;
    float gyroX=0,gyroY=0,assist=0;
    // Held pitch/bank and live turn rate, independent of camera deltas.
    float flightYaw=0,flightPitch=0,flightRoll=0;
    bool flightReady=false,autoCenter=true;
    // Per-seat correction for rotorcraft with persistent asymmetric torque.
    const VehicleDynamics* flightBody=nullptr;
    bool touchPiloting=false;
    // Direction keys are digital. Use separate engage and release edges
    // so small horizontal drift near straight ahead cannot toggle steering.
    int roadSteering=0;
    int stickSteering(TouchProfile profile){
        if(profile!=Ground){
            roadSteering=0;
            return int(strafe>.2f)-int(strafe<-.2f);
        }
        if(strafe>.30f)roadSteering=1;
        else if(strafe<-.30f)roadSteering=-1;
        else if(strafe*roadSteering<=.27f)roadSteering=0;
        return roadSteering;
    }
    float yawTrim=0;
    int trimPause=0;
    int gyroMode=0,seatRequest=0;
    std::array<float,5> sensitivity={1,1,1,1,1},gyroSensitivity={1,1,1,1,1};
    static size_t sensitivitySlot(TouchProfile profile,bool zoomed){
        if(profile==Foot)return zoomed?1:0;
        return profile==Flight?4:profile==Fixed?3:2;
    }
    int held=0,pressed=0;
    SoldierMouseSettings infantry{.25f,false},land{.25f,false},air{.25f,false};
    enum Button { Fire=1,Alt=2,Jump=4,Use=8,Reload=16,Next=32,Crouch=64,Prone=128,Pickup=256,Seat=512,
        ZoomMap=8192,Camera=16384,Gear=32768,FreeLook=65536,NextSeat=131072,PreviousSeat=262144,Walk=1<<22,Parachute=1<<23 };
    JeepLiveInput sample(JeepLiveWorld&);
};
struct Match {
    FrameWorkers workers;
    std::vector<AnimatedBundleModel::PoseJob> faceJobs;
    ModOverlay overlay;
    Vfs assets;
    Terrain terrain;
    LevelRenderSettings levelRender;
    Scene scene;
    VehicleModels vehicles;
    ConquestCatalog conquest;
    ContactMaterialLoad contacts;
    DamageMaterials damage;
    AnimationScriptProfile animations;
    CameraShakeDefinitions shakes;
    KitMenuProfile kits;
    SoldierInventoryCatalog inventory;
    VehicleWeaponCatalog weapons;
    MountedTracers tracers;
    std::map<std::string,float> previewObjects;
    SoldierPoseCameras cameras;
    SoldierLookLimits limits;
    ObjectIdentityRegistry identities;
    ParticleRandom effects;
    GameHaptics haptics;
    GameplaySoundBank soundBank;
    VehicleEffectSounds effectSounds;
    ParticleEffects particleData;
    WeatherParticles weather;
    std::unique_ptr<ParticleScene> particles;
    struct EngineEffect {
        size_t model,visual,level,node;
        uint64_t owner;
        bool running=false;
    };
    std::vector<EngineEffect> engineEffects;
    struct AttachedEffect {
        size_t model,node;
        ParticleEffectPlacement source;
        bool requested=true,running=false;
        std::vector<GameplaySoundEvent> sounds;
    };
    std::map<uint64_t,AttachedEffect> attachedEffects;
    void updateAttachedEffects();
    // Only stages with an active sound or visual need a removal check.
    // A wreck's ArmorState can remain allocated after its last update.
    struct ArmorEffectStage {
        ArmorSoundSelection sound;
        ArmorParticleSelection visual;
        bool initialized=false,committed=false,tracked=false;
    };
    std::map<std::pair<size_t,size_t>,std::shared_ptr<ArmorEffectStage>> armorEffects;
    void retireArmorEffects(size_t replacing=SIZE_MAX);
    struct WearableEffects {
        struct Source {size_t child;uint64_t owner;};
        std::vector<Source> sources;
        uint64_t kit=0;
        float remaining=0;
        bool seen=false,firing=false,active=false;
    };
    bool hasWearableEffects=false;
    std::map<std::pair<size_t,size_t>,WearableEffects> wearableEffects;
    void updateWearableEffects(float dt);
    void updateEngineEffects();
    struct ActiveEffect {
        struct Sound { GameplaySoundEvent event;M4 relative; };
        uint64_t id=0;
        std::vector<Sound> sounds;
    };
    std::map<std::pair<bool,uint64_t>,ActiveEffect> active;
    uint64_t serial=uint64_t(3)<<60;
    std::function<void(uint64_t,M4,std::optional<bool>)> moveSound;
    AnimationRandomStream random;
    unsigned variant=originalInitialBundleVariantOrdinal;
    int assistTarget=-1;
    float assistReach=85.f;
    bool sightDiagnostic=false;
    uint32_t spawnSeed=77;
    float fov=1;
    float vehicleFov=1;
    uint64_t viewSerial=0,seatSerial=0,ikSerial=0;
    bool handsVisible=true;
    const VehicleModel* poseVehicle=nullptr;
    std::unique_ptr<MountedSoldierIkBindings> mounted;
    int team=2, kit=1;
    std::unique_ptr<SceneAnimation> scenery;
    std::unique_ptr<SoldierFirstPersonModel> hands;
    std::unique_ptr<SoldierBodyVisualModel> body;
    std::map<std::string,std::unique_ptr<HandheldModel>> items;
    std::unique_ptr<SoldierPreview> soldier;
    std::unique_ptr<JeepLiveWorld> world;
    std::unique_ptr<AiHostedRound> bots;
    struct Rig {
        const VehicleModel* model=nullptr;
        std::map<size_t,std::unique_ptr<VehicleTrackMesh>> tracks;
        std::vector<size_t> contactVisuals;
        struct Contact {
            size_t spring=0;
            float depth=0;
            std::vector<V3> tread;
            const Mesh* wheel=nullptr;
            WheelEnvelope rim;
            V3 low{},high{},scale{1,1,1};
        };
        // Only allocated if a visible spring and its physics spring are
        // two exactly co-located, separately authored nodes.
        std::vector<size_t> wheelSources;
        size_t wheelSource(size_t index)const{
            return index<wheelSources.size()&&wheelSources[index]!=SIZE_MAX?wheelSources[index]:index;
        }
        std::vector<Contact> supports;
        std::vector<float> lift;
        bool parked=false;
    };
    std::vector<Rig> rigs;
    std::optional<uint32_t> gearTick;
    bool visualTrackClock=false;
    struct TrackSpan {
        VehicleTrackMesh::Update update;
        size_t part,first,last;
    };
    std::vector<TrackSpan> trackJobs;
    M4 vehicleVisualWorld(size_t model,size_t node)const;
    M4 camera=matrix_identity_float4x4;
    Match(const std::filesystem::path&,int team,int kit,unsigned count,const Progress&,const FrontMatchSettings* settings=nullptr,
        const GameModActivation* active=nullptr,std::array<uint32_t,2> display={1280,720});
    void bindSoldier();
    void loadEffects(VehicleModels&,Vfs&);
    void bindVehicleEffects(size_t model);
    void present(const VehicleWeaponEvent&);
    std::optional<M4> heldEffectPose(uint64_t owner) const;
    std::optional<M4> remoteHandRoot(size_t index,const std::string& key) const;
    std::optional<V3> handPoint(int player,const std::string& item,V3 offset,float tanY) const;
    void refreshBotEffects();
    void animate(float seconds);
    void bindItemPose();
    void mountedPose(MountedSoldierIkBindings::Phase);
    HandheldModel* selected();
    void adjustAim(JeepLiveInput&,float strength);
    struct ParkRow {std::string code,label,source;unsigned page;size_t local;bool airStart;};
    std::vector<ParkRow> directory;
    unsigned currentPage=0;
    void prepareTracks();
    // Non-rendering callers can use frame(), which also completes the last
    // visual batch. A renderer joins it before consuming any deformed mesh.
    [[nodiscard]] FrameWorkers::Batch startFrame(double dt,Controls& keys);
    void frame(double dt, Controls& keys);
    void finish(float dt);
    unsigned botLives() const;
};
}
