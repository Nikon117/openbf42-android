// SPDX-License-Identifier: GPL-3.0-or-later
#include "soldier_kit_model.hpp"
#include "soldier_kit_world.hpp"
#include "soldier_kit_geometry.hpp"
#include "animated_bundle_model.hpp"
#include "vehicle_model.hpp"
#include "collision_transform.hpp"
namespace bf {
M4 soldierRigidPartRoot(const M4& bone) {
    // BFSoldier0xd32b8..d3930 multiplies bone.absolute by the fixed
    // diag(-1,1,-1,1) mesh basis0x98cad0, then overwrites child.relative.
    return originalMatrixMultiply(animatedBundleBoneBasis(),bone);
}
namespace {
void require(bool ok,const std::string& reason){if(!ok)throw std::runtime_error(reason);}
}

SoldierKitVisualModel::SoldierKitVisualModel(Vfs& assets,const SoldierKitDefinition& kit) {
    const auto geometry=kit.worldGeometry&&kit.worldGeometry->declarations?kit.worldGeometry->declarations:SoldierKitGeometryCatalog::load(assets);
    for(size_t slot=0;slot<kit.kitParts.size();++slot){
        const auto& worn=kit.kitParts[slot];
        for(unsigned i=0;i<std::max(1u,worn.variants);++i){
            const auto name=worn.variants?worn.base+std::to_string(i+1):worn.base;
            const auto provider=kit.kitPartDefinitions.find(canonical(name));
            require(provider!=kit.kitPartDefinitions.end(),kit.source+": Missing KitPart provider: "+name);
            const auto& object=provider->second;
            const auto location=object.source+":"+std::to_string(object.sourceLine)+": "+name+": ";
            require((object.type=="kitpart"||object.type=="activekitpart")&&object.copyLinksCount==0,
                location+"Unsupported KitPart skeleton binding (class="+object.type+
                ", copyLinksCount="+std::to_string(object.copyLinksCount)+")");
            require(!object.bone.empty(),location+"KitPart lacks an authored bone");
            auto addMesh=[&](const std::string& geometryName,M4 attachment,size_t child=SIZE_MAX){
                if(geometryName.empty())return;
                const auto geometryFound=geometry->resolve(assets,geometryName);
                require(bool(geometryFound),location+"KitPart geometry declaration not in mounted object declarations: "+geometryName);
                const auto& g=*geometryFound;require((g.type=="standardmesh"||g.type=="treemesh")&&!g.file.empty(),location+"Unrecovered KitPart geometry class: "+g.type);
                SoldierKitVisualPart part;part.name=name;part.attachment=attachment;part.wornSlot=slot;part.childIndex=child;part.visible=!worn.variants;part.source=object.source;part.bone=object.bone;part.scale=g.scale;
                part.mesh=resolveGeometryFile(assets,assets.levelPrefix(),g.file,g.type=="treemesh");
                part.geometry=loadVehicleMesh(assets,part.mesh);parts.push_back(std::move(part));
            };
            addMesh(object.geometry,matrix_identity_float4x4);
            for(size_t i=0;i<object.children.size();++i){
                const auto& child=object.children[i];
                if(child.type=="spawnpoint")continue;
                if(child.type=="simpleobject"||child.type=="bundle")addMesh(child.geometry,child.relative,i);
                else require(object.type=="activekitpart"&&child.type=="effectbundle",
                    location+"Unsupported worn KitPart child "+child.name+" ("+child.type+")");
            }
        }
    }
}
void SoldierKitVisualModel::update(const SkeletalPose& parent,const SoldierInventory* owner) {
    demand(parent.world.size()==parent.bones.size(),"Kit binding requires transformed soldier skeleton");
    for(auto& part:parts) {
        if(owner)part.visible=owner->wornPartNames().at(part.wornSlot)==part.name&&
            (part.childIndex==SIZE_MAX||owner->wearingChild(part.wornSlot,part.childIndex));
        if(!part.visible)continue;
        const int bone=parent.find(part.bone);demand(bone>=0,"Missing original KitPart bone");
        part.relative=originalMatrixMultiply(part.attachment,soldierRigidPartRoot(parent.world[size_t(bone)]));
    }
}
}
