// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include <cstdint>
#include <cmath>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bf::bfnav {
using ObjectKey=uintptr_t; // opaque, snapshot-local identity; never dereferenced
// This affects steering only. The world still resolves contact, damage,
// friendly fire and the motion of each pedestrian through normal physics.
inline bool drivePast(int side,int otherSide,bool pedestrian,bool vehicle){
    return pedestrian||(vehicle&&side>0&&otherSide>0&&side!=otherSide);
}
// Geometry is expressed in world space, in metres. X/Z are the ground plane.
// The vertical interval is independent of the horizontal OBB (bridges/decks).
struct Body {
    ObjectKey key=0;
    uint32_t generation=UINT32_MAX; // optional Information handle
    V3 centre{},forward{0,0,1},velocity{};
    float halfWidth=.35f,halfLength=.35f,halfHeight=.85f;
    bool foot=false,settled=false;
    bool cooperative=false,naval=false,air=false,walkableDeck=false;
    // Identity of the current physical carrier. A load becomes an
    // independent obstacle again as soon as its live hold is dropped.
    ObjectKey assembly=0;
    int team=0;
    bool mobileVehicle=false,advancing=false;
    uint32_t collisionGroups=0;
    bool occupied=false;
    bool wounded=false;
    // Local extents remain constant as a hull rolls or climbs a slope.
    // World half-extents above still govern contact and dynamic sweeps.
    float localRadius=0,localHeight=0;
    bool detailedContact=false;
    bool pass(const Body& other)const{
        return advancing&&!foot&&drivePast(team,other.team,other.foot,other.mobileVehicle);
    }
    bool sharedRoadTraffic(const Body& peer)const{
        // A same-direction column can come to a complete stop at a
        // merge. Preserve the realtime follow/yield interaction instead
        // of rerouting around each temporarily stationary member.
        return mobileVehicle&&!air&&!naval&&team>0&&peer.team==team&&
               peer.mobileVehicle&&peer.cooperative&&!sameVehicle(peer)&&
               (!peer.settled||forward.x*peer.forward.x+forward.z*peer.forward.z>.55f);
    }
    bool sameVehicle(const Body& p) const {
        return key==p.key||(assembly&&assembly==p.assembly);
    }
    V3 right() const {return {forward.z,0,-forward.x};}
    // Route points follow the model pivot. The collision box of an
    // asymmetric vehicle (e.g. a sidecar) can be offset from that line.
    float halfWidthFrom(V3 pivot)const{
        const V3 offset=centre-pivot;
        return halfWidth+std::fabs(offset.x*forward.z-offset.z*forward.x);
    }
};
struct Hit {
    ObjectKey key=0;
    float time=0; // seconds from start of the sweep
    bool settled=false;
};
// Immutable after construction. Physics owner publishes a new snapshot;
// callers perform read-only queries, and never retain pointers to game objects.
struct RoadWalls;
class Snapshot {
    static constexpr float cellSize=12.f, prediction=6.f;
    std::vector<Body> bodies_;
    std::unordered_map<ObjectKey,size_t> byKey_;
    std::unordered_map<uint64_t,std::vector<size_t>> grid_;
    std::vector<size_t> wide_;
    std::unordered_map<ObjectKey,std::vector<size_t>> loads_;
    struct FirstCell {int x,z;};
    std::vector<FirstCell> first_;
    template<class Visitor> bool visit(const Body&,V3 displacement,Visitor&&) const;
public:
    explicit Snapshot(std::vector<Body> bodies={});
    const Body* find(ObjectKey key) const;
    size_t size() const {return bodies_.size();}
    // Swept SAT with relative velocity, including vertical interval. An
    // initially overlapping hull may move out, but cannot drive deeper in.
    std::optional<Hit> sweep(const Body& self,V3 displacement,float duration,
                             float margin=.12f,float startTime=0.f,
                             bool settledOnly=false,ObjectKey contact=0) const;
    bool nearby(const Body&,float radius) const;
    unsigned friendlyDrivers(V3 position,int team,float range,unsigned limit) const;
    struct Support {
        unsigned soldiers=0,advancing=0,injured=0,drivers=0,queued=0;
    };
    // Nearby teammates only. Enemy contact and identification remain
    // exclusively with the original sight, fire and hearing memories.
    Support support(ObjectKey owner,V3 position,int team,V3 towards)const;
    // Project only stationary, unoccupied bodies for this steering sample.
    // Live encounters and braking continue to use the full snapshot.
    void parkedEdges(const Body&,float reach,RoadWalls&)const;
    bool carries(ObjectKey key)const{return !loads_.empty()&&loads_.count(key)!=0;}
    std::vector<const Body*> neighbors(const Body&,float radius,float age=0,size_t limit=SIZE_MAX) const;
    // Approximate ground-vehicle arc, sampled with rotational swept margin.
    std::optional<Hit> vehicleRisk(const Body&,float signedSpeed,float turnRate,
                                   float horizon,float margin=.2f,float snapshotAge=0.f,ObjectKey contact=0) const;
};
// Physics-owner state: settle only after continuous observed low speed AND
// small displacement; a new generation, missed sample or movement resets it.
class ObstacleTracker {
    struct State {V3 centre{},forward{};uint32_t generation=UINT32_MAX;float since=0,last=0;};
    std::unordered_map<ObjectKey,State> records_;
public:
    std::vector<Body> update(std::vector<Body>,float now);
    void clear(){records_.clear();}
};
}
