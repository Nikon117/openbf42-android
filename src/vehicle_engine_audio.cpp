// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle_engine_audio.hpp"
#include "jeep_live.hpp"
#include <algorithm>
#include <set>
namespace bf {
std::string VehicleEngineSounds::resolveScript(Vfs& v,GameplaySoundBank& bank,const std::string& path,const std::string& node){
    bank.load(v,path,"");
    auto hasPatch=[&](const std::string& name){return !bank.performances.at(canonical(name)).patches.empty();};
    if(hasPatch(path))return path;
    namespace fs=std::filesystem;
    const fs::path source(canonical(path)),directory=source.parent_path();
    // Some packs use the engine template name as the local script stem
    // or ship the HIGH body directly. Only inspect exact sibling paths.
    // In particular, a similarly named file on another vehicle is unrelated.
    if(directory.filename()!="sounds"||source.extension()!=".ssc")return path;
    const auto stem=source.stem().string();
    const auto component=canonical(node);
    std::vector<fs::path> candidates{directory/"high"/source.filename()};
    if(!component.empty()&&component.find_first_of("/\\:")==std::string::npos)
        candidates.push_back(directory/(component+".ssc"));
    // For variants, the same numbered engine slot may be prefixed by
    // either the complete local folder or its base before a variant dash.
    const auto family=directory.parent_path().filename().string();
    const auto dash=family.find('-');
    if(dash!=std::string::npos&&dash>0){
        const auto base=family.substr(0,dash);
        for(const auto& prefix:{family,base}){
            if(stem.rfind(prefix+"engine",0)!=0)continue;
            const auto suffix=stem.substr(prefix.size()+6);
            if(suffix.find_first_not_of("0123456789")!=std::string::npos)continue;
            candidates.push_back(directory/((prefix==base?family:base)+"engine"+suffix+".ssc"));
        }
    }
    for(const auto& file:candidates){
        auto key=file.generic_string();
        if(key==path||!v.contains(key))continue;
        bank.load(v,key,"");
        if(hasPatch(key))return key;
    }
    return path;
}
namespace {
// The same template may be attached several times under one parent. The
// concrete tree supplies the count and attachment order, even after respawn.
std::pair<size_t,size_t> engineMount(const VehicleModel& model,const VehicleNode& node){
    size_t slot=0,count=0;
    if(node.parent<0||node.soundScripts.size()!=1)return {};
    for(const auto& peer:model.nodes){
        if(peer.parent!=node.parent||peer.type!="engine"||peer.name!=node.name||
           peer.source!=node.source||peer.soundScripts!=node.soundScripts)continue;
        if(&peer==&node)slot=count;
        ++count;
    }
    return {slot,count};
}
std::vector<std::string> indexedEngineFiles(const Vfs& v,const VehicleModel& model,
                                            const VehicleNode& node,const std::string& path){
    namespace fs=std::filesystem;
    const fs::path requested(path),dir=requested.parent_path();
    if(dir.filename()!="sounds"||requested.extension()!=".ssc"||
       dir.parent_path()!=fs::path(node.source).parent_path()||node.name.empty()||
       node.name.find_first_of("/\\:")!=std::string::npos)return {};
    auto file=[&](size_t slot){return (dir/(node.name+std::to_string(slot)+".ssc")).generic_string();};
    if(!v.contains(file(1)))return {};
    const auto [slot,count]=engineMount(model,node);
    if(slot||count<2)return {};
    std::vector<std::string> files;
    for(size_t i=1;i<=count;++i){
        const auto key=file(i);
        if(!v.contains(key))return {};
        files.push_back(key);
    }
    // Reject zero-based and sparse extra slots as well as an extra N+1.
    // This inventory is needed only once for an otherwise matching family.
    for(const auto& raw:v.findOriginalFiles(dir.generic_string())){
        const fs::path entry(canonical(raw));
        if(entry.has_parent_path()||entry.extension()!=".ssc")continue;
        const auto stem=entry.stem().string();
        if(stem.size()<=node.name.size()||stem.rfind(node.name,0)!=0||
           stem.find_first_not_of("0123456789",node.name.size())!=std::string::npos)continue;
        const auto key=(dir/entry).generic_string();
        if(std::find(files.begin(),files.end(),key)==files.end())return {};
    }
    return files;
}
}
void VehicleEngineSounds::preload(Vfs& v,const VehicleModels& models,GameplaySoundBank& bank){
    auto collect=[&](const VehicleModel& model){
        for(auto& n:model.nodes)if(n.type=="engine")for(auto& path:n.soundScripts){
            auto [it,added]=prepared.try_emplace(std::make_pair(path,n.name));
            if(!added&&!it->second.empty())continue;
            try{
                size_t start=bank.issues.size();
                const auto chosen=added?resolveScript(v,bank,path,n.name):path;
                std::vector<std::string> files;
                if(chosen==path&&!v.contains(path)&&bank.performances.at(path).patches.empty())
                    files=indexedEngineFiles(v,model,n,path);
                if(files.empty()){
                    if(!added)continue;
                    files.push_back(chosen);
                }
                // Commit only a complete, usable set. One broken member must
                // never shift another engine to the wrong attachment point.
                Programs programs;
                for(const auto& key:files){
                    bank.load(v,key,"");
                    programs.push_back({key,std::make_shared<VehicleSoundScript>(
                        VehicleSoundScript::fromPerformance(bank.performances.at(key)))});
                }
                it->second=std::move(programs);
                for(const auto& key:files)if(key!=path)notes.push_back(path+": using local engine script "+key);
                for(size_t i=start;i<bank.issues.size();++i)notes.push_back(bank.issues[i]);
            }catch(const std::exception& e){issues.push_back(path+": "+e.what());}
        }
    };
    auto all=[&](const VehicleModel& model){
        if(model.variantTrees){for(auto& branch:model.variantTrees->outcomes)collect(branch.model);}
        else collect(model);
    };
    for(auto& model:models.vehicles)all(model);
    for(auto& pair:models.spawnTemplates)all(pair.second);
    for(auto& pair:models.weaponTargets)all(pair.second);
}
void VehicleEngineSounds::bindModel(const VehicleModel& model,size_t index){
    for(size_t i=0;i<model.nodes.size();++i){
        auto& node=model.nodes[i];if(node.type!="engine")continue;
        for(auto& path:node.soundScripts){
            auto p=prepared.find({path,node.name});if(p==prepared.end()||p->second.empty())continue;
            size_t slot=0;
            if(p->second.size()>1){
                const auto mount=engineMount(model,node);
                if(mount.second!=p->second.size()||
                   std::filesystem::path(path).parent_path().parent_path()!=std::filesystem::path(node.source).parent_path())continue;
                slot=mount.first;
            }
            bool attach=node.properties.count("setattachtolistener")&&node.scalar("setattachtolistener")!=0;
            const auto& program=p->second[slot];
            bindings.push_back({index,i,program.path,attach,program.script});
        }
    }
}
VehicleEngineSounds VehicleEngineSounds::load(Vfs& v,const VehicleModels& models,GameplaySoundBank& bank) {
    VehicleEngineSounds out;out.preload(v,models,bank);
    for(size_t i=0;i<models.vehicles.size();++i)if(!models.vehicles[i].variantTrees)
        out.bindModel(models.vehicles[i],i);
    out.inspected=models.vehicles.size();
    return out;
}
void VehicleEngineSounds::bindLive(const JeepLiveWorld& world){
    for(;inspected<world.modelCount();++inspected)
        bindModel(world.modelDefinition(inspected),inspected);
}
std::vector<std::shared_ptr<const VehicleSoundScript>> VehicleEngineSounds::definitions() const {
    std::vector<std::shared_ptr<const VehicleSoundScript>> out;out.reserve(bindings.size());
    for(const auto& binding:bindings)out.push_back(binding.script);return out;
}
std::vector<EngineSoundInput> VehicleEngineSounds::inputs(const JeepLiveWorld& world) const {
    std::vector<EngineSoundInput> out;inputs(world,out);return out;
}
void VehicleEngineSounds::inputs(const JeepLiveWorld& world,std::vector<EngineSoundInput>& out)const{
    out.clear();out.reserve(bindings.size());
    for(const auto& binding:bindings) {
        if(world.modelRemoved(binding.model)){out.emplace_back().removed=true;continue;}
        auto& body=world.dynamics(binding.model);auto state=body.engineState(binding.node);
        auto pose=body.graph.nodes.at(binding.node)->object.worldTransform();
        auto pco=body.graph.modelIndex.controlOwner(binding.node);
        // Attachment belongs to the nearest occupied PCO, not every seat
        // sharing the same physical vehicle root.
        bool attach=binding.attachToListener&&pco&&world.occupiedControlNode()==pco&&world.drivenModel()==binding.model;
        EngineSoundInput input{state.running,state.rpm,pose.columns[3].xyz,body.body.linear.velocity,pose,attach};
        input.removed=body.removed();out.push_back(input);
    }
}
}
