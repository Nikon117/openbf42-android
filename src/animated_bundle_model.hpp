// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "soldier_model.hpp"
namespace bf {
// Resolve the authored child class and animated geometry for a soldier part.
// Retains the parent's authored transform/visibility; never infers a model from
// the animation-state name or a vehicle/map identity.
SoldierVisualPart resolveSoldierChildVisual(Vfs&,SoldierVisualPart,const SoldierRigResources* rig=nullptr);
// AnimatedBundle::updateAnimations useSkeletonPartAsMain branch. The supplied
// name only enables this branch; retail uses local bones0 and1 after animation.
M4 animatedBundleBoneBasis();
M4 animatedBundleMainRoot(const M4& bone0,const M4& bone1);
void bindAnimatedBundleSoldierBones(SkeletalPose& child,const SkeletalPose& parent,size_t first,unsigned count);
class AnimatedBundleModel {
    Vfs* assets;
    SkeletalPose bindPose,pose;
    struct Clips {std::unordered_map<std::string,BoneAnimation> entries;size_t available=1024*1024;};
    std::shared_ptr<Clips> clips=std::make_shared<Clips>();
    const BoneAnimation& animation(const AnimationClip&);
public:
    SoldierVisualPart definition;
    SkinnedMesh geometry;
    bool deferSkinUntilDraw=false;
    AnimatedBundleModel(Vfs&,SoldierVisualPart);
    void reset();
    // AnimatedBundle::setGeometry replaces the mesh while retaining its
    // existing animation/skeleton instance (0xc536c).
    void replaceGeometry(const Mesh&,TrackSkin);
    // AnimatedBundle reset-state branch restores local matrices only; bound
    // absolute modifiers and disabled-subtree state survive.
    void restoreLocalBindPose();
    void setRelativeBoneTransform(size_t,const M4&);
    void setPostAbsoluteBoneTransform(size_t,const M4&);
    // BFSoldier count>0 binding: root receives the parent's absolute matrix;
    // subsequent bones receive parent locals and any existing modifiers.
    void bindSoldierBones(const SkeletalPose&,size_t first,unsigned count);
    // Animation clock is owned by AnimatedBundle's display update. This only
    // samples its current/previous state and builds local skinned geometry.
    // The owner resolves lazy clips and advances clocks before dispatch.
    // Each job holds only references stable until the frame joins.
    struct PoseJob {
        AnimatedBundleModel* model;
        const BoneAnimation *previous=nullptr,*current=nullptr;
        float previousPhase=0,phase=0,blend=0;
        bool loopPrevious=false,loopCurrent=false;
        void run()const;
    };
    PoseJob preparePose(const AnimationInstance*);
    void update(const AnimationInstance&);
    void update(const AnimationInstance*);
    const SkeletalPose& skeleton() const{return pose;}
};

// Render-only template animation. Child skins can share an ancestor's
// skeleton/state without joining a soldier rig or a vehicle track system.
class ScriptedBundlePlayer {
    AnimationInstance animation;
    AnimatedBundleModel model;
    AnimationRandomStream random;
    uint32_t initialSeed=0,sampled=0;
    bool initialized=false;
public:
    using Properties=std::map<std::string,std::string>;
    template<class Nodes> static const Properties* binding(const Nodes& nodes,size_t index){
        const std::string* skeleton=nullptr;
        for(;;){
            const auto& n=nodes.at(index);
            if(auto sk=n.properties.find("createskeleton");sk!=n.properties.end()){
                if(skeleton&&canonical(*skeleton)!=canonical(sk->second))return nullptr;
                if(n.properties.count("setanimationstate"))return &n.properties;
                skeleton=&sk->second;
            }
            if(n.parent<0||size_t(n.parent)>=index)return nullptr;
            index=size_t(n.parent);
        }
    }
    ScriptedBundlePlayer(Vfs&,const AnimationStates&,const Mesh&,const std::string& skin,const Properties&,uint32_t seed);
    // Start from an unsampled binding, never from another object's live pose.
    ScriptedBundlePlayer(const ScriptedBundlePlayer& prototype,uint32_t seed);
    // Restore this placement after it has spent a frame outside the view.
    void restart(const ScriptedBundlePlayer& prototype);
    size_t estimatedInstanceBytes()const;
    const Mesh& sample(uint32_t ageTicks);
};
}
