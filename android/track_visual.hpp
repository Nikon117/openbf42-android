// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_model.hpp"
#include "visibility.hpp"
#include <algorithm>
#include <cmath>

namespace mobile {
// A skinned track can contain short collision springs inside a longer row
// of separately modelled wheels. Only omit a complete pair of contact
// visuals when both have an overlapping wheel in that same band. Leave the
// original graph, collision meshes, grip, suspension and bone links alone.
inline std::vector<size_t> contactWheelVisuals(const bf::VehicleModel& model,
                                               const bf::VehicleModels& assets,size_t band){
    struct Wheel {size_t index;float radius;};
    std::vector<Wheel> wheels,contacts;
    auto& parent=model.nodes.at(band);
    for(auto i:parent.animationBoneNodes){
        if(i>=model.nodes.size())return {};
        const auto& n=model.nodes[i];
        if(n.parent!=int(band)||n.type!="spring"||!n.initiallyVisible()||n.seatedAlternative)continue;
        auto grip=n.properties.find("grip");
        auto geo=assets.meshes.find(n.mesh);
        if(grip==n.properties.end()||geo==assets.meshes.end())continue;
        const VisualBox box(geo->second);
        if(!box.valid)continue;
        float radius=std::abs((box.high.y-box.low.y)*n.meshScale.y)*.5f;
        auto mode=bf::canonical(grip->second);
        if(mode=="c_pgfenginedummygrip")wheels.push_back({i,radius});
        if(mode=="c_pgfenginegrip")contacts.push_back({i,radius});
    }
    if(wheels.size()<3||contacts.size()!=2)return {};
    if(model.nodes[contacts[0].index].mesh!=model.nodes[contacts[1].index].mesh)return {};
    size_t previous=SIZE_MAX;
    for(auto& contact:contacts){
        const auto& n=model.nodes[contact.index];
        auto a=n.relative.columns[3].xyz;
        size_t match=SIZE_MAX;
        for(auto& wheel:wheels){
            const auto& other=model.nodes[wheel.index];
            if(other.mesh==n.mesh||wheel.radius<=contact.radius)continue;
            auto b=other.relative.columns[3].xyz;
            if(a.y-contact.radius>=b.y-wheel.radius||std::abs(a.z-b.z)>.5f*contact.radius||
               simd_distance_squared(a,b)>=wheel.radius*wheel.radius)continue;
            if(std::count_if(wheels.begin(),wheels.end(),[&](auto& q){
                return model.nodes[q.index].mesh==other.mesh;
            })<3)continue;
            if(match!=SIZE_MAX)return {};
            match=wheel.index;
        }
        if(match==SIZE_MAX||match==previous)return {};
        previous=match;
    }
    return {contacts[0].index,contacts[1].index};
}
}
