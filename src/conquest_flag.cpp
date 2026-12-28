// SPDX-License-Identifier: GPL-3.0-or-later
#include "conquest_flag.hpp"
#include "binary.hpp"
namespace bf {
ConquestFlagModel::Animated::Animated(size_t n,Vfs& v,SoldierVisualPart part,const AnimationStates& states,int initial):
    node(n),state(states,initial),model(v,std::move(part)){}
ConquestFlagModel::ConquestFlagModel(Vfs& v,const VehicleModels& models,const std::string& name,const AnimationStates& states):
    catalog(&models),definition(&models.controlPoints.at(canonical(name))),assets(&v) {
    if(definition->model.nodes.size()>1)firstScale=definition->model.nodes[1].meshScale;
    for(size_t n=0;n<definition->model.nodes.size();++n) {
        const auto& nodes=definition->model.nodes;
        const auto& node=nodes[n];
        if(node.type!="animatedbundle"&&node.animatedSkin.empty())continue;
        const auto* binding=ScriptedBundlePlayer::binding(nodes,n);
        if(!binding)continue; // No clip declared. Keep the mesh in its bind pose.
        if(binding!=&node.properties){
            // Additional skins on the same rig must follow the already
            // sampled parent, including random choices and transitions.
            if(!node.mesh.empty()&&!node.animatedSkin.empty())for(const auto& parent:animated){
                if(&nodes[parent->node].properties!=binding)continue;
                auto skin=decodeTrackSkin(v.read(resolveLevelFile(v,v.levelPrefix(),node.animatedSkin)));
                linked.emplace(n,LinkedSkin{parent.get(),SkinnedMesh(models.meshes.at(node.mesh),
                    std::move(skin),parent->model.skeleton())});
                break;
            }
            continue;
        }
        SoldierVisualPart part;part.name=node.name;part.type="animatedbundle";part.source=node.source;
        if(!node.standardGeometryFile)part.mesh=node.mesh;
        part.skin=resolveLevelFile(v,v.levelPrefix(),node.animatedSkin);
        part.skeleton=resolveLevelFile(v,v.levelPrefix(),node.properties.at("createskeleton"));part.scale=node.meshScale;
        const int state=states.find(node.properties.at("setanimationstate"));demand(state>=0,("Missing control-point animation state: "+node.properties.at("setanimationstate")+" on "+node.name).c_str());
        try{animated.push_back(std::make_unique<Animated>(n,v,std::move(part),states,state));}
        catch(const std::exception& e){throw std::runtime_error("Control point "+node.name+": "+e.what());}
        if(node.standardGeometryFile)animated.back()->rigid=&catalog->meshes.at(node.mesh);
    }
}
void ConquestFlagModel::selectTeam(int team) {
    if(team==currentTeam)return;currentTeam=team;
    if(definition->model.nodes.size()<2||definition->model.nodes.front().type!="controlpoint"||definition->model.nodes[1].type!="animatedbundle")return;
    const auto found=definition->teamGeometry.find(team);firstVisible=found!=definition->teamGeometry.end()&&!found->second.mesh.empty();
    if(!firstVisible)return;const auto& selected=found->second;firstScale=selected.meshScale;
    for(auto& entry:animated)if(entry->node==1){
        const auto& mesh=catalog->meshes.at(selected.mesh);
        // AnimatedBundle::setGeometry (0xc53f8..0xc5440) attaches its existing
        // skeleton only if the new geometry exposes IAnimatedMesh.
        entry->rigid=selected.standardGeometryFile?&mesh:nullptr;
        if(entry->rigid)entry->model.geometry=SkinnedMesh{};
        else try{
            const auto path=resolveLevelFile(*assets,assets->levelPrefix(),selected.animatedSkin);
            auto skin=decodeTrackSkin(assets->read(path));
            // An inherited team mesh can be authored for a different rig.
            // Retain its bind geometry if the active skeleton cannot supply
            // its influences. Never reuse the previous team's deformed mesh.
            const auto& pose=entry->model.skeleton();
            const bool compatible=std::all_of(skin.vertices.begin(),skin.vertices.end(),[&](const auto& vertex){
                return std::all_of(vertex.influences.begin(),vertex.influences.end(),[&](const auto& influence){
                    return pose.find(skin.boneNames.at(influence.bone))>=0;
                });
            });
            if(compatible)entry->model.replaceGeometry(mesh,std::move(skin));
            else{entry->rigid=&mesh;entry->model.geometry=SkinnedMesh{};}
        }catch(const std::exception& e){throw std::runtime_error("Control point "+selected.name+" "+selected.animatedSkin+": "+e.what());}
    }
}
void ConquestFlagModel::updateVisual(float seconds,int team,const AnimationRandom& random) {
    // A repeated presentation of the same instant must not advance a
    // transition or sample another pose. A team change still replaces
    // geometry immediately, including on a paused or newly loaded frame.
    if(seconds==0&&team==currentTeam&&currentTeam!=INT32_MIN)return;
    selectTeam(team);draws_.clear();
    for(auto& entry:animated) {
        if(!visible(entry->node))continue;
        entry->state.checkTransitions(random);entry->state.update(seconds,0,random,std::string{});entry->model.update(entry->state);
    }
    for(size_t n=0;n<definition->model.nodes.size();++n) {
        const auto& node=definition->model.nodes[n];if(!visible(n))continue;
        const Mesh* mesh=node.mesh.empty()?nullptr:&catalog->meshes.at(node.mesh);bool dynamic=false;
        for(const auto& entry:animated)if(entry->node==n){
            if(entry->rigid)mesh=entry->rigid;
            else if(!entry->model.geometry.mesh.parts.empty()){mesh=&entry->model.geometry.mesh;dynamic=true;}
            break;
        }
        if(auto it=linked.find(n);it!=linked.end()){
            it->second.geometry.update(it->second.parent->model.skeleton());
            mesh=&it->second.geometry.mesh;dynamic=true;
        }
        if(mesh)draws_.push_back({mesh,node.model,n==1?firstScale:node.meshScale,dynamic});
    }
}
bool ConquestFlagModel::visible(size_t index) const {
    if(firstVisible)return true;
    // setGeometry("") sets flag1 on the first child. Original ObjectDrawer
    // prunes its entire disabled subtree, preserving all animation clocks.
    for(int n=int(index);n>=0;n=definition->model.nodes[n].parent)if(n==1)return false;
    return true;
}
}
