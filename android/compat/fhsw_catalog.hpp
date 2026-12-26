// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Only used inside the FHSW module. Legacy names are resolved after local,
// global and inherited declarations have been read, never ahead of a real
// definition provided by the installed map or a newer archive.
namespace fhsw_catalog {
template<class Patch> void mount(Patch& p){
    const std::string level=p.api.level;
    const auto mode=lower(p.api.mode?p.api.mode:"");
    const bool solo=mode.find("singleplayer")!=std::string::npos||mode.find("coop")!=std::string::npos;
    p.set("@vehicles/openbf42/spawnaliases.con",
        "none -\n0 -\n"
        "3german_atpanzeschreck 3german_atpanzerschreck\n"
        "4gb_tankhunterno4satchel 4gb_tankhuntern04satchel\n"
        "4jap_supportkneemortar 4jap_kneemortar\n"
        "ger_fortificationmortar german_fortificationmortar\n"
        // The archived British kit contains the two original Lewis mounts.
        "gb_fortificationlewis gb_fortificationbren\n"
        "jap_smokemortar 4jap_kneemortar\n"
        "lcvp_omaha2 lcvp_omaha_2\n"
        "laforey hms_laforey\nlance hms_lance\n"
        "fletchermid1942 fletcher\ngearingmid1942 gearing\n"
        "ff4f-3s_catfish_dc f4f-3s_catfish\n"
        "stationary_dp stationary_dp1928\n"
        "pzkpfwivh panzerivh\npziiinskirt_hl_c pziiinskirt_hl-c\n"
        "bofors aa_allies\n120mm mortar120mm\n"
        "opelblitznebelwerfer panzerwerfer\n");
    // These are references in the 0.81 scripts, resolved only after every
    // authored declaration and literal .sm name has been tried. "frame"
    // retains the local transform when the part is already in the parent
    // mesh or is a controller, so no second shell is drawn on top of it.
    p.set("@vehicles/openbf42/geometrylinks.con",p.stationLinks+
        "file fordgpa_rudder_m1 ford_gpa_rudder_m1\n"
        "file ho-ri_ganbase2_m1 ho-ri_outer_shield\n"
        "file horsek98trigger k98_trigger_m1\n"
        "file t-vit-vi_torsionbar_late_m1 t-vi_torsionbar_late_m1\n"
        "file tigertiger_torsionbar_late_m1 tiger_torsionbar_late_m1\n"
        "file b29_bayl_m1 b29_bombdoor_l\nfile b29_bayr_m1 b29_bombdoor_r\n"
        "file fw190gd_whe1_m1 fw190_wheel_left_m1\n"
        "file ju87_wheb_m1 ju87_wheel_back_m1\nfile ju87wb81_wheb_m1 ju87_wheel_back_m1\n"
        "file ju87e_flap_tail_left_m1 ju87_flap_tail_left_m1\n"
        "file ju87e_flap_tail_right_m1 ju87_flap_tail_right_m1\n"
        "file he111z_fus2_m1 he111_fus2_m1\n"
        "file sfh18_handle2_m1 sfh18_handle_y_m1\n"
        "file priest_gun_base priest_canon1_m1\n"
        "file comet_frontmg_m1 cromwell_mg\n"
        "file t95gmc_turret_mg_base_m1 t29_turret_mg_base_m1\n"
        "file bunker_20p7_thing_m1 addguns_thing_m1\n"
        "file singlebofors_dummy_m1 ratte_88_dummy_m1\n"
        "file wreck_f4u-1a1_m1 wreck_corsair1_m1\n"
        "file wreck_f4u-1d1_m1 wreck_corsair1_m1\n"
        "file wreck_f4u-4c1_m1 wreck_corsair1_m1\n"
        "file wracked_94mmaa_1_m1 94mmaa_bunker_wreck_m1\n"
        "file wreck_ma205_m1 wreck_ma202_m1\n"
        "file k433(r)_wreck_m1 k433(r)_lod_m1\n"
        "frame blank weather\nframe scold inventory\n"
        "frame ki100_canopy_m1 ki100_hull_m1\n"
        "frame ki100_cover_backl_m1 ki100_hull_m1\nframe ki100_cover_backr_m1 ki100_hull_m1\n"
        "frame ki100_flap_left_lo_m1 ki100_aileron_l_m1\nframe ki100_flap_right_lo_m1 ki100_aileron_r_m1\n"
        "frame ki100_landinggear_back_m1 ki100_back_wheel\n"
        "frame hamakaze_cannon_m1 hamakazecannon_dummy_x\n"
        "frame carrierbowmg_gun carrierbowmgcamera\n"
        "frame 3,9inchtype98_gunbase_m1 hatsuzuki_turret_mod_m1\n"
        "frame b29_20mm_gun_m1 b29_tail_guns_m1\n"
        "frame dshkshipaa_gun_m1 dshkshipaa_y\n"
        "frame bergetiger_cannon1_m1 bergetigercockpitexternal\n"
        "frame 85mmaa_control_handle_m1 85mmaabatteryhandle\n");
    // The declarations exist in the level stack but their original runner
    // is no longer mentioned by the active Init.con.
    auto local=[&](const std::string& name){
        for(auto leaf:{"objects.con","geometries.con"}){
            const auto path=level+"/objects/"+name+"/"+leaf;
            auto data=p.read(path);if(data.empty())continue;
            auto alias="objects/~level/"+name+"/"+leaf;
            p.set("@vehicles/"+alias,data);
            p.set("@source/"+alias,path);
        }
    };
    if(level=="bf1942/levels/soletschnogorsk-1941")local("pushcage2");
    if(level=="bf1942/levels/liberation_of_caen")local("paratrooperspawnobject");
    if(level=="bf1942/levels/invasion_of_the_philippines"){
        // Islands is an origin-relative, team-gated spawn group at OSID 6.
        // The original point transforms are in a disabled block in this
        // revision. Restore just its attached points on the AlliedBeach
        // controller, never the global, always-live placements.
        const auto dir=level+(solo?"/singleplayer/":"/conquest/");
        auto points=p.read(dir+"soldierspawns.con");
        auto templates=p.read(dir+"soldierspawntemplates.con");
        std::string root="ObjectTemplate.create PlayerControlObject AlliedBeach\nObjectTemplate.hasMobilePhysics 0\n";
        std::string defs;
        auto names=lower(points),types=lower(templates);
        for(int id=1;id<=5;++id){
            auto name="islands"+std::to_string(id);
            auto a=names.find("object.create "+name),b=types.find("objecttemplate.create spawnpoint "+name);
            if(a==std::string::npos||b==std::string::npos)continue;
            auto field=[](const std::string& text,size_t start,const std::string& key,const std::string& stop){
                auto at=text.find(key,start);
                if(at==std::string::npos||at>text.find(stop,start+1))return std::string{};
                auto w=tokens(text.substr(at,text.find('\n',at)-at));
                return w.size()==2?w[1]:std::string{};
            };
            auto pos=field(names,a,"object.absoluteposition ","object.create ");
            auto rot=field(names,a,"object.rotation ","object.create ");
            auto index=field(types,b,"objecttemplate.setspawnid ","objecttemplate.create ");
            if(pos.empty()||rot.empty()||index.empty()||field(types,b,"objecttemplate.setgroup ","objecttemplate.create ")!="6")continue;
            root+="ObjectTemplate.addTemplate "+name+"\nObjectTemplate.setPosition "+pos+"\nObjectTemplate.setRotation "+rot+"\n";
            defs+="ObjectTemplate.create SpawnPoint "+name+"\nObjectTemplate.setSpawnId "+index+"\nObjectTemplate.setGroup 6\n";
        }
        if(!defs.empty())p.set("@vehicles/objects/~level/alliedbeach/objects.con",root+defs);
    }
    // Rebuild legacy combinations from their original faction's roster
    // and the referenced components. Both inventory and model readers see
    // the same kit identity and random-geometry counter.
    auto kit=[&](const std::string& file,const std::string& old,const std::string& name,
                 std::initializer_list<std::pair<std::string,std::string>> changes){
        auto raw=p.read("objects/items/"+file);
        auto text=lower(raw),header="objecttemplate.create kit "+old;
        auto pos=text.find(header);
        while(pos!=std::string::npos&&text.find_first_of(" \r\t\n",pos+header.size())!=pos+header.size())
            pos=text.find(header,pos+header.size());
        if(pos==std::string::npos)return;
        auto end=text.find("\nobjecttemplate.create ",pos);
        auto body=raw.substr(pos,end-pos);
        body.replace(header.size()-old.size(),old.size(),name);
        for(auto& [from,to]:changes){
            auto at=lower(body).find(from);
            if(at==std::string::npos)return;
            body.replace(at,from.size(),to);
        }
        p.set("objects/items/~fhsw_legacy/"+name+"/objects.con",body+"\n");
    };
    if(level=="bf1942/levels/operation_goodwood-1944")
        kit("britkit/spotterno4wellington/objects.con","gb_spotterno4wellington","gb_spotterno4wellington_frag",
            {{"objecttemplate.addtemplate spotterwellington","ObjectTemplate.addTemplate SpotterWellington_Frag"}});
    if(level=="bf1942/levels/transcarpathia-1944")
        kit("hunkit/spotterfw190g_500/objects.con","hun_spotterfw190g_500","hun_spotterstuka",
            {{"objecttemplate.addtemplate spotterfw190g_500","ObjectTemplate.addTemplate SpotterStuka"}});
    if(level=="bf1942/levels/operation_rattrap")
        kit("gerkit/!_pack_ger/compressed.con","3german_atrandompzf","german_atrandom9seizedsmgpzf",
            {{"objecttemplate.addtemplate k98","ObjectTemplate.addTemplate RandomGerSeizedSMG\nObjectTemplate.setRandomGeometries 9"}});
    if(level=="bf1942/levels/fht_conquest_of_java-1942")
        kit("britkit/fortificationmortar/objects.con","gb_fortificationmortar","knil_fortificationsmokemortar",
            {{"objecttemplate.addtemplate brit_helmet","ObjectTemplate.addTemplate Dutch_Hat"},
             {"objecttemplate.addtemplate british_hippack","ObjectTemplate.addTemplate Dutch_HipPack"}});
}
}
