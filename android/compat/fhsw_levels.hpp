// SPDX-License-Identifier: GPL-3.0-or-later
// Private replacements for extra declarations in individual 0.81 levels.
#pragma once
namespace fhsw_levels {
using presentation::replace;
template<class P> void normalize(P& p){
    const std::string root=p.api.level;
    const auto name=root.substr(root.find_last_of('/')+1);
    const std::map<std::string,Words> scripts={
        {"air_raid_alert_-kure-1945",{"b29/weapons"}},
        {"bombing_the_reich-1945",{"b17g/weapons","b40/weapons","lancaster/weapons"}},
        {"fall_of_berlin-1945",{"markv/weapons","handheld_flag_soviet/objects"}},
        {"lake_ladoga-1944",{"mas_motorboat/weapons"}},
        {"midway-1942",{"h8k2/weapons","kate/weapons","effects/effects"}},
        {"monster_des_stahles",{"bomber/weapons","common/weapons"}},
        {"operation_varsity",{"2inchmortar/objects"}},
        {"the_merville_battery",{"searchlight/weapons"}},
        {"westwall-1945",{"tortoise/objects"}}
    };
    auto found=scripts.find(name);
    if(found==scripts.end())return;
    for(const auto& id:found->second){
        auto path=root+"/objects/"+id+".con";
        auto contents=p.read(path);
        if(contents.empty())continue;
        bool changed=replace(contents,"ObjectTemplate.AddRootSpeed ","ObjectTemplate.setAddRootSpeed ");
        changed|=replace(contents,"ObjectTemplate.addRootSpeed ","ObjectTemplate.setAddRootSpeed ");
        changed|=replace(contents,"CRD_UNIFOEM/","CRD_UNIFORM/");
        changed|=replace(contents,"ObjectTemplate.radius Arty 46.71","ObjectTemplate.radius 46.71");
        changed|=replace(contents,"61cmType90TorpedoHullDamagg","61cmType90TorpedoHullDamage");
        if(id=="2inchmortar/objects"&&lower(contents).find("projectiletemplate t89heprojectile")!=std::string::npos)
            changed|=replace(contents,"ObjectTemplate.magType 2","ObjectTemplate.magType 0");
        if(id=="searchlight/weapons"){
            changed|=replace(contents,"ObjectTemplate.lodDistance 1500","rem ObjectTemplate.lodDistance 1500");
            for(auto end:{"\r\n","\n"}){
                std::string mesh="ObjectTemplate.geometry Searchlight_Large_m1";
                changed|=replace(contents,mesh+end+"ObjectTemplate.setRotation 0/0/0",mesh);
            }
        }
        if(id=="handheld_flag_soviet/objects"){
            // Menu-select addresses the flag container, which has no firing
            // template. Its separately bound child handles the voice action.
            changed|=replace(contents,"ObjectTemplate.setInputFire c_PIMenuSelect1","rem ObjectTemplate.setInputFire c_PIMenuSelect1");
        }
        if(id=="tortoise/objects"){
            const std::string command="ObjectTemplate.setMinimapIcon \"Minimap/minima";
            const auto complete=command+"p_icon_heavyStuG_16x16.tga\"";
            if(contents.find(complete)!=std::string::npos)for(auto end:{"\r\n","\n"})
                changed|=replace(contents,command+end,complete+end);
        }
        if(id=="effects/effects"&&name=="midway-1942"){
            // Both water emitters have the same origin and are started on
            // creation. Retain their placements in the visual-only catalogue.
            // Flatten the identity carrier for the physics/AI projection.
            auto effects=contents;
            auto carrier=lower(contents).find("objecttemplate.create effectbundle e_watertorpedo");
            auto child=lower(contents).find("objecttemplate.addtemplate e_watertorpimpact",carrier);
            if(child!=std::string::npos&&child-carrier<600){
                auto line=contents.substr(child,contents.find('\n',child)-child);
                replace(contents,line,"ObjectTemplate.addTemplate Em_WaterTorpImpact");
                auto end=lower(contents).find("objecttemplate.create effectbundle e_watertorpimpact",carrier);
                auto body=contents.substr(carrier,end-carrier);
                replace(body,"ObjectTemplate.CullRadiusScale 9999","rem display scale");
                contents.replace(carrier,end-carrier,body);
                p.set("@vehicles/objects/effects/~~local/effects.con",effects);changed=true;
            }
        }
        if(changed)p.set(path,contents);
    }
}
// Four variants of the shared strategic factory contain a player-operated
// station. The bare building must keep its common-knowledge registration.
template<class P> void factories(P& p){
    if(std::string(p.api.level)!="bf1942/levels/bombing_the_reich-1943")return;
    for(unsigned i=1;i<=4;++i){
        auto number=std::to_string(i);
        auto name="German_Factory"+number;
        auto base=std::string(p.api.level)+"/objects/"+lower(name)+"/";
        auto ai=p.read(base+"ai/objects.con"),model=p.read(base+"objects.con");
        auto begin=ai.find("aiTemplate.create "+name);
        auto owner=model.find("ObjectTemplate.create PlayerControlObject Factory"+number+"_");
        auto slot=model.find("ObjectTemplate.aiTemplate "+name,owner);
        if(begin==std::string::npos||slot==std::string::npos)continue;
        auto station=ai.substr(begin);
        if(!replace(station,"aiTemplate.commonKnowledge 1","aiTemplate.commonKnowledge 0"))continue;
        replace(station,"aiTemplate.create "+name,"aiTemplate.create "+name+"_Station");
        model.insert(slot+std::strlen("ObjectTemplate.aiTemplate ")+name.size(),"_Station");
        p.set(base+"ai/objects.con",ai+"\n"+station);
        p.set(base+"objects.con",model);
    }
}
template<class P> void stationRoles(P& p,std::string& model){
    const std::string original="objects/vehicles/land/mortar/ai/objects.con";
    const auto common=p.read(original);
    auto begin=common.find("aiTemplate.create Mortar");
    const std::string root="ObjectTemplate.create PlayerControlObject DeployedMortar";
    auto parent=model.find(root+"\r");
    if(parent==std::string::npos)parent=model.find(root+"\n");
    auto child=model.find(root+"_GunnerPCO");
    auto slot=model.find("ObjectTemplate.aiTemplate Mortar",child);
    if(parent==std::string::npos||begin==std::string::npos||slot==std::string::npos||slot<parent)return;
    if(model.find("ObjectTemplate.aiTemplate ",parent)<child)return;
    auto primary=common.substr(begin),secondary=primary;
    replace(primary,"aiTemplate.create Mortar","aiTemplate.create DeployedBaseAI");
    replace(primary,"aiTemplate.addPlugIn MortarArmament","rem owned by second station");
    replace(secondary,"aiTemplate.create Mortar","aiTemplate.create DeployedSeatAI");
    replace(secondary,"aiTemplate.addPlugIn MortarPhysical","aiTemplate.secondary 1");
    model.replace(slot+std::strlen("ObjectTemplate.aiTemplate "),6,"DeployedSeatAI");
    model.insert(parent+root.size(),"\nObjectTemplate.aiTemplate DeployedBaseAI");
    p.set(original,common+"\n"+primary+"\n"+secondary);
}
template<class P> void ai(P& p){
    factories(p);
    // Match renamed templates by the declarations packaged in the active
    // vehicle's own AI directory. Preserve the original component placement.
    auto adjust=[&](std::string path,const std::vector<std::pair<std::string,std::string>>& entries){
        std::string bytes=p.read(path);
        bool changed=false;
        for(auto& [from,to]:entries){
            std::string prefix="objecttemplate.aitemplate ";
            auto folded=lower(bytes),before=prefix+lower(from);
            for(auto n=folded.find(before);n!=std::string::npos;n=folded.find(before,n+prefix.size()+to.size())){
                auto end=n+before.size();
                if(end<folded.size()&&folded.find_first_of(" \t\r\n",end)!=end)continue;
                bytes.replace(n+prefix.size(),from.size(),to);
                changed=true;folded=lower(bytes);
            }
        }
        if(changed)p.set(path,bytes);
    };
    const std::string base="objects/vehicles/land/";
    // The adjustment station on the packed half-track only owns Unit
    // and ControlInfo. It shares the parent vehicle's physical provider,
    // just like the neighbouring station, and must not start a second AI.
    {
        auto file=base+"m4a1_ai/ai/objects.con";
        auto bytes=p.read(file),folded=lower(bytes);
        const std::string key="aitemplate.create m4a1leveladjuster_pco";
        const auto at=folded.find(key);
        if(at!=std::string::npos){
            auto end=folded.find("\naitemplate.create ",at+key.size());
            auto body=folded.substr(at,end-at);
            auto model=lower(p.read(base+"!_pack_usa/compressed.con"));
            if(body.find("aitemplate.secondary")==std::string::npos&&
               body.find("aitemplate.addplugin m4a1leveladjusterpco_unit")!=std::string::npos&&
               body.find("aitemplate.addplugin m4a1leveladjusterpco_ctrl")!=std::string::npos&&
               model.find("objecttemplate.addtemplate m4a1leveladjusterpco")!=std::string::npos&&
               model.find("objecttemplate.aitemplate m4a1leveladjuster_pco")!=std::string::npos){
                bytes.insert(at+key.size(),"\naiTemplate.secondary 1");
                p.set(file,bytes);
            }
        }
    }
    for(std::string model:{"bishop","sexton","katyusha","bt42","m4a1"}){
        auto original=(model=="m4a1"?"priest":model)+"maingun";
        const std::string correct=model=="bt42"?"bt42aimaingun":original+"ai";
        const auto script=p.read(base+(model=="m4a1"?"priest":model)+"/ai/weapons.con");
        const std::string declaration="weapontemplate.create ";
        auto at=lower(script).find(declaration+correct);
        if(at!=std::string::npos)
            adjust(base+model+"/weapons.con",{{original,script.substr(at+declaration.size(),correct.size())}});
    }
    adjust(base+"t34-85/objects.con",{{"T34","T34-85"},{"T34bowMGAI","T34-85bowMGAI"}});
    adjust(base+"t34-85/weapons.con",{{"T34MainGun","T34-85MainGun"}});
    adjust(base+"stug3b/objects.con",{{"StuG3b","StuG3B"}});
    adjust(base+"stug3b/weapons.con",{{"StuG3bMainGun","StuG3BMainGun"}});
    adjust(base+"vierling/objects.con",{{"Vierling","VierlingAI"}});
    if(std::string(p.api.level)=="bf1942/levels/el_alamein")
        adjust(std::string(p.api.level)+"/objects/vierlingbattery/objects.con",{{"Vierling","VierlingAI"}});
    for(std::string model:{"flamg81zwilling","flamg131zwilling","flamg81achtling","flamgff"}){
        auto path="objects/stationary_weapons/"+model+"/";
        auto bytes=p.read(path+"!_pack_common/compressed.con");
        if(!bytes.empty()&&p.read(path+"ai/objects.con").empty())
            p.set(path+"ai/objects.con",bytes);
    }
    const std::string naval="objects/vehicles/sea/yamato/ai/";
    const auto inherited=p.read("@dependency/fh/"+naval+"weapons.con");
    std::string selects;
    for(std::string id:{"yamatogunai","yamatoaagunai"}){
        const auto begin=lower(inherited).find("weapontemplate.create "+id);
        if(begin==std::string::npos||lower(p.read(naval+"weapons.con")).find("weapontemplate.create "+id)!=std::string::npos)continue;
        auto end=lower(inherited).find("weapontemplate.create ",begin+1);
        selects+=inherited.substr(begin,end-begin)+"\n";
    }
    if(!selects.empty())p.set(naval+"inherited.con",selects);
    if(std::string(p.api.level)=="bf1942/levels/alpenfestung-1945"){
        const std::string path="objects/vehicles/air/flettner/objects.con";
        auto body=p.read(path);
        constexpr char key[]="ObjectTemplate.create PlayerControlObject Flettner";
        const auto at=lower(body).find(lower(key));
        if(at!=std::string::npos&&lower(body).find("objecttemplate.aitemplate flettner")==std::string::npos&&
           lower(p.read("objects/vehicles/air/!_pack_ger/compressed.con")).find("objecttemplate.aitemplate flettner")!=std::string::npos){
            body.insert(at+sizeof(key)-1,"\nObjectTemplate.aiTemplate Flettner");p.set(path,body);
        }
    }
    auto previous=p.read("@dependency/fh/objects/vehicles/land/common/ai/weapons.con");
    auto pos=lower(previous).find("weapontemplate.create landammoboxgunai");
    if(pos!=std::string::npos&&lower(p.read(base+"common/ai/weapons.con")).find("landammoboxgunai")==std::string::npos){
        auto end=lower(previous).find("weapontemplate.create ",pos+1);
        p.set(base+"common/ai/inherited.con",previous.substr(pos,end-pos));
    }
}
}