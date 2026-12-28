// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "animated_bundle_model.hpp"
#include <memory>
namespace bf {
struct SoldierKitGeometryCatalog;
struct HandheldVisualNode {
    std::string name,type,skeleton,boundBone,mesh;
    int parent=-1;
    bool mainBone=false;
    M4 relative=matrix_identity_float4x4;
    V3 scale={1,1,1};
    std::vector<float> lodSquaredDistances;
};
struct HandheldVisualDefinition {
    std::string name;
    std::vector<HandheldVisualNode> nodes;
    // Preorder ranges keep each complete branch (including its LOD and
    // animation nodes) immutable. Selection changes visibility, never meshes.
    struct Branch {std::string name;size_t first,end;};
    struct Variant {std::string key;std::vector<Branch> alternatives;};
    std::vector<Variant> variants;
    std::vector<std::string> unresolved;
    // Bounded ordered model projection; runtime effects remain owned by their
    // components. Retains all children of the recovered distance selector.
    static HandheldVisualDefinition load(Vfs&,const std::string& name,const std::string& source,
        std::shared_ptr<const SoldierKitGeometryCatalog> geometry={});
};
M4 animatedBundleBoundChild(const M4& boneLocal);
class HandheldModel {
    Vfs* assets;
    const AnimationStates* states;
    struct Skeleton {
        SkeletalPose bind,pose;
        std::unique_ptr<AnimationInstance> animation;
    };
    std::map<size_t,Skeleton> skeletons;
    std::map<std::string,BoneAnimation> clips;
    std::vector<uint8_t> enabled;
    void selectBranches(const std::map<std::string,std::string>*);
    bool active(size_t n)const{return enabled.empty()||enabled[n];}
    size_t commandNode=0;
    const BoneAnimation& clip(const AnimationClip&);
    void sample(size_t);
    void updateSkeleton(size_t,float,const AnimationRandom&);
public:
    HandheldVisualDefinition definition;
    std::vector<M4> transforms; // Relative to the soldier, after hand binding.
    std::map<size_t,Mesh> geometry;
    HandheldModel(Vfs&,HandheldVisualDefinition,const AnimationStates&);
    // Preload never consumes Bundle's construction ordinal. Bind the exact
    // choice retained by the actual HandFireArms, including dropped Kit reuse.
    void selectChildVariants(const std::map<std::string,std::string>&);
    void reset();
    // c54c8: the main root forwards to its first child's first child. A changed
    // state performs the original immediate zero-time visual update.
    void setAnimationState(int,const AnimationRandom&);
    void advance(float,const AnimationRandom&);
    // d31d8 supplies the soldier's absolute hand bone in soldier-local space.
    // c56e4 advances the complex child before deriving the main root matrix.
    void update(const M4& hand);
    const AnimationInstance* animation() const;
    const SkeletalPose* skeleton(size_t node) const;
    M4 root() const{return transforms.at(0);}
    M4 visualRoot(const M4& hand)const{
        return animatedBundleMainRoot(hand,skeletons.at(0).bind.bones.at(1).local);
    }
    // Original DistCompareSelector2 is controlled by the draw pass, not by a
    // first-person flag. Every ancestor LOD branch must admit this node.
    bool nodeVisible(size_t,const M4& soldierWorld,V3 cameraWorldPosition,
        float renderFieldOfView,float distanceLodFactor=1,bool comparisonPass=true,
        bool forceHighest=false) const;
};
}
