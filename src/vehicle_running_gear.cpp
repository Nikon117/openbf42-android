// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle_running_gear.hpp"
#include "vehicle_graph.hpp"
#include "collision_transform.hpp"
#include <algorithm>

namespace bf {
WheelEnvelope WheelEnvelope::measure(V3 low,V3 high,V3 scale){
    const V3 a=low*scale,b=high*scale;
    const float y=std::fabs(b.y-a.y)*.5f,z=std::fabs(b.z-a.z)*.5f;
    const float radius=std::max(y,z);
    // A tyre or sprocket is centred on its local X axle. Preserve authored
    // geometry support for skids, offset linkages and irregular components.
    // Small billboard rollers can be vertically cropped at the belt.
    // A flat centred face still provides a full diameter on the other axis.
    const float ratio=std::fabs(b.x-a.x)<.05f*radius?.65f:.78f;
    if(!(radius>=.035f&&std::min(y,z)>=ratio*radius)||
       std::fabs(a.y+b.y)>.30f*radius||std::fabs(a.z+b.z)>.30f*radius)return {};
    return {radius,std::min(a.x,b.x),std::max(a.x,b.x)};
}
float WheelEnvelope::below(V3 axle)const{
    const float radial=std::sqrt(std::max(0.f,1.f-axle.y*axle.y));
    return radius*radial-std::min(lowX*axle.y,highX*axle.y);
}
VehicleRunningGear::VehicleRunningGear(const M4& pose):last_(pose),valid_(true){}
void VehicleRunningGear::wheel(VehicleCollisionGraph& graph,size_t n,float radius,bool needsContact){
    if(!(radius>0)||n>=graph.nodes.size())return;
    if(index_.empty())index_.assign(graph.nodes.size(),-1);
    if(index_[n]>=0)return;
    const auto& part=graph.model.nodes[n];
    if(part.parent<0||part.type!="spring")return;
    index_[n]=int(wheels_.size());
    wheels_.push_back({n,radius,part.model.columns[3].xyz,0,needsContact,{}});
}
void VehicleRunningGear::contact(size_t n,V3 motion,bool moving){
    if(!needsContact(n)||!simd::all(simd::isfinite(motion)))return;
    auto& wheel=wheels_[index_[n]];
    if(moving||!wheel.surfaceDelta)wheel.surfaceDelta=motion;
    supported_=true;
}
std::optional<VehicleRunningGear::Step> VehicleRunningGear::motion(const M4& a,const M4& b){
    const auto delta=b.columns[3].xyz-a.columns[3].xyz;
    // A spawn, a test-park transfer or a network correction is not a lap.
    if(!simd::all(simd::isfinite(delta))||simd_length_squared(delta)>64.f)return {};
    const auto oldForward=a.columns[2].xyz,forward=b.columns[2].xyz;
    const auto oldRight=a.columns[0].xyz,right=b.columns[0].xyz;
    const float cosine=simd_dot(oldForward,forward)+simd_dot(oldRight,right);
    const float sine=simd_dot(oldRight,forward)-simd_dot(oldForward,right);
    if(!(cosine>1.f)||!std::isfinite(sine))return {};
    const float turn=std::atan2(sine,cosine);
    const float chord=std::fabs(turn)<.001f?1.f:(.5f*turn/std::sin(.5f*turn));
    const auto midForward=simd::normalize(oldForward+forward);
    const auto midRight=simd::normalize(oldRight+right);
    return Step{simd_dot(delta,midForward)*chord,simd_dot(delta,midRight)*chord,turn};
}
void VehicleRunningGear::advance(VehicleCollisionGraph& graph,bool carried){
    const auto& root=graph.nodes.front()->object.worldTransform();
    if(!carried&&!supported_&&valid_&&simd_equal(last_,root))return;
    const auto step=valid_&&!carried?motion(last_,root):std::nullopt;
    last_=root;valid_=!carried;
    if(!step){
        if(supported_)for(auto& wheel:wheels_)wheel.surfaceDelta.reset();
        supported_=false;return;
    }
    supported_=false;
    travel_.distance+=step->forward;
    travel_.yaw+=step->turn;
    for(auto& wheel:wheels_){
        const auto& part=*graph.nodes[wheel.node];
        const auto surface=wheel.surfaceDelta;
        wheel.surfaceDelta.reset();
        if(wheel.needsContact&&!part.terrainIntersection&&!surface)continue;
        auto* parent=part.object.parent;
        if(!parent)continue;
        // Project the local path of the axle onto its actual steering plane.
        // Ignore vertical spring travel and chassis pitch when counting turns.
        const auto& basis=parent->worldTransform();
        const auto& origin=graph.model.nodes[wheel.node].relative;
        const auto axis=originalTransformDirection(basis,origin.columns[0].xyz);
        const V3 tangent=simd_cross(axis,root.columns[1].xyz);
        const float length2=simd_length_squared(tangent);
        if(length2<.25f)continue;
        const auto arc=root.columns[2].xyz*(step->forward-wheel.pivot.x*step->turn)
                      +root.columns[0].xyz*(step->side+wheel.pivot.z*step->turn);
        const auto travel=surface&&!part.terrainIntersection?arc-*surface:arc;
        const float metres=simd_dot(tangent,travel)/std::sqrt(length2);
        if(!std::isfinite(metres))continue;
        wheel.rotation=std::remainder(wheel.rotation+metres/wheel.radius,6.283185307179586f);
    }
}
bool VehicleRunningGear::pose(VehicleCollisionGraph& graph,size_t node,M4& transform)const{
    if(node>=index_.size()||index_[node]<0)return false;
    const auto& part=graph.nodes[node]->object;
    if(!part.parent||(part.flags&ObjectNode::absoluteMode))return false;
    const auto& wheel=wheels_[index_[node]];
    const auto& frame=part.parent->worldTransform();
    const auto& rest=graph.model.nodes[node].relative;
    const float sn=std::sin(wheel.rotation),cs=std::cos(wheel.rotation);
    const auto y=rest.columns[1].xyz,z=rest.columns[2].xyz;
    transform.columns[0].xyz=originalTransformDirection(frame,rest.columns[0].xyz);
    transform.columns[1].xyz=originalTransformDirection(frame,y*cs+z*sn);
    transform.columns[2].xyz=originalTransformDirection(frame,z*cs-y*sn);
    return true;
}
}
