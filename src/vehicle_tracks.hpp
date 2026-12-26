// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_model.hpp"
#include "vehicle_running_gear.hpp"
#include <functional>
namespace bf {
// AnimatedBundle tracks use the authored rest basis and suspension travel.
// Springs may be in the belt itself or a sibling bogie assembly. Soldier
// animations and state machines use their own paths.
void advanceAnimatedTextureOffset(V2& offset,V2 speed,float differentialRpm,float gearRatio);
struct TrackBone {std::string name;V3 translation={0,0,0};};
struct TrackInfluence {uint16_t bone=0;float weight=1;V3 local={0,0,0};};
struct TrackSkinVertex {V3 position={0,0,0};std::vector<TrackInfluence> influences;};
struct TrackSkin {
    std::vector<TrackSkinVertex> vertices;
    std::vector<std::string> boneNames;
};
std::vector<TrackBone> decodeTrackSkeleton(const Bytes&);
TrackSkin decodeTrackSkin(const Bytes&);
// Matches standard-mesh vertices to skin vertices using the original 4096
// buckets, same/previous/next bucket order, and strict squared-distance gate.
std::vector<std::vector<int>> matchTrackSkin(const Mesh&,const TrackSkin&);
class VehicleTrackMesh {
public:
    size_t node=0;
    Mesh mesh; // Per-instance rendering copy; shared collision geometry is untouched.
    V2 textureOffset={0,0};
    size_t matchedVertices=0,unmatchedVertices=0;
    uint64_t visualUpdates=0;
    // Pose and UV changes have different costs in the renderer. These
    // versions describe actual vertex data, independent of frame rate.
    uint64_t poseRevision=0,vertexRevision=0;
    VehicleTrackMesh(Vfs&,const VehicleModel&,size_t,const Mesh&);
    // Once per visual update, after suspension has produced child local poses.
    // differentialRpm and ratio are outputs of the parent PhysicsEngine; the
    // original call intentionally does not scale UV motion by dt or wrap it.
    void update(const VehicleModel&,float differentialRpm=0,float ratio=0);
    using LocalTransform=std::function<M4(size_t)>;
    void update(const LocalTransform&,float differentialRpm=0,float ratio=0);
    // Sample the live suspension on the owner. A prepared update writes
    // only this track's private vertex data, never the shared mesh.
    struct Update {
        VehicleTrackMesh* track;
        bool positions,uv;
        void run()const;
        void run(size_t part,size_t begin,size_t end)const;
    };
    Update prepare(const LocalTransform&,float differentialRpm,float ratio);
    Update prepareTravel(const LocalTransform&,const GroundTravel&);
    bool followsGround()const{return groundDriven;}
    bool hasTextureClock()const{return textureSpeed.x!=0||textureSpeed.y!=0;}
    // Pose-only refresh (e.g. a snapshot) must not advance texture phase.
    void updatePose(const VehicleModel&);
    void updatePose(const LocalTransform&);
    const std::vector<size_t>& boneNodes() const{return children;}
    // Vertices below each driving axle in its parent's reference frame.
    // The contact depth depends on both the roll and pitch of the chassis.
    std::map<size_t,std::vector<V3>> treadSupports(const VehicleModel&) const;
private:
    bool samplePose(const LocalTransform&);
    void deform(size_t part,size_t begin,size_t end);
    void scroll(size_t part,size_t begin,size_t end);
    struct RestBinding {
        size_t bone,node;V3 pivot;float originalHeight;float heightScale=1;
        size_t next=SIZE_MAX;
        float nextHeight=0,weight=0;
    };
    std::vector<RestBinding> restBindings;
    TrackSkin skin;
    std::vector<TrackBone> bones;
    std::vector<size_t> children;
    std::vector<std::vector<int>> matches;
    std::vector<std::vector<V2>> baseUv;
    V2 textureSpeed={0,0};
    bool groundDriven=false;
    struct Band {
        float lateral=0,periodsPerMetre=0,offset=0;
    };
    Band bands[2];
    std::vector<std::vector<uint8_t>> bandForVertex;
    void measureBands(const VehicleNode&);
};
}
