// SPDX-License-Identifier: GPL-3.0-or-later
#include "front.hpp"
#include "game_ui.hpp"
#include "camera.hpp"
#include "soldier_kit_world.hpp"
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
            std::cout<<"CONTROL_VALUES_OK accepted=7 rejected=7 torque=2"<<std::endl;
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
            for(const auto& root:f.mod.searchRoots())std::cout<<"ROOT "<<root<<std::endl;
            for(const auto& path:{f.mod.mod().music[0],f.mod.mod().music[1],std::string("Movies/Background.bik")}){
                auto resolved=f.mod.resolveFile(path);
                std::cout<<"MEDIA "<<path<<" lookup="<<resolved<<" active="<<modMedia(f.mod,path,path=="Movies/Background.bik")<<std::endl;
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
        f.go(single?Page::InstantBattle:Page::CreateGame);f.refresh();
        for(auto& l:f.levels)std::cout<<"AVAILABLE "<<l.archive.stem().string()<<" "<<l.available[1]<<"/"<<l.available[2]<<"\n";
        if(map=="list")return 0;
        auto it=std::find_if(f.levels.begin(),f.levels.end(),[&](auto& l){return canonical(l.archive.stem().string())==map;});
        demand(it!=f.levels.end(),"Map unavailable");
        f.selected=f.focus=it-f.levels.begin();
        if(!single)f.rotation.push_back(f.selected);
        f.action(single?"Skirmish/StartSkirmish":"Host/Lan/HostLanGame");
        f.refresh();
        auto match=*f.settings;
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
            unsigned count=0,bad=0;
            for(const auto& [team,slots]:g->kits.teams)for(const auto& [slot,k]:slots){
                ++count;const auto id=canonical(k.objectTemplate);auto pos=g->inventory.kits.find(id);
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
            demand(!bad,"Invalid roster entry");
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
        phase="renderer";Renderer render(*g,[](int){});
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
        #include "field_test.inc"
        if(argc>6&&std::string(argv[6]).rfind("pickup=",0)==0){
            auto& w=*g->world;
            auto target=canonical(std::string(argv[6]).substr(7));
            auto tick=[&](int pressed=0){
                keys={};keys.pressed=pressed;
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
        const bool stationary=std::getenv("OB42_IDLE");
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
                    actor->damageAt(100000.f,actor->state().object.worldPosition());
                    if(!owner.player.alive){waveLosses.insert(slot);mountedDeaths+=wasSeated;}
                }
                std::cout<<"WAVE begin="<<i<<" losses="<<waveLosses.size()
                         <<" seated="<<mountedDeaths<<std::endl;
                demand(!waveLosses.empty(),"Wave test produced no real casualties");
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
            if(extended&&i%300==299)std::cout<<"TRAVEL step="<<i+1<<" team1="<<progress[1]<<" team2="<<progress[2]
                <<" driving="<<drivingProgress[1]<<"/"<<drivingProgress[2]<<" nearest="<<nearest[1]<<"/"<<nearest[2]
                <<" moved="<<moved.size()<<" occupied="<<vehicles.size()<<std::endl;
            if((i%drawEvery)==0||played==35||(fireTest&&entered&&!exited)){
                render.render(display.w,display.h,1.f/30,std::move(animation));ui.paint(paint);glFinish();
                remoteDraws+=render.attachmentDraws[2];mountedDraws+=render.attachmentDraws[3];
                for(auto& t:render.visibleTracers())if(t.first&&launched.count(t.id))
                    displayed.insert(t.id);
            }
            animation.join();
            if(g->bots&&behaviorTrace.enabled()){
                if(i%15==14)behaviorTrace.observe(*g,i+1);
                behaviorTrace.observeSteering(*g,i+1);
            }
            g->finish(1.f/30);
            // A scheduled casualty wave can outlast the local respawn check.
            if(!extended&&!waveSetting&&(!(mounted||!entryTarget.empty())||exited)&&(!respawn||respawnTick>=0)&&played>=60&&(!g->bots||(activeBots>0&&i>=int(firstSpawn)+120)))break;
        }
        behaviorTrace.finish();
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
