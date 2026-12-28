// SPDX-License-Identifier: GPL-3.0-or-later
#include "ambient_audio.hpp"
#include "sound_script_path.hpp"
#include "passive_vehicle_physics.hpp"
#include "jeep_live.hpp"
#include <iostream>
#include <sstream>
#include <string_view>
#pragma STDC FP_CONTRACT OFF
namespace bf {
namespace {
constexpr uint64_t environmentOwner=0xa100000000000000ULL;
std::vector<float> values(std::string text){std::replace(text.begin(),text.end(),'/',' ');std::istringstream in(text);std::vector<float> out;float v;while(in>>v)out.push_back(v);return out;}
void include(AreaSoundDefinition& a,V3 p){a.low=simd::min(a.low,p);a.high=simd::max(a.high,p);}
GameplaySoundEvent event(const AmbientSoundBinding& b,const Scene& scene){GameplaySoundEvent e;e.owner=b.owner;e.performance=b.performance;e.pose=scene.objectWorld(b.objectId);e.position=e.pose->columns[3].xyz;return e;}
bool vehicleSoundNode(const std::string& type){
    return type=="simpleobject"||type=="bundle"||type=="animatedbundle"||type=="wing"||
           type=="rotationalbundle"||type=="landinggear"||type=="playercontrolobject"||type=="spring";
}
// Only missing vehicle components participate. Require evidence in this
// instantiated vehicle and in the very same mounted Sounds directory.
std::string componentSoundScript(Vfs& files,const VehicleModel& model,const VehicleNode& node,const std::string& path){
    const auto local=localSoundScript(files,path,node.name);
    if(files.contains(local))return local;
    const std::filesystem::path requested(path);
    const auto dir=requested.parent_path();
    if(dir.filename()!="sounds"||requested.extension()!=".ssc"||
       dir.parent_path()!=std::filesystem::path(node.source).parent_path())return path;
    const auto folder=dir.parent_path().filename().string(),stem=requested.stem().string();
    if(folder.empty()||node.name.rfind(folder,0)!=0)return path;
    std::set<std::string> choices;
    auto ends=[](const std::string& value,const std::string& part){
        return value.size()>=part.size()&&!value.compare(value.size()-part.size(),part.size(),part);
    };
    // Paired moving parts sometimes share a local track script. Require
    // complementary side names, the same joint owner, class and sound role.
    const auto separator=node.name.rfind('_');
    if(separator!=std::string::npos&&node.name.size()>separator+3&&node.soundScripts.size()==1){
        auto other=node.name;
        const auto side=other.back();
        other.back()=side=='l'?'r':'l';
        const auto role=node.name.substr(separator+1,node.name.size()-separator-2);
        if((side=='l'||side=='r')&&ends(stem,role))for(const auto& peer:model.nodes)
            if(peer.name==other&&peer.source==node.source&&peer.parent==node.parent&&
               peer.type==node.type&&peer.soundScripts.size()==1){
                const auto& key=peer.soundScripts.front();
                const std::filesystem::path link(key);
                if(link.parent_path()==dir&&ends(link.stem().string(),role)&&files.contains(key))choices.insert(key);
            }
    }
    // A variant can retain the old body prefix in a component path.
    // Infer the actual local prefix only from an explicitly bound engine
    // of this vehicle. Never search the rest of the mod by filename.
    size_t common=0;
    while(common<stem.size()&&common<folder.size()&&stem[common]==folder[common])++common;
    if(common>=3&&stem.size()>=common+3&&common<folder.size())
        for(const auto& part:model.nodes)if(part.type=="engine"&&part.name.rfind(folder,0)==0)
            for(const auto& script:part.soundScripts){
                const std::filesystem::path engine(script);
                auto base=engine.stem().string();
                if(engine.parent_path()!=dir||!ends(base,"engine")||!files.contains(script))continue;
                base.resize(base.size()-6);
                if(base.size()<=common||folder.rfind(base,0)!=0)continue;
                const auto candidate=(dir/(base+stem.substr(common)+".ssc")).generic_string();
                if(files.contains(candidate))choices.insert(candidate);
            }
    if(choices.size()!=1)return path;
    std::clog<<"Resolved vehicle sound "<<node.name<<" "<<path<<" -> "<<*choices.begin()<<"\n";
    return *choices.begin();
}
// A persistent effect on a vehicle part can already own the body's
// entire loop. Preserve any other layers, including a separate ignition.
bool attachedLoop(const VehicleModels::EffectBindings* fx,const VehicleCollisionGraph& graph,size_t owner,
        const GameplaySoundBank& bank,const GameplaySoundPerformance& sound){
    if(!fx||sound.patches.size()!=1||sound.patches[0].layers.size()!=1)return false;
    const auto& layer=sound.patches.front().layers.front().sound;
    if(!layer.loop||!layer.sample)return false;
    for(size_t i=0;i<graph.model.nodes.size();++i){
        const auto& part=graph.model.nodes[i];
        // An adjacent seat, a wheel contact or a weapon may happen to
        // share the recording. None of them represents this body's loop.
        if(i!=owner&&graph.modelIndex.controlOwner(i)!=owner)continue;
        if(part.type=="spring"||part.type=="engine")continue;
        bool independent=false;
        for(int j=int(i);j>=0&&size_t(j)!=owner;j=graph.model.nodes[j].parent){
            const auto& type=graph.model.nodes[j].type;
            if(type=="firearms"||type=="handfirearms"||type=="lodobject"||type=="projectile"){
                independent=true;break;
            }
        }
        if(independent)continue;
        auto links=fx->attached.find(part.name);
        if(links==fx->attached.end())continue;
        for(const auto& child:links->second){
            auto bundle=fx->definitions.find(child.name);
            if(bundle==fx->definitions.end())continue;
            const auto& props=bundle->second.properties;
            auto ttl=props.find("timetolive");
            if(ttl==props.end()||canonical(ttl->second).rfind("crd_none/-1/",0)!=0||
               props.count("mindistanceunderwatersurface"))continue;
            for(const auto& key:bundle->second.soundScripts){
                auto s=bank.performances.find(key);
                if(s==bank.performances.end())continue;
                for(const auto& group:s->second.patches)for(const auto& other:group.layers)
                    if(other.sound.loop&&other.sound.sample==layer.sample)return true;
            }
        }
    }
    return false;
}
bool soundReleased(const VehicleDynamics& body,size_t index){
    if(body.graph.nodes[index]->object.destroyed)return true;
    // Bundle forwards message 21 to its children. SimpleObject releases its
    // SoundObject on that message, before the wreck's lifetime expires.
    for(int n=int(index);n>=0;n=body.graph.model.nodes[n].parent){
        auto armor=body.armor.find(size_t(n));
        if(armor!=body.armor.end()&&armor->second.destroyed)return true;
    }
    return body.removed();
}
}
void AreaSoundDefinition::setTriggerRadius(float value){
    demand(std::isfinite(value),"Invalid AreaObject triggerRadius");
    radius=std::fabs(value);radiusSet=true;
    const float twice=radius*2.f;
    include(*this,V3{twice,twice,twice});include(*this,V3{-twice,-twice,-twice});
}
void AreaSoundDefinition::addLinePoint(V2 point){
    demand(radiusSet,"AreaObject point before radius: original constructor default unresolved");
    demand(std::isfinite(point.x)&&std::isfinite(point.y),"Invalid AreaObject line point");
    points.push_back(point);
    const float x=(point.x<0?-radius:radius)*2.f,z=(point.y<0?-radius:radius)*2.f;
    include(*this,V3{point.x+x,0,point.y+z});
}
AreaSoundDefinition AreaSoundDefinition::loadCommands(const decltype(SceneObject::areaCommands)& commands){
    AreaSoundDefinition out;
    for(const auto& [command,arg]:commands){auto v=values(arg);
        if(command=="objecttemplate.triggerradius"||command=="triggerradius"){
            demand(v.size()==1,"Invalid AreaObject triggerRadius");out.setTriggerRadius(v[0]);
        }else if(command=="objecttemplate.addlinepoint"||command=="addlinepoint"){
            demand(v.size()==2,"Invalid AreaObject line point");out.addLinePoint({v[0],v[1]});
        }
    }
    demand(out.radiusSet,"AreaObject missing authored triggerRadius");return out;
}
AreaSoundSample originalAreaSoundSample(const AreaSoundDefinition& a,V3 object,V3 camera){
    AreaSoundSample out;if(a.points.size()<3)return out;
    auto local=camera-object;local.y=0;
    out.action=AreaSoundSample::Action::Stop;
    if(simd::any(local<a.low)||simd::any(local>a.high))return out;
    float closest=6666666496.f;V2 selected={0,0};
    for(size_t i=1;i<=a.points.size();++i){auto start=a.points[i-1]+V2{object.x,object.z},end=a.points[i%a.points.size()]+V2{object.x,object.z};
        auto d=end-start;float length=float(std::sqrt(double(std::fma(d.x,d.x,d.y*d.y))));float inverse=1.f/length;auto normal=d*inverse;
        V2 delta={camera.x-start.x,camera.z-start.y};float projection=std::fma(normal.x,delta.x,normal.y*delta.y);V2 point;
        if(projection<0)point=start;else if(projection>length)point=end;else point=start+normal*projection;
        delta=V2{camera.x-point.x,camera.z-point.y};float square=std::fma(delta.x,delta.x,delta.y*delta.y);
        if(square<closest){closest=square;selected=point;}
    }
    if(closest>=a.radius*a.radius)return out;
    out.action=AreaSoundSample::Action::Play;out.pose.columns[3]={selected.x,object.y,selected.y,1};return out;
}
AmbientSoundCatalog AmbientSoundCatalog::load(Vfs& v,const Scene& scene,GameplaySoundBank& bank,const VehicleModels* vehicles,
        const std::map<int,std::string>& languages,int listenerTeam){
    AmbientSoundCatalog out;uint64_t owner=environmentOwner;
    for(const auto& object:scene.objects)for(const auto& script:object.soundScripts){
        try{bank.load(v,script,"");AmbientSoundBinding binding;binding.owner=++owner;binding.objectId=object.objectId;binding.performance=script;binding.rotation=object.type=="rotationalbundle";
            if(object.type=="areaobject")binding.area=AreaSoundDefinition::load(object);out.objects.push_back(std::move(binding));
        }catch(const std::exception& error){out.issues.push_back(object.source+": "+object.name+": "+error.what());}
    }
    for(const auto& script:scene.environmentSoundScripts){
        // load releases the previous SoundObject before admitting the new one.
        out.environment.clear();try{bank.load(v,script,"");out.environment=script;}catch(const std::exception& error){out.issues.push_back(script+": "+error.what());}
    }
    if(vehicles){
        out.attachedEffects=vehicles->effectBindings;
        auto local=languages.find(listenerTeam);
        if(local==languages.end())local=languages.begin();
        const std::string initial=local==languages.end()?std::string{}:local->second;
        std::set<std::string> attempted;
        auto collect=[&](const VehicleModel& model){
            for(const auto& node:model.nodes){
                if(!vehicleSoundNode(node.type))continue;
                for(const auto& script:node.soundScripts)if(attempted.insert(script).second)try{
                    const auto file=componentSoundScript(v,model,node,script);
                    bank.load(v,file,initial,script);
                    const auto& sound=bank.performances.at(script);
                    if(sound.localized)for(const auto& [team,lang]:languages){
                        auto& key=out.vehicleLanguages[script][team];
                        key=lang==initial?script:script+"@"+canonical(lang);
                        if(key!=script)bank.load(v,file,lang,key);
                    }
                    if(!sound.patches.empty())out.vehiclePerformances.insert(script);
                }catch(const std::exception& error){out.issues.push_back(node.source+": "+node.name+": "+error.what());}
            }
        };
        auto all=[&](const VehicleModel& model){
            if(model.variantTrees)for(const auto& branch:model.variantTrees->outcomes)collect(branch.model);
            else collect(model);
        };
        for(const auto& model:vehicles->vehicles)all(model);
        for(const auto& item:vehicles->spawnTemplates)all(item.second);
        for(const auto& item:vehicles->weaponTargets)all(item.second);
    }
    return out;
}
void AmbientSoundState::sampleVehicle(VehicleSource& source,const JeepLiveWorld& world,GameplaySoundScene& audio){
    const auto& body=world.dynamics(source.model);
    const auto& graph=body.graph;
    const auto pose=graph.nodes[source.node]->object.worldTransform();
    const auto velocity=body.body.linear.velocity;
    const auto attach=[&]{
        return source.attached&&world.drivenModel()==source.model&&world.firstPersonVehicleCamera()&&
               world.occupiedControlNode()==graph.modelIndex.controlOwner(source.node);
    };
    if(source.kind==VehicleSource::Control){
        // These are station greetings or activation cues. Do not play a map
        // full of radio messages on load, or repeat a cue on camera changes.
        const bool seated=world.drivenModel()==source.model&&world.occupiedControlNode()==source.node;
        if(!seated){
            if(source.playing)audio.remove(source.owner);
            source.playing=false;
            return;
        }
        std::string_view key=source.script;
        auto variants=catalog.vehicleLanguages.find(source.script);
        if(variants!=catalog.vehicleLanguages.end()){
            auto voice=variants->second.find(world.playerState().team);
            if(voice!=variants->second.end())key=voice->second;
        }
        if(!source.playing||source.activeVoice!=key){
            if(source.playing)audio.remove(source.owner);
            source.activeVoice=key;
            GameplaySoundEvent e;e.owner=source.owner;e.performance=source.activeVoice;
            e.pose=pose;e.position=pose.columns[3].xyz;e.attachToListener=attach();
            audio.event(e);source.playing=true;
        }
        audio.move(source.owner,pose,attach());
        return;
    }
    if(source.kind==VehicleSource::Rotation){
        const auto speed=body.rotationSoundModifier(source.node);
        if(!speed||(!source.playing&&*speed<=0))return;
        source.playing=*speed>0;
        EngineSoundInput input{source.playing,*speed,pose.columns[3].xyz,velocity,pose,attach()};
        input.producer=EngineSoundInput::Producer::Rotation;
        audio.sampleEngine(source.owner,source.script,input);
        return;
    }
    auto send=[&](bool stop){
        GameplaySoundEvent e;e.owner=source.owner;e.performance=source.script;e.pose=pose;e.position=pose.columns[3].xyz;
        e.stop=stop;e.attachToListener=attach();
        if(source.kind==VehicleSource::Gear)e.patches={source.patch};
        audio.event(e);source.playing=!stop;
    };
    if(source.kind==VehicleSource::Gear){
        auto* plane=dynamic_cast<const PassiveVehiclePhysics*>(&body);
        if(!plane)return;
        auto state=plane->gearAudioState(source.node);if(!state)return;
        const auto [retract,moving]=*state;
        // Initial deployment is not a change. Play one authored group per
        // direction and send release once when the movement ends.
        if(source.retract&&*source.retract!=retract){
            if(source.playing)send(true);
            const auto& groups=audio.definition().performances.at(source.script).patches;
            source.patch=retract&&groups.size()>1?1:0;
            send(false);
        }else if(source.playing&&!moving)send(true);
        source.retract=retract;
        if(source.playing)audio.move(source.owner,pose);
        return;
    }
    if(!source.playing)send(false);
    if(source.kind==VehicleSource::Motion)audio.move(source.owner,pose,velocity);
    else audio.move(source.owner,pose);
}
void AmbientSoundState::frameVehicles(const JeepLiveWorld& world,GameplaySoundScene& audio){
    if(catalog.vehiclePerformances.empty())return;
    for(;vehiclesSeen<world.modelCount();++vehiclesSeen){
        if(world.modelRemoved(vehiclesSeen))continue;
        const auto& body=world.dynamics(vehiclesSeen);const auto& graph=body.graph;
        for(size_t n=0;n<graph.nodes.size();++n){
            const auto& node=graph.model.nodes[n];
            if(node.soundScripts.empty()||soundReleased(body,n))continue;
            if(!vehicleSoundNode(node.type))continue;
            for(const auto& script:node.soundScripts)if(catalog.vehiclePerformances.count(script)){
                VehicleSource source{vehiclesSeen,n,++nextVehicleOwner,script};
                bool motion=false,driven=false;
                const auto& sound=audio.definition().performances.at(script);
                for(const auto& patch:sound.patches)for(const auto& layer:patch.layers)for(const auto& effect:layer.sound.effects){
                    motion|=effect.source==SoundEnvelope::Source::Speed||effect.source==SoundEnvelope::Source::Acceleration;
                    driven|=effect.source==SoundEnvelope::Source::Engine;
                }
                if(node.type=="landinggear")source.kind=VehicleSource::Gear;
                else if(node.type=="rotationalbundle"&&!motion)source.kind=VehicleSource::Rotation;
                else if(motion)source.kind=VehicleSource::Motion;
                else if(node.type=="playercontrolobject"){
                    // Leave RPM/servo-controlled layers to their own producers.
                    if(driven)continue;
                    bool station=sound.localized;
                    for(size_t j=0;!station&&j<graph.model.nodes.size();++j)
                        station=graph.model.nodes[j].type=="camera"&&graph.modelIndex.controlOwner(j)==n;
                    if(station)source.kind=VehicleSource::Control;
                    else if(attachedLoop(catalog.attachedEffects.get(),graph,n,audio.definition(),sound))continue;
                }else if(node.type!="simpleobject"&&node.type!="bundle")continue;
                auto attached=node.properties.find("setattachtolistener");
                source.attached=attached!=node.properties.end()&&attached->second=="1";
                vehicleSources.push_back(std::move(source));
            }
        }
    }
    vehicleSources.erase(std::remove_if(vehicleSources.begin(),vehicleSources.end(),[&](VehicleSource& source){
        if(world.modelRemoved(source.model)||soundReleased(world.dynamics(source.model),source.node)){
            audio.remove(source.owner);return true;
        }
        try{sampleVehicle(source,world,audio);}
        catch(const std::exception& e){
            catalog.issues.push_back(source.script+": "+e.what());audio.remove(source.owner);return true;
        }
        return false;
    }),vehicleSources.end());
}
AmbientSoundState::AmbientSoundState(AmbientSoundCatalog c,const Scene& s):catalog(std::move(c)),scene(s){}
namespace {
template<class F> void visitAmbient(AmbientSoundCatalog& catalog,GameplaySoundScene& audio,F update){
    auto& entries=catalog.objects;
    entries.erase(std::remove_if(entries.begin(),entries.end(),[&](const auto& b){
        try{update(b);return false;}
        catch(const std::exception& error){
            catalog.issues.push_back(b.performance+": "+error.what());
            audio.remove(b.owner);
            return true;
        }
    }),entries.end());
}
}
void AmbientSoundState::initialize(GameplaySoundScene& audio){
    if(initialized)return;initialized=true;
    visitAmbient(catalog,audio,[&](const auto& b){
        auto e=event(b,scene);audio.event(e);
        if(b.area){e.stop=true;audio.event(e);}
    });
}
void AmbientSoundState::frame(V3 camera,GameplaySoundScene& audio){
    initialize(audio);
    visitAmbient(catalog,audio,[&](const auto& b){
        auto e=event(b,scene);
        if(!b.area){audio.move(b.owner,*e.pose);return;}
        auto sample=originalAreaSoundSample(*b.area,e.position,camera);
        if(sample.action==AreaSoundSample::Action::Unchanged)return;
        e.stop=sample.action==AreaSoundSample::Action::Stop;
        e.pose=sample.pose;e.position=sample.pose.columns[3].xyz;audio.event(e);
    });
}
void AmbientSoundState::sampleRotations(const SceneAnimation& animation,GameplaySoundScene& audio){
    initialize(audio);
    visitAmbient(catalog,audio,[&](const auto& b){
        if(b.rotation)if(auto modifier=animation.rotationSoundModifier(b.objectId))audio.modifier0(b.owner,*modifier);
    });
}
void AmbientSoundState::audio(float seconds,std::optional<bool> enabled,GameplaySoundScene& audio){
    initialize(audio);updateEnvironment(seconds,enabled,audio);
}
void AmbientSoundState::updateEnvironment(float seconds,std::optional<bool> enabled,GameplaySoundScene& audio){
    soundClock+=seconds;if(soundClock<1.f/15)return;soundClock=0;
    if(!catalog.environment.empty()&&enabled){GameplaySoundEvent e;e.owner=environmentOwner;e.performance=catalog.environment;e.attachToListener=true;e.stop=!*enabled;audio.event(e);}
}
}
