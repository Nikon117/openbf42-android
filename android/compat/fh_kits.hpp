// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstring>
#include <string>
// Shared data dependencies of FH and its child mod. This code reads only
// mounted game resources. No loose scripts or RFA files are written back.
namespace fh_kits {
inline bool accept(const char* name,const char* child,const char* kind){
    if(!std::strcmp(kind,"emptyitem"))return !std::strcmp(name,"kv11gunbarrel");
    if(!std::strcmp(kind,"itemlink"))return true;
    if(!std::strcmp(kind,"poolpoint"))
        return !std::strcmp(name,"geballteladungprojectile")||!std::strcmp(name,"rpg43projectile")||
               !std::strcmp(name,"no73projectile");
    if(!std::strcmp(kind,"itemvehicle"))
        return !std::strncmp(name,"spotter",7)&&!std::strncmp(child,"remote",6);
    return false;
}
inline bool replace(std::string& s,const std::string& from,const std::string& to){
    bool changed=false;
    for(auto pos=s.find(from);pos!=std::string::npos;pos=s.find(from,pos+to.size())){
        s.replace(pos,from.size(),to);changed=true;
    }
    return changed;
}
template<class T> void fanLevel(T& patch,const std::string& level){
    // The inherited patched control point file expects the hosting role,
    // even though the two original FH callers have already tested it.
    if(level=="bf1942/levels/bocage"&&patch.read(level+"/singleplayer/controlpoints.con").find("if v_arg1 == host")!=std::string::npos){
        for(std::string side:{"singleplayerallied","singleplayeraxis"}){
            auto path=level+"/"+side+".con";auto script=patch.read(path);bool changed=false;
            for(std::string end:{"\r\n","\n"})changed|=replace(script,"run singleplayer/ControlPoints"+end,
                "run singleplayer/ControlPoints v_arg1"+end);
            if(changed)patch.set(path,script);
        }
    }
    // The two fan maps specify non-zero fractions for an integer slot
    // count. Keep one slot for these entries, preserving explicit zeroes.
    if(level=="bf1942/levels/cretan_village"||level=="bf1942/levels/tulagi_island"){
        const auto path=level+"/ai/strategies.con";
        auto text=patch.read(path);bool changed=false;
        const std::string prefix="aiStrategy.NumberOfDefences ";
        for(std::string fraction:{".5",".2","0.5"})
            for(std::string end:{"\r\n","\n"})changed|=replace(text,prefix+fraction+end,prefix+"1"+end);
        if(changed)patch.set(path,text);
    }
    if(level!="bf1942/levels/a_day_of_zitadelle")return;
    const auto path=level+"/objects/su152/geometries.con";
    auto text=patch.read(path);
    if(replace(text,"GeometryTemplate.file rem ISU_152_GunBase","GeometryTemplate.file ISU_152_GunBase"))
        patch.set(path,text);
}
inline std::string inheritedSlots(){
    // FH uses slot one for MedPack, while stock medic Kits already have a
    // knife in that slot. Their fifth icon is the original MedPack slot.
    std::string slots;
    for(auto id:{"gb_medic","canadian_medic","german_medic","german_medic_desert",
                 "jap_medic","rus_medic","us_medic","usmarine_medic"})
        slots+=std::string(id)+" medpack 1 5\n";
    return slots;
}
template<class T> void shared(T& patch){
    const std::string folder="objects/items/";
    const auto path=folder+"japkit/common/geometries.con";
    const std::string key="GeometryTemplate.create StandardMesh Kit_Jap_Engineer";
    if(patch.read(path).find(key)==std::string::npos){
        auto source=patch.read("@dependency/bf1942/"+path);
        auto begin=source.find(key);
        if(begin!=std::string::npos){
            auto end=source.find("\nGeometryTemplate.create ",begin);
            patch.set(folder+"japkit/shared_engineer/geometries.con",source.substr(begin,end-begin)+"\n");
        }
    }
    for(std::string id:{"polkit/medick98","polkit/medick98p","gerkitdesert/antitank","gerkitdesert/assault",
                        "gerkitdesert/engineer","russkit/5engineernagantlandmine"}){
        const auto file=folder+id+"/objects.con";
        auto text=patch.read(file);
        bool modified=replace(text,"addTemplate Germ_DesertHelmet","addTemplate German_DesertHelmet");
        modified|=replace(text,"addTemplate Pol_Medic_hippack","addTemplate Polish_Medic_hippack");
        modified|=replace(text,"addTemplate Pol_Britt_Bacpac","addTemplate Bac_pac_Big_Pol");
        modified|=replace(text,"setType EngineerLandmine","setType Engineer");
        if(modified)patch.set(file,text);
    }
}
}