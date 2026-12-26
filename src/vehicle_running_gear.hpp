// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include <cmath>
#include <optional>
#include <vector>

namespace bf {
class VehicleCollisionGraph;
// The contact solver owns the instantaneous impulses. The accumulated
// distance is the signed, measured motion of the chassis, in metres.
// Both texture and wheel presentation read this state after the last tick.
struct GroundTravel {
    double distance=0,yaw=0;
    double at(float lateral)const{return distance-double(lateral)*yaw;}
};
struct WheelEnvelope {
    float radius=0,lowX=0,highX=0;
    static WheelEnvelope measure(V3 low,V3 high,V3 scale);
    // A masked wheel can be a pair of square quads. The invisible corners
    // are not part of its rolling surface.
    float below(V3 axle)const;
};
class VehicleRunningGear {
    struct Wheel {
        size_t node;
        float radius;
        V3 pivot;
        float rotation=0;
        bool needsContact=false;
        std::optional<V3> surfaceDelta;
    };
    M4 last_=matrix_identity_float4x4;
    std::vector<Wheel> wheels_;
    std::vector<int> index_;
    GroundTravel travel_;
    bool valid_=false,supported_=false;
public:
    explicit VehicleRunningGear(const M4& initial);
    void wheel(VehicleCollisionGraph&,size_t node,float radius,bool needsContact);
    bool needsContact(size_t n)const{
        return n<index_.size()&&index_[n]>=0&&wheels_[index_[n]].needsContact;
    }
    // A tyre on an object may be above the terrain. The support's
    // displacement includes rotation of a ship about its own centre.
    void contact(size_t,V3 surfaceDelta,bool moving);
    void advance(VehicleCollisionGraph&,bool carried);
    const GroundTravel& travel()const{return travel_;}
    // The caller supplies the current suspension centre. Steering belongs
    // to the parent frame and the authored basis remains intact.
    bool pose(VehicleCollisionGraph&,size_t node,M4&)const;
    struct Step {float forward,side,turn;};
    static std::optional<Step> motion(const M4& before,const M4& now);
};
}
