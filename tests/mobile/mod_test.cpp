// SPDX-License-Identifier: GPL-3.0-or-later
#include "front.hpp"
#include "game_ui.hpp"
#include "camera.hpp"
#include "soldier_kit_world.hpp"
#include "vehicle_projectile_world.hpp"
#include "emitted_object_world.hpp"
#define OPENBF42_AV_TEST
#include "audio.hpp"
#include "seat_entry.hpp"
#include "ai_bot_runtime.hpp"
#include "ai_bot_construction.hpp"
#include "ai/tactics/ai_team_tactics.hpp"
#include "ai_server_bot_movement.hpp"
#include "ai_waypoints.hpp"
#include "ai_bot_firing_state.hpp"
#include "ai/perception/ai_bot_sensing.hpp"
#include "ai_virtual_fire.hpp"
#include "ai_weapon_template.hpp"
#include "sound_script_path.hpp"
#include "vehicle_weapon_audio.hpp"
#include "passive_vehicle_forces.hpp"
#include "console_reused_float.hpp"
#include "object_rotational149.hpp"
#include "object_engine149.hpp"
#include "object_template_registry.hpp"
#include <dlfcn.h>
#include <cstdio>
#include <unwind.h>
#include <iostream>
#include <fstream>

#ifdef OPENBF42_NAVIGATION_LAB
namespace bf::navtest {
int runNavigationLab(const Terrain&,const Scene&,const ConquestCatalog&,Vfs&,int,char**);
}
#endif
using namespace mobile;
#include "ai_behavior_test.inc"
extern "C" void __real___cxa_throw(void*,std::type_info*,void(*)(void*));
extern "C" void __wrap___cxa_throw(void* value,std::type_info* type,void(*drop)(void*)){
    const auto* filter=std::getenv("OB42_TRACE_ERROR");
    const bool tracing=filter&&type&&(
        (*type==typeid(std::runtime_error)&&std::strstr(static_cast<std::runtime_error*>(value)->what(),filter))||
        (*type==typeid(std::invalid_argument)&&std::strstr(static_cast<std::invalid_argument*>(value)->what(),filter)));
    if(tracing||(type&&*type==typeid(std::out_of_range))){
        std::cerr<<(tracing?"TRACE_ERROR":"OUT_OF_RANGE");
        _Unwind_Backtrace([](_Unwind_Context* c,void*){
            auto pc=_Unwind_GetIP(c);Dl_info info{};
            if(dladdr(reinterpret_cast<void*>(pc),&info))std::cerr<<" 0x"<<std::hex<<(pc-uintptr_t(info.dli_fbase)-4)<<std::dec;
            return _URC_NO_REASON;
        },nullptr);
        std::cerr<<std::endl;
    }
    __real___cxa_throw(value,type,drop);
}
// Test-only checks of the production spatializer and callback. No
// sound asset, timing or input override is installed in the APK.
#include "sound_test.inc"
#include "feedback_test.inc"
#include "media_test.inc"
static void checkOutput16(){
    auto identity=matrix_identity_float4x4;
    auto pan=[&](V3 p){return listenerSoundSpatial(p,p,identity,1);};
    float maxChange=0;
    auto last=pan(V3{0,0,4});
    for(int i=1;i<=7200;++i){
        float angle=i*.000872664626f;
        auto next=pan(V3{4*std::sin(angle),0,4*std::cos(angle)});
        for(int c:{0,1})maxChange=std::max(maxChange,std::abs(next[c]-last[c]));
        demand(std::abs(next[2]-.25f)<.0001f,"Spatial rolloff changed");
        last=next;
    }
    demand(maxChange<.002f,"Discontinuous azimuth");
    auto left=pan(V3{-1,0,0}),right=pan(V3{1,0,0});
    demand(left[0]>left[1]&&right[1]>right[0],"Channels reversed");
    for(float x:{-.00012207f,0.f,.00012207f}){
        auto front=pan(V3{x,0,4}),rear=pan(V3{x,0,-4});
        demand(std::abs(front[0]-front[1])<.0001f&&std::abs(rear[0]-rear[1])<.0001f,"Centre line jump");
    }
    std::cout<<"PAN steps=7200 max="<<maxChange<<std::endl;
    for(unsigned rate:{32000u,44100u,48000u,96000u}){
        int n=int(rate/500);
        StereoPeakControl peak;
        float loudest=0;
        for(int pass=0;pass<2;++pass){
            peak.reset();
            int current=0;
            for(int count:{23,64,109,237,192,256,384,512,960,1024}){
                float block[2048]{};
                for(int k=0;k<count;++k){
                    auto level=pass==0?.3f:((current+k)%511==0?5.f:.47f);
                    block[2*k]=level;block[2*k+1]=-.5f*level;
                }
                peak.process(block,count,rate);
                for(int k=0;k<count;++k){
                    float x=block[2*k];
                    demand(std::isfinite(x)&&std::abs(x)<=.99501f,"Audio peak exceeded ceiling");
                    demand(block[2*k+1]==-.5f*x,"Stereo peak ratio changed");
                    if(current+k<2*n)demand(x==0,"Old PCM leaked on restart");
                    else if(!pass)demand(x==.3f,"Unnecessary attenuation");
                    loudest=std::max(loudest,x);
                }
                current+=count;
            }
        }
        demand(loudest>.99f,"Missing signal under load");
        AudioOutput output;std::mutex guard;
        output.live=true;output.rate=rate;
        int produced=0,consumed=0;
        auto fill=[&](int count){
            float buf[2048]{};
            output.fill(buf,count,guard,[&](float* out,int frames){
                for(int n=0;n<frames;++n){out[2*n]=float(++produced);out[2*n+1]=-float(produced);}
            });
            for(int n=0;n<count;++n){
                ++consumed;demand(buf[2*n]==float(consumed)&&buf[2*n+1]==-float(consumed),"PCM lost or duplicated");
            }
        };
        for(int n:{64,192,240,256,480}){
            fill(n);
            std::lock_guard<std::mutex> hold(guard);
            std::thread blocked([&]{fill(n);fill(n);});blocked.join();
        }
        output.close();output.live=true;produced=consumed=0;fill(256);
        std::cout<<"STREAM rate="<<rate<<" peak="<<loudest<<" ordered=1 reset=1"<<std::endl;
    }
}
static void checkAirSounds(const char* root,const std::string& mod){
    auto game=GameModCatalog::discover(root).activate(mod);
    Vfs assets;game.mountShared(assets);
    std::map<std::string,std::string> list,registered;
    for(const auto& name:assets.names()){
        if(name.rfind("objects/vehicles/air/",0)!=0||std::filesystem::path(name).extension()!=".con")continue;
        std::istringstream data(assets.text(name));
        std::string line,kind,node;bool skip=false;
        while(std::getline(data,line)){
            std::istringstream args(line);std::string key,token;args>>key>>token;key=canonical(key);
            if(key=="beginrem")skip=true;
            if(key=="endrem")skip=false;
            if(skip)continue;
            if(key=="objecttemplate.create"){
                kind=canonical(token);node.clear();args>>node;node=canonical(node);
                if(kind=="engine"&&!registered.emplace(node,name).second)kind="duplicate";
            }
            if(key=="objecttemplate.active"){
                node=canonical(token);kind=registered.count(node)?"engine":"";
            }
            if(key=="objecttemplate.loadsoundscript"&&!token.empty()){
                const auto script=originalSoundScriptPath(name,token);
                if(kind=="engine")list.emplace(script,node);
                if(kind=="duplicate")std::cout<<"SHADOW "<<node<<" source="<<registered.at(node)<<" ignored="<<script<<"\n";
            }
        }
    }
    unsigned heard=0,skipped=0,quiet=0;
    for(auto& [file,node]:list){
        GameplaySoundBank bank;
        const auto resolved=VehicleEngineSounds::resolveScript(assets,bank,file,node);
        if(file!=resolved)std::cout<<"LOCAL_SCRIPT "<<file<<" -> "<<resolved<<std::endl;
        VehicleSoundScript script;
        try{script=VehicleSoundScript::fromPerformance(bank.performances.at(resolved));}
        catch(const std::exception& e){++skipped;std::cout<<"UNAVAILABLE "<<file<<" "<<e.what()<<std::endl;continue;}
        VehicleSoundScene audio(std::move(script),1);
        EngineSoundInput input;input.running=true;input.pose=matrix_identity_float4x4;
        float peak=0,worst=0;
        for(int t=0;t<72;++t){
            input.rpm=t<24?float(t)/24:1;
            input.position=V3{(t%3-1)*.0001220703125f,0,4};
            if(t==55)input.pose=transform(input.position,V3{0,55,0});
            input.pose->columns[3].xyz=input.position;input.velocity=V3{0,0,48.f*input.rpm};
            audio.update(1.f/15,{input},matrix_identity_float4x4);
            for(const auto& v:audio.audibleSources())if(t>24){
                const auto& layer=audio.definition().layers[v.layer];
                if(layer.relativePosition.x==0)worst=std::max(worst,std::abs(v.left-v.right));
            }
            float block[6400];audio.render(block,3200,48000);
            for(float s:block){demand(std::isfinite(s),"Invalid PCM");peak=std::max(peak,std::abs(s));}
        }
        if(peak>0)++heard;else ++quiet;
        std::cout<<"ENGINE "<<file<<" peak="<<peak<<" centre="<<worst<<std::endl;
        demand(worst<=.0041f,"Unstable centred engine layer");
    }
    std::cout<<"BANK "<<mod<<" total="<<list.size()<<" audible="<<heard<<" unavailable="<<skipped<<" quiet="<<quiet<<std::endl;
    demand(heard>0,"No audible aircraft sources");
}
static void checkObservationLifetimes(){
    AiBotRuntime manager;
    AiBotRuntimeEntry victim;victim.isDead=[]{return false;};
    manager.addUnspawned(victim);
    AiWeaponTemplate definition;
    AiVirtualShotTarget target{nullptr,0,0,0,[]{return 100.f;}};
    auto skill=[]{return .5f;};
    // A distant simulation update before the first detailed plan used to
    // leave an active record without either counter, for hits and misses.
    for(bool detailedFirst:{false,true})for(bool hit:{false,true}){
        AiSpottedObject seen;
        seen.notify(1);seen.contact();
        demand(!seen.counters&&!seen.predictionBlocked(),"Sighting alone started an observation");
        if(detailedFirst)originalAiInitializeFireObservation(seen);
        definition.battleStrength[0]=hit?10:0;
        bool accepted=originalAiRegisterVirtualShot(manager,0,0,definition,0,target,&seen,[]{return .5f;},skill);
        demand(accepted==hit&&seen.counters&&seen.counters->contacts==int(hit)&&
            seen.counters->notifications==1&&!seen.predictionBlocked(),"Incomplete virtual observation");
        originalAiInitializeFireObservation(seen);
        demand(seen.counters->notifications==1&&seen.counters->contacts==int(hit),"Counters were reinitialized");
        seen.beginObservation().contacts=-100;
        originalAiInitializeFireObservation(seen);
        seen.contact();
        demand(seen.predictionBlocked()&&seen.counters->contacts==-99,"Lost negative observation state");
        seen.beginObservation().contacts=INT32_MAX;seen.contact();
        demand(seen.counters->contacts==INT32_MIN,"Incorrect signed counter wrap");
    }
    std::cout<<"OBSERVATION_OK paths=4"<<std::endl;
}
int main(int argc,char** argv){
    if(argc<5)return 2;
    std::string phase="mount";int frameIndex=-1;
    const auto started=std::chrono::steady_clock::now();
    auto stamp=[&](const std::string& stage){
        auto now=std::chrono::steady_clock::now();
        std::cout<<"STAGE "<<stage<<" ms="<<std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count()<<std::endl;
    };
    try{
        std::string game=argv[2],map=canonical(argv[3]),mode=argv[4];
        if(map=="feedbackdistance"){checkFeedbackDistance();return 0;}
        if(map=="skycheck"){checkLevelSkies(argv[1],game);return 0;}
        if(map=="controlvalues"){
            VehicleNode n;n.type="engine";n.name="test";
            const std::pair<const char*,float> samples[]={
                {"2,0",2},{"2,8",2},{"0.5.0",.5f},{"-.5",-.5f},{"-3.125e+2",-312.5f},{"+6/4",6},{"  7.25",7.25f}
            };
            for(auto [token,value]:samples){
                n.properties["settorque"]=token;
                demand(n.scalar("settorque")==value&&originalConsoleScalar(token,"input")==value,"Console scalar mismatch");
            }
            for(auto token:{"","?","--3","1e-","1e499","NaN","inf"}){
                bool bad=false;
                try{(void)originalConsoleScalar(token,"input");}catch(const std::exception&){bad=true;}
                demand(bad,"Malformed scalar accepted");
            }
            n.properties["settorque"]="2,0";
            n.properties["setmaxrotation"]="0/0/4500";
            n.properties["setmaxspeed"]="0/0/30000";
            n.properties["setacceleration"]="0/0/30000";
            demand(CarEngineSettings::fromTemplate(n).torque==2,"Lost parsed torque");
            std::map<std::string,float> slots;
            std::vector<std::string> warnings;
            auto project=[&](std::string field,std::string arg){
                return projectOriginalEngineScalar149(field,{{"engine.con",4},"ObjectTemplate."+field,{arg}},
                                                        slots,n.properties,warnings);
            };
            int fieldIndex=0;
            for(const auto* name:{"torque","differential","nopropellereffectatspeed","gearup","geardown",
                                  "gearchangetime","heatincrement","coolingfactor"}){
                const auto field=std::string("set")+name;
                const float expected=float(++fieldIndex);
                demand(project(field,".")&&n.scalar(field)==0,"Initial engine argument leaked across fields");
                demand(project(name,std::to_string(fieldIndex))&&project(field,".")&&n.scalar(field)==expected,
                       "Engine argument failed to retain its own alias value");
            }
            demand(warnings.size()==16&&!project("setwinglift","."),"Unexpected engine argument coverage");
            ObjectTemplateRegistry registry;
            auto first=registry.createTemplate("Engine","first",{"test",1});
            auto set=[&](const char* name,const char* text){
                demand(registry.dispatch({{"test",2},name,{text}}).status==AiStartupCommandStatus::Applied,
                       "Engine registry rejected retained scalar");
            };
            set("ObjectTemplate.setTorque",".");
            demand(first->engine->torque==0,"Engine argument leaked between loads");
            set("ObjectTemplate.torque",".01");
            set("ObjectTemplate.setDifferential","8.4");
            auto next=registry.createTemplate("Engine","next",{"test",3});
            set("ObjectTemplate.setTorque",".");
            set("ObjectTemplate.setDifferential","01");
            demand(next->engine->torque==.01f&&next->engine->differential==1&&first->engine->differential==8.4f,
                   "Engine setters overwrote neighboring arguments or an earlier engine");
            std::cout<<"CONTROL_VALUES_OK accepted=7 rejected=7 torque=2 retained_fields="<<fieldIndex<<std::endl;
            return 0;
        }
        if(map=="soundstate"){checkSoundState();return 0;}
        if(map=="soundrelease"){checkReleaseRecording(argv[1],game,canonical(mode));return 0;}
        if(map=="soundpaths"){checkSoundPaths(argv[1]);return 0;}
        if(map=="audioall"){checkObjectSounds(argv[1],game);return 0;}
        if(map=="recordings"){checkMountedRecordings(argv[1],game);return 0;}
        if(map=="weaponlayouts"){checkWeaponLayouts(argv[1],game);return 0;}
        if(map=="observation"){checkObservationLifetimes();return 0;}
        if(map=="audiocheck"){checkOutput16();checkAirSounds(argv[1],game);return 0;}
        Front f(argv[1],game);f.go(Page::CustomGame);f.refresh();
        stamp("menu");
        std::cout<<"Active "<<f.mod.mod().id<<" games="<<f.games.size()<<std::endl;
        if(map=="media"){
            const auto video=modMedia(f.mod,"Movies/Background.bik",MediaUse::MenuMovie);
            for(const char* ref:{"Movies/Background","movies/background.BIK","Background.bik","background"})
                demand(video==modMedia(f.mod,ref,MediaUse::MenuMovie),"Menu movie extension changed mod precedence");
            auto intro=modIntro(f.mod);
            demand(intro.empty()||canonical(intro.extension().string())==".bik","Still selected for a full-screen intro");
            std::cout<<"INTRO "<<intro<<"\n";
            for(const auto& root:f.mod.searchRoots())std::cout<<"ROOT "<<root<<std::endl;
            for(const auto& path:{f.mod.mod().music[0],f.mod.mod().music[1],std::string("Movies/Background.bik")}){
                auto resolved=f.mod.resolveFile(path);
                std::cout<<"MEDIA "<<path<<" lookup="<<resolved<<" active="<<modMedia(f.mod,path,path=="Movies/Background.bik"?MediaUse::MenuMovie:MediaUse::Music)<<std::endl;
            }
            return 0;
        }
        Display display;display.open(nullptr);Painter paint(display,f.files,f.lex,"");
        paint.begin(f.files);paint.paint(f.layout,&f.layout);paint.end();
        if(map=="modpictures"){
            size_t seen=0;
            for(size_t n=0;n<f.games.size();++n){
                const auto& d=f.games[n];if(d.icon.empty())continue;
                f.modTop=n;f.selectedMod=n;f.refresh();
                const auto path=SpawnMenuProfile::textureAsset(f.files,d.icon);
                demand(canonical(path)=="mods/"+canonical(d.id)+"/"+canonical(std::filesystem::path(d.icon).filename().string()),
                       ("Wrong custom game picture: "+d.id+" "+path).c_str());
                auto raw=f.files.read(path);
                auto image=raw.size()>4&&raw[0]=='D'&&raw[1]=='D'?decodeDDS(raw):decodeMenuTGA(raw);
                demand(image.width>0&&image.height>0&&std::any_of(f.layout.draws.begin(),f.layout.draws.end(),
                       [&](const auto& draw){return draw.texture==d.icon;}),("Missing custom game row "+d.id).c_str());
                paint.begin(f.files);paint.paint(f.layout,&f.layout);paint.end();
                demand(glGetError()==GL_NO_ERROR,"Custom game GL error");
                std::cout<<"PICTURE "<<d.id<<" "<<image.width<<" "<<image.height<<" "<<path<<"\n";++seen;
            }
            demand(seen,"No installed mod artwork");
            std::cout<<"PICTURES_OK "<<seen<<std::endl;return 0;
        }
        phase="levels";
        bool single=mode=="axis"||mode=="allied";
        f.team=(mode=="axis"||(!single&&std::getenv("OB42_QA_AXIS")))?1:2;
        if(mode=="coop")f.host.numbers["Host/Create/GameType"]=4;
        if(mode=="ctf")f.host.numbers["Host/Create/GameType"]=1;
        f.go(single?Page::InstantBattle:Page::CreateGame);f.refresh();
        for(auto& l:f.levels)std::cout<<"AVAILABLE "<<l.archive.stem().string()<<" "<<l.available[1]<<"/"<<l.available[2]<<"\n";
        if(map=="list"){
            if(single){
                std::map<std::u32string,std::vector<std::string>> labels;
                for(const auto& level:f.catalog)labels[f.lex.at(level.directory)].push_back(level.directory);
                for(const auto& [label,dirs]:labels)if(dirs.size()>1){
                    std::cout<<"MENU_SAME_LABEL";
                    for(const auto& id:dirs)std::cout<<" "<<id;
                    std::cout<<std::endl;
                }
                for(const auto& level:f.catalog)if((level.available[1]||level.available[2])&&
                        std::none_of(f.levels.begin(),f.levels.end(),[&](auto& l){return f.lex.at(l.directory)==f.lex.at(level.directory);}))
                    std::cout<<"MENU_MISSING "<<level.directory<<std::endl;
            }
            return 0;
        }
        auto it=std::find_if(f.levels.begin(),f.levels.end(),[&](auto& l){return canonical(l.archive.stem().string())==map;});
        demand(it!=f.levels.end(),"Map unavailable");
        f.selected=f.focus=it-f.levels.begin();
        if(!single)f.rotation.push_back(f.selected);
        f.action(single?"Skirmish/StartSkirmish":"Host/Lan/HostLanGame");
        f.refresh();
        auto match=*f.settings;
        const bool flagAudit=std::getenv("OB42_FLAG_AUDIT")&&match.captureTheFlag;
        if(flagAudit)match.startDelay=0;
        if(auto value=std::getenv("OB42_BOTS");value&&match.versusAI){
            const auto n=std::stoul(value);
            demand(n>=1&&n<=256,"Invalid test bot count");
            match.players=unsigned(n)+1;
        }
#ifdef OPENBF42_NAVIGATION_LAB
        if(argc>5&&std::string(argv[5])=="navprobe"){
            phase="navigation survey";
            ModOverlay patch;Vfs files;f.mod.mountLevel(files,it->archive);
            patch.mount(f.mod,files,match.levelScript());
            auto t=Terrain::load(files,it->archive.stem().string());
            files.levelScriptMode={single?LevelScriptMode::Role::Single:LevelScriptMode::Role::ClientServer,
                match.cooperative?4u:2u};
            auto c=ConquestCatalog::loadScript(files,t.prefix,match.levelScript(),true);
            auto scene=Scene::load(files,t.prefix,&t);
            return bf::navtest::runNavigationLab(t,scene,c,files,argc,argv);
        }
#endif
        if(argc>5&&std::string(argv[5])=="inspect"){
            ModOverlay patch;Vfs files;f.mod.mountLevel(files,it->archive);
            patch.mount(f.mod,files,match.levelScript());
            auto t=Terrain::load(files,it->archive.stem().string());
            files.levelScriptMode={single?LevelScriptMode::Role::Single:LevelScriptMode::Role::ClientServer,
                match.cooperative?4u:2u};
            auto c=ConquestCatalog::loadScript(files,t.prefix,match.levelScript(),true);
            auto view=patch.vehicleView(f.mod,files,it->archive);
            auto models=VehicleModels::load(view?*view:files,t.prefix,match.versusAI?"SinglePlayer":"Conquest",c,true,patch.vehicleBindings());
            std::set<std::string> roots;
            for(const auto& model:models.vehicles)if(roots.insert(model.name).second){
                std::cout<<"PLACED "<<model.name<<" n="<<model.nodes.size()<<std::endl;
                for(const auto& n:model.nodes)if(n.type=="landinggear"||n.type=="entrypoint"||n.type=="engine"||n.type=="camera")
                    std::cout<<"NODE "<<model.name<<" "<<n.type<<" "<<n.name<<" "<<n.source<<std::endl;
            }
            if(std::getenv("OB42_COMPONENTS")){
                auto all=models;
                for(auto& [id,m]:models.spawnTemplates)all.vehicles.push_back(m);
                for(auto& [id,m]:models.weaponTargets)all.vehicles.push_back(m);
                auto shakes=CameraShakeDefinitions::forVehicles(files,all);
                auto catalog=VehicleWeaponCatalog::load(files,all,[&](const auto& id){return shakes.find(id)!=nullptr;});
                std::set<std::string> checked;
                for(const auto& m:all.vehicles)for(const auto& n:m.nodes)if(n.type=="firearms"&&n.properties.count("aitemplate")&&checked.insert(n.name).second){
                    auto w=catalog.weapons.find(n.name);
                    if(w==catalog.weapons.end()){
                        for(auto& issue:catalog.issues)if(issue.rfind(n.name+":",0)==0)
                            std::cout<<"UNRESOLVED "<<m.name<<" "<<issue<<std::endl;
                        continue;
                    }
                    auto found=catalog.projectiles.find(w->second.projectile);
                    if(found==catalog.projectiles.end())continue;
                    auto& data=found->second;
                    if(data.model.spawnChildren.empty()&&data.childEffects.empty()&&data.model.nodes.size()<2)continue;
                    std::cout<<"COMPOSITE "<<m.name<<" "<<n.name<<" "<<data.name;
                    for(const auto& ref:data.model.spawnChildren)for(const auto& [team,id]:ref->definition.templates)
                        if(!models.spawnTemplates.count(id))std::cout<<" require="<<ref->name<<"/"<<id;
                    for(const auto& child:data.childEffects)std::cout<<" fx="<<child.effect<<"/"<<int(bool(data.aiVisualChildRadius));
                    for(auto& part:data.model.nodes)if(part.parent>=0)std::cout<<" "<<part.type;
                    std::cout<<std::endl;
                }
            }
            for(const auto& model:models.vehicles)for(const auto& node:model.nodes)
                if(node.type=="engine"&&!node.properties.count("setenginetype")){
                    std::cout<<"UNTYPED "<<model.name<<" "<<node.name<<" "<<node.source<<std::endl;
                    for(auto& [prop,value]:node.properties)std::cout<<"PROP "<<prop<<" "<<value<<std::endl;
                }
            auto scene=Scene::load(files,t.prefix,&t);
            std::set<size_t> rendered;
            for(auto& mesh:scene.instances){
                int id=int(mesh.sceneObject);
                while(id>=0&&rendered.insert(size_t(id)).second)id=scene.objects.at(size_t(id)).parent;
            }
            std::set<std::string> seen;
            for(size_t i=0;i<scene.objects.size();++i){
                auto& item=scene.objects[i];
                if(!rendered.count(i)&&item.properties.count("aitemplate")&&seen.insert(item.name).second)
                    std::cout<<"EMPTY "<<item.name<<" "<<item.properties.at("aitemplate")<<" "<<item.source<<std::endl;
            }
            return 0;
        }
        if(argc>5&&std::string(argv[5])=="data"){
            Vfs files;f.mod.mountLevel(files,it->archive);
            auto t=Terrain::load(files,it->archive.stem().string());
            files.levelScriptMode={LevelScriptMode::Role::ClientServer,2};
            auto c=ConquestCatalog::loadScript(files,t.prefix,"Conquest.con",true);
            auto v=VehicleModels::load(files,t.prefix,"Conquest",c,true);
            std::set<std::string> seen;
            for(auto& model:v.vehicles)for(auto& n:model.nodes)if(seen.insert(n.name).second){
                if(n.type=="spring"&&!n.properties.count("grip"))std::cout<<"DEFAULT "<<model.name<<" "<<n.name<<"\n";
                if(!n.properties.count("setminrotation")&&!n.properties.count("setmaxrotation"))continue;
                auto a=n.properties.count("setminrotation")?n.vector("setminrotation"):V3{};
                auto b=n.properties.count("setmaxrotation")?n.vector("setmaxrotation"):V3{};
                if(simd_any(a>b))std::cout<<"LIMIT "<<model.name<<" "<<n.name<<" "<<n.type<<" "<<n.source
                    <<" min="<<a.x<<"/"<<a.y<<"/"<<a.z<<" max="<<b.x<<"/"<<b.y<<"/"<<b.z<<"\n";
            }
            return 0;
        }
        unsigned count=match.versusAI?match.players-1:0;
        if(auto page=std::getenv("OB42_PARK_PAGE"))f.mod.trainingPage=unsigned(std::stoul(page));
        const auto* selectedKit=std::getenv("OB42_KIT");
        auto g=std::make_unique<Match>(it->archive,f.team,selectedKit?std::stoi(selectedKit):1,count,[&](int i){phase=std::to_string(i);stamp(phase);},&match,&f.mod);
        stamp("world");
        demand(it->vehiclePark==!g->world->parkBays().empty(),"Vehicle picker leaked across level scope");
        std::cout<<"PARK_UI enabled="<<it->vehiclePark<<" bays="<<g->world->parkBays().size()<<std::endl;
        if(g->bots&&std::getenv("OB42_COVER_PROBE")){
            auto probe=g->bots->auditPlacedCover();
            std::cout<<"COVER samples="<<probe.sampled<<" no_portals="<<probe.withoutPortals
                <<" known="<<probe.known<<" mesh="<<probe.meshSamples<<" stale_rejected="<<probe.staleRejected<<std::endl;
            demand(probe.sampled==probe.staleRejected,"Stale cover accepted");
        }
        std::cout<<"PARTICLES active="<<bool(g->particles)<<" sprites="<<(g->particles?g->particleData.spriteDefinitions():0)<<std::endl;
        if(std::getenv("OB42_EXPECT_PARTICLES"))demand(bool(g->particles),"Presentation graph failed to load");
        if(g->bots&&std::getenv("OB42_BEHAVIOR_TRACE")){
            if(std::getenv("OB42_SERIAL_PLANS"))g->workers.stages&=~(1u<<unsigned(FrameWorkers::Stage::Plans));
            g->workers.measure=true;
            auto& runtime=g->bots->auditBotRuntime();
            runtime.measurePlans=true;
            runtime.inlinePlanWork=std::getenv("OB42_INLINE_PLANS")!=nullptr;
        }
        if(g->bots&&std::getenv("OB42_ROSTER_CHECK")){
            std::set<std::string> names;
            for(size_t i=0;i<g->bots->botCount();++i){
                const auto& name=g->bots->botName(i);
                demand(!name.empty()&&names.insert(name).second,"Empty or duplicate bot identity");
            }
            std::cout<<"ROSTER requested="<<count<<" registered="<<g->bots->botCount()<<" unique="<<names.size()<<std::endl;
            demand(names.size()==count,"Requested roster was not fully admitted");
        }
#ifdef OPENBF42_COMPONENT_TEST
        if(auto targets=std::getenv("OB42_VEHICLE_VIEWS")){
            std::istringstream list(targets);
            for(std::string id;list>>id;){
                size_t i=0;
                while(i<g->world->modelCount()&&g->world->modelDefinition(i).name!=id)++i;
                demand(i<g->world->modelCount(),("Requested object never reached the live world: "+id).c_str());
                const auto& model=g->world->modelDefinition(i);
                size_t assigned=0,mounted=0,meshes=0,collision=0,interiors=0;
                for(size_t n=0;n<model.nodes.size();++n){
                    const auto& part=model.nodes[n];
                    if(part.type=="playercontrolobject"&&part.properties.count("aitemplate"))++assigned;
                    if(g->bots&&part.type=="firearms"&&g->bots->auditMountedComponent(i,n))++mounted;
                    if(!part.mesh.empty()){
                        ++meshes;
                        if(!g->vehicles.meshes.at(part.mesh).collision.empty())++collision;
                    }
                    if(part.seatedAlternative&&!part.seatedMesh.empty())++interiors;
                }
                std::cout<<"LIVE_MODEL "<<id<<" ai_refs="<<assigned<<" weapons="<<mounted<<" meshes="<<meshes
                         <<" colliders="<<collision<<" interiors="<<interiors<<"\n";
            }
        }
#endif
        if(g->bots){
            std::set<std::pair<std::string,std::string>> seen;
            for(size_t i=0;i<g->world->modelCount();++i){
                auto& m=g->world->modelDefinition(i);
                for(size_t j=0;j<m.nodes.size();j++){
                    auto& node=m.nodes[j];
                    if(node.type!="firearms"||!seen.emplace(m.name,node.name).second)continue;
                    std::cout<<"BIND "<<m.name<<"/"<<node.name<<" declared="<<node.properties.count("aitemplate")
                        <<" definition="<<g->weapons.weapons.count(node.name)
                        <<" mounted="<<g->bots->auditMountedComponent(i,j)<<std::endl;
                }
            }
        }
        for(auto& warning:g->vehicles.consoleWarnings)if(warning.rfind("Resolved emitted mesh filename ",0)==0)
            std::cout<<"MESH "<<warning<<std::endl;
        size_t engineGroups=0,engineLevels=0;
        for(auto& vehicle:g->vehicles.vehicles)for(auto& group:vehicle.engineRender){
            ++engineGroups;
            demand(group.levels.size()==group.comparisons.size()+1,"Lost engine LOD slot");
            for(auto& level:group.levels){demand(!level.empty(),"Empty engine LOD slot");++engineLevels;}
        }
        for(auto& [message,n]:g->vehicles.omitted)
            if(message.find("engine visual ")!=std::string::npos||message.find("destroyed visual ")!=std::string::npos||
               message.find("distance visual ")!=std::string::npos||message.find("engine render: ")!=std::string::npos)
                std::cout<<"OPTIONAL_VISUAL "<<message<<" count="<<n<<"\n";
        std::cout<<"GROUPS engine="<<engineGroups<<" levels="<<engineLevels<<std::endl;
        std::cout<<"VISUALS "<<g->items.size()<<"/"<<g->inventory.items.size()<<std::endl;
        for(auto& [name,model]:g->weapons.weapons)if(!model.visibleDummy.empty()){
            unsigned meshes=0;
            for(auto& node:model.visibleDummyModel.nodes){
                const auto mesh=g->weapons.meshes.find(node.mesh);
                if(mesh!=g->weapons.meshes.end()&&!mesh->second.parts.empty())++meshes;
            }
            std::cout<<"ATTACHMENT "<<name<<" hand="<<model.handheld<<" meshes="<<meshes<<" visual="<<model.visibleDummy<<std::endl;
        }
        for(const auto& [name,item]:g->inventory.items)if(!g->items.count(name))std::cout<<"MISSING_VISUAL "<<name<<std::endl;
        if(argc>6&&std::string(argv[6])=="roster"){
            const auto& roster=g->vehicles.roster;
            const auto& spawns=g->world->spawnCatalog();
            demand(roster&&g->conquest.roster,"Missing level roster");
            for(const auto& [slot,name]:g->conquest.roster->kits){
                const auto found=roster->kits.find(slot);
                if(found==roster->kits.end()){
                    std::cout<<"UNRESOLVED_KIT "<<slot.first<<" "<<slot.second<<" "<<name<<std::endl;
                    demand(!g->inventory.kits.count(canonical(name)),"Existing kit was removed from spawn roster");
                }else demand(found->second==name,"Authored kit was rebound");
            }
            demand(spawns.kits==roster->kits&&spawns.soldierTemplates==roster->skins,"Spawn and game-mode rosters differ");
            for(const auto& [team,name]:roster->skins){
                demand(g->kits.soldiers.count(team),"Spawn team missing from kit HUD");
                std::cout<<"SKIN "<<team<<" "<<name<<std::endl;
            }
            unsigned count=0,bad=0;
            for(const auto& [team,slots]:g->kits.teams)for(const auto& [slot,k]:slots){
                ++count;const auto id=canonical(k.objectTemplate);auto pos=g->inventory.kits.find(id);
                demand(canonical(spawns.kits.at({team,slot}))==id,"Spawn kit and menu kit differ");
                if(pos==g->inventory.kits.end()){++bad;std::cout<<"NO_KIT "<<id<<std::endl;continue;}
                auto& kit=pos->second;
                std::cout<<"KIT "<<team<<" "<<slot<<" "<<id<<" "<<kit.type;
                unsigned hands=0;
                for(const auto& [index,name]:kit.items){std::cout<<" "<<index<<"="<<name;++hands;}
                std::cout<<std::endl;
                if(!hands){++bad;std::cout<<"EMPTY "<<id<<std::endl;}
                if(canonical(kit.type)=="scout"&&!kit.items.count(3)&&!kit.items.count(4))
                    std::cout<<"CHECK_SCOUT "<<id<<std::endl;
            }
            for(const auto& warning:g->inventory.issues)std::cout<<"INVENTORY "<<warning<<std::endl;
            demand(count==spawns.kits.size(),"Spawn kit missing from menu");
            demand(!bad,"Invalid roster entry");
            // Selecting a team with fewer kits must leave a valid original slot.
            for(const auto& [slot,name]:spawns.kits){
                const int other=3-slot.first;
                if(!g->kits.teams.count(other)||g->kits.hasKit(other,slot.second))continue;
                GameUI ui(*g,f.lex,f.nickname);
                ui.spawn.visible=true;
                auto press=[&](int team,int kit){
                    SpawnMenuButton b;b.action=kit<0?"ChangeTeam":"Kit/OnKitSelect";
                    b.rectangle={0,0,10,10};b.selectedTeam=team;b.selectedKit=kit;
                    ui.frame.buttons={b};ui.click({5,5});
                };
                if(g->world->playerState().team!=slot.first)press(slot.first,-1);
                press(-1,slot.second);
                demand(g->kit==slot.second,"Valid extra roster slot was not selectable");
                press(other,-1);
                demand(g->world->playerState().team==other&&g->kits.hasKit(other,g->kit)&&
                       ui.kit.selectedKit==g->kit&&ui.spawn.selectedKit==g->kit,"Stale kit after changing teams");
                std::cout<<"KIT_TEAM_CHANGE "<<slot.second<<" -> "<<g->kit<<std::endl;
                break;
            }
            std::cout<<"PASS "<<game<<" roster="<<count<<" missing="<<bad<<std::endl;return 0;
        }
        phase="ui";GameUI ui(*g,f.lex,f.nickname);
#ifdef OPENBF42_COMPONENT_TEST
        if(std::getenv("OB42_DOUBLE_SPRINGS")){
            for(auto& model:g->vehicles.vehicles)for(auto& n:model.nodes)
                if(n.type=="spring"&&g->vehicles.meshes.count(n.mesh))
                    for(auto& part:g->vehicles.meshes.at(n.mesh).parts)part.twoSided=true;
        }
#endif
        std::vector<bool> restoreMotion;
        if(std::getenv("OB42_SCENE_UNBAKED")){
            // Force the reference draw path at construction, then restore
            // the original visibility tests before the first frame.
            for(auto& instance:g->scene.instances){
                restoreMotion.push_back(instance.moving);instance.moving=true;
            }
        }
        phase="renderer";Renderer render(*g,[](int){});
        for(size_t i=0;i<restoreMotion.size();++i)g->scene.instances[i].moving=restoreMotion[i];
        if(const auto* filter=std::getenv("OB42_SCENE_AUDIT")){
            const auto controls=parsePlacements("Object.create asset\nObject.isVisible 0\nObject.create asset\n"
                                                 "Object.create asset\nObject.setIsVisible 0\nObject.isVisible 1\n");
            demand(controls.size()==3&&!controls[0].visible&&controls[1].visible&&controls[2].visible,
                   "Visibility leaked to another placement of the same template");
            const auto& scene=g->scene;
            std::cout<<"SCENE_PHYSICS colliders="<<scene.colliders.size()<<" depots="<<scene.supplies.size()<<std::endl;
            if(std::getenv("OB42_OBJECT_COUNTS")){
                std::map<std::string,size_t> instances,visible,models,sources;
                for(const auto& item:scene.objects){
                    ++instances[item.name];
                    if(item.type=="emitter"&&g->particles&&g->particles->hasSource((uint64_t(0xf2)<<56)|item.objectId))++sources[item.name];
                }
                for(const auto& item:scene.instances)if(item.visible)++visible[item.object];
                for(size_t i=0;i<g->world->modelCount();++i)++models[g->world->modelDefinition(i).name];
                for(const auto& [key,count]:instances)
                    std::cout<<"PLACED "<<key<<" "<<count<<" "<<visible[key]<<" "<<sources[key]<<'\n';
                for(const auto& [key,count]:models)std::cout<<"MODELS "<<key<<" "<<count<<'\n';
                for(const auto& warning:g->particleData.issues)std::cout<<"VISUAL_NOTE "<<warning<<'\n';
                if(g->weather.count()){
                    auto weather=g->weather;
                    std::set<std::string> textures;
                    size_t minimum=weather.count(),maximum=0;
                    for(int frame=0;frame<120;++frame){
                        const auto pose=placementTransform(V3{100.f+frame,50.f,frame<60?200.f:1300.f},V3{float(frame*3),0,0});
                        weather.update(1.f/30,pose);
                        std::vector<ParticleSprite> projected;
                        weather.append(projected,pose,1.1f,.7f,720);
                        for(auto& s:projected){
                            textures.insert(s.texture);
                            demand(g->particleData.textures.count(s.texture)&&simd::all(simd::isfinite(s.center))&&
                                   simd::all(simd::isfinite(s.color))&&s.viewDepth>0,"Invalid weather billboard");
                        }
                        minimum=std::min(minimum,projected.size());maximum=std::max(maximum,projected.size());
                    }
                    std::cout<<"WEATHER "<<weather.count()<<" textures="<<textures.size()<<" visible="<<minimum<<"/"<<maximum<<std::endl;
                    demand(minimum&&maximum<=weather.count(),"Weather dropped out under camera movement");
                }
                if(const auto* name=std::getenv("OB42_CHECK_SCENERY")){
                    auto it=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const auto& item){return item.name==name;});
                    demand(it!=scene.objects.end(),"Missing authored scenery source");
                    auto sample=[&](float range){
                        ParticleScene probe(g->particleData,13);
                        probe.startScenery(scene);
                        auto view=it->world;view.columns[3].x+=range;
                        probe.setView(view);
                        for(int i=0;i<70;++i)probe.update(1.f/30,-14.73f);
                        return probe.activeParticles();
                    };
                    const auto near=sample(0),far=sample(65536);
                    std::cout<<"SCENERY_LOD "<<name<<" near="<<near<<" far="<<far<<std::endl;
                    demand(near>far,"Distance gate did not distinguish scenery");
                }
            }
            if(*filter)for(const auto& item:scene.instances)if(item.mesh.find(filter)!=std::string::npos){
                const auto depots=std::count_if(scene.supplies.begin(),scene.supplies.end(),[&](const auto& supply){
                    return supply.rootId==item.rootId;
                });
                std::cout<<"SCENE_INSTANCE "<<item.object<<" visible="<<item.visible<<" collides="<<item.collisionEnabled
                         <<" depots="<<depots<<std::endl;
            }
            for(const auto& [why,total]:g->scene.skipped)std::cout<<"SCENE_SKIP "<<total<<" "<<why<<std::endl;
            for(const auto& [id,mesh]:g->scene.meshes){
                if(!*filter||id.find(filter)==std::string::npos)continue;
                std::cout<<"SCENE_MESH "<<id<<" parts="<<mesh.parts.size()<<std::endl;
                for(const auto& part:mesh.parts)std::cout<<"SCENE_PART "<<part.material<<" "<<part.texture
                    <<" idx="<<part.indices.size()<<" blend="<<part.transparent<<" fade="<<part.textureFade<<std::endl;
            }
        }
        const auto& env=g->levelRender;
        std::cout<<"LEVEL_RENDER view="<<env.fog.viewDistance<<" fog="<<env.fog.enabled<<" range="<<env.fog.start<<"/"<<env.fog.end
                 <<" water="<<g->terrain.waterLevel<<" layer="<<WaterAppearance::load(env.waterScript).layer1
                 <<" objects="<<g->scene.objects.size()<<" instances="<<g->scene.instances.size()
                 <<" lightmaps="<<std::count_if(g->scene.instances.begin(),g->scene.instances.end(),[](auto& i){return !i.lightmap.empty();})
                 <<" hidden="<<std::count_if(g->scene.instances.begin(),g->scene.instances.end(),[](auto& i){return !i.visible;})<<std::endl;
        phase="deploy";stamp("ready");Controls keys;
        if(it->vehiclePark&&std::getenv("OB42_PARK_TRACE")){
            auto& world=*g->world;
            for(size_t i=0;i<world.modelCount();++i){
                auto& d=world.dynamics(i);
                auto previous=d.destruction;
                d.destruction=[&,i,previous](size_t node){
                    auto& m=g->world->modelDefinition(i);
                    auto top=m.spawnPlacement;
                    while(top&&top->parent)top=top->parent;
                    std::cout<<"PARK_DAMAGE "<<i<<" "<<m.name<<" part="<<node<<" "<<m.nodes.at(node).name
                             <<" stand="<<(top?top->name:"-")<<" parked="<<g->world->parkedForInspection(i)
                             <<" frame="<<g->world->frames()<<std::endl;
                    if(previous)previous(node);
                };
                const auto& m=world.modelDefinition(i);
                std::cout<<"PARK_ITEM "<<i<<" "<<m.name<<" "<<m.spawner<<" parent="
                         <<bool(m.spawnPlacement&&m.spawnPlacement->parent)
                         <<" mounted="<<world.parkedForInspection(i)<<std::endl;
            }
        }
        for(int i=0;i<60;i++){g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);}
        auto draw=[&]{render.render(display.w,display.h,1.f/30);ui.paint(paint);glFinish();};
        draw();
        bool chosen=false;
        if(it->vehiclePark){
            const auto field=g->world->parkDeployment(f.team);
            if(field)chosen=g->world->chooseSpawnGroup(*field);
        }else for(auto& p:g->world->spawnMenuGroups())if(p.team==int(f.team)&&p.active&&g->world->chooseSpawnGroup(p.id)){chosen=true;break;}
        demand(chosen,"No spawn");
        ui.spawn.close();
        phase="play";
        #include "vehicle_park_test.inc"
        if(const auto* check=std::getenv("OB42_DAMAGE_ACTION")){
            auto& w=*g->world;
            auto tick=[&]{keys={};g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);};
            for(int n=0;n<800&&(w.serverGameStatus()!=1||!w.playerState().alive);++n)tick();
            demand(w.playerState().alive,"Action needs an active player");
            std::set<std::string> types;size_t id=w.modelCount();
            for(size_t i=0;i<w.modelCount();++i){
                types.insert(w.modelDefinition(i).name);
                if(w.modelDefinition(i).name==canonical(check)&&!w.modelRemoved(i)&&!w.modelDestroyed(i))id=i;
            }
            if(id==w.modelCount()){
                for(const auto& name:types)std::cout<<"TYPE "<<name<<std::endl;
                demand(false,"Damage source absent");
            }
            const auto center=w.modelWorld(id,0).columns[3].xyz;
            const auto* expected=std::getenv("OB42_EXPECT_SPAWN");
            const auto* range=std::getenv("OB42_SUPPLY_RANGE");
            auto audio=std::make_shared<Audio>(*g);audio->open(false);
            if(range){
                M4 pose=g->soldier->state().object.worldTransform();
                pose.columns[3].xyz=center+V3{std::stof(range),.5f,0};
                g->soldier->relocateLiving(pose);
                g->soldier->damage(25);
            }
            auto* hull=w.dynamics(id).armorFor(0);demand(hull&&hull->hitpoints>0,"No active armor");
            const auto before=w.modelCount();
            const auto hp=g->soldier->obstacleArmor()->hitpoints;
            std::set<size_t> spawned;int supplied=0,removed=0,attached=0;
            const auto* expectedFx=std::getenv("OB42_EXPECT_ATTACHMENT");
            const auto* debris=std::getenv("OB42_DEBRIS");
            size_t peakDebris=0,retained=0;float travel=0;std::optional<V3> initial;
            std::set<std::string> sounds;
            if(auto forceWater=std::getenv("OB42_DAMAGE_WATER"))hull->collisionWithWater=std::stoi(forceWater)!=0;
            if(auto material=std::getenv("OB42_DAMAGE_MATERIAL"))hull->lastHitMaterial=std::stoi(material);
            std::cout<<"DAMAGE_STAGE "<<check<<" water="<<hull->collisionWithWater<<" mat="<<hull->lastHitMaterial
                     <<" level="<<g->terrain.waterLevelAt(center)<<" y="<<center.y<<" blast="<<hull->parameters.explosionDamage<<std::endl;
            w.damageVehicle(w.dynamics(id),0,hull->hitpoints+1,center,{});
            for(int i=0;i<(debris?380:300);++i){
                tick();audio->update(1.f/30);
                if(debris){
                    retained=0;
                    for(const auto& item:g->particles->meshes())if(item.mesh.find(debris)!=std::string::npos){
                        const V3 pos=item.world.columns[3].xyz;
                        demand(simd::all(simd::isfinite(pos)),"Invalid debris location");
                        if(!retained++){
                            if(!initial)initial=pos;
                            travel=std::max(travel,simd::length(pos-*initial));
                        }
                    }
                    peakDebris=std::max(peakDebris,retained);
                }
                float block[3200]{};audio->checkBlock(block,1600,48000);
                for(auto& v:audio->checkVoices())if(sounds.insert(v.performance).second)
                    std::cout<<"HEARD "<<i<<" "<<v.performance<<std::endl;
                for(size_t j=before;j<w.modelCount();++j)if(expected&&w.modelDefinition(j).name==canonical(expected)&&spawned.insert(j).second){
                    V3 p=w.modelWorld(j,0).columns[3].xyz-center;
                    std::cout<<"CREATED "<<i<<" "<<j<<" offset="<<p.x<<"/"<<p.y<<"/"<<p.z<<std::endl;
                }
                for(const auto& [key,fx]:g->attachedEffects)if(spawned.count(fx.model)&&fx.running){
                    if(expectedFx&&fx.source.effect!=canonical(expectedFx))continue;
                    demand(!w.modelRemoved(fx.model)&&!w.modelDestroyed(fx.model),"Attachment retained a dead object");
                    if(g->particles&&g->particles->hasSource(key))++attached;
                }
                if(w.supplyHud().heal)++supplied;
                if(w.modelRemoved(id)&&!removed)removed=i+1;
            }
            const auto after=g->soldier->obstacleArmor()->hitpoints;
            std::cout<<"ACTION "<<check<<" spawns="<<spawned.size()<<" healing="<<supplied
                     <<" hp="<<hp<<"/"<<after<<" removed="<<removed<<std::endl;
            if(debris){
                std::cout<<"DEBRIS "<<debris<<" peak="<<peakDebris<<" retained="<<retained<<" travel="<<travel<<std::endl;
                demand(peakDebris&&travel>.1f,"Missing or immobile mesh");
                if(std::getenv("OB42_PERSIST_DEBRIS"))demand(retained==peakDebris,"Intact object used the death timer");
                g->particles->reset();
                demand(!g->particles->activeObjects(),"Object leaked across scene reset");
            }
            if(expected){
                const size_t count=std::getenv("OB42_NO_SPAWN")?0:1;
                demand(spawned.size()==count,"Unexpected spawn count for one destruction");
                for(auto index:spawned){
                    auto pose=w.modelWorld(index,0);
                    demand(simd::all(simd::isfinite(pose.columns[3].xyz)),"Spawned object has an invalid pose");
                    std::cout<<"SPAWNED "<<expected<<" y="<<pose.columns[3].y<<" removed="<<w.modelRemoved(index)
                        <<" destroyed="<<w.modelDestroyed(index)<<std::endl;
                }
            }
            if(expectedFx){
                std::cout<<"ATTACHED "<<expectedFx<<" frames="<<attached<<std::endl;
                demand(attached>0,"Missing attached effect");
            }
            if(range)demand(std::getenv("OB42_EXPECT_HEAL")?after>hp&&supplied>0:after<=hp&&supplied==0,"Incorrect supply range");
            std::cout<<"PASS action "<<check<<std::endl;return 0;
        }
        if(const auto* check=std::getenv("OB42_DAMAGE_DEPOT")){
            auto& w=*g->world;
            std::cout<<"DEPOT_STATUS initial="<<w.serverGameStatus()<<std::endl;
            for(int n=0;n<600&&(w.serverGameStatus()!=1||!w.playerState().alive);++n){
                keys={};g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
            }
            demand(w.serverGameStatus()==1&&w.playerState().alive,"Wait for playing before damaging a structure");
            std::cout<<"DEPOT_STATUS ready="<<w.serverGameStatus()<<" ticks="<<w.frames()<<std::endl;
            size_t checked=0;
            for(size_t i=0;i<w.modelCount();++i){
                const auto& model=w.modelDefinition(i);
                if(model.name!=canonical(check)||model.spawnPlacement)continue;
                auto& body=w.dynamics(i);
                auto* hull=body.armorFor(0);
                demand(hull&&!hull->destroyed,"No active structure armor");
                for(size_t n=0;n<model.nodes.size();++n)if(model.nodes[n].supply){
                    demand(body.armorFor(n)==hull,"Detached supply damage owner");
                    demand(!w.modelDestroyed(i,n),"Depot already inactive");
                    demand(std::none_of(g->scene.supplies.begin(),g->scene.supplies.end(),[&](const auto& s){
                        return s.name==model.nodes[n].name&&simd_distance(s.world.columns[3].xyz,
                            w.modelWorld(i,n).columns[3].xyz)<.01f;
                    }),"Duplicated static and active depot");
                    const auto hp=hull->hitpoints;
                    w.damageVehicle(body,0,hp+1,w.modelWorld(i,0).columns[3].xyz,{});
                    demand(w.modelDestroyed(i,n),"Depot did not follow its damaged parent");
                    std::cout<<"DEPOT_OWNER "<<model.name<<" "<<model.nodes[n].name
                             <<" before="<<hp<<" after="<<hull->hitpoints<<" destroyed=1"<<std::endl;
                    ++checked;
                }
            }
            demand(checked>0,"No requested active repair fixture");
        }
        #include "vehicle_sink_test.inc"
        auto saveFrame=[&](const std::string& id){
        demand(glGetError()==GL_NO_ERROR,"HUD GL error");
        int bytes=display.w*display.h*4;std::vector<uint8_t> pixels(bytes);
        glReadPixels(0,0,display.w,display.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        for(int i=0;i<bytes;i+=4)std::swap(pixels[i],pixels[i+2]);
        uint32_t header[]={uint32_t(54+bytes),0,54,40,unsigned(display.w),unsigned(display.h),0x200001,0,unsigned(bytes),0,0,0,0};
        std::ofstream(std::string(argv[1])+"/"+id+".bmp",std::ios::binary).write("BM",2).write((char*)header,sizeof(header)).write((char*)pixels.data(),bytes);
        };
        #include "field_test.inc"
        if(argc>6&&std::string(argv[6]).rfind("pickup=",0)==0){
            auto& w=*g->world;
            auto target=canonical(std::string(argv[6]).substr(7));
            auto tick=[&](int pressed=0,int held=0){
                keys={};keys.pressed=pressed;keys.held=held;
                phase="kit/input";g->frame(1./30,keys);
                phase="kit/HUD";ui.update(1.f/30);ui.feed.advance(1.f/30);
                phase="kit/finish";g->finish(1.f/30);
            };
            auto paintKit=[&](){phase="kit/render";draw();};
            for(int i=0;i<1250&&!w.playerState().alive;++i)tick();
            demand(w.playerState().alive,"Pickup needs a deployed soldier");
            for(int n=0;n<80;++n)tick();
            auto current=[&](){
                auto* inv=w.soldierInventory();
                return inv&&inv->kit()?canonical(inv->kit()->name):std::string{};
            };
            auto initial=current();
            const auto staging=g->soldier->state().object.worldPosition();
            const bool stageBetween=std::getenv("OB42_STAGE_BETWEEN");
            const bool exactPickup=std::getenv("OB42_EXACT_PICKUP");
            auto place=[&](V3 pos){
                auto pose=g->soldier->state().object.worldTransform();
                pose.columns[3].xyz=pos;
                g->soldier->relocateLiving(pose);
                g->soldier->inheritVehicleExitVelocity({0,0,0});
            };
            std::shared_ptr<Audio> wearAudio;
            if(std::getenv("OB42_CHECK_WEARABLE")){
                wearAudio=std::make_shared<Audio>(*g);wearAudio->open(false);
            }
            bool tryRemote=std::getenv("OB42_TEST_REMOTE");
            std::cout<<"START_KIT "<<initial<<" models="<<w.modelCount()<<" templates="<<g->inventory.kits.size()<<std::endl;
            for(const auto& issue:g->inventory.issues)if(issue.find("Kit")!=std::string::npos||issue.find("kit")!=std::string::npos)
                std::cout<<"KIT_ISSUE "<<issue<<std::endl;
            std::vector<size_t> candidates;
            for(size_t i=0;i<w.modelCount();++i){
                const auto& m=w.modelDefinition(i);
                if(m.nodes.empty()||m.nodes[0].type!="kit"||w.modelRemoved(i))continue;
                auto pos=w.modelWorld(i,0).columns[3].xyz;
                auto it=g->inventory.kits.find(m.name);
                std::cout<<"GROUND "<<i<<" "<<m.name<<" at="<<pos.x<<"/"<<pos.y<<"/"<<pos.z
                    <<" known="<<(it!=g->inventory.kits.end())<<" class="<<(it!=g->inventory.kits.end()?it->second.itemType:-99)<<std::endl;
                if(target=="all"||m.name==target||target==std::to_string(i))candidates.push_back(i);
            }
            if(target=="list")return 0;
            if(auto chunk=std::getenv("OB42_PICKUP_SLICE")){
                const auto begin=std::stoul(chunk);
                const auto end=std::min(candidates.size(),begin+10);
                demand(begin<end,"Pickup range out of bounds");
                candidates=std::vector<size_t>(candidates.begin()+begin,candidates.begin()+end);
            }
            demand(!candidates.empty(),"No matching ground kits");
            unsigned done=0;
            auto acquire=[&](V3 pos,const std::string& name){
                auto before=w.localPlayerOwner().hand.kitOwner;
                std::cout<<"TAKE "<<name<<" from="<<current()<<" owner="<<before<<" tick="<<w.frames()<<std::endl;
                for(int attempt=0;attempt<4&&before==w.localPlayerOwner().hand.kitOwner;attempt++){
                    if(attempt)for(int n=0;n<28;++n)tick();
                    demand(w.playerState().alive&&!w.driving(),"No live player on foot");
                    // A rack can contain multiple kits at the same X/Z on
                    // different shelves. Approach the actual root and let
                    // the ordinary pickup search select the closest object.
                    place(exactPickup?pos:pos+V3{0,.32f,0});
                    tick(Controls::Pickup);
                    demand(w.playerState().alive,"Actor died at the pickup point");
                }
                auto* inv=w.soldierInventory();
                std::cout<<"EQUIPPED "<<current()<<" expected="<<name<<" owner="<<w.localPlayerOwner().hand.kitOwner
                    <<" item="<<(inv?inv->itemName():"-")<<std::endl;
                demand(before!=w.localPlayerOwner().hand.kitOwner&&current()==name,"Wrong Kit after Pickup");
                demand(inv&&!inv->items().empty()&&inv->selectedItem(),"No selected item after Pickup");
                paintKit();
                // Some opposing base zones cause normal combat-area damage.
                // Keep the pickup itself at the actual object, then wait at
                // the friendly spawn between acquisitions when requested.
                if(stageBetween)place(staging);
                for(int n=0;n<70;++n){
                    tick(!tryRemote&&!std::getenv("OB42_DEPLOY")&&n==52?Controls::Next:0);
                    if(n==2||n==32||n==69)paintKit();
                }
                if(wearAudio&&inv->hasActiveParts()){
                    auto& part=inv->activeParts().front();
                    std::cout<<"WEAR "<<part.definition->geometry<<" bone="<<part.definition->bone
                        <<" trigger="<<part.definition->active->trigger<<" states="<<g->wearableEffects.size()<<std::endl;
                    float wait=part.state.burstRemaining;
                    for(int n=0;n<1800&&part.state.burstRemaining>0;++n)tick();
                    std::cout<<"COOLDOWN "<<wait<<"/"<<part.state.burstRemaining<<std::endl;
                    unsigned active=0,idle=0,heard=0;float gain=0,peak=0;
                    const auto origin=g->soldier->state().object.worldPosition();
                    for(int step=0;step<96;++step){
                        tick(step==10?Controls::Jump:0);
                        if(step==8||step==18||step==60)paintKit();
                        wearAudio->update(1.f/30);float block[3200]{};wearAudio->checkBlock(block,1600,48000);
                        for(const auto& v:wearAudio->checkVoices())if(std::find(part.definition->soundScripts.begin(),part.definition->soundScripts.end(),v.performance)!=part.definition->soundScripts.end()){
                            ++heard;
                            for(float x:block)peak=std::max(peak,std::abs(x));
                        }
                        gain=std::max(gain,g->soldier->state().object.worldPosition().y-origin.y);
                        for(const auto& [key,fx]:g->wearableEffects)if(key.first==0)for(auto& src:fx.sources){
                            auto it=g->active.find({false,src.owner});
                            if(it==g->active.end()||!g->particles->hasSource(it->second.id))continue;
                            if(fx.active)++active;else ++idle;
                        }
                    }
                    std::cout<<"JET "<<name<<" boost="<<active<<" idle="<<idle<<" sound="<<heard<<" peak="<<peak<<" climb="<<gain<<std::endl;
                    demand(active&&idle&&heard&&peak>0,"Missing wearable effects");
                    place(staging);
                }else if(wearAudio){
                    for(const auto& [key,fx]:g->wearableEffects)demand(key.first!=0,"Stale effect after a kit change");
                }
                if(tryRemote&&target==name){
                    auto* menu=w.soldierWeaponSelection();
                    int index=-1;
                    for(const auto& [slot,hand]:inv->items())if(hand->firearms().definition().guidedControlTarget)index=slot;
                    std::cout<<"MENU items="<<inv->items().size()<<" count="<<menu->count<<" desired="<<index<<std::endl;
                    for(const auto& issue:g->weapons.issues)std::cout<<"ITEM_ISSUE "<<issue<<std::endl;
                    demand(index>0&&index<=menu->count,"Missing remote item or icon");
                    for(int i=0;i<=menu->count&&(menu->directSelection||!menu->visible||menu->selected!=index);++i)tick(Controls::Next);
                    demand(menu->visible&&!menu->directSelection&&menu->selected==index,"Remote was not highlighted");
                    tick(Controls::Fire);
                    for(int n=0;n<60;++n)tick();
                    demand(inv->selectedItem()->firearms().definition().guidedControlTarget,"Remote was not selectable");
                    const auto start=g->soldier->state().object.worldPosition();
                    std::cout<<"REMOTE item="<<inv->itemName()<<std::endl;
                    tick(Controls::Fire);
                    for(int n=0;n<50&&!w.driving();++n)tick();
                    demand(w.driving(),"No control transfer");
                    for(int n=0;n<55;++n){tick();if(n%15==0)paintKit();}
                    if(w.driving())tick(Controls::Use);
                    demand(!w.driving(),"No return from remote");
                    const auto finish=g->soldier->state().object.worldPosition();
                    demand(simd_distance(start,finish)<3.f,"Remote did not restore soldier position");
                    std::cout<<"RETURN "<<name<<" delta="<<simd_distance(start,finish)<<std::endl;
                    tryRemote=false;
                }
                if(current()!=name){
                    std::cout<<"AFTER_PICKUP expected="<<name<<" actual="<<current()<<" alive="<<w.playerState().alive
                        <<" seated="<<w.driving()<<" dropped="<<w.retainedSoldierKits()<<" tick="<<w.frames()<<std::endl;
                    demand(w.playerState().alive,"Local player died after pickup");
                    demand(false,"Unexpected inventory change");
                }
                return before;
            };
            auto dropped=[&](uint64_t owner){
                std::optional<V3> pos;
                w.visitDroppedSoldierKits([&](const auto& kit){
                    demand(kit.identity!=w.localPlayerOwner().hand.kitOwner,"Equipped Kit is also on the ground");
                    if(kit.identity!=owner)return;
                    demand(!pos,"Duplicate dropped Kit");
                    pos=kit.world.columns[3].xyz;
                });
                demand(pos.has_value(),"Dropped Kit not retained");
                return *pos;
            };
            for(auto i:candidates){
                if(w.modelRemoved(i))throw std::runtime_error("Ground Kit disappeared");
                const auto name=w.modelDefinition(i).name;
                auto pos=w.modelWorld(i,0).columns[3].xyz;
                auto former=current();
                auto prior=acquire(pos,name);
                if(exactPickup)demand(w.dynamics(i).inItemInventory,"Picked a different physical Kit");
                auto claimed=acquire(dropped(prior),former);
                demand(w.localPlayerOwner().hand.kitOwner==prior,"Swapped Kit lost instance");
                acquire(dropped(claimed),name);
                demand(w.localPlayerOwner().hand.kitOwner==claimed,"Reacquired Kit lost instance");
                (void)dropped(prior);
                if(const auto* selected=std::getenv("OB42_PICKUP_FIRE")){
                    auto audio=std::make_shared<Audio>(*g);audio->open(false);
                    std::istringstream slots(selected);
                    for(int slot=0;slots>>slot;){
                        auto* inv=w.localPlayerOwner().hand.inventory.get();
                        demand(inv&&inv->items().count(slot),"Missing slot on reacquired kit");
                        auto& gun=inv->items().at(slot)->firearms();
                        // The earlier Next input leaves the HUD browsing. Commit the
                        // requested slot through the same controls a player uses.
                        auto* menu=w.soldierWeaponSelection();
                        demand(menu&&slot>0&&slot<=menu->count,"Missing pickup weapon icon");
                        for(int n=0;n<100&&menu->visible&&menu->directSelection;++n)tick();
                        for(int n=0;n<=menu->count&&(!menu->visible||menu->selected!=slot);++n)tick(Controls::Next);
                        demand(menu->visible&&!menu->directSelection&&menu->selected==slot,"Slot was not highlighted");
                        tick(Controls::Fire);
                        for(int n=0;n<60;++n)tick();
                        demand(!menu->visible&&inv->selectedIndex()==slot,"Could not confirm pickup weapon");
                        const auto serial=gun.fireSerial();
                        const auto item=inv->itemName();
                        std::set<std::string> clips;
                        float peak=0;
                        for(int n=0;n<100;++n){
                            tick(0,n%26<5?Controls::Fire:0);
                            demand(w.playerState().alive&&w.soldierInventory()==inv,"Changed inventory during pickup weapon test");
                            audio->update(1.f/30);float block[3200]{};audio->checkBlock(block,1600,48000);
                            for(auto& v:audio->checkVoices())if(clips.insert(v.performance).second)
                                std::cout<<"PICK_CLIP "<<slot<<" "<<v.performance<<" "<<v.recording<<std::endl;
                            for(float x:block)peak=std::max(peak,std::abs(x));
                            if(n<10||n%10==0)paintKit();
                        }
                        std::cout<<"PICK_GUN "<<slot<<" "<<item<<" fired="<<(gun.fireSerial()-serial)<<" peak="<<peak<<std::endl;
                        demand(gun.fireSerial()>serial,"No shot after reacquiring equipment");
                    }
                }
                if(std::getenv("OB42_DEPLOY")){
                    auto& who=w.localPlayerOwner();
                    auto* carried=who.hand.inventory.get();
                    auto deployedTick=[&](int press){
                        tick(press);
                        demand(w.playerState().alive&&who.hand.inventory.get()==carried,"Player died or dropped the test Kit");
                    };
                    std::vector<int> slots;
                    for(auto& [n,part]:who.hand.inventory->items()){
                        auto p=g->weapons.projectiles.find(canonical(part->firearms().definition().projectile));
                        if(p==g->weapons.projectiles.end()||p->second.model.spawnChildren.empty())continue;
                        slots.push_back(n);
                        for(auto& sub:p->second.model.spawnChildren)for(auto& [team,child]:sub->definition.templates)
                            std::cout<<"BUNDLE "<<n<<" "<<sub->name<<" "<<child<<" known="<<g->vehicles.spawnTemplates.count(child)<<" absent="<<g->vehicles.absentSpawnTemplates.count(child)<<std::endl;
                    }
                    demand(!slots.empty(),"Kit has no deployable items");
                    unsigned round=0;
                    for(auto slot:slots){
                    auto& item=*who.hand.inventory->items().at(slot);
                    auto& state=item.firearms();
                    auto source=g->weapons.projectiles.find(canonical(state.definition().projectile));
                    demand(source!=g->weapons.projectiles.end(),"Missing deployment definition");
                    for(auto& sub:source->second.model.spawnChildren)for(auto& [team,child]:sub->definition.templates)
                        std::cout<<"TARGET "<<sub->name<<" "<<child<<" known="<<g->vehicles.spawnTemplates.count(child)<<std::endl;
                    for(unsigned turn=0;turn<(std::getenv("OB42_ONCE")?1:3);++turn){
                        if(std::getenv("OB42_OPEN_FIELD")){
                            const bool allies=w.playerState().team==2;
                            V3 point={(allies?1224.f:601.f)+5.f*(round%3),0,(allies?560.f:1003.f)+5.f*(round/3)};
                            point.y=g->terrain.facetedCollisionSurfaceAt(point.x,point.z).height+.15f;
                            place(point);
                        }
                        ++round;
                        if(!state.ammo())state.reloadAmmo(99,[&]{w.reloadIndependentHand(who);});
                        for(int t=0;t<40;++t)deployedTick(t==0&&!state.ammo()?Controls::Reload:0);
                        if(who.hand.inventory->selectedIndex()!=slot)who.hand.inventory->select(slot,0,w.frames()/30.);
                        for(int n=0;n<52;++n)deployedTick(0);
                        auto* chooser=w.soldierWeaponSelection();
                        std::cout<<"READY "<<turn<<" primary="<<item.primaryReady()<<" anim="<<item.animationReady()<<" menu="<<chooser->visible<<" direct="<<chooser->directSelection<<std::endl;
                        std::cout<<"DEPLOY "<<turn<<" ammo="<<state.ammo()<<" total="<<state.totalAmmo()<<" item="<<who.hand.inventory->itemName()<<" models="<<w.modelCount()<<std::endl;
                        auto first=w.modelCount();auto serial=state.fireSerial();
                        for(int t=0;t<115;++t){
                            deployedTick((t%14==0&&state.fireSerial()==serial)?Controls::Fire:0);
                            if(t%24==0)paintKit();
                        }
                        for(size_t m=first;m<w.modelCount();++m)std::cout<<"CREATED "<<turn<<" "<<m<<" "<<w.modelDefinition(m).name<<" removed="<<w.modelRemoved(m)<<std::endl;
                        std::cout<<"RESULT "<<turn<<" serial="<<state.fireSerial()<<" current="<<who.hand.inventory->itemName()<<" available="<<state.ammo()<<" primary="<<item.primaryReady()<<std::endl;
                        bool created=false;
                        for(auto& sub:source->second.model.spawnChildren)for(auto& [team,child]:sub->definition.templates)
                            for(size_t m=first;m<w.modelCount();++m)if(w.modelDefinition(m).name==child)created=true;
                        std::cout<<"DEPLOY_OBJECT "<<state.definition().name<<" turn="<<turn<<" created="<<created<<std::endl;
                        if(std::getenv("OB42_OPEN_FIELD"))demand(created,"No deployed model after activation");
                        demand(state.fireSerial()>serial,"Item was not activated");
                        demand(w.playerState().alive,"Player died during deployment");
                    }
                    }
                    std::cout<<"DEPLOY_OK "<<name<<std::endl;
                }
                std::cout<<"KIT_OK "<<i<<" "<<name<<" cycles=3"<<std::endl;++done;
            }
            std::cout<<"PICKUPS "<<game<<" "<<map<<" "<<mode<<" checked="<<done<<" ticks="<<w.frames()<<std::endl;
            return 0;
        }
        if(argc>6&&std::string(argv[6])=="stations"){
            // The test root contains the generated, local-only station list.
            auto& w=*g->world;
            std::ifstream manifest(std::filesystem::path(argv[1])/"stations.txt");
            demand(bool(manifest),"Station manifest missing");
            auto tick=[&](int pressed=0,int held=0){
                keys={};keys.pressed=pressed;keys.held=held;
                g->frame(1./30,keys);ui.update(1.f/30);g->finish(1.f/30);
            };
            for(int n=0;n<1200&&!w.playerState().alive;++n)tick();
            demand(w.playerState().alive,"Unable to deploy for the station test");
            unsigned entered=0,missing=0,actions=0;
            auto original=w.weaponEvent;
            w.weaponEvent=[&](const VehicleWeaponEvent& e){
                if(e.kind==VehicleWeaponEvent::Kind::Muzzle||e.kind==VehicleWeaponEvent::Kind::ProjectileStart)++actions;
                original(e);
            };
            for(std::string name;manifest>>name;){
                if(!w.playerState().alive)throw std::runtime_error("Local test player died before "+name);
                phase="station-"+name;
                size_t i=0;
                while(i<w.modelCount()&&(w.modelRemoved(i)||w.modelDefinition(i).name!=name))++i;
                if(i==w.modelCount()){++missing;std::cout<<"STATION_MISSING "<<name<<std::endl;continue;}
                auto& graph=w.dynamics(i).graph;
                std::optional<size_t> entry;
                for(auto& n:vehicleControlObjectIds(graph))if((entry=vehicleEntryPoint(graph,n.second)))break;
                if(!entry){++missing;std::cout<<"STATION_NOENTRY "<<name<<std::endl;continue;}
                std::cout<<"STATION_TRY "<<name<<std::endl;
                for(int retry=0;retry<3&&!w.driving();retry++){
                    for(int n=0;n<(retry?15:2);n++)tick();
                    g->soldier->state().object.setPhysicsPosition(graph.nodes.at(*entry)->object.worldPosition());
                    tick(Controls::Use);tick();
                }
                if(!w.driving()){++missing;std::cout<<"STATION_BLOCKED "<<name<<std::endl;continue;}
                demand(w.drivenModel()==i,"Unexpected station");
                auto before=actions;
                draw();w.selectCamera(VehicleCameraCommand::Chase);
                for(int n=0;n<43;n++){
                    auto held=n>=3&&n<12?Controls::Fire:n>=17&&n<25?Controls::Alt:0;
                    tick(n==3||n==17?held:0,held);
                    if(n==5||n==19)draw();
                }
                if(actions==before&&w.driving()&&vehicleControlObjectIds(graph).size()>1){
                    tick(Controls::Seat);
                    for(int n=0;n<52;++n){
                        auto held=n>=6&&n<19?Controls::Fire:n>=28&&n<35?Controls::Alt:0;
                        tick(n==6||n==28?held:0,held);
                        if(n==10||n==30)draw();
                    }
                    if(w.driving())std::cout<<"STATION_NEXT "<<name<<" seat="<<*w.seatNumber()<<std::endl;
                }
                for(int attempt=0;attempt<4&&w.driving();attempt++){
                    tick(Controls::Use);for(int n=0;n<10;++n)tick();
                }
                demand(!w.driving(),"Could not leave station");
                std::cout<<"STATION_OK "<<name<<" events="<<actions-before<<std::endl;
                ++entered;
            }
            w.weaponEvent=original;
            std::cout<<"STATIONS entered="<<entered<<" missing="<<missing<<" events="<<actions<<std::endl;
            return missing||!entered?1:0;
        }
        unsigned played=0,peakBots=0,activeBots=0,firstSpawn=0;
        std::map<int,V3> start;
        std::set<int> moved;
        std::map<int,float> firstDistance;
        std::array<float,3> progress{},drivingProgress{};
        std::array<float,3> nearest{1e5f,1e5f,1e5f};
        int limit=argc>5?std::atoi(argv[5]):1000;
        const bool extended=argc>6&&std::string(argv[6])=="extended";
        const bool respawn=argc>6&&std::string(argv[6])=="respawn";
        const bool mounted=argc>6&&std::string(argv[6])=="mounted";
        const std::string entryTarget=argc>6&&std::string(argv[6]).rfind("enter=",0)==0?canonical(std::string(argv[6]).substr(6)):"";
        if(extended&&g->world->botGroundControl){
            auto call=g->world->botGroundControl;
            g->world->botGroundControl=[call,counts=std::map<int,int>{}](const VehicleDynamics& v,int id,VehicleTurretInput& input,float dt)mutable{
                call(v,id,input,dt);
                if(++counts[id]%450==0){
                    auto& o=v.graph.nodes.front()->object;
                    auto p=o.worldPosition(),forward=o.worldTransform().columns[2].xyz;
                    std::cout<<"CONTROL "<<id<<" "<<p.x<<"/"<<p.z<<" fwd="<<forward.x<<"/"<<forward.z
                        <<" speed="<<simd_length(v.body.linear.velocity)<<" input="<<input.throttle<<"/"<<input.yaw<<std::endl;
                }
            };
        }
        const auto* fireTest=std::getenv("OB42_STATION_INPUT");
        struct ListenerProbe {
            std::set<uint64_t> local,spatial,restored;
            unsigned phase=0,attachedShots=0,unexpected=0;
        };
        std::shared_ptr<ListenerProbe> listener;
        if(std::getenv("OB42_STATION_LISTENER")){
            listener=std::make_shared<ListenerProbe>();
            auto* world=g->world.get();
            g->world->weaponSound=[listener,world,send=g->world->weaponSound](const GameplaySoundEvent& e){
                if(!e.stop&&e.attachToListener){
                    if(!world->driving()||!world->firstPersonVehicleCamera())++listener->unexpected;
                    else ++listener->attachedShots;
                }
                if(send)send(e);
            };
            g->moveSound=[listener,move=g->moveSound](uint64_t owner,M4 pose,std::optional<bool> attached){
                if(attached){
                    if(listener->phase==0&&*attached)listener->local.insert(owner);
                    if(listener->phase==1&&!(*attached)&&listener->local.count(owner))listener->spatial.insert(owner);
                    if(listener->phase==2&&*attached&&listener->spatial.count(owner))listener->restored.insert(owner);
                }
                if(move)move(owner,pose,attached);
            };
        }
        std::set<uint64_t> launched,displayed;
        auto observeShot=g->world->mountedShot;
        if(fireTest&&observeShot)g->world->mountedShot=[&](uint64_t id,const auto& def,const auto& shot,const M4& pose,const auto& parent){
            observeShot(id,def,shot,pose,parent);
            if(g->tracers.contains(id))launched.insert(id);
        };
        unsigned remoteDraws=0,mountedDraws=0;
        bool entered=false,exited=false;
        int deathTick=-1,respawnTick=-1;
        const auto* waveSetting=std::getenv("OB42_TEST_WAVE");
        const int waveTick=waveSetting?std::atoi(waveSetting):-1;
        std::set<size_t> waveLosses,waveReturned,waveDrivers,waveDeparted;
        std::map<size_t,std::pair<uint32_t,V3>> firstBoard;
        int lastReturn=-1;
        if(waveSetting)demand(g->bots&&waveTick>0&&limit>waveTick+1000,
                              "Wave test requires a hosted roster and time for its next wave");
        auto deathVisible=[&]{
            SpawnMenuView v;ui.feed.bind(v,ui.notes,"","");
            return v.numbers.at("KillMessage/ShowKillMessage")!=0&&!v.strings.at("KillMessage/KillMessage").empty();
        };
        std::set<std::pair<int,std::string>> vehicles;
        HostedBehaviorTrace behaviorTrace(argv[1]);
        const char* traceVehicles=std::getenv("OB42_TRACE_VEHICLES");
        if(traceVehicles)for(const auto& node:g->scene.objects)if(node.type=="objectspawner"){
            auto p=node.world.columns[3].xyz;
            std::cout<<"SCENERY_SPAWN "<<node.name<<" "<<p.x<<" "<<p.y<<" "<<p.z<<std::endl;
        }
        // Audit template-driven presentation with the mounted match catalog.
        // No map, weapon or vehicle names are required by this probe.
        const bool motionAudit=std::getenv("OB42_MOTION_AUDIT");
        std::set<std::pair<std::string,std::string>> clips;
        auto sampleMotion=[&](const auto& nodes,size_t n,const auto& meshes){
            const auto& part=nodes[n];
            if(part.animatedSkin.empty()||part.mesh.empty())return;
            const auto* p=ScriptedBundlePlayer::binding(nodes,n);if(!p)return;
            if(!clips.emplace(part.animatedSkin,p->at("setanimationstate")).second)return;
            ScriptedBundlePlayer player(g->assets,g->animations.definitions,meshes.at(part.mesh),part.animatedSkin,*p,1);
            const auto initial=player.sample(0);
            float delta=0;
            for(unsigned tick:{2u,8u,17u,41u}){
                const auto& mesh=player.sample(tick);
                demand(mesh.parts.size()==initial.parts.size(),"Animation changed mesh topology");
                for(size_t j=0;j<mesh.parts.size();++j){
                    const auto& a=initial.parts[j].vertices;
                    const auto& b=mesh.parts[j].vertices;
                    demand(a.size()==b.size(),"Animation changed vertex count");
                    for(size_t k=0;k<a.size();++k){
                        const float d=simd_length(a[k].position-b[k].position);
                        demand(std::isfinite(d),"Nonfinite animated vertex");delta=std::max(delta,d);
                    }
                }
            }
            const auto& rewind=player.sample(0);
            for(size_t j=0;j<initial.parts.size();++j){
                const auto& a=initial.parts[j].vertices;
                const auto& b=rewind.parts.at(j).vertices;
                demand(a.size()==b.size(),"Rewound mesh changed vertex count");
                for(size_t k=0;k<a.size();++k)
                    demand(simd_length(a[k].position-b[k].position)<1e-5f,"Template animation failed to rewind");
            }
            std::cout<<"ANIMATED "<<part.animatedSkin<<" "<<p->at("setanimationstate")<<" delta="<<delta<<std::endl;
        };
        if(motionAudit){
            for(const auto& inst:g->scene.instances)if(!inst.animatedSkin.empty()){
                const auto* props=ScriptedBundlePlayer::binding(g->scene.objects,inst.sceneObject);
                if(!props)continue;
                VehicleNode node;node.mesh=inst.mesh;node.animatedSkin=inst.animatedSkin;node.properties=*props;
                sampleMotion(std::vector<VehicleNode>{node},0,g->scene.meshes);
            }
            for(const auto& [id,p]:g->weapons.projectiles)
                for(size_t n=0;n<p.model.nodes.size();++n)sampleMotion(p.model.nodes,n,g->weapons.meshes);
        }
        std::set<size_t> checkedModels;
        std::map<uint64_t,VehicleProjectileVisual> launches;
        std::map<uint64_t,uint64_t> firstPooledShot;
        std::array<size_t,3> bases{SIZE_MAX,SIZE_MAX,SIZE_MAX};
        if(flagAudit){
            const auto& data=g->conquest;
            for(size_t n=0;n<data.bases.size();++n)bases.at(data.bases[n].team)=n;
            demand(bases[1]!=SIZE_MAX&&bases[2]!=SIZE_MAX,"Missing faction base");
            // Exercise both teams with the level's own radii and return timer.
            auto simulation=data;simulation.settings.scoreLimit=1;
            for(int team:{1,2}){
                ConquestState state(simulation);
                auto from=bases[team],to=bases[3-team];
                const auto& foe=data.bases[to];
                ConquestPlayer p{11,team,true,foe.position};
                state.advanceFlags(.1f,{p});
                demand(state.flagCarriedBy(11)==foe.team,"Failed to pick up opposing flag");
                p.controlledPosition=.5f*(p.controlledPosition+data.bases[from].position);
                state.advanceFlags(.1f,{p});
                p.alive=false;state.advanceFlags(.1f,{p});
                demand(state.flags()[to].location==CaptureFlagState::Location::Dropped,"Flag not dropped on death");
                state.advanceFlags(foe.returnSeconds,{});
                demand(state.flags()[to].location==CaptureFlagState::Location::Home,"No automatic flag return");
                p.alive=true;p.controlledPosition=foe.position;
                ConquestPlayer other{22,foe.team,true,data.bases[from].position};
                state.advanceFlags(.1f,{p,other});
                p.controlledPosition=data.bases[from].position;
                demand(state.advanceFlags(.1f,{p,other}).empty(),"Scored with missing home flag");
                other.alive=false;
                auto scored=state.advanceFlags(.1f,{p,other});
                demand(scored.size()==1&&scored.front().first==p.id,"Failed to return flag or score");
                state.advanceTickets(.1f,1,{});
                demand(state.winner()==team,"CTF score limit did not end the round");
            }
        }
        const bool stationary=std::getenv("OB42_IDLE");
        const bool combatAudit=std::getenv("OB42_COMBAT");
        const char* fireSlot=std::getenv("OB42_FIRE_SLOT");
        const bool useTrigger=std::getenv("OB42_TRIGGER");
        const bool remoteSequence=std::getenv("OB42_REMOTE_SEQUENCE");
        const bool cycleWeapons=std::getenv("OB42_CYCLE_WEAPONS");
        const unsigned triggerEnd=std::getenv("OB42_TRIGGER_END")?std::stoul(std::getenv("OB42_TRIGGER_END")):138;
        std::set<unsigned> captureFrames;
        std::optional<M4> combatView;
        if(auto view=std::getenv("OB42_COMBAT_VIEW")){
            std::istringstream values(view);
            float x,y,z,a,b,c;char comma;
            demand(bool(values>>x>>comma>>y>>comma>>z>>comma>>a>>comma>>b>>comma>>c),"Invalid combat view");
            combatView=originalRigidInverse(viewMatrix(V3{x,y,z},V3{a,b,c}));
        }
        if(auto frames=std::getenv("OB42_COMBAT_FRAMES")){
            std::istringstream input(frames);
            for(std::string t;std::getline(input,t,',');)captureFrames.insert(std::stoul(t));
        }
        std::map<std::string,uint64_t> botHands,botStations,localHands;
        unsigned hitFrames=0,botProjectiles=0,botKills=0,muzzleEvents=0,impactEvents=0;
        std::array<unsigned,3> killsByTeam{},shotsByTeam{};
        std::shared_ptr<Audio> soundCheck;
        std::map<std::string,unsigned> sampled;
        std::set<uint64_t> emitted;
        const char* auditMode=std::getenv("OB42_SOUND_AUDIT");
        const bool fullSoundTrace=auditMode&&std::string(auditMode)=="full";
        // The hosted round dispatches stop events while destroying its soldiers.
        // Detach observers before their local counters go out of scope.
        struct RestoreObservers {
            std::function<void()> restore;
            ~RestoreObservers(){if(restore)restore();}
        } observers;
        if(combatAudit){
            auto* w=g->world.get();
            observers.restore=[w,sound=w->weaponSound,event=w->weaponEvent,shot=w->handShot,
                               killed=w->playerKilled,move=g->moveSound,game=g.get()]{
                w->weaponSound=sound;w->weaponEvent=event;w->handShot=shot;w->playerKilled=killed;game->moveSound=move;
            };
        }
        if(combatAudit&&std::getenv("OB42_SOUND_AUDIT")){
            soundCheck=std::make_shared<Audio>(*g);
            soundCheck->open(false);
            for(auto& s:soundCheck->inspectBank().issues)std::cout<<"AUDIO_NOTE "<<s<<"\n";
            for(auto& s:g->particleData.issues)std::cout<<"VISUAL_NOTE "<<s<<"\n";
            if(std::getenv("OB42_ATTACHMENT_AUDIT"))for(const auto& [id,fx]:g->attachedEffects)
                std::cout<<"BOUND "<<id<<" "<<fx.model<<" "<<fx.node<<" "<<fx.source.effect<<" "<<fx.source.engineControlled<<"\n";
            for(auto& s:g->effectSounds.issues)std::cout<<"EFFECT_NOTE "<<s<<"\n";
            if(g->particles)g->particles->onVisualError([](const std::string& source,const std::string& message){
                std::cout<<"SKIP_VISUAL "<<source<<" "<<message<<std::endl;
            });
            g->world->weaponSound=[&,previous=g->world->weaponSound](const GameplaySoundEvent& e){
                previous(e);
                if(!e.stop)emitted.insert(e.owner);
                if(sampled[e.performance]++<100){
                    std::cout<<"SOUND_EVENT "<<played<<" "<<e.owner<<" "<<e.performance<<" bank="
                             <<soundCheck->inspectBank().performances.count(canonical(e.performance))<<" stop="<<e.stop
                             <<" dist="<<simd_length(e.position-g->camera.columns[3].xyz)<<" patches=";
                    for(auto id:e.patches)std::cout<<id<<",";
                    std::cout<<"\n";
                }
            };
        }
        if(combatAudit){
            auto* world=g->world.get();
            auto teamOf=[&,world](int player){
                if(player!=world->localPlayerOwner().player.id&&g->bots)
                    for(size_t i=0;i<g->bots->botCount();++i){
                        const auto& p=g->bots->bot(i).player;
                        if(p.id==player&&p.team>=1&&p.team<=2)return int(p.team);
                    }
                return 0;
            };
            world->playerKilled=[&,teamOf,previous=world->playerKilled](int attacker,int victim,bool friendly,const std::string& weapon){
                if(!friendly&&attacker!=victim)if(auto team=teamOf(attacker)){++killsByTeam[team];++botKills;}
                if(previous)previous(attacker,victim,friendly,weapon);
            };
            world->weaponEvent=[&,previous=world->weaponEvent](const VehicleWeaponEvent& event){
                muzzleEvents+=event.kind==VehicleWeaponEvent::Kind::Muzzle;
                impactEvents+=event.kind==VehicleWeaponEvent::Kind::Impact;
                if(previous)previous(event);
                using K=VehicleWeaponEvent::Kind;
                if(soundCheck&&event.kind!=K::MuzzleMove&&event.kind!=K::MuzzlePose&&event.kind!=K::WeaponSoundMove&&event.kind!=K::MuzzleStop){
                    std::string effect=event.effect;
                    if((event.kind==K::Impact&&effect.empty())||
                       (event.kind==K::EndEffect&&(event.materialEffect||event.attackerMaterial!=UINT32_MAX)))
                        effect=g->effectSounds.collisionTemplate(event.attackerMaterial,event.targetMaterial,event.effectSelectionAngle);
                    const auto origin=event.world.columns[3].xyz;
                    const auto it=g->active.find({event.kind==K::Muzzle,event.owner});
                    const bool live=g->particles&&it!=g->active.end()&&g->particles->hasSource(it->second.id);
                    if(sampled[std::to_string(int(event.kind))+":"+effect]++<160)
                        std::cout<<"FX_EVENT "<<played<<" "<<event.owner<<" "<<int(event.kind)<<" "<<effect<<" mat="
                                 <<int(event.attackerMaterial)<<"/"<<int(event.targetMaterial)<<" live="<<live
                                 <<" at="<<origin.x<<","<<origin.y<<","<<origin.z<<" snd="<<g->effectSounds.effect(effect).size()<<"\n";
                }
            };
            world->handShot=[&,world,teamOf,previous=world->handShot](uint64_t id,const auto& weapon,
                                         const auto& shot,const M4& pose,int player){
                if(player==world->localPlayerOwner().player.id)++localHands[weapon.name];
                else if(auto team=teamOf(player)){++shotsByTeam[team];++botProjectiles;}
                if(previous)previous(id,weapon,shot,pose,player);
            };
        }
        auto readShots=[&](const SoldierPlayerOwner& who){
            for(const auto& [id,gun]:g->weapons.weapons){
                auto shots=who.shotsFired(gun);
                if(!shots)continue;
                (gun.handheld?botHands:botStations)[id]+=shots;
            }
        };
        auto reportShots=[&](){
            if(g->bots)for(size_t slot=0;slot<g->bots->botCount();++slot)readShots(g->bots->bot(slot));
            std::cout<<"HIT_FRAMES "<<hitFrames<<std::endl;
            std::cout<<"CONTACT bot_hand="<<botProjectiles<<" axis="<<shotsByTeam[1]<<" allied="<<shotsByTeam[2]
                     <<" bot_kills="<<botKills<<" axis="<<killsByTeam[1]<<" allied="<<killsByTeam[2]
                     <<" muzzle="<<muzzleEvents<<" impact="<<impactEvents<<std::endl;
            for(auto* group:{&localHands,&botHands,&botStations}){
                uint64_t total=0;for(const auto& [id,n]:*group)total+=n;
                std::cout<<"FIRE_AUDIT "<<(group==&localHands?"player":group==&botHands?"bot_foot":"bot_vehicle")<<" "<<total;
                for(const auto& [id,n]:*group)std::cout<<" "<<id<<"="<<n;
                std::cout<<std::endl;
            }
        };
        const bool replaySpawn=std::getenv("OB42_REDEPLOY");
        int drawEvery=90;
        if(auto v=std::getenv("OB42_DRAW_EVERY"))drawEvery=std::max(1,std::atoi(v));
        std::cout<<"SCENARIO bots="<<count<<" mode="<<mode<<" steps="<<limit<<" drawEvery="<<drawEvery<<std::endl;
        for(int i=0;i<limit;i++){
            frameIndex=i;
            if(g->world->playerState().alive){++played;keys.forward=stationary?0:1;}
            else if(replaySpawn&&i%30==0&&g->world->conquestState()->playing()){
                for(auto& p:g->world->spawnMenuGroups())
                    if(p.team==int(f.team)&&p.active&&g->world->chooseSpawnGroup(p.id)){ui.spawn.close();break;}
            }
            if(!entryTarget.empty()&&played==5){
                bool found=false;
                for(size_t j=0;j<g->world->modelCount();++j){
                    if(g->world->modelRemoved(j)||g->world->modelDefinition(j).name!=entryTarget)continue;
                    auto& graph=g->world->dynamics(j).graph;
                    auto entry=testEntryDoor(graph);demand(bool(entry),"No real entry");
                    auto positions=vehiclePositions(graph);
                    demand(!positions.empty()&&!positions.front().cameras.empty(),"No station camera");
                    g->soldier->state().object.setPhysicsPosition(graph.nodes.at(*entry)->object.worldPosition());
                    keys.forward=0;keys.pressed=Controls::Use;found=true;break;
                }
                demand(found,"Entry test target not placed");
            }
            if(!entryTarget.empty()&&played==12){
                demand(g->world->driving()&&g->world->modelDefinition(*g->world->drivenModel()).name==entryTarget,"Station entry failed");
                draw();entered=true;
                std::cout<<"ENTERED "<<entryTarget<<" camera=ok"<<std::endl;
            }
            if(fireTest&&entered&&!exited){
                keys.forward=0;keys.held=0;
                if(listener&&played==30){listener->phase=1;g->world->selectCamera(VehicleCameraCommand::Chase);}
                if(listener&&played==38){listener->phase=2;g->world->selectCamera(VehicleCameraCommand::Cockpit);}
                if(played==13&&std::string(fireTest)=="second")keys.pressed=Controls::Seat;
                if(played>=14&&played<22)keys.dy=-2;
                if(played>=24&&played<46)keys.held=std::string(fireTest)=="alt"?Controls::Alt:Controls::Fire;
            }
            if(!entryTarget.empty()&&played>=47&&played%15==2&&!exited)keys.pressed=Controls::Use;
            if(!entryTarget.empty()&&played>47&&!g->world->driving()&&!exited){
                exited=true;std::cout<<"EXITED "<<entryTarget<<" tick="<<i<<std::endl;
            }
            if(flagAudit&&played>0){
                const auto& p=g->world->playerState();
                const auto& state=*g->world->conquestState();
                if(played==5||played==18){
                    const auto& target=g->conquest.bases.at(bases.at(played==5?3-p.team:p.team));
                    g->soldier->state().object.setPhysicsPosition(target.position+V3{.6f,.35f,0});
                }
                if(played==8){demand(state.flagCarriedBy(p.id)==3-p.team,"Live flag pickup failed");draw();}
                if(played==22){
                    demand(!state.flagCarriedBy(p.id)&&state.teamScores()[p.team]==1,"Live flag score failed");draw();
                    std::cout<<"CTF verified team="<<p.team<<" bases="<<state.flags().size()<<" points=1"<<std::endl;
                }
            }
            if(mounted&&played==1){
                demand(g->world->driving()&&g->soldier->seated(),"Vehicle spawn did not occupy a station");
                entered=true;
                std::cout<<"ENTERED "<<g->world->modelDefinition(*g->world->drivenModel()).name
                    <<" seat="<<*g->world->seatNumber()<<std::endl;
                draw();
            }
            if(mounted&&played>=42&&played%10==2&&!exited)keys.pressed|=Controls::Use;
            if(respawn&&deathTick<0&&played>=20&&g->bots&&g->world->playerState().alive){
                for(size_t b=0;b<g->bots->botCount();++b){
                    auto& enemy=g->bots->bot(b).player;
                    if(enemy.team==int(f.team)||!enemy.alive)continue;
                    if(auto* source=g->soldier->soldierTemplate())
                        std::cout<<"ACTOR_DEATH player "<<source->name<<" frame="<<played<<std::endl;
                    g->world->damageSoldier(*g->soldier,100000.f,g->soldier->state().object.worldPosition(),
                        {enemy.id,false,false,{}});
                    demand(!g->world->playerState().alive&&deathVisible(),"Missing local death message");
                    std::cout<<"DEATH tick="<<i<<" yellow=1 feed="<<ui.feed.killMessages().size()<<std::endl;
                    deathTick=i;keys={};break;
                }
            }
            if(waveSetting&&i==waveTick){
                // Only the standalone test can inject damage. All subsequent
                // cleanup, timers, kit selection, movement and entry are live.
                unsigned mountedDeaths=0;
                for(size_t slot=0;slot<g->bots->botCount();++slot){
                    auto& owner=g->bots->bot(slot);
                    auto* actor=owner.soldier();
                    if(!owner.player.alive||!actor||actor->dead())continue;
                    const bool wasSeated=actor->seated();
                    if(auto* source=actor->soldierTemplate())
                        std::cout<<"ACTOR_DEATH bot "<<source->name<<" frame="<<played<<std::endl;
                    actor->damageAt(100000.f,actor->state().object.worldPosition());
                    if(!owner.player.alive){waveLosses.insert(slot);mountedDeaths+=wasSeated;}
                }
                std::cout<<"WAVE begin="<<i<<" losses="<<waveLosses.size()
                         <<" seated="<<mountedDeaths<<std::endl;
                demand(!waveLosses.empty(),"Wave test produced no real casualties");
            }
            if(combatAudit){
                keys.held=0;
                if(g->world->playerState().alive&&!g->world->driving()){
                    auto& owner=g->world->localPlayerOwner();
                    auto* inv=owner.hand.inventory.get();
                    if(inv&&inv->selectedItem()){
                        if(played==2){
                            std::cout<<"KIT_LOAD "<<inv->kit()->name<<" active="<<inv->selectedIndex();
                            for(auto& [n,item]:inv->items())std::cout<<" "<<n<<":"<<item->firearms().definition().name;
                            std::cout<<std::endl;
                        }
                        if(fireSlot&&played==10)
                            inv->select(std::stoi(fireSlot),0,g->world->frames()/30.);
                        const unsigned elapsed=cycleWeapons?played%165:played;
                        if(cycleWeapons&&!elapsed)keys.pressed|=Controls::Next;
                        if(elapsed==33||elapsed==145||(remoteSequence&&(elapsed==113||elapsed==192||elapsed==240))){
                            const auto& gun=inv->selectedItem()->firearms();
                            std::cout<<"HAND "<<played<<" "<<inv->itemName()<<" rounds="<<gun.ammo()<<" serial="<<gun.fireSerial()<<" binding="<<gun.definition().input<<std::endl;
                        }
                        if(const auto* target=std::getenv("OB42_TOOL_TARGET")){
                            if(played==30&&!std::strcmp(target,"self"))g->soldier->damage(20);
                            if(played==30||played==145){
                                auto& w=*g->world;
                                std::cout<<"TOOL "<<played<<" hp="<<g->soldier->obstacleArmor()->hitpoints;
                                for(size_t j=0;j<w.modelCount();++j)if(!w.modelRemoved(j)&&!w.modelDestroyed(j)&&w.modelDefinition(j).name==target){
                                    auto& vehicle=w.dynamics(j);
                                    auto* hull=vehicle.armorFor(0);if(!hull)continue;
                                    if(played==30){
                                        const auto center=w.modelWorld(j,0).columns[3].xyz;
                                        auto pose=g->soldier->state().object.worldTransform();
                                        pose.columns[3].xyz=center+V3{2.15f,.6f,0};
                                        g->soldier->relocateLiving(pose);
                                        w.damageVehicle(vehicle,0,hull->hitpoints*.22f,center,{});
                                    }
                                    std::cout<<" vehicle="<<j<<" hull="<<hull->hitpoints;break;
                                }
                                std::cout<<std::endl;
                            }
                        }
                        if(remoteSequence){
                            if(elapsed==125)keys.held=keys.pressed=Controls::Alt;
                            if(elapsed==39||elapsed==209)keys.held=keys.pressed=Controls::Fire;
                        }else if(useTrigger&&elapsed>=36&&elapsed<triggerEnd&&(elapsed-36)%17<13)
                            keys.held=std::getenv("OB42_ALT_TRIGGER")?Controls::Alt:Controls::Fire;
                        if(std::getenv("OB42_AIM_FLOOR")&&played>=10&&played<22)keys.dy=18;
                    }
                }
            }
            auto animation=g->startFrame(1./30,keys);ui.update(1.f/30);ui.feed.advance(1.f/30);
            if(waveSetting&&i>waveTick)for(size_t slot:waveLosses){
                const auto& owner=g->bots->bot(slot);
                auto* object=owner.controlledObject();
                if(!owner.player.alive||!object)continue;
                if(waveReturned.insert(slot).second)lastReturn=i;
                if(!owner.soldier()||!owner.soldier()->seated())continue;
                auto model=g->world->modelForObject(*object);
                if(!model)continue;
                auto& root=*g->world->dynamics(*model).graph.nodes.front();
                if(object!=&root.object||!root.mobile)continue;
                waveDrivers.insert(slot);
                const auto vehicle=g->bots->auditBotController(slot).currentEquipment;
                const auto position=object->worldPosition();
                auto [start,fresh]=firstBoard.try_emplace(slot,vehicle,position);
                if(!fresh&&start->second.first!=vehicle)start->second={vehicle,position};
                if(simd_length(position-start->second.second)>12.f)waveDeparted.insert(slot);
            }
            if(mounted&&entered&&!exited&&!g->world->driving()&&g->world->playerState().alive&&!g->soldier->seated()){
                exited=true;std::cout<<"EXITED tick="<<i<<std::endl;
            }
            if(respawn&&deathTick>=0&&respawnTick<0){
                if(g->world->playerState().alive){
                    demand(!deathVisible(),"Local death message survived respawn");
                    std::cout<<"RESPAWN tick="<<i<<" yellow=0"<<std::endl;
                    respawnTick=i;
                }else{
                    demand(deathVisible(),"Local death message vanished while dead");
                    if((i-deathTick)%30==0)
                        for(const auto& p:g->world->spawnMenuGroups())if(p.team==int(f.team)&&p.active&&g->world->chooseSpawnGroup(p.id)){ui.spawn.close();break;}
                }
            }
            if(g->bots){
                auto alive=g->botLives();peakBots=std::max(peakBots,alive);
                if(alive&&firstSpawn==0)firstSpawn=i;
                for(size_t b=0;b<g->bots->botCount();b++){
                    auto& bot=g->bots->bot(b);
                    if(!bot.player.alive||!bot.controlledObject())continue;
                    auto p=bot.controlledObject()->worldPosition();
                    if(extended&&!g->conquest.points.empty()){
                        auto goal=g->conquest.points.back().position;
                        float distance=std::hypot(p.x-goal.x,p.z-goal.z);
                        auto [initial,added]=firstDistance.emplace(bot.player.id,distance);
                        auto& best=progress.at(bot.player.team);
                        best=std::max(best,initial->second-distance);
                        const auto side=bot.player.team;
                        nearest.at(side)=std::min(nearest.at(side),distance);
                        if(auto vehicle=g->world->modelForObject(*bot.controlledObject())){
                            auto& drive=drivingProgress.at(side);
                            drive=std::max(drive,initial->second-distance);
                            if(i%900==899)std::cout<<"RACER "<<i+1<<" team="<<side<<" bot="<<bot.player.id<<" x="<<p.x<<" z="<<p.z
                                <<" name="<<g->world->modelDefinition(*vehicle).name<<" distance="<<distance<<"\n";
                        }
                    }
                    if(extended&&i%10==0){
                        if(auto model=g->world->modelForObject(*bot.controlledObject())){
                            auto& name=g->world->modelDefinition(*model).name;
                            if(vehicles.emplace(bot.player.id,name).second)
                                std::cout<<"OCCUPIED "<<name<<" bot="<<bot.player.id<<" tick="<<g->world->frames()<<std::endl;
                        }
                    }
                    auto [pos,added]=start.emplace(bot.player.id,p);
                    if(!added&&simd_length(p-pos->second)>.75f)moved.insert(bot.player.id);
                }
                activeBots=moved.size();
            }
            if(motionAudit){
                auto& world=*g->world;
                for(size_t j=0;j<world.modelCount();++j)if(!world.modelRemoved(j)&&checkedModels.insert(j).second){
                    const auto& model=world.modelDefinition(j);
                    for(size_t n=0;n<model.nodes.size();++n)sampleMotion(model.nodes,n,g->vehicles.meshes);
                    for(const auto& alt:model.destroyedRender)
                        for(size_t n=0;n<alt.nodes.size();++n)sampleMotion(alt.nodes,n,g->vehicles.meshes);
                }
                if(played==5||played==35){
                    uint64_t pool=0x73000000;
                    for(const auto& [id,p]:g->weapons.projectiles){
                        if(p.invisible||!std::any_of(p.model.nodes.begin(),p.model.nodes.end(),[](const auto& node){
                            return node.properties.count("setcontinousrotationspeed")||node.properties.count("setanimationstate");}))continue;
                        auto owner=std::find_if(g->weapons.weapons.begin(),g->weapons.weapons.end(),[&projectile=id](auto& gun){
                            return canonical(gun.second.projectile)==projectile;});
                        if(owner==g->weapons.weapons.end())continue;
                        ++pool;
                        auto& simulation=world.weaponProjectiles();
                        const auto count=p.networkableInfo.empty()?0:simulation.prepareWeaponPool(pool,owner->second);
                        VehicleWeaponShot shot;shot.weapon=owner->first;shot.projectile=id;
                        shot.world.columns[3].xyz=g->soldier->state().object.worldPosition()+V3{float(pool%16)*4,70,8};
                        const double now=world.frames()/30.;
                        auto fire=[&,definition=&p]{
                            return simulation.spawn(*definition,shot,&g->soldier->state().object,now,now,pool,
                                                    world.localPlayerOwner().player.id);
                        };
                        // Cycle through the remaining pool so the second measured
                        // launch actually reuses the same body, even for large magazines.
                        if(played==35)for(size_t i=1;i<count;++i)
                            demand(simulation.resetProjectile(fire()),"Missing intermediate pool slot");
                        const auto key=fire();
                        if(count){
                            if(played==5)firstPooledShot.emplace(pool,key);
                            else demand(firstPooledShot.at(pool)==key,"Weapon did not reuse its first slot");
                        }
                        for(auto& v:world.projectileVisuals())if(v.owner==key){
                            if(count&&played==35)demand(v.activation==2,"Pool failed to advance activation");
                            demand(v.ageTicks==0,"Reused projectile animation clock");launches[key]=v;
                        }
                        demand(launches.count(key),"Launched projectile has no visual");
                    }
                }
                if(played==16||played==46){
                    for(const auto& v:world.projectileVisuals())if(launches.count(v.owner)){
                        auto& before=launches.at(v.owner);
                        demand(v.ageTicks>0&&v.activation==before.activation,"Projectile presentation clock stalled");
                        const auto& model=v.variant?*v.variant:g->weapons.projectiles.at(v.projectile).model;
                        for(size_t n=1;n<model.nodes.size();++n)if(model.nodes[n].properties.count("setcontinousrotationspeed")){
                            float delta=0;
                            for(int axis=0;axis<3;++axis)delta+=simd_length(v.localPose(n,model).columns[axis].xyz-before.localPose(n,model).columns[axis].xyz);
                            std::cout<<"ROTATION "<<v.projectile<<" delta="<<delta<<std::endl;
                        }
                        std::cout<<"LAUNCH "<<v.projectile<<" age="<<v.ageTicks<<" activation="<<v.activation<<std::endl;
                        world.weaponProjectiles().resetProjectile(v.owner);launches.erase(v.owner);
                    }
                    demand(launches.empty(),"Test shot vanished in clear space");
                }
            }
            if(traceVehicles&&i%std::max(1,std::atoi(traceVehicles))==0){
                auto& world=*g->world;
                for(size_t n=0;n<world.modelCount();++n){
                    if(world.modelRemoved(n))continue;
                    const auto& model=world.modelDefinition(n);auto pose=world.modelWorld(n,0);
                    const auto p=pose.columns[3].xyz,d=pose.columns[2].xyz;float rpm=0;
                    for(size_t j=0;j<model.nodes.size();++j)if(model.nodes[j].type=="engine"){
                        auto state=world.dynamics(n).engineState(j);
                        if(std::abs(state.rpm)>std::abs(rpm))rpm=state.rpm;
                    }
                    std::cout<<"VEHICLE "<<world.frames()<<" "<<n<<" "<<model.name<<" "<<p.x<<" "<<p.y<<" "<<p.z
                             <<" "<<d.x<<" "<<d.y<<" "<<d.z<<" "<<rpm<<" "<<world.modelDestroyed(n)<<" "<<model.spawner<<"\n";
                }
            }
            if(extended&&i%300==299)std::cout<<"TRAVEL step="<<i+1<<" team1="<<progress[1]<<" team2="<<progress[2]
                <<" driving="<<drivingProgress[1]<<"/"<<drivingProgress[2]<<" nearest="<<nearest[1]<<"/"<<nearest[2]
                <<" moved="<<moved.size()<<" occupied="<<vehicles.size()<<std::endl;
            const bool capture=captureFrames.erase(played)>0;
            if(capture||(i%drawEvery)==0||played==35||(fireTest&&entered&&!exited)){
                auto camera=g->camera;
                auto hands=g->handsVisible;
                if(capture&&combatView){g->camera=*combatView;g->handsVisible=false;}
                render.render(display.w,display.h,1.f/30,std::move(animation));
                if(capture&&combatView){g->camera=camera;g->handsVisible=hands;}
                else ui.paint(paint);
                glFinish();
                if(capture)saveFrame("combat"+std::to_string(played));
                if(combatAudit&&g->world->localHitIndicationTime>0)++hitFrames;
                remoteDraws+=render.attachmentDraws[2];mountedDraws+=render.attachmentDraws[3];
                for(auto& t:render.visibleTracers())if(t.first&&launched.count(t.id))
                    displayed.insert(t.id);
            }
            animation.join();
            if(g->bots&&behaviorTrace.enabled()){
                if(i%15==14)behaviorTrace.observe(*g,i+1);
                behaviorTrace.observeSteering(*g,i+1);
            }
            if(soundCheck){
                soundCheck->update(1.f/30);
                float pcm[3200]{},peak=0;
                for(auto& v:soundCheck->checkVoices())if(emitted.count(v.owner)||std::getenv("OB42_SCENE_VOICES")){
                    if(fullSoundTrace||sampled[v.performance+":"+v.recording+":"+std::to_string(v.owner)]++<4)
                        std::cout<<"VOICE "<<played<<" "<<v.owner<<" "<<v.performance<<" "<<v.patch<<" "<<v.recording
                                 <<" gain="<<std::max(std::abs(v.left),std::abs(v.right))<<" cursor="<<v.cursor<<" loop="<<v.loop<<"\n";
                }
                soundCheck->checkBlock(pcm,1600,48000);
                for(float v:pcm){
                    demand(std::isfinite(v),"Nonfinite mixed audio");
                    peak=std::max(peak,std::abs(v));
                }
                if(fullSoundTrace||(played>30&&played<330))std::cout<<"MIX "<<played<<" peak="<<peak<<" particles="
                    <<(g->particles?g->particles->activeParticles():0)<<" applied="<<g->active.size()<<"\n";
            }
            g->finish(1.f/30);
            if(soundCheck&&waveSetting&&g->particles&&(i==waveTick+6||i==waveTick+370)){
                std::map<std::string,unsigned> models;
                for(const auto& mesh:g->particles->meshes())++models[mesh.mesh];
                for(const auto& [name,count]:models)std::cout<<"WAVE_MESH "<<i<<" "<<name<<" "<<count<<"\n";
            }
            if(soundCheck&&i%12==0&&std::getenv("OB42_ATTACHMENT_AUDIT")){
                for(const auto& [id,fx]:g->attachedEffects)if(fx.running&&g->particles->hasSource(id))
                    std::cout<<"ATTACH "<<i<<" "<<id<<" "<<fx.model<<" "<<fx.node<<" "<<fx.source.effect<<" "<<fx.source.engineControlled<<"\n";
            }
            // A scheduled casualty wave can outlast the local respawn check.
            if(!extended&&!waveSetting&&(!(mounted||!entryTarget.empty())||exited)&&(!respawn||respawnTick>=0)&&played>=60&&(!g->bots||(activeBots>0&&i>=int(firstSpawn)+120)))break;
        }
        behaviorTrace.finish();
        if(combatAudit)reportShots();
        if(waveSetting){
            std::cout<<"WAVE losses="<<waveLosses.size()<<" returned="<<waveReturned.size()
                     <<" lastDelay="<<(lastReturn-waveTick)/30.f
                     <<" drivers="<<waveDrivers.size()<<" traveled12m="<<waveDeparted.size()<<std::endl;
            demand(!waveLosses.empty()&&waveReturned==waveLosses,"Wave lost one or more eligible bots");
        }
        if(g->bots&&std::getenv("OB42_BEHAVIOR_TRACE")){
            const auto& timing=g->bots->auditBotRuntime().planStats;
            const auto& work=g->workers.stats[size_t(FrameWorkers::Stage::Plans)];
            const auto percentile=[&](unsigned percentage){
                uint64_t total=0;
                for(size_t n=0;n<timing.duration.size();++n){
                    total+=timing.duration[n];
                    if(total*100>=timing.frames*percentage)return .25*(n+1);
                }
                return 0.;
            };
            std::cout<<"PLAN_WORK frames="<<timing.frames<<" eligible="<<timing.eligible
                     <<" updated="<<timing.updated<<" prepared="<<timing.prepared<<" maxWait="<<timing.longestWait
                     <<" late="<<timing.late<<" ms="<<timing.elapsed*1000/std::max<uint64_t>(1,timing.frames)
                     <<" prepMs="<<timing.preparation*1000/std::max<uint64_t>(1,timing.frames)
                     <<" p95Ms="<<percentile(95)<<" p99Ms="<<percentile(99)<<" reads="<<timing.budgetReads
                     <<" batches="<<work.batches<<" multi="<<work.sharedBatches<<" offloaded="<<work.offloaded
                     <<" cores="<<work.peakCores<<" waitMs="<<work.waitNs*1e-6/std::max<uint64_t>(1,timing.frames)<<" gaps=";
            for(auto count:timing.gaps)std::cout<<count<<"/";
            std::cout<<std::endl;
            auto s=g->bots->teamTactics().statistics();
            std::cout<<"DRIVERS offers="<<s.offers<<" redirected="<<s.changedGroup<<" foot="<<s.onFoot
                     <<" boarded="<<s.assignedDriver<<" expired="<<s.expired
                     <<" transferTimeout="<<s.abortedTransfers<<std::endl;
            const auto mesh=g->bots->teamTactics().meshTotals();
            std::cout<<"NAV_LIVE lanes="<<mesh.workers<<" profiles="<<mesh.layers<<" ready="<<mesh.ready
                     <<" empty="<<mesh.empty<<" budget="<<mesh.skipped<<" errors="<<mesh.errors
                     <<" tiles="<<mesh.tiles<<" polys="<<mesh.polygons<<" bytes="<<mesh.bytes
                     <<" buildSumMs="<<mesh.bakeUs*.001<<" queries="<<mesh.queries<<" queryMs="<<mesh.queryUs*.001<<std::endl;
            auto printMesh=[](const char* role,const auto& m){
                std::cout<<"NAV_ROLE "<<role<<" requested="<<m.submitted<<" stale="<<m.stale<<" complete="<<m.complete
                    <<" noStart="<<m.noStart<<" noGoal="<<m.noGoal<<" partial="<<m.partial
                    <<" exhausted="<<m.exhausted<<" mask="<<m.maskConflict<<" projected="<<m.projected
                    <<" checked="<<m.checked<<" adopted="<<m.adopted<<" orders="<<m.orders
                    <<" changed="<<m.changed<<" switched="<<m.switched<<" unavailable="<<m.unavailable
                    <<" displaced="<<m.displaced<<" expired="<<m.expired<<" segment="<<m.segment<<" layerTargets="<<m.layerTargets<<std::endl;
            };
            printMesh("foot",s.footMesh);printMesh("driver",s.roadMesh);
            std::cout<<"ROAD routes="<<s.vehicleRoutes<<" segments="<<s.vehicleSegments
                     <<" replans="<<s.replans<<" approvedApproaches="<<s.validatedApproaches
                     <<" unavailableApproaches="<<s.unavailableApproaches<<std::endl;
            std::cout<<"CONTEXT samples="<<s.contexts<<" incoming="<<s.underFire<<" heard="<<s.heard
                     <<" probes="<<s.coverChecks<<" screen="<<s.screened<<" inRange="<<s.inRange
                     <<" congestion="<<s.trafficAware<<" supported="<<s.supported<<std::endl;
            std::cout<<"AIRCREW offered="<<s.crewOffered<<" boarded="<<s.crewBoarded
                     <<" formerPilots="<<s.crewReassigned<<std::endl;
            std::cout<<"TRAFFIC encounters="<<s.encounters<<" grants="<<s.queueMoves<<" rejectedArcs="<<s.failedArcs<<" disengaged="<<s.disengaged<<" simultaneous="<<s.parallelMoves<<" slides="<<s.slides<<" remote="<<s.remote<<" multiple="<<s.multiple
                     <<" pass="<<s.passes<<" push="<<s.pushes<<" clear="<<s.cleared<<std::endl;
            std::cout<<"TEAM_BIND updates="<<s.updates<<" online="<<s.online<<" points="<<s.points
                     <<" areas="<<s.areas<<" links="<<s.links<<" alive="<<s.alive<<" eligible="<<s.eligible
                     <<" walking="<<s.walking<<" review="<<s.review<<std::endl;
            std::cout<<"TEAM_TACTICS considered="<<s.considered<<" issued="<<s.issued<<" redirected="<<s.redirected
                     <<" approaches="<<s.approaches<<" holds="<<s.holds<<" reinforced="<<s.reinforced
                     <<" relieved="<<s.relieved<<" perimeter="<<s.perimeter
                     <<" recoveries="<<s.recoveries<<" abandoned="<<s.abandoned<<" claims="<<s.reservations
                     <<" conflicts="<<s.conflicts<<" routed="<<s.routed<<" clear="<<s.clear
                     <<" beached="<<s.beached<<" unload="<<s.unload<<" ashore="<<s.ashore
                     <<" taxi="<<s.taxi<<" armour="<<s.armoured<<" water="<<s.approachesByWater<<" committed="<<s.retainedLandings
                     <<" exits="<<s.exits<<" hops="<<s.hops<<" bounds="<<s.bounds<<" staged="<<s.staged<<" yielding="<<s.yielding<<" probes="<<s.probes<<" escaped="<<s.escaped<<" reverse="<<s.reverse
                     <<" targeted="<<s.targeted<<" steps="<<s.steps<<" banks="<<s.banks<<" detours="<<s.detours<<" waiting="<<s.waiting<<" links="<<s.linksVisited<<std::endl;
        }
        draw();
        if(limit>=1000)demand(played!=0,"No deployment");
        if(limit>=1000&&match.versusAI)demand(peakBots&&activeBots,"No AI movement");
        if(respawn)demand(respawnTick>deathTick&&deathTick>=0,"No complete respawn");
        if(fireTest){
            g->world->mountedShot=observeShot;
            std::cout<<"TRACER_PLAY "<<entryTarget<<" mode="<<fireTest<<" launched="<<launched.size()<<" seen="<<displayed.size()<<std::endl;
            demand(!displayed.empty(),"No mounted tracers in the hosted match");
        }
        if(listener){
            std::cout<<"LISTENER "<<entryTarget<<" local="<<listener->local.size()<<" spatial="<<listener->spatial.size()
                     <<" restored="<<listener->restored.size()<<" shots="<<listener->attachedShots
                     <<" unexpected="<<listener->unexpected<<std::endl;
            demand(!listener->local.empty()&&listener->local==listener->restored&&listener->attachedShots&&!listener->unexpected,
                   "Weapon listener routing did not follow the camera");
        }
        if(mounted)demand(entered&&exited,"No complete mounted spawn and exit");
        if(!entryTarget.empty())demand(entered&&exited,"Could not enter and leave station");
        std::cout<<"DRAWN remote="<<remoteDraws<<" mounted="<<mountedDraws<<std::endl;
        std::cout<<"PASS "<<game<<" "<<map<<" "<<mode<<" models="<<g->world->modelCount()<<" bots="<<peakBots<<" moved="<<activeBots
            <<" played="<<played<<" ticks="<<g->world->frames()<<" script="<<match.levelScript()<<std::endl;
    }catch(const std::exception& e){
        std::cerr<<"FAIL "<<argv[3]<<" "<<argv[4]<<" phase="<<phase<<" step="<<frameIndex<<" "<<e.what()<<std::endl;return 1;
    }
}
