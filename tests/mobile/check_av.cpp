// SPDX-License-Identifier: GPL-3.0-or-later
// Reproducible checks driven by the installed game archives, on Android only.
#include "front.hpp"
#include "game_ui.hpp"
#define OPENBF42_AV_TEST
#include "audio.hpp"
#include "camera.hpp"
#include "sound_script_path.hpp"
#include "vehicle_weapon_audio.hpp"
#include "vehicle_entry.hpp"
#include <fstream>
#include <iostream>
#include <sstream>
#include <unordered_set>
using namespace mobile;
namespace fs=std::filesystem;

static void snapshot(const Display& d,const fs::path& file){
    std::vector<uint8_t> pixels(size_t(d.w)*d.h*4);
    glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    for(size_t n=0;n<pixels.size();n+=4)std::swap(pixels[n],pixels[n+2]);
    uint32_t header[]={uint32_t(54+pixels.size()),0,54,40,unsigned(d.w),unsigned(d.h),0x200001,0,0,0,0,0,0};
    std::ofstream stream(file,std::ios::binary);
    stream.write("BM",2).write((char*)header,sizeof(header)).write((char*)pixels.data(),pixels.size());
    demand(bool(stream),"Cannot write snapshot");
}
static void checkRates(Front& f){
    auto path=gameModFile(f.mod.mod().directory,"Archives/Sound.rfa");
    Archive sound(path);
    std::map<std::string,std::set<std::string>> recordings;
    for(const auto& file:sound.entries()){
        auto key=canonical(file.name);
        if(key.rfind("sound/",0)!=0||fs::path(key).extension()!=".wav")continue;
        auto slash=key.find('/',6);if(slash==std::string::npos)continue;
        recordings[key.substr(slash+1)].insert(key.substr(6,slash-6));
    }
    unsigned checked=0,fallback=0,missing=0,wrong=0,silent=0,muted=0;
    for(auto& [stem,folders]:recordings){
        if(stem=="silence.wav"){++muted;continue;}
        GameplaySoundBank bank;
        GameplaySoundPerformance perf;
        auto& layer=perf.patches.emplace_back().layers.emplace_back().sound;
        layer.path="sound/44khz/"+stem;layer.spatial=false;layer.volume=1;
        auto loaded=bank.instantiate(f.files,perf);
        if(loaded.patches.empty()||loaded.patches.front().layers.empty()||!loaded.patches.front().layers.front().sound.sample){std::cout<<"MISSING "<<stem<<"\n";++missing;continue;}
        auto& selected=loaded.patches.front().layers.front().sound;
        const auto& sample=*selected.sample;
        std::string expected=folders.count("44khz")?"44khz":folders.count("22khz")?"22khz":"11khz";
        if(selected.path!="sound/"+expected+"/"+stem){std::cout<<"WRONG "<<selected.path<<"\n";++wrong;}
        ++checked;
        if(expected=="44khz")continue;
        ++fallback;
        bank.performances.emplace("check",std::move(loaded));
        GameplaySoundScene mixer(std::move(bank),[]{return 1u;});
        for(unsigned rate:{44100u,48000u}){
            mixer.reset();GameplaySoundEvent e;e.owner=1;e.performance="check";mixer.event(e);
            std::vector<float> buffer(2048);
            size_t frames=0;float peak=0;
            const auto expectedFrames=size_t(std::ceil(double(sample.mono.size())*rate/sample.rate));
            while(mixer.activeVoices()||!frames){
                std::fill(buffer.begin(),buffer.end(),0.f);
                mixer.update(.07f,matrix_identity_float4x4);
                mixer.mix(buffer.data(),1024,rate);frames+=1024;
                for(auto v:buffer){demand(std::isfinite(v),"Nonfinite audio");peak=std::max(peak,std::abs(v));}
                if(frames>expectedFrames+4096)break;
            }
            if(!(peak>0))++silent;
            demand(frames>=expectedFrames&&frames<=expectedFrames+1024,"Unexpected resampling duration");
            std::cout<<"SAMPLE "<<selected.path<<" hz="<<sample.rate<<" output="<<rate<<" peak="<<peak
                <<" frames="<<frames<<" expected="<<expectedFrames<<"\n";
        }
    }
    std::cout<<"RATES "<<f.mod.mod().id<<" unique="<<recordings.size()<<" checked="<<checked<<" intentionalMute="<<muted<<" fallback="<<fallback<<" missing="<<missing<<" wrong="<<wrong<<" silent="<<silent<<std::endl;
    demand(!wrong&&!missing&&!silent,"Recording test failed");
}
static void checkScripts(Front& f){
    auto& files=f.files;
    std::map<std::string,std::string> scripts;
    for(auto& path:files.names()){
        if(path.rfind("objects/",0)!=0||fs::path(path).extension()!=".con")continue;
        std::istringstream lines(files.text(path));std::string line,kind;
        bool block=false;
        while(std::getline(lines,line)){
            std::istringstream in(line);std::string cmd,arg;in>>cmd>>arg;cmd=canonical(cmd);
            if(cmd=="beginrem")block=true;if(cmd=="endrem")block=false;
            if(block)continue;
            if(cmd=="objecttemplate.create")kind=canonical(arg);
            if(cmd=="objecttemplate.loadsoundscript"&&(kind=="engine"||kind=="firearms"||kind=="handfirearms")&&!arg.empty())
                scripts.emplace(originalSoundScriptPath(path,arg),kind);
        }
    }
    unsigned total=0,heard=0,missing=0,errors=0;
    for(auto& [path,type]:scripts){
        try{
            GameplaySoundBank bank;
            GameplaySoundPerformance input;
            if(!bank.parseObjectTemplate(files,path,input)){std::cout<<"NO_SCRIPT "<<path<<"\n";++missing;continue;}
            auto loaded=bank.instantiate(files,input);
            auto patches=loaded.patches.size();
            for(auto& issue:bank.issues)if(!originalSoundCommandDiagnostic(issue))std::cout<<"NOTE "<<path<<" "<<issue<<"\n";
            if(input.patches.size()!=patches)std::cout<<"SLOTS "<<path<<" "<<input.patches.size()<<"/"<<patches<<"\n";
            bank.performances.emplace(path,std::move(loaded));
            AnimationRandomStream rnd{1};
            GameplaySoundScene mix(std::move(bank),[&]{return rnd.next();});
            float best=0,reload=0;
            for(float distance:{.25f,4.f,30.f,100.f})for(int sample=0;sample<=(type!="engine");++sample){
                if(sample&&patches<=1)continue;
                mix.reset();
                GameplaySoundEvent e;e.owner=10;e.performance=path;e.position={0,0,distance};
                if(type=="engine"){e.controls.engine=.8f;e.controls.speed=10;}
                else e.patches=sample?std::vector<unsigned>{1}:std::vector<unsigned>{0,5};
                mix.event(e);
                for(int i=0;i<18;i++){
                    mix.update(1.f/15,matrix_identity_float4x4);
                    float block[6400]{};mix.mix(block,3200,48000);
                    for(float v:block){demand(std::isfinite(v),"Invalid PCM");auto& peak=sample?reload:best;peak=std::max(peak,std::abs(v));}
                    if((sample?reload:best)>0.001f)break;
                }
            }
            std::cout<<"SOUND "<<type<<" "<<path<<" slots="<<patches<<" peak="<<best<<" reload="<<reload<<"\n";
            ++total;if(best>0)++heard;
        }catch(const std::exception& e){std::cout<<"BAD_SCRIPT "<<path<<" "<<e.what()<<"\n";++errors;}
    }
    std::cout<<"SCRIPTS "<<f.mod.mod().id<<" count="<<total<<" audible="<<heard<<" missing="<<missing<<" errors="<<errors<<std::endl;
}
static unsigned checkSkin(Match& g,Renderer& render,const Display& d){
    unsigned vertices=0;
    auto saved=g.camera;
    for(auto& life:g.bots->soldierLives()){
        auto* actor=life.actor;
        if(!life.body||!life.owner||actor->removed()||actor->dead()||actor->seated()||(actor->state().object.flags&1))continue;
        auto p=actor->state().object.worldPosition();
        g.camera=originalRigidInverse(viewMatrix(p+V3{1,1,3},p));
        if(render.hasActorGpu()){
            std::vector<unsigned char> gpu(size_t(d.w)*d.h*4),cpu(gpu.size());
            render.render(d.w,d.h,0);
            const auto parts=render.actorInstances;
            glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,gpu.data());
            render.enableActorGpu(false);
            render.render(d.w,d.h,0);
            glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,cpu.data());
            render.enableActorGpu(true);
            demand(glGetError()==GL_NO_ERROR&&parts,"Missing GPU actor comparison");
            size_t sum=0,changed=0;
            for(size_t i=0;i<cpu.size();i+=4){
                int error=0;
                for(unsigned j=0;j<3;++j){
                    int delta=std::abs(gpu[i+j]-cpu[i+j]);
                    sum+=delta;error=std::max(error,delta);
                }
                if(error>20)++changed;
            }
            const double pixels=double(d.w)*d.h;
            std::cout<<"SKIN parts="<<parts<<" mean="<<sum/(3*pixels)<<" changed="<<changed/pixels<<std::endl;
            demand(sum/(3*pixels)<2&&changed/pixels<.02,"Actor GPU reference mismatch");
        }else render.render(d.w,d.h,0);
        for(const auto& part:life.body->parts){
            if(!soldierVisualPartVisible(part.definition,false,false,0))continue;
            auto& def=part.definition;
            auto& pose=life.body->body.skeleton();
            auto reference=loadVehicleMesh(g.assets,def.mesh);
            auto skin=decodeTrackSkin(g.assets.read(def.skin));
            auto matches=matchTrackSkin(reference,skin);
            for(size_t i=0;i<reference.parts.size();++i){
                const auto& samples=reference.parts[i].vertices;
                const auto& actual=part.geometry.mesh.parts.at(i).vertices;
                demand(actual.size()==samples.size(),"Skin vertex count changed");
                for(size_t n=0;n<samples.size();++n){
                    auto wanted=samples[n].position;
                    auto idx=matches[i][n];
                    if(idx>=0){
                        auto& weights=skin.vertices.at(idx).influences;
                        wanted=V3{};
                        for(auto w=weights.rbegin();w!=weights.rend();++w){
                            int bone=pose.find(skin.boneNames.at(w->bone));
                            auto point=originalTransformPoint(pose.world.at(bone),w->local);
                            if(weights.size()==1)wanted=point;
                            else for(unsigned k=0;k<3;k++)wanted[k]=std::fma(point[k],w->weight,wanted[k]);
                        }
                    }
                    demand(simd_all(wanted==actual[n].position),"Culled actor showed stale vertices");
                    ++vertices;
                }
            }
        }
        if(vertices>4000)break;
    }
    g.camera=saved;return vertices;
}
static void checkNames(const AnimationStates& states){
    auto linear=states;linear.indexedNames.reset();
    demand(states.indexed(),"No name index on completed animation script");
    unsigned checks=0;
    for(const auto& state:states.states){
        auto flipped=state.name;
        for(char& c:flipped)if(c>='A'&&c<='Z')c+='a'-'A';else if(c>='a'&&c<='z')c-='a'-'A';
        for(const auto& key:{state.name,flipped,state.name+"!"}){
            demand(states.find(key)==linear.find(key),"Indexed/linear state lookup differs");
            ++checks;
        }
    }
    AnimationStates example;
    for(const char* name:{"A/B","a\\b","a/b"})example.states.emplace_back().name=name;
    example.indexNames();
    demand(example.find("a/b")==2&&example.find("A/B")==0,"Case-sensitive names changed");
    example.caseInsensitiveNames=true;
    bool caught=false;
    try{example.indexNames();}catch(const std::exception&){caught=true;}
    demand(caught,"Duplicate name accepted");
    example.states.pop_back();example.indexNames();
    demand(example.find("a/b")==0&&example.find("A\\B")==1,"Animation name treated as a path");
    std::cout<<"NAMES states="<<states.states.size()<<" comparisons="<<checks<<" duplicate=ok"<<std::endl;
}
static void checkClips(Match& game){
    checkNames(game.animations.definitions);
    std::set<std::string> sampled;
    unsigned checks=0;
    for(auto& s:game.animations.definitions.states)for(auto& clip:s.clips){
        auto path=canonical(clip.path);
        if(fs::path(path).extension()!=".baf")path+=".baf";
        if(sampled.size()>=64||!game.assets.contains(path)||!sampled.insert(path).second)continue;
        auto anim=decodeBoneAnimation(game.assets.read(path));
        size_t space=16u<<20;
        anim.prepare(game.body->body.skeleton(),space);
        for(float phase:{.0f,.03125f,.25f,.53f,.87f,.9999f}){
            auto pose=game.body->body.skeleton();
            anim.apply(pose,phase,1,true);
            auto repeated=game.body->body.skeleton();
            anim.apply(repeated,phase,1,true);
            float f=phase*float(anim.frameCount);unsigned lo=unsigned(f)%anim.frameCount,hi=(lo+1)%anim.frameCount;
            for(size_t i=0;i<anim.channels.size();i++){
                int k=pose.find(anim.channels[i].bone);if(k<0)continue;
                simd::float4 a{},b{};
                for(int c=0;c<4;c++){a[c]=anim.value(i,lo,c);b[c]=anim.value(i,hi,c);}
                auto m=skeletonQuaternionMatrix(skeletonSlerp(a,b,f-unsigned(f)));
                for(int c=0;c<3;c++){
                    float x=anim.value(i,lo,c+4),y=anim.value(i,hi,c+4);
                    m.columns[3][c]=x+(y-x)*(f-unsigned(f));
                }
                for(int c=0;c<4;++c){
                    const auto result=pose.bones.at(k).local.columns[c];
                    demand(simd_distance(m.columns[c].xyz,result.xyz)<1.e-6f,"Animation mismatch");
                    demand(simd_all(result==repeated.bones.at(k).local.columns[c]),"Repeated sample changed");
                }
                ++checks;
            }
        }
    }
    std::cout<<"CLIPS assets="<<sampled.size()<<" comparisons="<<checks<<std::endl;
    demand(checks>0,"No animation comparisons");
}
int main(int argc,char** argv){
    if(argc<4)return 2;
    std::string phase="init";
    int frameNo=0;
    try{
        Front f(argv[1],argv[2]);
        std::string test=canonical(argv[3]);
        if(test=="rates"){checkRates(f);return 0;}
        if(test=="scripts"){checkScripts(f);return 0;}
        f.team=argc>5?std::stoi(argv[5]):2;
        const std::string seat=argc>7?canonical(argv[7]):"";
        bool mountedTest=!seat.empty()&&seat!="clips";
        f.go(mountedTest?Page::CreateGame:Page::InstantBattle);f.refresh();
        auto l=std::find_if(f.levels.begin(),f.levels.end(),[&](auto& x){
            return canonical(x.archive.stem().string())==test;
        });
        demand(l!=f.levels.end(),"No map");
        f.selected=f.focus=l-f.levels.begin();
        if(mountedTest)f.rotation.push_back(f.selected);
        f.action(mountedTest?"Host/Lan/HostLanGame":"Skirmish/StartSkirmish");
        Match game(l->archive,f.team,1,mountedTest?0:f.settings->players-1,[](int){},&*f.settings,&f.mod);
        if(seat=="clips"){checkClips(game);return 0;}
        Display d;d.open(nullptr);Renderer scene(game,[](int){});
        auto& w=*game.world;
        unsigned local=0,remote=0,vehicle=0,poses=0,firstFrames=0;
        float maxError=0;
        unsigned checked=0,skinned=0;
        std::map<std::string,std::unique_ptr<HandheldModel>> refs;
        std::set<std::string> recordings;
        int played=0,shots=0;
        const bool trace=mountedTest&&std::getenv("OB42_TRACE_FX");
        const bool traceCheck=trace&&std::getenv("OB42_VALIDATE_TRACE");
        const bool altOnly=trace&&std::getenv("OB42_ALT");
        const bool second=trace&&std::getenv("OB42_SECOND");
        std::set<uint64_t> traced;
        std::map<uint64_t,V3> impacts;
        std::vector<V3> flashes;
        std::map<uint64_t,std::string> sources;
        auto mountedShot=w.mountedShot;
        if(trace&&mountedShot)w.mountedShot=[&](uint64_t id,const auto& def,const auto& shot,const M4& pose,const std::string& parent){
            if(game.tracers.material(shot.projectile))sources[id]=def.name;
            mountedShot(id,def,shot,pose,parent);
        };
        float endpointError=0,flashError=0;
        unsigned compared=0,clipped=0;
        auto action=w.weaponEvent;
        w.weaponEvent=[&](const VehicleWeaponEvent& event){
            using Kind=VehicleWeaponEvent::Kind;
            if(trace&&event.kind==Kind::Impact)impacts[event.owner]=event.world.columns[3].xyz;
            if(trace&&event.kind==Kind::Muzzle&&event.effect.find("muzz")!=std::string::npos)
                flashes.push_back(event.world.columns[3].xyz);
            if(trace&&event.kind!=Kind::MuzzlePose&&event.kind!=Kind::MuzzleMove&&event.kind!=Kind::ProjectileMove&&event.kind!=Kind::WeaponSoundMove){
                auto p=event.world.columns[3].xyz;
                auto name=event.effect;
                if((event.kind==Kind::Impact&&name.empty())||(event.kind==Kind::EndEffect&&(event.materialEffect||event.attackerMaterial!=UINT32_MAX)))
                    name=game.effectSounds.collisionTemplate(event.attackerMaterial,event.targetMaterial,event.effectSelectionAngle);
                std::cout<<"FX "<<played<<" kind="<<int(event.kind)<<" id="<<event.owner<<" name="<<name<<" sounds="<<game.effectSounds.effect(name).size()
                    <<" at="<<p.x<<"/"<<p.y<<"/"<<p.z<<" material="<<event.attackerMaterial<<"/"<<event.targetMaterial<<std::endl;
            }
            if(event.kind==Kind::Muzzle){
                bool bot=(event.owner&(uint64_t(1)<<59))!=0;
                bool mounted=event.emitterParent.kind==WeaponEffectParent::Kind::Vehicle;
                if(mounted)++vehicle;else if(bot)++remote;else ++local;
                if(!bot&&!mounted&&local<=9)std::cout<<"LOCAL "<<event.effect<<"\n";
            }
            if(event.kind==Kind::MuzzlePose&&(event.owner&(uint64_t(1)<<59))){
                ++poses;
                for(auto& life:game.bots->soldierLives()){
                    if(!life.owner||!life.owner->hand.inventory||!life.body)continue;
                    if(AiHostedRound::presentationId(life.owner->hand.presentationOwner)!=(event.owner&~uint64_t(0xffff)))continue;
                    auto* held=life.owner->hand.inventory->selectedItem();if(!held)continue;
                    auto name=canonical(held->definition().name);
                    auto& model=refs[name];if(!model)model=std::make_unique<HandheldModel>(game.assets,game.items.at(name)->definition,game.animations.definitions);
                    const auto& skel=life.body->body.skeleton();
                    model->selectChildVariants(held->childVariantNames());
                    model->update(skel.world.at(skel.find("Bip01 R Hand")));
                    auto node=held->firearms().definition().childEffects.at((event.owner&65535)-1);
                    auto expected=originalMatrixMultiply(node.relative,originalMatrixMultiply(model->root(),life.actor->state().object.worldTransform()));
                    for(int col=0;col<4;col++)maxError=std::max(maxError,simd_distance(expected.columns[col].xyz,event.world.columns[col].xyz));
                    ++checked;break;
                }
            }
            action(event);
        };
        unsigned additive=0,materials=0;size_t peakBurst=0;
        for(auto& [name,parts]:game.particleData.meshMaterials)
            for(auto& p:parts){++materials;additive+=p.additive;}
        std::cout<<"MATERIALS meshes="<<game.particleData.meshes.size()<<" parts="<<materials<<" additive="<<additive<<std::endl;
        auto audio=std::make_shared<Audio>(game);audio->open();
        phase="spawn";
        for(auto& p:w.spawnMenuGroups())if(p.team==f.team&&p.active&&w.chooseSpawnGroup(p.id))break;
        Controls keys;
        int stop=argc>6?std::atoi(argv[6]):240;
        const fs::path dest=argc>4?argv[4]:"";
        for(int i=0;i<stop+1500&&played<stop;++i){
            frameNo=i;phase="player";
            if(w.playerState().alive){
                ++played;
                if(played==10&&mountedTest){
                    size_t i=0;
                    for(;i<w.modelCount();++i)if(w.modelDefinition(i).name==seat&&!w.modelRemoved(i))break;
                    if(i>=w.modelCount()){
                        for(size_t j=0;j<w.modelCount();++j)std::cout<<"MODEL "<<w.modelDefinition(j).name<<std::endl;
                        demand(false,"No test vehicle");
                    }
                    auto& graph=w.dynamics(i).graph;
                    if(trace){
                        for(auto& part:w.modelDefinition(i).nodes)if(part.type=="firearms"){
                            auto& gun=game.weapons.weapons.at(part.name);
                            if(!part.mesh.empty()){
                                auto mesh=game.vehicles.meshes.find(part.mesh);
                                if(mesh!=game.vehicles.meshes.end()){
                                    float front=-INFINITY;
                                    for(auto& subset:mesh->second.parts)for(auto& v:subset.vertices)
                                        front=std::max(front,v.position.z*part.meshScale.z);
                                    for(auto& child:gun.childEffects)if(child.effect.find("muzz")!=std::string::npos){
                                        auto p=child.relative.columns[3].xyz;
                                        std::cout<<"SOCKET "<<part.name<<" mesh="<<part.mesh<<" front="<<front<<" local="<<p.x<<"/"<<p.y<<"/"<<p.z
                                            <<" gap="<<std::abs(p.z-front)<<std::endl;
                                    }
                                }
                            }
                            std::cout<<"GUN "<<part.name<<" model="<<part.source<<" source="<<gun.source
                                <<" projectile="<<gun.projectile<<" tracer="<<gun.tracer<<" sounds="<<gun.soundScripts.size()<<std::endl;
                            for(auto& id:{gun.projectile,gun.tracer})if(game.weapons.projectiles.count(id)){
                                auto& p=game.weapons.projectiles.at(id);
                                std::cout<<"SHOT "<<id<<" end="<<p.endEffect<<" start="<<p.startEffect<<" timed="<<p.onTimeEffect
                                    <<" scale="<<p.tracerScale<<" material="<<p.material<<" visible="<<!p.invisible<<std::endl;
                                for(auto& n:p.model.nodes)if(game.weapons.meshes.count(n.mesh))
                                    for(auto& part:game.weapons.meshes.at(n.mesh).parts)
                                        std::cout<<"DRAW "<<n.mesh<<" texture="<<part.texture<<" blend="<<part.transparent<<" add="<<(game.tracers.material(id)!=nullptr)<<std::endl;
                            }
                        }
                        for(auto& issue:game.particleData.issues)std::cout<<"PARTICLE "<<issue<<"\n";
                        for(auto& issue:game.effectSounds.issues)std::cout<<"SOUND_FX "<<issue<<"\n";
                    }
                    auto entry=vehicleEntryPoint(graph,0);demand(bool(entry),"No entry");
                    game.soldier->state().object.setPhysicsPosition(graph.nodes.at(*entry)->object.worldPosition());
                    keys.pressed=Controls::Use;
                }
                if(mountedTest&&played==20){
                    demand(w.driving(),"No seat");
                    if(!std::getenv("OB42_COCKPIT"))w.selectCamera(VehicleCameraCommand::Chase);
                    keys.forward=traceCheck&&!std::getenv("OB42_DRIVE")?0.f:.5f;
                    if(second)keys.pressed=Controls::Seat;
                }
                if(trace&&played>22&&played<58&&std::getenv("OB42_DY"))keys.dy=std::atof(std::getenv("OB42_DY"));
                if(trace&&std::getenv("OB42_TURN")&&played>=60&&played<=105)keys.dx=std::atof(std::getenv("OB42_TURN"));
                if(played==64||played==117)keys.pressed|=altOnly?Controls::Alt:Controls::Fire;
                if(played>=64&&played<85||played>=117&&played<=136)keys.held=altOnly?Controls::Alt:Controls::Fire;else keys.held=0;
                if(trace&&played>=235&&played<=259)keys.held=Controls::Alt;
                if(traceCheck&&played>=64&&played<115)keys.held=altOnly?Controls::Alt:Controls::Fire;
                if(played==108&&!mountedTest)keys.pressed|=Controls::Prone;
                if(played==148)keys.pressed|=Controls::Reload;
            }
            flashes.clear();phase="frame";game.frame(1./30,keys);phase="sound";audio->update(1.f/30);
            if(trace&&(played==64||played==66||played==71||played==80||played==95||played==115)){
                for(auto& s:w.projectileVisuals(true)){
                    auto p=s.world.columns[3].xyz;
                    std::cout<<"VIS "<<played<<" "<<s.projectile<<" at="<<p.x<<"/"<<p.y<<"/"<<p.z<<" scale="<<s.scale.x<<"/"<<s.scale.y<<"/"<<s.scale.z<<std::endl;
                }
                if(!dest.empty()){scene.render(d.w,d.h,0);snapshot(d,dest/("track"+std::to_string(played)+".bmp"));}
            }
            if(played>=55)for(auto& voice:audio->checkVoices()){
                if(recordings.insert(voice.recording).second)
                    std::cout<<"VOICE "<<voice.recording<<" gain="<<std::max(voice.left,voice.right)<<" slot="<<voice.patch<<std::endl;
            }
            phase="render";
            if(played>0||i%90==0){
                scene.render(d.w,d.h,1.f/30);
                if(played==45&&!mountedTest)skinned=checkSkin(game,scene,d);
                bool capture=false;
                if(trace)for(auto& ray:scene.visibleTracers()){
                    auto transform=[&](float z){return ray.transform.columns[3].xyz+ray.transform.columns[2].xyz*z;};
                    auto start=transform(ray.material->back),end=transform(ray.material->front);
                    demand(simd::all(simd::isfinite(start))&&simd::all(simd::isfinite(end)),"Nonfinite tracer");
                    const float error=std::max(simd_distance(start,ray.from),simd_distance(end,ray.to));
                    endpointError=std::max(endpointError,error);
                    if(!ray.first||!traced.insert(ray.id).second)continue;
                    float dist=INFINITY;
                    for(auto flash:flashes)dist=std::min(dist,simd_distance(start,flash));
                    if(std::isfinite(dist)){++compared;flashError=std::max(flashError,dist);}
                    if(ray.impact&&impacts.count(ray.id)){
                        ++clipped;
                        demand(simd_distance(end,impacts.at(ray.id))<.002f,"Trace crossed contact");
                    }
                    std::cout<<"TRACE "<<played<<" gun="<<sources[ray.id]<<" texture="<<ray.material->texture<<" seat="<<w.seatNumber().value_or(0)
                        <<" emitterError="<<dist<<" meshError="<<error<<" offset="<<simd_distance(ray.muzzle,ray.launch)
                        <<" oldDistance="<<simd_distance(ray.muzzle,ray.to)<<" impact="<<ray.impact<<std::endl;
                    capture=traced.size()==1;
                }
                if(capture&&!dest.empty()){
                    snapshot(d,dest/"tracer.bmp");
                    const auto& t=scene.visibleTracers().front();
                    auto before=game.camera;
                    auto direction=simd_normalize(t.to-t.from);
                    auto right=simd_cross(V3{0,1,0},direction);
                    if(simd_length(right)>.05f){
                        auto eye=t.from+direction*1.7f-simd_normalize(right)*10.f+V3{0,1,0};
                        game.camera=originalRigidInverse(viewMatrix(eye,t.from+direction*1.7f));
                        scene.render(d.w,d.h,0);snapshot(d,dest/"side.bmp");
                        game.camera=before;
                    }
                }
                if(trace&&scene.distantSprites>peakBurst){
                    peakBurst=scene.distantSprites;std::cout<<"BURST "<<played<<" count="<<peakBurst<<std::endl;
                }
                if(trace&&!dest.empty()&&(played==165||played==178||played==191||played==215||played==240))
                    snapshot(d,dest/("burst"+std::to_string(played)+".bmp"));
                if(!dest.empty()&&played==61)snapshot(d,dest/"idle.bmp");
                if(mountedTest&&vehicle&&shots<6&&!dest.empty()){
                    snapshot(d,dest/("vehicle"+std::to_string(shots++)+".bmp"));
                }
                if(game.particles)for(auto& p:game.particles->meshes())if(p.firstPersonFov>0){
                    ++firstFrames;
                    if(shots<3||played>=117&&shots<5){
                        std::cout<<"FLASH "<<played<<" "<<p.mesh<<" alpha="<<int(p.alpha)<<" fov="<<p.firstPersonFov<<std::endl;
                        if(!dest.empty())snapshot(d,dest/("flash"+std::to_string(shots)+".bmp"));++shots;
                    }
                    break;
                }
            }
            phase="finish";game.finish(1.f/30);
        }
        std::cout<<"BIND poses="<<poses<<" checked="<<checked<<" error="<<maxError<<" vertices="<<skinned<<std::endl;
        std::cout<<"AUDIO voices="<<recordings.size()<<" diagnostics="<<audio->recordingIssues()<<std::endl;
        demand(checked==poses&&maxError<.00001f,"Wrong pose in bot effect");
        if(trace)std::cout<<"TRACERS "<<seat<<" total="<<traced.size()<<" matched="<<compared<<" flashMax="<<flashError
            <<" endpointsMax="<<endpointError<<" clipped="<<clipped<<" live="<<game.tracers.activeCount()<<std::endl;
        if(traceCheck&&second)demand(w.seatNumber()==2,"Requested second seat is not occupied");
        if(traceCheck)demand(!traced.empty()&&compared==traced.size()&&flashError<.002f&&endpointError<.002f,"Missing or detached tracer");
        if(mountedTest)demand(vehicle>0,"No mounted presentation");
        w.mountedShot=mountedShot;
        std::cout<<"EVENTS "<<argv[2]<<" "<<test<<" bots="<<(game.bots?game.bots->botCount():0)<<" played="<<played
            <<" local="<<local<<" remote="<<remote<<" vehicle="<<vehicle<<" poses="<<poses<<" firstFrames="<<firstFrames<<std::endl;
        demand(played>60,"No deployment");w.weaponEvent=action;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<phase<<" frame="<<frameNo<<" "<<typeid(e).name()<<" "<<e.what()<<std::endl;return 1;}
}
