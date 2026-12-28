// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_model.hpp"
#include "vehicle_audio.hpp"
namespace bf {
// Effect identity is not a physical-object index. Preserve the actual ancestor
// so emitters can query its velocity at their world position.
struct WeaponEffectParent {
    enum class Kind {Detached,Soldier,Vehicle};
    Kind kind=Kind::Detached;
    size_t model=0;
};
// Native presentation messages emitted by the recovered weapon/projectile
// lifecycle. World owns event timing; the viewer only presents the result.
struct VehicleWeaponEvent {
    enum class Kind {Muzzle,MuzzleMove,MuzzlePose,WeaponSoundMove,ProjectileStart,ProjectileMove,ProjectileStop,Impact,EndEffect,MuzzleStop,Blast};
    Kind kind=Kind::Muzzle;
    uint64_t owner=0;
    std::string effect;
    M4 world=matrix_identity_float4x4;
    V3 velocity={0,0,0};
    uint32_t attackerMaterial=UINT32_MAX,targetMaterial=UINT32_MAX;
    bool materialEffect=false; // Explicit selection includes authored material -1.
    float angle=0,speed=0;
    // Impact selection differs from effect control on terrain: lookup angle1,
    // while angle retains the actual absolute collision cosine.
    float effectSelectionAngle=0;
    WeaponEffectParent emitterParent;
    float blastRadius=0;
    bool pooledChild=false; // Initialize visibility from the launch pose of a pooled body.
    bool attachToListener=false; // WeaponSoundMove follows the current viewing station.
};
inline uint64_t projectileChildEffectOwner(uint64_t projectile,size_t child){
    return (uint64_t(1)<<61)|(uint64_t(child)<<48)|(projectile&((uint64_t(1)<<48)-1));
}
struct VehicleProjectileVisual {
    uint64_t owner=0;
    std::string projectile;
    M4 world=matrix_identity_float4x4;
    V3 scale={1,1,1};
    uint32_t activation=0,ageTicks=0;
    // A projectile can carry a rotating assembly or a selected random
    // subtree. Only those objects need a snapshot of their child poses.
    std::vector<M4> childModels;
    std::shared_ptr<const VehicleModel> variant;
    const M4& localPose(size_t node,const VehicleModel& model) const {
        return node&&!childModels.empty()?childModels.at(node-1):model.nodes.at(node).model;
    }
};
struct VehicleProjectileEngineSound {
    uint64_t owner=0;size_t node=0;
    const VehicleNode* definition=nullptr;
    EngineSoundInput input;
};
struct VehicleWeaponDummyVisual {
    uint64_t owner=0;size_t node=0;
    const VehicleModel* model=nullptr;
    M4 world=matrix_identity_float4x4;
    // Borrowed for the draw pass only, so a visual override can identify
    // the correct mount even when several use one shared display mesh.
    const VehicleNode* mount=nullptr;
    const VehicleNode* parent=nullptr;
};
}
