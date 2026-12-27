// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Diagnostic build only. Inspect authored model hierarchies in the live
// mount, including the visual-only engine, seat, distance and wreck branches.
#include "vehicle_model.hpp"
#include "willy_ground_physics.hpp"
#include "vehicle_tracks.hpp"
#include "track_visual.hpp"
#include "collision_transform.hpp"
#include <iostream>
#include <fstream>
#include <iomanip>
#include <set>
#include <cmath>

namespace vehicle_audit {
// Comparison input for the active view versus the complete packed catalog.
// Record the complete parent chain, including non-rendered coordinate bases.
inline void geometry(std::ostream& stream,const bf::VehicleModel& m,const bf::VehicleModels& models){
    if(m.nodes.empty())return;
    stream<<"ROOT "<<m.name<<" "<<m.nodes[0].source<<"\n";
    auto vector=[&](bf::V3 v){stream<<" "<<v.x<<" "<<v.y<<" "<<v.z;};
    for(size_t i=0;i<m.nodes.size();++i){
        const auto& n=m.nodes[i];
        stream<<i<<" "<<n.parent<<" "<<n.type<<" "<<n.name<<" "<<(n.mesh.empty()?"-":n.mesh)
              <<" "<<(n.seatedMesh.empty()?"-":n.seatedMesh)<<" "<<n.initiallyVisible();
        vector(n.model.columns[3].xyz);
        for(int axis=0;axis<3;++axis)vector(n.model.columns[axis].xyz*n.meshScale[axis]);
        vector(n.relative.columns[3].xyz);
        auto mesh=models.meshes.find(n.mesh);
        if(mesh!=models.meshes.end()){
            const mobile::VisualBox drawn(mesh->second);
            if(drawn.valid&&std::getenv("OB42_PARK_PROJECT")){vector(drawn.low);vector(drawn.high);}
            else{vector(mesh->second.bounds.minimum);vector(mesh->second.bounds.maximum);}
        }
        if(std::getenv("OB42_PARK_PROJECT")){
            stream<<" | "<<n.authoredChildIndex;
            for(int axis=0;axis<3;++axis)vector(n.relative.columns[axis].xyz);
            vector(n.meshScale);
        }
        stream<<"\n";
    }
}
inline void verify(const bf::VehicleModel& m,const bf::VehicleModels& models){
    auto check=[](bool ok,const std::string& id){
        if(!ok)throw std::runtime_error("Invalid model transform or binding "+id);
    };
    size_t seats=0,parts=0,alternates=0;
    auto inspect=[&](const bf::VehicleNode& n){
        for(auto& c:n.relative.columns)check(simd::all(simd::isfinite(c)),n.name);
        check(simd::all(simd::isfinite(n.meshScale)),n.name);
        if(n.type=="seatobject"||n.type=="camera")++seats;
        if(!n.mesh.empty()){check(models.meshes.count(n.mesh),n.name);++parts;}
        if(n.seatedAlternative){
            ++alternates;
            for(auto& extra:n.seatedParts){
                check(!extra.mesh.empty()&&models.meshes.count(extra.mesh),n.name);
                check(simd::all(simd::isfinite(extra.scale)),n.name);
                for(auto& c:extra.relative.columns)check(simd::all(simd::isfinite(c)),n.name);
            }
            for(auto& c:n.seatedRelative.columns)check(simd::all(simd::isfinite(c)),n.name);
            check(simd::all(simd::isfinite(n.seatedScale)),n.name);
            if(!n.seatedMesh.empty())check(models.meshes.count(n.seatedMesh),n.name);
        }
    };
    auto tree=[&](const auto& list){
        for(size_t i=0;i<list.size();++i){
            const auto& n=list[i];
            check(n.parent>=-1&&n.parent<int(i),n.name);
            inspect(n);
        }
    };
    tree(m.nodes);
    for(auto& n:m.nodes)for(auto& c:n.model.columns)check(simd::all(simd::isfinite(c)),n.name);
    for(auto& lod:m.engineRender){
        check(lod.engineNode<m.nodes.size()&&lod.lodNode<m.nodes.size()&&lod.levels.size()==lod.comparisons.size()+1,m.name);
        for(auto& level:lod.levels)tree(level);
    }
    for(auto& lod:m.distanceRender){
        check(lod.lodNode<m.nodes.size(),m.name);
        for(auto& n:lod.levels)inspect(n);
    }
    for(auto& lod:m.destroyedRender){
        check(lod.lodNode<m.nodes.size()&&lod.armorNode<m.nodes.size(),m.name);
        tree(lod.nodes);
    }
    for(auto& v:m.leafVariants)for(auto& n:v.alternatives)inspect(n);
    if(m.nodes.empty())return;
    auto& n=m.nodes.front();
    if(std::any_of(m.nodes.begin(),m.nodes.end(),[](const auto& n){
        auto type=n.properties.find("setenginetype");
        return n.type=="engine"&&type!=n.properties.end()&&bf::canonical(type->second)=="c_etcar";
    })){
        bool ground=bf::WillyGroundPhysics::hasCarEngine(m);
        bf::VehicleModelIndex index(m);
        for(size_t i=0;i<m.nodes.size();++i){
            auto& engine=m.nodes[i];if(engine.type!="engine")continue;
            auto owner=index.controlOwner(i);
            auto type=engine.properties.find("setenginetype");
            if(owner!=0||std::getenv("OB42_DRIVE_GRAPH"))
                std::cout<<"DRIVE_GRAPH "<<m.name<<" root="<<n.type<<" node="<<engine.name<<" owner="
                         <<(owner?m.nodes[*owner].name:"none")<<" kind="<<(type==engine.properties.end()?"?":type->second)
                         <<" ground="<<ground<<" source="<<engine.source<<std::endl;
        }
    }
    auto path=n.source;
    auto i=path.find("vehicles/");
    std::string domain=i==std::string::npos?"other":path.substr(i+9,path.find('/',i+9)-i-9);
    if(std::getenv("OB42_STATION_AUDIT")){
        bf::VehicleModelIndex hierarchy(m);
        for(size_t i=0;i<m.nodes.size();++i){
            const auto& node=m.nodes[i];if(node.type!="camera")continue;
            auto owner=hierarchy.controlOwner(i);if(!owner)continue;
            auto loc=node.properties.find("outsidehudoffset");
            size_t overlays=0;
            for(size_t j=0;j<m.nodes.size();++j){
                const auto& p=m.nodes[j];
                if(hierarchy.controlOwner(j)==owner)
                    overlays+=p.seatedParts.size()+!p.seatedMesh.empty();
            }
            auto delta=loc==node.properties.end()?bf::V3{}:node.vector("outsidehudoffset");
            std::cout<<"STATION "<<m.name<<" "<<m.nodes[*owner].name<<" "<<node.name<<" "<<overlays<<" "
                     <<delta.x<<"/"<<delta.y<<"/"<<delta.z<<" "<<(node.properties.count("togglemouselook")&&node.scalar("togglemouselook")!=0)<<"\n";
        }
    }
    std::cout<<"MODEL_VIEW "<<m.name<<" "<<domain<<" nodes="<<m.nodes.size()<<" meshes="<<parts
             <<" cockpit="<<alternates<<" seats="<<seats<<" engine="<<m.engineRender.size()
             <<" distance="<<m.distanceRender.size()<<" wreck="<<m.destroyedRender.size()<<"\n";
}
// Run on actual decoded meshes. Keep the sampled pose independent
// of the data used by the game or the next vehicle.
inline void beltMotion(bf::Vfs& assets,const bf::VehicleModel& m,const bf::VehicleModels& models){
    using namespace bf;
    struct Band {float lo,hi;std::string name;};
    std::vector<Band> bands;
    for(size_t i=0;i<m.nodes.size();++i){
        const auto& node=m.nodes[i];
        if(node.type!="animatedbundle"||node.animatedSkin.empty()||node.mesh.empty()||
           !node.properties.count("createskeleton")||(!node.properties.count("setanimatedtexturespeed")&&node.animationBoneNodes.empty()))continue;
        try{
            VehicleTrackMesh belt(assets,m,i,models.meshes.at(node.mesh));
            for(auto index:mobile::contactWheelVisuals(m,models,i))
                std::cout<<"CONTACT_VISUAL "<<m.name<<" "<<node.name<<" "<<m.nodes[index].name<<" "<<index<<"\n";
            float lo=INFINITY,hi=-INFINITY,peak=0;
            std::vector<float> heights;
            size_t moved=0;
            for(auto& part:belt.mesh.parts)for(auto& v:part.vertices){
                auto world=originalTransformPoint(node.model,v.position*node.meshScale);
                lo=std::min(lo,float(world.x));hi=std::max(hi,float(world.x));
                heights.push_back(v.position.y);
            }
            for(int frame=0;frame<8;++frame){
                belt.update([&](size_t index){
                    auto mat=m.nodes.at(index).relative;
                    mat.columns[3].y+=.09f*std::sin((index+frame)*.8f);
                    return mat;
                },1.25f,2.f);
                size_t n=0;
                for(auto& part:belt.mesh.parts)for(auto& v:part.vertices){
                    if(!simd::all(simd::isfinite(v.position))||!simd::all(simd::isfinite(v.uv)))throw std::runtime_error("Nonfinite animated vertex");
                    float change=std::abs(v.position.y-heights.at(n++));
                    if(change>.0001f)++moved;
                    peak=std::max(peak,change);
                }
            }
            bands.push_back({lo,hi,node.name});
            std::cout<<"BELT_SAMPLE "<<m.name<<" "<<node.name<<" mesh="<<node.mesh<<" skin="<<node.animatedSkin
                     <<" bones="<<belt.boneNodes().size()<<" bound="<<belt.matchedVertices<<" minX="<<lo<<" maxX="<<hi
                     <<" moved="<<moved<<" travel="<<peak<<" uv="<<belt.textureOffset.x<<"\n";
        }catch(const std::exception& e){
            std::cout<<"BELT_ERROR "<<m.name<<" "<<node.name<<" "<<e.what()<<"\n";
        }
    }
    if(bands.size()==2){
        float width=std::min(bands[0].hi,bands[1].hi)-std::max(bands[0].lo,bands[1].lo);
        if(width>.02f)std::cout<<"BELT_INTERSECT "<<m.name<<" "<<bands[0].name<<" "<<bands[1].name<<" width="<<width<<"\n";
    }
}
inline void audit(const bf::VehicleModels& models){
    std::set<std::string> seen;
    auto each=[&](const bf::VehicleModel& model){
        if(!seen.insert(model.name).second)return;
        verify(model,models);
        if(model.variantTrees)for(auto& variant:model.variantTrees->outcomes)verify(variant.model,models);
    };
    for(auto& m:models.vehicles)each(m);
    for(auto& pair:models.spawnTemplates)each(pair.second);
    for(auto& pair:models.weaponTargets)each(pair.second);
    for(auto& [msg,n]:models.omitted)if(msg.find("vehicle ")!=std::string::npos||msg.find("visual")!=std::string::npos||msg.find("cockpit ")!=std::string::npos)
        std::cout<<"OMITTED "<<n<<" "<<msg<<"\n";
    for(auto& id:models.absentSpawnTemplates)std::cout<<"ABSENT_SPAWN "<<id<<"\n";
    std::cout<<"MAP_VIEW unique="<<seen.size()<<" instances="<<models.vehicles.size()<<" meshes="<<models.meshes.size()
             <<" absent="<<models.absentSpawnTemplates.size()<<std::endl;
}
}
