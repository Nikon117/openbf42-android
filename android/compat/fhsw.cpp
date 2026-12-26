// SPDX-License-Identifier: GPL-3.0-or-later
// FHSW 0.81 compatibility. This is an independent APK library, never linked
// against the engine. All per-level data below is local to one activation.
#include "patch_api.hpp"
#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <zlib.h>

namespace {
std::string lower(std::string s){
    for(auto& ch:s)if(ch>='A'&&ch<='Z')ch+='a'-'A';
    return s;
}
using Words=std::vector<std::string>;
Words tokens(const std::string& line){
    std::istringstream stream(line);Words w;
    for(std::string word;stream>>word;)w.push_back(lower(word));
    return w;
}
#include "fhsw_presentation.hpp"
#include "fhsw_levels.hpp"
#include "fhsw_kits.hpp"
#include "fhsw_catalog.hpp"
#include "fhsw_tracks.hpp"
#include "fhsw_deploy.hpp"
#include "fhsw_layout.hpp"
struct Patch {
    const ModPatchHost& api;
    std::string stationLinks;
    std::string read(const std::string& name)const{
        const uint8_t* data=nullptr;size_t length=0;
        int result=api.read(api.context,name.c_str(),&data,&length);
        if(result<0)throw std::runtime_error("read failed: "+name);
        if(!result||!length)return {};
        return std::string(reinterpret_cast<const char*>(data),length);
    }
    void set(const std::string& name,const std::string& bytes)const{
        if(!api.replace(api.context,name.c_str(),reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size()))
            throw std::runtime_error("cannot overlay "+name);
    }
    void log(const std::string& text)const{api.message(("FHSW "+text).c_str());}
    // The workbook repeats the active group before every row. Both engine
    // readers hold the selection until a different group or an include.
    // Preserve every row, its exact values and the effect order.
    void materials(){
        const std::string root="bf1942/game/";
        const auto runner=read(root+"materialmanagerrunner.con");
        if(runner.empty())return;
        std::set<std::string> done;
        size_t before=0,after=0,rows=0,effects=0;
        std::istringstream list(runner);
        for(std::string command;std::getline(list,command);){
            auto w=tokens(command);
            if(w.size()!=2||w[0]!="run")continue;
            auto name=w[1];std::replace(name.begin(),name.end(),'\\','/');
            if(name.rfind("damage_system/",0)!=0||name.find("..")!=std::string::npos)continue;
            if(name.find('.',name.rfind('/')+1)==std::string::npos)name+=".con";
            if(!done.insert(name).second)continue;
            const auto input=read(root+name);if(input.empty())continue;
            before+=input.size();
            if(before>64u*1024*1024||done.size()>1024)throw std::runtime_error("oversized FHSW material set");
            std::string output,selected;output.reserve(input.size());
            bool block=false;
            size_t start=0;
            while(start<input.size()){
                auto end=input.find('\n',start);
                if(end==std::string::npos)end=input.size();
                auto line=input.substr(start,end-start);start=end+1;
                auto pos=line.find_first_not_of(" \r\t");
                if(pos==std::string::npos)continue;
                line=line.substr(pos,line.find_last_not_of(" \r\t")-pos+1);
                auto key=lower(line.substr(0,line.find_first_of(" \t")));
                if(key=="beginrem"){block=true;continue;}
                if(key=="endrem"){block=false;continue;}
                if(block||key=="rem")continue;
                if(key=="materialmanager.attgroup"){
                    if(selected==line)continue;
                    selected=line;
                }else if(key=="materialmanager.damagemod")++rows;
                else if(key=="materialmanager.seteffecttemplate")++effects;
                else if(key!="materialmanager.defgroup")selected.clear();
                output+=line;output+='\n';
            }
            if(block)throw std::runtime_error("unterminated FHSW material comment: "+name);
            after+=output.size();
            if(output.size()<input.size())set(root+name,output);
        }
        log("material bytes "+std::to_string(before)+" -> "+std::to_string(after)+
            " rows="+std::to_string(rows)+" effects="+std::to_string(effects));
    }

    void language(){
        if(!api.lexicons)return;
        auto first=read("@lexicon/0");
        // Supplied 0.81 table ends in "Air supremac" followed immediately
        // by nine offsets. Never guess at a translation for other revisions.
        if(first.size()!=1695948||crc32(0,reinterpret_cast<const Bytef*>(first.data()),first.size())!=0x3eceea08u){
            log("lexicon unchanged");return;
        }
        first.resize(first.size()-36);first.append("y\0\0\0",4);
        // Concatenate only the declared UTF-16 rows, in the original order.
        // The menu parser keeps the first translation for duplicate keys.
        std::string joined;uint32_t total=0;
        for(size_t file=0;file<api.lexicons;file++){
            auto bytes=file?read("@lexicon/"+std::to_string(file)):std::move(first);
            if(bytes.size()<8)throw std::runtime_error("lexicon header missing");
            uint32_t rows=0,cols=0;
            std::memcpy(&rows,bytes.data(),4);std::memcpy(&cols,bytes.data()+4,4);
            if(!rows||rows>100000||cols!=9)throw std::runtime_error("unexpected lexicon layout");
            size_t pos=8,body=8;
            for(size_t cell=0;cell<rows*cols;cell++){
                while(pos+1<bytes.size()&&(bytes[pos]||bytes[pos+1]))pos+=2;
                if(pos+1>=bytes.size())throw std::runtime_error("incomplete dependency lexicon");
                pos+=2;if(cell+1==cols)body=pos;
            }
            if(!file)joined.assign(bytes,0,body);
            else if(lower(bytes.substr(8,body-8))!=lower(joined.substr(8,body-8)))
                throw std::runtime_error("different lexicon language order");
            joined.append(bytes,body,pos-body);total+=rows-1;
        }
        ++total;std::memcpy(joined.data(),&total,4);
        set("@lexicon",joined);log("repaired last cell in memory, rows="+std::to_string(total));
    }
    void levelResources(){
        std::string prefix=api.level;
        if(prefix=="bf1942/levels/simusyu_to-1945"){
            auto path=prefix+"/init/terrain.con";
            auto text=read(path);
            if(presentation::replace(text,"bf1942\\Simusyu_To-1945\\Materialmap",prefix+"/materialmap"))set(path,text);
        }
        const auto night=prefix+"/objects/e_nighteffects/effects.con";
        auto nightText=read(night);
        if(presentation::replace(nightText,"ObjectTemplate.Active SpriteParticle fx_LightRocketFume_NightFlash",
                                          "ObjectTemplate.Active fx_LightRocketFume_NightFlash"))set(night,nightText);
        if(prefix=="bf1942/levels/guadalcanal"){
            auto file=prefix+"/objects/fog_rain_pco/objects.con";
            auto body=read(file);
            constexpr char marker[]="ObjectTemplate.create Engine fog_rain_effect_pco_Engine";
            auto pos=body.find(marker);
            if(pos!=std::string::npos){
                // The weather carrier's placeholder has just a network ID,
                // no engine type or input. Keep its child slot as a bundle.
                auto end=body.find("ObjectTemplate.create ",pos+sizeof(marker));
                auto section=lower(body.substr(pos,end-pos));
                if(section.find("setenginetype")==std::string::npos&&
                   section.find("setnetworkableinfo fog_rain_effect_pco_engine_info")!=std::string::npos){
                    body.replace(pos+std::strlen("ObjectTemplate.create "),6,"Bundle");
                    // VehicleDynamics initializes mass to one. The contact
                    // grid requires the same value in the declaration.
                    const std::string root="ObjectTemplate.create PlayerControlObject fog_rain_effect_pco";
                    auto start=body.find(root);
                    if(start!=std::string::npos&&start<pos&&
                       lower(body.substr(start,pos-start)).find("objecttemplate.mass")==std::string::npos)
                        body.insert(start+root.size(),"\nObjectTemplate.mass 1");
                    set("@vehicles/"+file,body);
                }
            }
        }
        // The scenery loader enumerates geometries.con. Expose the exact
        // matching wreck declaration from the FHSW asset pack for this map.
        if(prefix=="bf1942/levels/battle_of_stalingrad"||prefix=="bf1942/levels/battle_of_valirisk-1943"||
           prefix=="bf1942/levels/soletschnogorsk-1941"){
            auto src=read("objects/vehicles/land/!_pack_rus/compressed.con");
            auto pos=src.find("GeometryTemplate.create StandardMesh Wreck_T34-76_M1");
            if(pos!=std::string::npos){
                auto end=src.find("\nGeometryTemplate.create ",pos);
                if(end!=std::string::npos&&end-pos<4096)
                    set("objects/buildings/common/wreck_t34/geometries.con",src.substr(pos,end-pos)+"\n");
            }
        }
        presentation::outfits(*this);
        fhsw_levels::normalize(*this);
        fhsw_levels::ai(*this);
        if(prefix=="bf1942/levels/tulagi_island"){
            auto path=prefix+"/ai/strategies.con",body=read(path);
            // Retail integer conversion reads the leading zero in "0.5".
            if(presentation::replace(body,"aiStrategy.NumberOfDefences 0.5","aiStrategy.NumberOfDefences 0"))
                set(path,body);
        }
        if(prefix=="bf1942/levels/soletschnogorsk-1941"){
            const std::string folder="objects/vehicles/land/!_pack_rus/";
            auto t34=presentation::units(read(folder+"compressed.con"),{"t34"});
            if(!t34.empty()){
                set("@vehicles/"+folder+"objects.con",t34);
                set("@source/"+folder+"objects.con",folder+"compressed.con");
            }
        }
        if(prefix=="bf1942/levels/operation_forager"||prefix=="bf1942/levels/reichsbahn-1945"){
            const auto path=prefix+"/aipathfinding.con";
            auto pf=read(path);
            if(prefix=="bf1942/levels/operation_forager"){
                // On the 1024 m map, both level-5 files are header-only with
                // negative cell counts. Level 4 already covers the entire map.
                if(read(prefix+"/pathfinding/boat2level5map.raw").size()==32&&
                   read(prefix+"/pathfinding/landingcraft3level5map.raw").size()==32)
                    presentation::replace(pf,"2.5 0 2 5","2.5 0 2 4");
            }else{
                // Three local maps in this level, indexed 0, 1, 2. Keep the
                // authored Car4 file stem separate from the runtime index.
                presentation::replace(pf," 0 1.0/3.0/7.0"," 0 2");
                presentation::replace(pf," 0 0/0/0"," 0 2");
                presentation::replace(pf,"ai.addSearchType Car 4 0","ai.addSearchType Car 2 0");
                presentation::replace(pf,"ai.setMapSpawnPoints 4 ","ai.setMapSpawnPoints 2 ");
                presentation::replace(pf,"ai.setSmoothing 4 ","ai.setSmoothing 2 ");
                presentation::replace(pf," , ",",");
            }
            if(!pf.empty())set(path,pf);
        }
        if(prefix=="bf1942/levels/operation_kikusui_day2"){
            auto path=prefix+"/aipathfinding.con",data=read(path),s=lower(data);
            auto at=s.find("ai.loadmaps");
            if(at!=std::string::npos&&s.find("ai.addsearchtype boat 2 2")<at&&
               s.find("ai.addsearchtype landingcraft")==std::string::npos){
                // The original LCVP Mobile requests slot 3. Match the FHSW
                // LandingCraft3 map used by Wake, Midway and Arctic Convoy.
                data.insert(at,"ai.addSearchMap LandingCraft3 1 1.4 30 4.0 0.3 2.5 0 2 5\n"
                               "ai.addSearchType LandingCraft 3 2\n");
                set(path,data);
            }
        }
        if(prefix=="bf1942/levels/remagen"){
            const auto path=prefix+"/ai_tweaks.con";
            auto original=read(path),folded=lower(original);
            // Evaluate the three absent legacy vehicle names in 0.81. Never
            // discard a block for an arbitrary or renamed object.
            for(std::string id:{"sturmgeschutz","m11-39","m3gmc"}){
                auto pos=folded.find("objecttemplate.info "+id+" -> v_info");
                auto end=folded.find("endif",pos);
                if(pos!=std::string::npos&&end!=std::string::npos&&end-pos<1024&&
                   folded.find("if v_exists",pos)<end&&folded.find("utils.expr v_info !=",pos)<end){
                    original.erase(pos,end+5-pos);folded=lower(original);
                }
            }
            if(!original.empty())set(path,original);
        }
        if(prefix=="bf1942/levels/eastern_blitz-1939"){
            const std::string path="objects/vehicles/air/pzl37/objects.con";
            auto body=read(path);
            for(std::string part:{"lback","lfront","rback","rfront"}){
                auto pos=lower(body).find("objecttemplate.create landinggear pzl38_geardoor_"+part);
                if(pos==std::string::npos)continue;
                auto next=lower(body).find("objecttemplate.create ",pos+1);
                auto section=body.substr(pos,next-pos);
                std::string extent=part=="lback"?"150":"90";
                if(presentation::replace(section,"setMinRotation 0/"+extent+"/0","setMinRotation 0/0/0")&&
                   presentation::replace(section,"setMaxRotation 0/0/0","setMaxRotation 0/"+extent+"/0"))
                    body.replace(pos,next-pos,section);
            }
            if(!body.empty())set(path,body);
        }
        if(prefix=="bf1942/levels/trois_ponts-1944"||prefix=="bf1942/levels/wake_night"){
            auto name=prefix+"/staticobjects.con",content=read(name);
            bool changed=presentation::replace(content,"-1.#IND/71.0/-0.998776","0/71.0/-0.998776");
            changed|=presentation::replace(content,"1003.41//60.75/864.98","1003.41/60.75/864.98");
            if(changed)set(name,content);
        }
        auto sky=read(prefix+"/init/skyandsun.con");
        std::istringstream lines(sky);
        for(std::string line;std::getline(lines,line);){
            auto w=tokens(line);
            if(w.size()!=2||w[0]!="geometrytemplate.file"||w[1].find("..")!=std::string::npos)continue;
            auto path="standardmesh/"+w[1]+".rs";
            auto rs=read(path);
            if(rs.empty()){path=prefix+"/"+path;rs=read(path);}
            bool changed=false;
            for(size_t pos=0;(pos=rs.find("lighting true;",pos))!=std::string::npos;){
                rs.replace(pos,14,"lighting false;");changed=true;
            }
            if(changed)set(path,rs);
        }
        const std::string own="objects/soldiers/volkssturmsoldier/objects.con";
        auto model=read(own);
        // The German and desert sets share the same first six names. This
        // uniform requests all 16 variants from the full declaration set.
        auto shared=read("objects/soldiers/germansoldier/objects.con");
        auto name=lower(model).find("objecttemplate.addtemplate gersoldiercomplexhead");
        if(name!=std::string::npos&&lower(model).find("animatedbundle gersoldiercomplexhead1")==std::string::npos){
            auto text=lower(shared);
            std::string extra;
            for(int i=1;i<=16;++i){
                std::string key="objecttemplate.create animatedbundle gersoldiercomplexhead"+std::to_string(i);
                size_t pos=text.find(key);
                if(pos==std::string::npos)return;
                auto end=text.find("objecttemplate.create ",pos+key.size());
                auto part=shared.substr(pos,end-pos);
                part.replace(lower(part).find("gersoldiercomplexhead"),3,"VSGer");
                extra+="\n"+part;
            }
            model.insert(name+std::strlen("objecttemplate.addtemplate "),"VS");
            set(own,model+extra);
        }
    }
    void vehicles(){
        // Some individual units expect this caller variable without
        // declaring it. Run the mod's own mode test, including its exact
        // spelling of True/False. Files with a local declaration still win.
        if(!read("bf1942/game/is_coop.con").empty()){
            const std::string setup="openbf42/leveldefaults.inc";
            set(setup,"Var v_is_coop\nrun /bf1942/game/is_coop.con\n");
            set("@leveldefaults",setup);
        }
        // The wrapper contributes only a fixed translation. Resolve it
        // in the local view while keeping the actual emitter and its sound.
        const std::string family="objects/vehicles/air/h8k2/";
        const auto baseAir=lower(read(family+"h8k2.inc"));
        if(baseAir.find("objecttemplate.hitpoints 2000")!=std::string::npos&&
           baseAir.find("objecttemplate.maxhitpoints 2000")!=std::string::npos){
            for(auto suffix:{"cluster","cluster60","torpedo"}){
                auto file=family+"h8k2_"+suffix+".inc";
                auto text=read(file);
                if(presentation::replace(text,"ObjectTemplate.hitpoints Torpedo","ObjectTemplate.hitpoints 2000")&&
                   presentation::replace(text,"ObjectTemplate.maxhitpoints Torpedo","ObjectTemplate.maxhitpoints 2000"))
                    set(file,text);
            }
        }
        const std::string air="objects/vehicles/air/common/weapons.con";
        auto data=read(air);
        bool changed=false;
        for(std::string eol:{"\r\n","\n"}){
            auto from="ObjectTemplate.addTemplate e_SkipBombWater"+eol+"ObjectTemplate.setPosition 0/0/1";
            auto to="ObjectTemplate.addTemplate Eb_SkipBombWater"+eol+"ObjectTemplate.setPosition 0/-1.5/1";
            for(size_t offset=0;(offset=data.find(from,offset))!=std::string::npos;offset+=to.size()){
                data.replace(offset,from.size(),to);changed=true;
            }
        }
        if(changed)set(air,data);
        const std::string fx="objects/effects/!_pack_common/compressed.con";
        auto stream=read(fx);
        // On an empty transform or emitter a display cull scale cannot
        // contribute geometry to the temporary AI sample.
        for(auto key:{"EffectBundle e_WaterTorpedo","Emitter Em_WaterTorpStreak"}){
            auto start=stream.find(std::string("ObjectTemplate.create ")+key);
            if(start==std::string::npos)continue;
            auto end=stream.find("ObjectTemplate.create ",start+1);
            auto scale=stream.find("ObjectTemplate.CullRadiusScale 9999",start);
            if(scale<end)stream.replace(scale,35,"rem");
        }
        if(!stream.empty()){set(fx,stream);presentation::bursts(*this,stream);}
        // The presentation readers enumerate effects.con and geometries.con in
        // path order. Keep the original directory depth for relative sounds.
        // Only the temporary model/effect view sees these additional scripts.
        for(std::string base:{"objects/effects/","objects/effects/fht/","objects/effects/fht/e_dmzsmokeholes/"}){
            auto source=base=="objects/effects/"?stream:read(base+"!_pack_common/compressed.con");
            if(source.empty())continue;
            std::istringstream rows(source);
            std::string objects,geometry;
            for(std::string row;std::getline(rows,row);){
                auto key=lower(row.substr(0,17));
                if(key.rfind("geometrytemplate.",0)==0)geometry+=row+'\n';
                else objects+=row+'\n';
            }
            set("@vehicles/"+base+"~packed/effects.con",presentation::drawCommands(objects));
            if(!geometry.empty())set("@vehicles/"+base+"~packed/geometries.con",geometry);
        }
        for(std::string path:{"objects/vehicles/sea/common/weapons.con","objects/vehicles/air/d.520/weapons.con","objects/handweapons/suomikp31_m44flam/objects.con"}){
            auto content=read(path);
            bool changed=presentation::replace(content,"ObjectTemplate.radius Arty 46.71","ObjectTemplate.radius 46.71");
            changed|=presentation::replace(content,"CRD_UNIFOEM/","CRD_UNIFORM/");
            changed|=presentation::replace(content,"ObjectTemplate.addRootSpeed ","ObjectTemplate.setAddRootSpeed ");
            for(auto end:{"\r\n","\n"})
                changed|=presentation::replace(content,std::string(" 0.58/0")+end,std::string(" 0.58/0/0")+end);
            if(changed)set(path,content);
        }
        {
            const std::string folder="objects/vehicles/weapons/!_pack_common/";
            auto selected=presentation::units(read(folder+"compressed.con"),{"flammexplosion","gasexplosion"});
            if(!selected.empty()){
                set("@vehicles/"+folder+"objects.con",selected);
                for(int n=1;n<=19;++n)set("@preload/flammexplosion"+(n==1?std::string{}:std::to_string(n))+"spawner","1");
                set("@preload/gasexplosionspawner","1");
            }
        }
        presentation::dependencies(*this);
        presentation::standaloneEffects(*this);
        std::string support;
        // Extract complete declarations from the same packed sources that the
        // inventory reads. The alternate vehicle view processes these before
        // the inherited declarations using the older FH template names.
        auto collect=[&](const std::string& bytes,const std::string& kind){
            const auto text=lower(bytes);
            const auto needle="objecttemplate.create "+kind+" ";
            for(size_t i=0;(i=text.find(needle,i))!=std::string::npos;i+=needle.size()){
                if(i&&text[i-1]!='\n')continue;
                const auto name=i+needle.size();
                auto next=text.find_first_of(" \t\r\n",name);
                auto id=text.substr(name,next-name);
                if(kind=="kit"&&id.find("nomine")==std::string::npos)continue;
                if(kind=="objectspawner"&&id.find("mgdeployspawner")==std::string::npos)continue;
                auto end=text.find("\nobjecttemplate.create ",name);
                auto section=bytes.substr(i,end-i);
                if(kind=="objectspawner"){
                    if(lower(section).find("nomine")==std::string::npos)continue;
                    set("@preload/"+id,"1");
                }
                support+=section+"\n";
            }
        };
        for(std::string key:{"britkit/!_pack_bri","gerkit/!_pack_ger","uskit/!_pack_usa",
                "japkit/!_pack_jpn","russkit/!_pack_rus"})
            collect(read("objects/items/"+key+"/compressed.con"),"kit");
        // Register the actual authored factories; this does not place an
        // additional object or consume the map's random stream.
        for(std::string name:{"brummbar","priest"}){
            const auto folder="objects/vehicles/land/"+name+"/";
            auto weapons=read(folder+"weapons.con");
            const auto tag="objecttemplate.aitemplate "+name+"maingun";
            if(auto at=lower(weapons).find(tag);at!=std::string::npos&&
               lower(weapons).compare(at+tag.size(),2,"ai")!=0&&
               lower(read(folder+"ai/weapons.con")).find("weapontemplate.create "+name+"maingunai")!=std::string::npos){
                weapons.insert(at+tag.size(),"AI");set(folder+"weapons.con",weapons);
            }
        }
        // The original object scan reads compressed.con. The independent
        // vehicle-model reader only considers the conventional filenames.
        // Expose the same common declarations once in its private view.
        for(std::string branch:{"land","air","sea"}){
            auto folder="objects/vehicles/"+branch+"/!_pack_common/";
            auto packed=folder+"compressed.con";
            auto raw=read(packed);if(raw.empty())continue;
            std::string model,kind,line,id;
            std::istringstream in(raw);
            size_t normalized=0;
            while(std::getline(in,line)){
                auto w=tokens(line);
                if(w.size()==3&&w[0]=="objecttemplate.create"){kind=w[1];id=w[2];}
                if(w.size()==3&&kind=="objectspawner"&&w[0]=="objecttemplate.create"&&
                   (id.rfind("penetrateexplosion",0)==0||id.rfind("rocketeffectpco",0)==0||
                    id.rfind("artyeffectpco",0)==0||id=="torpedobluedummypco_spawner"||
                    id=="torpedoreddummypco_spawner"))
                    set("@preload/"+id,"1");
                if(!w.empty()&&w[0]=="objecttemplate.active")kind.clear();
                // The front contact wheel uses the same untextured helper
                // mesh as the other springs. Only change its render flag.
                if(kind=="spring"&&id=="horsedummyspringf"&&w.size()==3&&w[0]=="rem"&&
                   w[1]=="objecttemplate.createinvisible"&&w[2]=="1"){
                    line="ObjectTemplate.createInvisible 1";++normalized;
                }
                if(kind=="seatobject"&&w.size()==2&&w[0]=="objecttemplate.seatanimationupperbody"){
                    auto alias=mountedStates.find(w[1]);
                    if(alias!=mountedStates.end()&&!alias->second.empty()){
                        line="ObjectTemplate.seatAnimationUpperBody "+alias->second;
                        ++normalized;
                    }
                }
                if(kind=="firearms"&&id.rfind("cavalry_",0)==0&&!w.empty()&&
                   (w[0]=="objecttemplate.setmiscdev"||w[0]=="objecttemplate.setdevmod"||
                    w[0]=="objecttemplate.setturndev"||w[0]=="objecttemplate.setspeeddev")){
                    // These inputs are authored on foot. The mounted profile
                    // uses its own min/fire deviation and station controls.
                    line.clear();++normalized;
                }
                if(id=="mortar_gunnerpco"&&w.size()==2&&w[0]=="objecttemplate.aitemplate"&&w[1]=="mortar"){
                    // The root already owns this primary. Keep the nested
                    // station and its separately declared components.
                    line.clear();++normalized;
                }
                model+=line+'\n';
            }
            if(normalized){
                set(packed,model);
                log(branch+" mounted metadata adjustments="+std::to_string(normalized));
            }
            set("@vehicles/"+folder+"objects.con",model);
            set("@source/"+folder+"objects.con",packed);
        }
        auto selectors=layouts::externalSelectors(*this);
        for(std::string dir:{"stationary_weapons","vehicles/air","vehicles/land","vehicles/sea"}){
            layouts::Table packedLayouts;
            layouts::Chassis rigs;
            if(dir=="vehicles/land"){
                // Some vehicle attachments use a zero-offset wrapper from
                // the shared station library. Supply the link to the layout
                // matcher only, without registering any additional objects.
                layouts::Table shared;
                layouts::scan(read("objects/stationary_weapons/!_pack_common/compressed.con"),shared);
                for(auto& [id,def]:shared)
                    if(def.type=="bundle"&&def.geometry.empty()&&!def.children.empty())
                        packedLayouts.emplace(id,std::move(def));
            }
            for(std::string suffix:{"common","ger","rus","jpn","usa","bri","fre","fin","ita","pol","hun"}){
                if(suffix=="common"&&dir!="stationary_weapons")continue;
                auto path="objects/"+dir+"/!_pack_"+suffix+"/compressed.con";
                auto bytes=read(path);
                if(bytes.empty())continue;
                auto folded=lower(bytes);
                if(dir=="vehicles/air"&&presentation::repeatedAssembly(bytes,folded)){
                    set(path,bytes);folded=lower(bytes);
                    log("validated repeated airframe include in "+path);
                }
                if(dir.rfind("vehicles/",0)==0)layouts::scan(bytes,packedLayouts,path);
                if(dir.rfind("vehicles/",0)==0)rigs.collect(path,bytes);
                if(dir=="vehicles/land"||dir=="vehicles/sea")collect(bytes,"objectspawner");
                if(dir.rfind("vehicles/",0)==0)layouts::dependencies(*this,path,bytes,folded,selectors);
                const std::string level=api.level;
                if(dir=="vehicles/land"&&((suffix=="bri"&&level=="bf1942/levels/battle_of_britain")||
                                          (suffix=="ger"&&level=="bf1942/levels/el_alamein"))){
                    auto copy=[&](std::string key){
                        auto pos=folded.find("objecttemplate.create "+key+"\r");
                        if(pos==std::string::npos)pos=folded.find("objecttemplate.create "+key+"\n");
                        if(pos==std::string::npos)return std::string{};
                        auto end=folded.find("\nobjecttemplate.create ",pos);
                        return bytes.substr(pos,end-pos)+"\n";
                    };
                    auto cameras=suffix=="bri"?copy("camera 94mmaacamera"):
                        copy("rotationalbundle vierlingcambase")+copy("camera vierling_camera");
                    if(!cameras.empty()){
                        auto alias="objects/"+dir+"/!_pack_"+suffix+"/effects.con";
                        set("@vehicles/"+alias,cameras);set("@source/"+alias,path);
                    }
                }
                bool corrected=presentation::replace(bytes,"CRD_UNIFOEM/","CRD_UNIFORM/");
                // These run-together fields prevent the shared presentation
                // reader from opening the *entire* packed scene effect set.
                if(dir=="vehicles/air"&&suffix=="ger"){
                    // The negative X wing uses the same Y/Z offsets as its
                    // mirrored mate. Two exports have a stray zero before Y.
                    for(const auto* z:{"0.735","0.569"}){
                        auto tail=std::string("/-0.42/")+z;
                        if(folded.find("setpositionoffset 0.5/-0.42/")!=std::string::npos)
                            corrected|=presentation::replace(bytes,std::string("-0.5/0-0.42/")+z,"-0.5"+tail);
                    }
                }
                if(dir=="vehicles/air"&&suffix=="jpn"){
                    corrected|=presentation::replace(bytes,"e_BomberDamage-3/0.5/5.46","e_BomberDamage -3/0.5/5.46");
                    corrected|=presentation::replace(bytes,"e_Ki84Fire0/0.6/2","e_Ki84Fire 0/0.6/2");
                }
                if(dir=="vehicles/sea"&&suffix=="usa")
                    corrected|=presentation::replace(bytes,"e_waterBoatSink 0/5-50","e_waterBoatSink 0/5/-50");
                if(dir=="vehicles/land"&&suffix=="jpn")
                    corrected|=presentation::replace(bytes,"40_DefGunDamage 0/6/0","40 e_DefGunDamage 0/6/0");
                if(dir=="vehicles/land"&&suffix=="jpn")
                    corrected|=presentation::replace(bytes,"ObjectTemplate.create Ho-Ru_hull_addcol",
                        "ObjectTemplate.create SimpleObject Ho-Ru_hull_addcol");
                if(dir=="vehicles/land"&&suffix=="rus")
                    corrected|=presentation::replace(bytes,"ObjectTemplate.create SimpleObject SimpleObject KV2RaseiniaSimple",
                        "ObjectTemplate.create SimpleObject KV2RaseiniaSimple");
                if(dir=="vehicles/sea"&&suffix=="jpn"){
                    // The port exit lost a digit. Confirm its mirrored
                    // starboard counterpart before restoring the sign pair.
                    auto a=folded.find("objecttemplate.create playercontrolobject no101_leftaa_pco2");
                    auto b=folded.find("objecttemplate.create playercontrolobject no101_rightaa_pco3");
                    auto x=folded.find("setsoldierexitlocation -/1/-1",a);
                    if(x!=std::string::npos&&x<folded.find("\nobjecttemplate.create ",a)&&
                       b!=std::string::npos&&folded.find("setsoldierexitlocation 1/1/-1",b)<folded.find("\nobjecttemplate.create ",b)){
                        bytes.insert(x+std::strlen("setsoldierexitlocation -"),"1");corrected=true;
                    }
                }
                if(dir=="vehicles/sea"&&suffix=="jpn")
                    corrected|=presentation::replace(bytes,"61cmType90TorpedoHullDamagg","61cmType90TorpedoHullDamage");
                if(dir=="vehicles/land"&&suffix=="jpn")
                    corrected|=presentation::replace(bytes,"Arty7,5cmL31Projectile_DistEffect_Tracer","Arty7,5cmL31Projectile_Tracer");
                // Angles in this sequence are authored modulo a full turn.
                if(dir=="vehicles/air"&&suffix=="jpn")
                    corrected|=presentation::replace(bytes,"projectileTemplate Rocket_200mm_Type3No6Model27Mark1_360","projectileTemplate Rocket_200mm_Type3No6Model27Mark1_0");
                if(dir=="vehicles/air"&&suffix=="bri"){
                    // Some racks reference one endpoint past the end of their
                    // repeating, numbered group. Use the existing wrap member.
                    for(auto pair:{std::pair{"AB250Container120","AB250Container220"},
                                   std::pair{"AB250DragContainer120","AB250DragContainer220"},
                                   std::pair{"NordenContainerAB250220","NordenContainerAB250120"},
                                   std::pair{"NordenClusterFrag240","NordenClusterFrag120"}})
                        corrected|=presentation::replace(bytes,std::string("projectileTemplate ")+pair.first,std::string("projectileTemplate ")+pair.second);
                    corrected|=presentation::replace(bytes,"setTracerTemplate NordenClusterFrag ","setTracerTemplate NordenClusterFrag120 ");
                }
                corrected|=presentation::replace(bytes,"0.1216//-0.002/1.3965","0.1216/-0.002/1.3965");
                corrected|=presentation::replace(bytes,"ObjectTemplate.setHasMag 2","ObjectTemplate.setHasMag 1");
                corrected|=presentation::replace(bytes,"c_PIYawd","c_PIYaw");
                if(corrected){set(path,bytes);folded=lower(bytes);}
                const std::string prop="objecttemplate.addrootspeed";
                if(folded.find(prop)!=std::string::npos){
                    for(size_t pos=folded.rfind(prop);pos!=std::string::npos&&pos;pos=folded.rfind(prop,pos-1))
                        bytes.insert(pos+15,"set");
                    set(path,bytes);
                }
                if(dir=="stationary_weapons"&&suffix=="common"){
                    const std::string alias="objects/stationary_weapons/!_pack_common/objects.con";
                    presentation::pairedEmitters(*this,bytes);
                    std::string stations=bytes;
                    fhsw_levels::stationRoles(*this,stations);
                    fhsw_deploy::seatBindings(*this,stations);
                    set("@vehicles/"+alias,stations);set("@source/"+alias,path);
                }
                if(dir=="vehicles/air"){
                    std::set<std::string> aircraft;
                    const std::string prefix="rem folder = remote";
                    for(auto i=folded.find(prefix);i!=std::string::npos;i=folded.find(prefix,i+prefix.size())){
                        const auto start=i+prefix.size()-6;
                        aircraft.insert(folded.substr(start,folded.find_first_of(" \r\n\t",start)-start));
                    }
                    // The family includes independently placed aircraft
                    // which do not exist in the parent mod's catalogue.
                    // Keep all their matching body and cockpit definitions.
                    if(suffix=="usa"){
                        for(const auto* id:{"p38","p38d","p38g"})
                            if(folded.find("objecttemplate.create playercontrolobject "+std::string(id)+"\r")!=std::string::npos||
                               folded.find("objecttemplate.create playercontrolobject "+std::string(id)+"\n")!=std::string::npos)
                                aircraft.insert(id);
                    }
                    // The replacement retractable dolly attaches via an engine
                    // and two landing gear nodes. Keep the working pivots.
                    if(suffix=="ger"&&folded.find("objecttemplate.create landinggear komet_dolly_pivot")!=std::string::npos)
                        aircraft.insert("komet");
                    if(!aircraft.empty()){
                        const auto alias="objects/vehicles/air/!_pack_"+suffix+"/objects.con";
                        set("@vehicles/"+alias,fhsw_deploy::completeUnits(bytes,aircraft));
                        set("@source/"+alias,path);
                    }
                }
                if(dir=="vehicles/land"){
                    // A changed root LOD and numbered hulls cannot be
                    // represented by retargeting individual legacy links.
                    // Keep these packed units together with their dependencies.
                    std::set<std::string> assemblies;
                    if(suffix=="rus")assemblies={"t34","t34-85","su76"};
                    if(suffix=="ger")assemblies={"ostwind","panzerivh","sdkfz10-4","kingtiger","stug3b"};
                    if(suffix=="ita")assemblies={"sahariana"};
                    if(suffix=="usa")assemblies={"m10","m36","lvt-4","m4a1","willymg"};
                    if(suffix=="bri")assemblies={"bishop","cromwell"};
                    if(suffix=="fre")assemblies={"lorraine37l"};
                    // Some hatches move from the old shell to a nested
                    // rotating parent. The old links cannot follow its motion.
                    if(suffix=="usa"&&folded.find("objecttemplate.addtemplate m4a1shermanbrowning_stabilizer")!=std::string::npos)
                        assemblies.insert({"m4a1sherman","m4a1shermanbag"});
                    if(suffix=="ger"&&folded.find("objecttemplate.addtemplate brummbar_director_pco")!=std::string::npos)
                        assemblies.insert("brummbar");
                    if(!assemblies.empty()){
                        auto group=fhsw_deploy::completeUnits(bytes,assemblies);
                        // Apply the same validated registry name to the
                        // packed station as to the loose declaration.
                        if(assemblies.count("m4a1")&&lower(read("objects/vehicles/land/priest/ai/weapons.con")).find(
                           "weapontemplate.create priestmaingunai")!=std::string::npos){
                            auto foldedGroup=lower(group);
                            const std::string key="objecttemplate.aitemplate priestmaingun";
                            auto start=foldedGroup.find("objecttemplate.create firearms m4a1mortarfirearm");
                            auto at=foldedGroup.find(key,start);
                            if(at!=std::string::npos&&at<foldedGroup.find("objecttemplate.create ",start+1)&&
                               foldedGroup.find_first_of(" \t\r\n",at+key.size())==at+key.size())
                                group.insert(at+key.size(),"AI");
                        }
                        if(!group.empty()){
                            auto alias="objects/"+dir+"/!_pack_"+suffix+"/weapons.con";
                            set("@vehicles/"+alias,group);set("@source/"+alias,path);
                        }
                    }
                    std::set<std::string> needed;
                    if(suffix=="usa")needed={"aa_allies","aa_base","howitzer105mm"};
                    // These replacement meshes use the six-spring chassis
                    // from this same packed unit, not the larger FH donor.
                    if(suffix=="ger")needed.insert("stug3g");
                    // Packed radio stations are created by a Kit child and
                    // have no world placement until the item is used.
                    const std::string prefix="objecttemplate.create objectspawner radio";
                    for(auto i=folded.find(prefix);i!=std::string::npos;i=folded.find(prefix,i+prefix.size())){
                        if(i&&folded[i-1]!='\n')continue;
                        const auto start=i+prefix.size()-5;
                        const auto name=folded.substr(start,folded.find_first_of(" \r\n\t",start)-start);
                        const auto tail=name.find("deployspawner");
                        if(tail==std::string::npos)continue;
                        needed.insert(name.substr(0,tail));
                        set("@preload/"+name,"1");
                    }
                    if(!needed.empty()){
                        auto units=presentation::units(bytes,needed);
                        const auto alias="objects/vehicles/land/!_pack_"+suffix+"/objects.con";
                        if(!units.empty()){set("@vehicles/"+alias,units);set("@source/"+alias,path);}
                    }
                }
            }
            if(dir=="vehicles/land")stationLinks=layouts::stationGeometry(packedLayouts,rigs);
            if(!packedLayouts.empty())layouts::apply(*this,dir.substr(9),packedLayouts,rigs);
        }
        if(!support.empty())set("@vehicles/objects/!_deployed/weapons.con",support);
    }
    void visuals(){
        // HandheldVisualDefinition reads an include only once per file. The
        // Finnish random set instead repeats it for several distinct roots.
        // Expand those references only in the visual copy.
        const std::string hand="objects/handweapons/";
        for(std::string group:{"randomfinsuomikp31","kasapanos"}){
            const auto path=hand+group+"/objects.con",alias=hand+group+"/model.visual";
            auto source=read(path);if(source.empty())continue;
            std::istringstream stream(source);
            Words models;std::string output;
            for(std::string line;std::getline(stream,line);){
                auto w=tokens(line);
                if(w.size()==3&&w[0]=="objecttemplate.create"&&w[1]=="handfirearms")
                    models.push_back(w[2]);
                if(w.size()==2&&w[0]=="include"&&w[1].rfind("../suomikp31/",0)==0&&w[1].find("..",3)==std::string::npos){
                    auto include=read(hand+w[1].substr(3));
                    if(!include.empty())line=std::move(include);
                }
                if(!w.empty()&&w[0].rfind("rem===",0)==0)line.clear();
                output+=line+'\n';
            }
            if(group=="randomfinsuomikp31"){
                auto shared=read(hand+"suomikp31/objects.con");
                auto begin=lower(shared).find("objecttemplate.create animatedbundle suomikp31complex");
                if(begin!=std::string::npos)output+="\n"+shared.substr(begin);
            }
            set(alias,output);
            for(auto& model:models)set("@visual/"+path+"/"+model,alias);
        }
        const std::string folder="objects/handweapons/!_pack_common/";
        const auto packed=folder+"compressed.con";
        auto data=read(packed);if(data.empty())return;
        bool adjusted=presentation::replace(data,"ObjectTemplate.addRootSpeed ","ObjectTemplate.setAddRootSpeed ");
        // The two-child sights have one distance and no comparison path.
        // Use the native handheld distance branch with that same threshold.
        for(std::string id:{"M18_57mm_RLR_SightSelector","RCL345SightSelector"})
            adjusted|=presentation::replace(data,"LodSelectorTemplate.create DistanceSelector "+id,
                                                "LodSelectorTemplate.create DistCompareSelector2 "+id);
        adjusted|=presentation::replace(data,"projectileTemplate Type99MagneticStackProjectile.","projectileTemplate Type99MagneticStackProjectile");
        auto observer=lower(data).find("objecttemplate.create handfirearms artyspotter\r");
        if(observer==std::string::npos)observer=lower(data).find("objecttemplate.create handfirearms artyspotter\n");
        if(observer!=std::string::npos){
            auto end=lower(data).find("objecttemplate.create ",observer+1);
            auto block=data.substr(observer,end-observer);
            if(presentation::replace(block,"projectileTemplate ArtySpotterProjectile","projectileTemplate Artillery_SpotterProjectile")&&
               presentation::replace(block,"ObjectTemplate.magType 0","ObjectTemplate.magType 2")){
                data.replace(observer,end-observer,block);adjusted=true;
            }
        }
        if(adjusted)set(packed,data);
        // Restore the authored visual units in the same virtual directory
        // so relative includes still work. Network and gameplay readers
        // continue to see the original packed file and its declaration order.
        struct Unit {std::string text;Words roots,links;};
        std::vector<Unit> units;
        std::map<std::string,size_t> index,objects;
        std::set<std::string> missing;
        for(std::string candidate:{"Owenflerp","Type4_70mmRocketLauncherTrigger","Type4_90mmRocketLauncherTrigger"}){
            auto start=data.find("GeometryTemplate.create StandardMesh "+candidate);
            if(start==std::string::npos)continue;
            auto file=data.find("GeometryTemplate.file",start);
            if(file!=std::string::npos&&file-start<100&&tokens(data.substr(file,data.find('\n',file)-file)).size()==1)
                missing.insert(lower(candidate));
        }
        std::istringstream lines(data);
        std::string selected,spawners;
        bool deployment=false;
        size_t id=0;bool visual=false,block=false;
        for(std::string line;std::getline(lines,line);){
            auto w=tokens(line);
            if(w.size()==3&&w[0]=="objecttemplate.create"){
                selected=w[2];
                deployment=w[1]=="objectspawner"&&selected.find("deploy")!=std::string::npos;
                if(deployment)set("@preload/"+selected,"1");
            }
            if(deployment&&!w.empty()&&w[0].rfind("objecttemplate.",0)==0)spawners+=line+'\n';
            if(w.empty())continue;
            if(w.size()>=4&&w[0]=="rem"&&w[2]=="="){
                if(w[1]=="folder"){
                    auto [it,add]=index.try_emplace(w[3],units.size());
                    if(add)units.emplace_back();
                    id=it->second;visual=block=false;
                }else if(w[1]=="sauce")visual=w[3]=="objects.con"||w[3]=="geometries.con";
            }
            if(!visual||id>=units.size())continue;
            // Preserve the object and bone of deliberately meshless children.
            if(w.size()==2&&w[0]=="objecttemplate.geometry"&&missing.count(w[1]))continue;
            if(w.size()==2&&w[0]=="objecttemplate.geometry"&&w[1]=="shad_lantern"&&
               read("standardmesh/shade_lantern_m1.sm").empty()&&!read("standardmesh/lantern_m1.sm").empty())
                line="ObjectTemplate.geometry lantern";
            if(w[0]=="beginrem"){block=true;continue;}
            if(w[0]=="endrem"){block=false;continue;}
            if(block||w[0]=="rem")continue;
            if(w[0]=="/type99magneticgrenade/sounds/type99atgrenadeyell.ssc")continue;
            auto& unit=units[id];
            if(w.size()==3&&w[0]=="objecttemplate.create"){
                objects[w[2]]=id;
                if(w[1]=="handfirearms")unit.roots.push_back(w[2]);
            }
            if(w.size()==2&&w[0]=="objecttemplate.addtemplate")unit.links.push_back(w[1]);
            if(w.size()==2&&w[0]=="include"&&w[1].rfind("../",0)==0&&w[1].find("..",3)==std::string::npos){
                auto inc=read("objects/handweapons/"+w[1].substr(3));
                if(!inc.empty()){
                    std::istringstream content(inc);
                    for(std::string row;std::getline(content,row);){
                        auto t=tokens(row);
                        if(t.size()==2&&t[0]=="objecttemplate.addtemplate")unit.links.push_back(t[1]);
                    }
                    unit.text+=inc+'\n';continue;
                }
            }
            unit.text+=line+'\n';
        }
        auto itemObjects=presentation::units(data,{"to-go","50lbsexplosive"});
        if(!itemObjects.empty()){
            spawners+="\n"+itemObjects;
            set("@preload/railgun_projectileobjspawner","1");
            set("@preload/50lbsexplosivepenetrateexplosionspawner","1");
        }
        if(!spawners.empty()){
            set("@vehicles/"+folder+"weapons.con",spawners);
            set("@source/"+folder+"weapons.con",packed);
        }
        // Resolve shared LOD subtrees independently of which player kits
        // happen to be active. The actual objects and inventories are unchanged.
        for(std::string group:{"randomjaparisakatype100","randomjaptrenchcarbinewinchester",
                              "randomjaptankcommander","timedlandmine","ammopack"}){
            const auto path=hand+group+"/objects.con",alias=hand+group+"/items.visual";
            const auto original=read(path);if(original.empty())continue;
            std::string combined=original+"\n";
            std::istringstream rows(original);
            std::set<size_t> added;
            for(std::string row;std::getline(rows,row);){
                auto w=tokens(row);
                if(w.size()==3&&w[0]=="objecttemplate.create"&&w[1]=="handfirearms")
                    set("@visual/"+path+"/"+w[2],alias);
                if(w.size()!=2||w[0]!="objecttemplate.addtemplate")continue;
                if(auto it=objects.find(w[1]);it!=objects.end()&&added.insert(it->second).second)
                    combined+=units[it->second].text+"\n";
            }
            if(group=="randomjaptrenchcarbinewinchester")combined+=read(hand+"arisakatrenchcarbine/objects.con");
            if(group=="ammopack")
                presentation::replace(combined,"ObjectTemplate.addTemplate OfficerSupplyDepot","rem gameplay child only");
            set(alias,combined);
        }
        unsigned count=0;
        for(size_t i=0;i<units.size();++i){
            const auto& unit=units[i];
            if(auto found=objects.find("deploy_aapod_dshk38lod");found!=objects.end()&&found->second==i){
                const auto file=hand+"dshk38deploy/objects.con";
                auto standalone=read(file);
                if(!standalone.empty()){
                    set(hand+"dshk38deploy/full.visual",standalone+"\n"+unit.text);
                    set("@visual/"+file+"/dshk38deploy",hand+"dshk38deploy/full.visual");
                }
            }
            if(unit.roots.empty())continue;
            std::set<size_t> visited;
            std::string body;
            std::function<void(size_t)> append=[&](size_t which){
                if(!visited.insert(which).second)return;
                if(visited.size()>128)throw std::runtime_error("oversized model dependency set");
                for(auto& key:units[which].links)if(auto it=objects.find(key);it!=objects.end())append(it->second);
                body+=units[which].text;
            };
            append(i);
            if(std::find(unit.links.begin(),unit.links.end(),"dp1928deploylod")!=unit.links.end())
                body+="\n"+read(hand+"dp1928deploy/objects.con");
            const auto file=folder+"model-"+std::to_string(i)+".visual";
            set(file,body);
            for(auto& item:unit.roots){set("@visual/"+packed+"/"+item,file);++count;}
        }
        log("indexed visual roots="+std::to_string(count));
    }
    // Mounted weapon states are a separate family. Use a shared posture
    // only if the mod explicitly aliases both weapon perspectives and
    // supplies the complete mounted idle/fire pair for the source.
    std::map<std::string,std::string> mountedStates;
    void mountedAnimations(const std::map<std::string,bool>& switches){
        std::map<std::string,std::string> names;
        std::istringstream states(read("animations/animationstatesvehicle.con"));
        std::string line,op,state;
        while(std::getline(states,line)){
            std::istringstream row(line);
            if(row>>op>>state&&lower(op)=="animationstatemachine.createstate")
                names.emplace(lower(state),state);
        }
        for(const auto& [key,enabled]:switches){
            std::istringstream aliases(read("animations/module_multishot_"+key.substr(16)+".inc"));
            while(std::getline(aliases,line)){
                auto w=tokens(line);
                if(w.size()!=7||w[0]!="animationstatemachine.copystate"||w[2]!="v_arg1"||
                   w[3]!=w[5]||w[1]==w[3])continue;
                const auto target="ub_cavalry"+w[1],source="ub_cavalry"+w[3];
                if(names.count(target)||names.count("ub_firecavalry"+w[1])||
                   !names.count(source)||!names.count("ub_firecavalry"+w[3]))continue;
                auto [it,added]=mountedStates.emplace(target,names.at(source));
                if(!added&&it->second!=names.at(source))it->second.clear();
            }
        }
    }
    void animations(){
        const std::string path="animations/animationstates.con";
        auto root=read(path);
        if(root.find("v_UseHandWeapon_")==std::string::npos)return;
        std::map<std::string,bool> switches;
        auto assign=[&](const Words& w){
            if(w.size()!=4||w[0]!="echo"||w[2]!="->"||!switches.count(w[3])||(w[1]!="1"&&w[1]!="0"))return false;
            switches[w[3]]=w[1]=="1";return true;
        };
        std::istringstream source(root);std::string line,output;bool inBlock=false,enabled=true;
        while(std::getline(source,line)){
            auto w=tokens(line);
            if(w.size()==2&&w[0]=="var"&&w[1].rfind("v_usehandweapon_",0)==0){
                switches.emplace(w[1],false);line.clear();
            }else if(assign(w))line.clear();
            else if(w.size()==2&&w[0]=="run"&&w[1]=="animationstatessetusehandweapon"){
                std::istringstream flags(read(std::string(api.level)+"/animations/animationstatessetusehandweapon.con"));
                for(std::string flag;std::getline(flags,flag);){
                    auto entry=tokens(flag);
                    if(!entry.empty()&&entry[0]!="rem"&&!assign(entry))
                        throw std::runtime_error("unrecognized level animation switch: "+flag);
                }
                line.clear();
            }else if(w.size()==4&&w[0]=="if"&&switches.count(w[1])&&w[2]=="=="&&w[3]=="1"&&!inBlock){
                enabled=switches.at(w[1]);inBlock=true;line.clear();
            }else if(w.size()==1&&w[0]=="endif"&&inBlock){
                inBlock=false;enabled=true;line.clear();
            }
            if(enabled)output+=line;
            output+='\n';
        }
        if(inBlock)throw std::runtime_error("unterminated animation module");
        mountedAnimations(switches);
        std::string used;
        for(const auto& [key,value]:switches)if(value)used+=" "+key.substr(16);
        log(std::string(api.level)+" "+api.mode+" modules"+used);
        set(path,output);
        Words scripts={"animations/3panimationstweaking.con","animations/animationstweaking/type99/type96s.con",
            "animations/animationstateslower.con","animations/animationstateslieactionweapons.con",
            "animations/animationstatesshoot.con","animations/singleshotweapons.inc",
            "animations/animationstatesjump.con","animations/animationstatescrouching.con"};
        for(const auto& [key,value]:switches)if(value){
            scripts.push_back("animations/animationstates_module_"+key.substr(16)+".con");
            scripts.push_back("animations/animationstates_modulelie_"+key.substr(16)+".con");
        }
        for(auto& file:scripts){
            auto bytes=read(file);std::string adjusted;
            std::istringstream lines(bytes);bool changed=false;
            while(std::getline(lines,line)){
                if(line.rfind("AAnimationStateMachine.set3pAnimationSpeed ",0)==0){line.erase(0,1);changed=true;}
                else if(line=="."||line==".\r"){line.clear();changed=true;}
                else if(line.rfind("AnimationStateMachine.addAnimation ",0)==0){
                    if(line.find("StandWalkRun/3P/LowerNormal")!=std::string::npos&&
                       line.find(".baf")!=std::string::npos&&line.find("1.6 1.6")!=std::string::npos){
                        line.replace(line.rfind("1.6"),3,"1");changed=true;
                    }
                    if(auto p=line.find(".baf1.0 ");p!=std::string::npos){line.insert(p+4," ");changed=true;}
                }else if(auto p=line.find("KnifeAxis_ID2v_arg1");p!=std::string::npos){
                    line.insert(p+13," ");changed=true;
                }else if(line=="AnimationStateMachine.copyState2 katana"||line=="AnimationStateMachine.copyState2 katana\r"){
                    // No replacement argument. This malformed no-op cannot create a state.
                    line.clear();changed=true;
                }
                adjusted+=line+'\n';
            }
            // These empty routers only dispatch to <state><equipped item>.
            // Give them the case-insensitive lookup spelling instead of the
            // "Lb_" prefix reserved for concrete lower-body pose declarations.
            // Their input name, selectors and transition targets still resolve
            // to the same IDs. Do not rewrite actual poses or their flags.
            if(file=="animations/animationstateslower.con"||file=="animations/animationstatesjump.con"||
               file=="animations/animationstatescrouching.con"){
                for(auto name:{"WalkForward","WalkBackward","StrafeLeft","StrafeRight","RunForward","RunBackward",
                    "RunJump","RunJumpBackward","Crouch","CrouchForward","CrouchBackward","CrouchStrafeRight",
                    "CrouchStrafeLeft","CrouchTurnLeft","CrouchTurnRight"}){
                    const std::string prefix="AnimationStateMachine.createState ";
                    for(auto eol:{"\r\n","\n"}){
                        auto declaration=prefix+"Lb_"+name+eol+"AnimationStateMachine.addTransitionItem"+eol;
                        auto off=adjusted.find(declaration);
                        if(off!=std::string::npos){adjusted[off+prefix.size()]='l';changed=true;}
                    }
                }
            }
            if(changed)set(file,adjusted);
        }
    }
};
}
#include "fhsw_adak.hpp"
extern "C" __attribute__((visibility("default"))) bool openbf42_supply_adjustment(
        const char* level,float amount,float* damage){
    // FHSW counter spawns use negative SupplyDepot grants to signal removal.
    if(!level||!damage||!std::isfinite(amount)||amount>=0)return false;
    *damage=-amount;
    return true;
}
extern "C" __attribute__((visibility("default"))) bool openbf42_bind_component(
        const char* root,const char* child,const char* kind){
    if(!std::strcmp(kind,"catalogfile")){
        // FHSW mounts original packed units and separate sibling variants.
        // Keep the declaring path so relative effects and sounds still work.
        auto leaf=std::strrchr(child,'/');
        if(!leaf)return false;
        if(!std::strcmp(leaf,"/compressed.con"))return true;
        if(!std::strncmp(leaf,"/objects_",9)){
            const auto* ext=std::strrchr(leaf,'.');
            return ext&&!std::strcmp(ext,".con");
        }
        return false;
    }
    if(!std::strcmp(kind,"previewcontrol"))return std::strstr(child,"tracgunbarrel")!=nullptr;
    if(!std::strcmp(kind,"kitpeer")){
        // The older "_HP" suffix denotes the Browning Hi-Power kit.
        // The role, weapon and ammunition prefix must remain identical.
        const auto n=std::strlen(root);
        return n>6&&!std::strcmp(root+n-3,"_hp")&&std::strlen(child)==n&&
               !std::strncmp(root,child,n-3)&&!std::strcmp(child+n-3,"bhp");
    }
    if(!std::strcmp(kind,"kitpeeritem"))return !std::strcmp(child,"browninghi-power");
    if(!std::strcmp(kind,"tracklayout"))return true;
    if(!std::strcmp(kind,"trackrest"))return fhsw_tracks::restPose(child);
    if(!std::strcmp(kind,"eyepiece"))return true;
    // The catapult symbol occupies the same weapon slot as the engine's
    // trigger. The other seat's automatic repair drive cannot unlock it.
    if(!std::strcmp(kind,"holdchannel"))return std::strstr(child,"catapult")!=nullptr;
    if(!std::strcmp(kind,"viewinstrument")){
        auto leaf=std::strrchr(child,'/');
        return !std::strncmp(leaf?leaf+1:child,"1p_",3);
    }
    if(!std::strcmp(kind,"viewhelper")){
        // Invisible projectile interceptors use actual collision meshes.
        // They can sit tens of metres away from the physical gun.
        const auto* leaf=std::strrchr(child,'/');
        leaf=leaf?leaf+1:child;
        // First-person sight meshes can be attached to a raised or remote
        // camera above the hull. Do not use them for exterior framing.
        return !std::strncmp(leaf,"bulletcatcher",13)||!std::strncmp(leaf,"1p_",3)||
               std::strstr(leaf,"_1p_")||std::strstr(leaf,"_1p.sm");
    }
    if(!std::strcmp(kind,"collisiongroup"))return !std::strcmp(child,"2")||!std::strcmp(child,"c_cgstaticobjects");
    if(!std::strcmp(kind,"itemrepair"))return !std::strcmp(root,"turbowrench");
    if(!std::strcmp(kind,"emptyitem"))return !std::strcmp(root,"ammopack")||!std::strcmp(root,"bombsightdummyfirearm")||!std::strcmp(root,"kv11gunbarrel");
    if(!std::strcmp(kind,"attachedvisual"))
        return !std::strcmp(root,"fritzx_sc1400")||!std::strcmp(root,"hs293_sc500")||
               !std::strcmp(root,"i-gomod1ko_sc500")||!std::strcmp(root,"430kghighballwaterskipbomb");
    if(!std::strcmp(kind,"persistentbody"))
        return !std::strcmp(root,"lanternprojectile")||!std::strcmp(root,"borgwardivprojectile")||
               !std::strcmp(root,"borgwardivprojectile2");
    if(!std::strcmp(kind,"contactattachment"))
        return !std::strcmp(root,"haft-hohlladungprojectile")||!std::strcmp(root,"stickyprojectile_stick")||
               !std::strcmp(root,"stickysocksprojectile")||!std::strcmp(root,"type99magneticquadprojectile")||
               !std::strcmp(root,"type99magneticstackprojectile")||!std::strcmp(root,"type99turtleprojectile");
    if(!std::strcmp(kind,"destroyedvariants")||!std::strcmp(kind,"itemlink"))return true;
    if(!std::strcmp(kind,"itemmetadata"))
        return !std::strncmp(root,"bayonet",7)||!std::strcmp(root,"flettner_mg42_gunbarrel");
    if(!std::strcmp(kind,"landinggear"))
        return !std::strcmp(root,"harley")&&!std::strcmp(child,"harleyidlesupport");
    if(!std::strcmp(kind,"spring"))
        return (!std::strcmp(child,"torpedohulldamagestabilizer")&&std::strstr(root,"torpedohulldamage"))||
               (!std::strcmp(child,"skipbomb_wheel")&&std::strstr(root,"skipbomb"));
    if(!std::strcmp(root,"7cmaaminedischargerprojectile"))
        return !std::strcmp(child,"rocket_86mmrsprgr_parachute")||
               !std::strncmp(child,"7cmaaminedischarger_wing",24);
    return false;
}
extern "C" __attribute__((visibility("default"))) int openbf42_apply_patch(const ModPatchHost* host){
    if(!host||host->abi!=1||!host->id||!host->version)return 0;
    try{
        if(lower(host->id)!="fhsw")return 0;
        Patch patch{*host};
        if(host->level){fhsw_kits::load(patch);adak::setup(patch);patch.animations();patch.materials();patch.visuals();patch.vehicles();patch.levelResources();fhsw_catalog::mount(patch);}
        else{patch.language();adak::menu(patch);}
        return 1;
    }catch(const std::exception& e){
        host->message(e.what());
        host->replace(host->context,"@error",reinterpret_cast<const uint8_t*>(e.what()),std::strlen(e.what()));
        return 0;
    }
}
