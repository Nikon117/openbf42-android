// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "fh_kits.hpp"
namespace fhsw_kits {
template<class T> void load(T& patch){
    fh_kits::shared(patch);
    const std::string level=patch.api.level;
    fh_kits::fanLevel(patch,level);
    auto slots=fh_kits::inheritedSlots();
    slots+="4german_supportmg34winterdime mg34 3 1\n4german_supportmg42winterdime mg42 3 1\n";
    if(level=="bf1942/levels/alaska-1948")slots+="4rus_atdrg40_ppd40_202 drg40 3 4\n";
    if(level=="bf1942/levels/kharkov_winter-1941")
        slots+="1german_officerk98smoke randomsmokeitem5ger2 5 6\n1rus_officersvtsmoke randomsmokeitem5rdg22 5 6\n";
    // Keep both items in the slots corresponding to this level's HUD icons.
    if(level=="bf1942/levels/naichi-1945")slots+="3us_atbazookam1carbine bazooka_t12 3 4\n3us_atbazookat12m2carbine bazooka_t12 3 4\n";
    if(level=="bf1942/levels/operation_nordwind-1944")slots+="3german_atrandompzf4_eihgr39 eihgr39 4 5\n";
    if(level=="bf1942/levels/pegasus")slots+="2gb_assaultno4ghawkins hawkins 4 5\n";
    if(level=="bf1942/levels/seelow-heights-1945")slots+="4german_at_haft-hohlladung_eihgr39 eihgr39 4 5\n";
    if(level=="bf1942/levels/trois_ponts-1944")slots+="4german_assaultsg44_eihgr39_kampfhe kampfpistole_he4x3 4 5\n";
    if(level=="bf1942/levels/way_to_paris-1946")slots+="2rus_assaultavt40flare kampfpistole_flarex1 4 5\n";
    if(level=="bf1942/levels/gazaps-1945")slots+="5italian_at_s18-1100_jetpack scoldid7 7 6\n";
    patch.set(level+"/openbf42/kit-slots-v1",slots);
    if(level=="bf1942/levels/stalingrad_redsquare"){
        // The level's starter Kits intentionally carry little equipment.
        // Only supply the dropped root, leaving their item lists unchanged.
        for(std::string id:{"1assaultnagantsmoke","2assaultnagant","3assaultnagant","4assaultnagant",
                              "5assaultnagant","ruspeoplesbraverykits","ruspeoplesbraveryspawnkits"}){
            auto file=level+"/objects/"+id+"/objects.con";
            auto text=patch.read(file);
            const std::string mesh=id.front()=='r'?"Kit_Russian_Assault":"Kit_Russian_nagant";
            bool changed=false;
            for(size_t p=0;(p=text.find("ObjectTemplate.create Kit ",p))!=std::string::npos;){
                auto end=text.find("ObjectTemplate.create ",p+1);
                auto header=text.find('\n',p);
                if(header==std::string::npos)break;
                if(text.find("ObjectTemplate.geometry ",p)>=end){
                    text.insert(header+1,"ObjectTemplate.geometry "+mesh+"\n");
                    changed=true;
                }
                p=header+1;
            }
            if(changed)patch.set(file,text);
        }
    }
    if(level=="bf1942/levels/gazaps-1945"){
        auto path=level+"/objects/items/gerelitekit/b3jet/objects.con";
        auto text=patch.read(path);bool changed=false;
        // The packed ATT3 and S18 sets use their current paired item names.
        for(std::string suffix:{"AP","HE"}){
            changed|=fh_kits::replace(text,"addTemplate HF_S18-1000-T3"+suffix,"addTemplate HF_S18-1000"+suffix);
            changed|=fh_kits::replace(text,"addTemplate HF_S18-1100"+suffix+"_FULL","addTemplate HF_S18-1100"+suffix+"_Lay");
        }
        if(changed)patch.set(path,text);
    }
    for(std::string group:{"japkit/navy/!_pack_jpn","gerkit/!_pack_ger",
                            "gerkitwinter/!_pack_gerwin","russkit/!_pack_rus"}){
        const auto file="objects/items/"+group+"/compressed.con";
        auto text=patch.read(file);
        bool modified=fh_kits::replace(text,"addTemplate German_GasMsskHelmet","addTemplate German_GasMaskHelmet");
        modified|=fh_kits::replace(text,"addTemplate Bacpac_DS_ger","addTemplate Bacpac_Big_ger");
        modified|=fh_kits::replace(text,"addTemplate Bacpac_SS_ger","addTemplate Bacpac_Big_ger");
        modified|=fh_kits::replace(text,"setType EngineerLandmine","setType Engineer");
        for(std::string sep:{"\r\n","\n"}){
            auto icon=std::string("ObjectTemplate.addWeaponIcon \"Weapon/Icon_taimatu.tga");
            modified|=fh_kits::replace(text,icon+sep,icon+"\""+sep);
            auto count=sep+"ObjectTemplate.setRandomGeometries 4";
            modified|=fh_kits::replace(text,"addTemplate RandomGerSeizedRifle3"+count,
                                           "addTemplate RandomGerSeizedRifle"+count);
            if(group=="gerkitwinter/!_pack_gerwin"){
                const auto link=std::string("addTemplate German_hippacks")+sep;
                modified|=fh_kits::replace(text,link+"ObjectTemplate.addTemplate Chutedisabler",
                     link+"ObjectTemplate.setRandomGeometries 6"+sep+"ObjectTemplate.addTemplate Chutedisabler");
            }
        }
        if(modified)patch.set(file,text);
    }
}
}