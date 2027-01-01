// SPDX-License-Identifier: GPL-3.0-or-later
#include "particle_effects.hpp"
#include "lens_flare.hpp"
#ifdef __ANDROID__
#include "frame_workers.hpp"
#endif
#include "emitted_object_world.hpp"
#include "armor_effect_selection.hpp"
#include "collision_transform.hpp"
#include "menu_font.hpp"
#include "soldier_look.hpp"
#include "positional_physics.hpp"
#include "geometry_scale.hpp"
#include "geometry_reference.hpp"
#include "level_textures.hpp"
#include "effect_child_placement.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <set>
#include <sstream>
#include "original_object_template_methods160.hpp"
#include <iomanip>
#include <limits>
#include <locale>
#include <unordered_map>
#pragma STDC FP_CONTRACT OFF
namespace bf {
namespace {
float scalar(const std::string& s){
    const auto n=float(std::strtod(s.c_str(),nullptr));
    demand(std::isfinite(n),"Non-finite particle number");return n;
}
std::vector<std::string> split(std::string s,char delimiter){std::vector<std::string> out;std::istringstream in(s);while(std::getline(in,s,delimiter))out.push_back(s);return out;}
V3 vector(std::string s){auto v=split(s,'/');demand(v.size()==3,("Invalid particle placement: "+s).c_str());return {scalar(v[0]),scalar(v[1]),scalar(v[2])};}
using Properties=std::map<std::string,std::string>;
void checkProperties(const Properties& properties,const std::string& allowed,const std::string& owner,std::vector<std::string>& diagnostics) {
    std::set<std::string> known;std::istringstream in(allowed);std::string key;while(in>>key)known.insert(key);
    for(const auto& property:properties)if(!known.count(property.first)){
        // Each console setter is independent. A setter for another template
        // class cannot invalidate the geometry or the rest of this source.
        diagnostics.push_back(owner+(originalObjectTemplateMethod(property.first)
            ?": inapplicable or unsupported setter ObjectTemplate."
            :": original console rejected ObjectTemplate.")+property.first);
    }
}
struct Object {std::string type;Properties properties;std::vector<Placement> children;std::vector<int> workOnMaterials;EffectChildPlacementEdits childEdits;};
template<class F>void commands(std::vector<std::string>& issues,const std::string& source,const std::string& text,F f){std::istringstream lines(text);std::string line;bool block=false;size_t lineNumber=0;
    while(std::getline(lines,line)){++lineNumber;std::istringstream in(line);std::string key,value;in>>key;key=canonical(key);if(key=="beginrem"){block=true;continue;}if(key=="endrem"){block=false;continue;}if(block||key.empty()||key=="rem")continue;
        std::getline(in,value);auto p=value.find_first_not_of(" \t\r");value=p==std::string::npos?"":value.substr(p,value.find_last_not_of(" \t\r")-p+1);if(key!="objecttemplate.setposition"&&key!="objecttemplate.setrotation"&&value.size()>1&&value.front()=='"'&&value.back()=='"')value=value.substr(1,value.size()-2);
        try{f(key,value);}
        catch(const std::bad_alloc&){throw;}
        catch(const std::exception& error){
            issues.push_back(source+":"+std::to_string(lineNumber)+": "+key+" "+value+": "+error.what());
        }
    }
}
ParticleDistribution dist(const Properties& p,const std::string& key,float initial=0){auto i=p.find(key);return i==p.end()?ParticleDistribution{ParticleDistribution::None,initial,0,false}:ParticleDistribution::parse(i->second);}
float value(const Properties& p,const std::string& key,float initial=0){auto i=p.find(key);return i==p.end()?initial:scalar(i->second);}
ParticleCurve curve(const Properties& p,const std::string& key,float initial=1){auto i=p.find(key);return i==p.end()?ParticleCurve(initial):ParticleCurve::parse(i->second);}
std::array<ParticleCurve,4> colorCurve(const Properties& p){std::array<ParticleCurve,4> result={ParticleCurve(255),ParticleCurve(255),ParticleCurve(255),ParticleCurve(255)};auto i=p.find("colorrgbaovertime");if(i==p.end())return result;
    return originalParticleColorCurves(i->second);}
V3 basis(M4 m,float forward,float up,float right){V3 out=m.columns[2].xyz*forward;out+=m.columns[1].xyz*up;out+=m.columns[0].xyz*right;return out;}
V3 meshParticleCross(V3 a,V3 b){float x=a.z*b.y,y=a.x*b.z,z=a.y*b.x;
    return {std::fma(a.y,b.z,-x),std::fma(a.z,b.x,-y),std::fma(a.x,b.y,-z)};}
bool meshParticleNormalize(V3& v){float q=std::fma(v.z,v.z,std::fma(v.x,v.x,v.y*v.y));
    constexpr float epsilon=1.1920928955078125e-7f;if(std::abs(q-1)<epsilon)return true;
    if(std::abs(q)<epsilon){v={0,0,0};return false;}v*=1.f/float(std::sqrt(double(q)));return true;}
struct SpriteDefinition {
    float distantRange=0;
    bool turnWithVelocity=false,rotateUV=false;
    ParticleSprite::SourceBlend sourceBlend=ParticleSprite::SourceBlend::Alpha;
    ParticleDistribution alphaReference{};
    ParticleCurve alphaCurve{1};
    std::string texture;ParticleDistribution lifetime,gravity,drag,size,aspect,rotation,rotationSpeed,frame,animationSpeed,colorOffset;
    ParticleCurve sizeCurve,aspectCurve,gravityCurve,dragCurve,rotationCurve,animationCurve;
    std::array<ParticleCurve,4> color;
    unsigned frames=0;bool additive=false,inverseSourceAlpha=false,staticColor=false,destinationAlpha=false;
};
struct MeshParticleDefinition {
    std::string mesh;V3 geometryScale={1,1,1},sizeModifier={0,0,0};
    ParticleDistribution lifetime,size,gravity,drag,rotation{},spin{};
    bool turnWithVelocity=false;
    ParticleCurve sizeCurve,gravityCurve,dragCurve,alphaCurve;
    bool hasAlphaCurve=false;float initialPointRadius=0;std::optional<GeometryBounds> resizablePointBounds;
};
V3 meshParticleScale(const MeshParticleDefinition& d,float size,float age){
    if(simd::all(d.sizeModifier==V3{}))return d.geometryScale;
    V3 scale{1,1,1};const float sampled=size*d.sizeCurve.at(age);
    for(unsigned axis=0;axis<3;++axis)if(d.sizeModifier[axis]>0)scale[axis]=sampled*d.sizeModifier[axis];
    return scale;
}
struct EmitterDefinition {
    std::string target;bool vehicle=false;ParticleDistribution delay,lifetime,intensity,startRotation;std::array<ParticleDistribution,3> position,speed,angularSpeed;
    ParticleCurve intensityCurve;float emitterSpeedScale=1,intensityAtSpeed=0,startProbability=1,lodDistance=300;bool looping=false,inheritSpeed=false,overDamage=false,addChild=false,noPhysics=false,cameraOriented=false,startsAtCreation=false,showInFirstPerson=false,showInThirdPerson=false,moveToWaterSurface=false;
};
struct OpticalDefinition {
    V3 ambient={};
    std::shared_ptr<const LensFlareDefinition> flare;
};
struct BundleDefinition {std::vector<int> workOnMaterials;bool startsAtCreation=false,declaresLifetime=false;std::vector<Placement> children;ParticleDistribution lifetime;float minimumDepth=-1,maximumDepth=-1;};
}
struct ParticleDefinitions {
    std::map<std::string,EmittedObjectDefinition> objects;
    std::map<std::string,SpriteDefinition> sprites;
    std::map<std::string,MeshParticleDefinition> meshes;
    std::map<std::string,EmitterDefinition> emitters;
    std::map<std::string,BundleDefinition> bundles;
    std::map<std::string,OpticalDefinition> optical;
    std::set<std::string> supplies;
    bool canEmit(const EmitterDefinition& emitter)const{
        if(emitter.vehicle)return true;
        const auto& key=emitter.target;
        return sprites.count(key)||meshes.count(key)||objects.count(key)||optical.count(key);
    }
    std::map<std::string,std::map<int,std::vector<ParticleEffectPlacement>>> armor;
    std::map<std::string,std::vector<ParticleEffectPlacement>> attached;
};
ParticleDistribution ParticleDistribution::parse(std::string text){auto values=split(canonical(text),'/');
    if(values.size()==1){
        const auto* start=values.front().c_str();char* end=nullptr;
        const float number=std::strtof(start,&end);
        if(end!=start&&*end==0&&std::isfinite(number))return {None,number,0,false};
    }
    // Older particle scripts omit the final random-sign toggle, especially
    // for constant frame speeds. Do not change the RNG stream for constants.
    if(values.size()==3)values.push_back("0");
    demand(values.size()==4,"Invalid original particle distribution");ParticleDistribution p;
    const std::map<std::string,Kind> kinds={{"crd_none",None},{"crd_uniform",Uniform},{"crd_exponential",Exponential},{"crd_normal",Normal}};
    auto kind=kinds.find(values[0]);demand(kind!=kinds.end(),"Unrecovered original particle distribution");
    p.kind=kind->second;p.first=scalar(values[1]);p.second=scalar(values[2]);
    // The PC reader (0x51c49e) extracts a numeric bool after the two floats.
    // A trailing 0.5 reads as 0. Treating it as true can flip a finite bundle
    // lifetime negative and leave its looping children without a deadline.
    std::istringstream flag(values[3]);
    flag.imbue(std::locale::classic());
    bool sign=false;
    if(flag>>sign)p.signedValue=sign;
    return p;
}
ParticleCurve ParticleCurve::parse(std::string text){
    if(text.find_first_of("/|")==std::string::npos){
        std::istringstream in(text);float constant=0;
        demand(bool(in>>constant)&&std::isfinite(constant)&&(in>>std::ws).eof(),"Invalid particle constant");
        return ParticleCurve(constant);
    }
    std::map<int,float> keys;for(auto& item:split(text,'|')){auto v=split(item,'/');demand(v.size()==2,"Invalid particle time curve");int key=int(scalar(v[0]));demand(key>=0&&key<=100,"Particle time key outside original table");keys[key]=scalar(v[1]);}demand(!keys.empty(),"Empty particle curve");ParticleCurve out;
    for(int n=0;n<=100;++n){auto hi=keys.lower_bound(n);if(hi==keys.begin())out.samples[n]=hi->second;else if(hi==keys.end())out.samples[n]=std::prev(hi)->second;else if(hi->first==n)out.samples[n]=hi->second;else{auto lo=std::prev(hi);out.samples[n]=std::fma(lo->second,float(hi->first-n),hi->second*float(n-lo->first))/float(hi->first-lo->first);}}return out;}
float ParticleCurve::at(float fraction) const{float position=100*std::clamp(fraction,0.f,1.f);size_t index=size_t(position);if(index>=100)return samples[100];float t=position-float(index);return std::fma(1-t,samples[index],t*samples[index+1]);}
std::array<ParticleCurve,4> originalParticleColorCurves(const std::string& text){
    std::istringstream input(text);std::array<std::ostringstream,4> parts;bool first=true;
    do {int key;char separator;std::array<float,4> color;
        while(input.peek()=='|')input.get();
        if(!first&&input.peek()==std::char_traits<char>::eof())break;
        demand(bool(input>>key>>separator),"Unrecovered incomplete particle color key");
        for(unsigned component=0;component<4;++component){
            demand(bool(input>>color[component])&&std::isfinite(color[component]),"Unrecovered incomplete particle color tuple");
            if(component<3)demand(bool(input>>separator),"Unrecovered incomplete particle color separator");
        }
        // The render table samples percentages 0..100. Retail's setter has
        // no bounds check. Preserve valid keys around malformed mod/stock keys.
        if(key<0||key>100)continue;
        for(unsigned component=0;component<4;++component){if(!first)parts[component]<<'|';parts[component]<<key<<'/'<<std::setprecision(std::numeric_limits<float>::max_digits10)<<color[component];}first=false;
        // 0xb0214..0xb0258 consumes precisely one byte after the Vec4. Extra
        // fields (Hellfire/Katyusha) end the curve without discarding its keys.
    }while(input.get()=='|');
    std::array<ParticleCurve,4> out;for(unsigned i=0;i<4;++i)out[i]=ParticleCurve::parse(parts[i].str());return out;
}
float ParticleRandom::uniform(){return originalEngineUniform(state);}
float ParticleRandom::sample(const ParticleDistribution& d){float sign=1;if(d.signedValue)sign=uniform()>.5f?1.f:-1.f;float v=d.first;
    if(d.kind==ParticleDistribution::Uniform)v=std::fma(d.second-d.first,uniform(),d.first);
    else if(d.kind==ParticleDistribution::Exponential)v=-d.first*float(std::log(double(uniform())));
    else if(d.kind==ParticleDistribution::Normal){float n;if(normalCached){normalCached=false;n=normalValue;}else{float x,y,r;do{x=std::fma(2.f,uniform(),-1.f);y=std::fma(2.f,uniform(),-1.f);r=std::fma(x,x,y*y);}while(r>1);float scale=float(std::sqrt(double((-2.f*float(std::log(double(r))))/r)));normalValue=y*scale;normalCached=true;n=x*scale;}v=std::fma(d.second,n,d.first);}return v*sign;}
ParticleEffects ParticleEffects::load(Vfs& v,const VehicleModels& models,const std::vector<std::string>& additionalRoots){ParticleEffects out;out.data=std::make_shared<ParticleDefinitions>();std::map<std::string,Object> objects;std::string selected;
    const auto* bindings=models.effectBindings.get();
    const bool resolved=bindings&&!bindings->definitions.empty();
    if(resolved){
        for(const auto& [id,def]:bindings->definitions)
            objects.emplace(id,Object{def.type,def.properties,def.children,def.materials,{}});
    }else for(auto& file:v.names()){if(file.rfind("objects/",0)||file.size()<12||file.substr(file.size()-12)!="/effects.con")continue;selected.clear();commands(out.issues,file,v.text(file),[&](const std::string& key,const std::string& args){
        if(key=="objecttemplate.create"){std::istringstream in(args);std::string type;selected.clear();demand(bool(in>>type>>selected),"Incomplete effect declaration");selected=canonical(selected);objects[selected]=Object{canonical(type),{}, {},{},{}};}
        else if(key=="objecttemplate.active")selected=canonical(args);
        else if(!selected.empty()&&key.rfind("objecttemplate.",0)==0){auto& object=objects[selected];auto property=key.substr(15);
            if(object.childEdits.apply(property,args,object.children))return;
            if(property=="addworkonmaterial"){std::istringstream input(args);int material=0;
                demand(bool(input>>material),"Undefined EffectBundle material argument");object.workOnMaterials.push_back(material);}
            // Zero-argument console queries retain any existing curve:
            // alphaTestRefOverTime0xb1514 and intensityOverTime0x99f4c.
            // colorRGBAOverTime 0xb02e0 likewise reads the current four curves.
            else if((property=="alphatestrefovertime"||property=="intensityovertime"||property=="colorrgbaovertime")&&args.empty()){}
            else object.properties[property]=args;
        }});}
    for(auto& [name,object]:objects)object.childEdits.finish(name,object.children,out.issues);
    // Setup::updateBloodStatus (0x5e3dd0), after the map's declarations.
    // The retail console selects this emitter by name, including when a mod
    // replaces it. It does not rewrite sprite colors or material effects.
    if(auto blood=objects.find("em_blood02");blood!=objects.end()&&blood->second.type=="emitter")
        blood->second.properties["showinfirstperson"]="1";
    struct Geometry {std::string type,file;V3 scale={1,1,1};};std::map<std::string,Geometry> geometries;
    if(resolved){
        for(const auto& [id,g]:bindings->geometries)geometries.emplace(id,Geometry{g.type,g.file,g.scale});
    }else for(const auto& file:v.names())if(file.rfind("objects/effects/",0)==0&&std::filesystem::path(file).filename()=="geometries.con"){
        std::string active;commands(out.issues,file,v.text(file),[&](const std::string& key,const std::string& args){
            if(key=="geometrytemplate.create"){std::istringstream in(args);std::string type;active.clear();demand(bool(in>>type>>active),"Incomplete effect geometry");active=canonical(active);geometries[active]={canonical(type),""};}
            else if(key=="geometrytemplate.active")active=canonical(args);
            else if(!active.empty()&&key=="geometrytemplate.file")geometries[active].file=canonical(args);
            else if(!active.empty()&&key=="geometrytemplate.scale")geometries[active].scale=originalGeometryTemplateScale(args);
        });
    }
    std::set<std::string> needed,visitedEffects;
    std::vector<std::pair<std::string,ParticleEffectPlacement>> creationAttachments;
    if(models.effectBindings)for(const auto& model:models.vehicles)for(const auto& node:model.nodes){
        const auto parent=canonical(node.name);
        if(!visitedEffects.insert(parent).second)continue;
        const auto& bindings=*models.effectBindings;
        if(auto it=bindings.damage.find(parent);it!=bindings.damage.end())for(const auto& effect:it->second){
            auto& stage=out.data->armor[parent][effect.threshold];
            if(effect.name=="none"||bindings.actionTemplates.count(effect.name))continue;
            stage.push_back({effect.name,placementTransform(effect.position,V3{})});
            needed.insert(effect.name);
        }
        if(auto it=bindings.attached.find(parent);it!=bindings.attached.end())for(const auto& child:it->second){
            auto effect=objects.find(child.name);
            if(effect==objects.end())continue;
            if(effect->second.type=="light"||effect->second.type=="lensflare"){
                needed.insert(child.name);
                out.data->attached[parent].push_back({child.name,placementTransform(child.position,child.rotation,child.scale)});
                continue;
            }
            if(effect->second.type!="effectbundle")continue;
            needed.insert(child.name);
            const auto& properties=effect->second.properties;
            try{
                ParticleEffectPlacement placement{child.name,placementTransform(child.position,child.rotation,child.scale)};
                // Engine start/stop messages select direct exhaust attachments.
                // Spring contacts and underwater intervals have their own gates.
                placement.engineControlled=node.type=="engine"&&
                    (int(value(properties,"setstartoneffects"))&32)&&(int(value(properties,"setstoponeffects"))&64);
                if(node.type=="spring"||placement.engineControlled||value(properties,"mindistanceunderwatersurface",-1)>=0)
                    out.data->attached[parent].push_back(std::move(placement));
                else creationAttachments.emplace_back(parent,std::move(placement));
            }catch(const std::exception& error){out.issues.push_back(child.name+": "+error.what());}
        }
    }
    for(const auto& model:models.vehicles)for(const auto& visual:model.engineRender)
        for(const auto& level:visual.levels)for(const auto& node:level)
            if(node.type=="effectbundle")needed.insert(node.name);
    for(const auto& name:additionalRoots)if(!name.empty())needed.insert(canonical(name));
    const LevelTexturePaths particleTextures(v,v.levelPrefix());
    auto loadTexture=[&](const std::string& key){
        if(out.textures.count(key))return;
        auto file=particleTextures.resolve(v,key);
        if(!v.contains(file))throw std::runtime_error("Missing original particle texture "+key);
        auto pixels=v.read(file);
        auto image=std::filesystem::path(file).extension()==".dds"?decodeDDS(pixels):decodeMenuTGA(pixels);
        out.textures.emplace(key,std::move(image));
    };
    auto loadMesh=[&](const std::string& path){
        if(out.meshes.count(path))return;
        // Use the same shader names, tokenization and DefaultShader as the
        // mesh itself. A missing subshader must not discard the particle.
        std::vector<ParticleMeshMaterial> materials;
        auto mesh=loadVehicleMesh(v,path,false,&materials);
        out.meshMaterials[path]=std::move(materials);
        out.meshes[path]=std::move(mesh);
    };
    std::set<std::string> traversed,loading;
    std::function<void(std::string)> visit=[&](std::string name){
        if(!traversed.insert(name).second)return;
        loading.insert(name);
        struct Exit {
            std::set<std::string>& loading;const std::string& name;
            ~Exit(){loading.erase(name);}
        } exit{loading,name};
        if(auto issue=models.emittedObjectIssues.find(name);issue!=models.emittedObjectIssues.end()){out.issues.push_back(issue->second);return;}
        if(auto emitted=models.emittedObjects.find(name);emitted!=models.emittedObjects.end()){
            try{
                for(const auto& node:emitted->second.nodes)if(!node.mesh.empty())loadMesh(node.mesh);
                auto definition=EmittedObjectDefinition::load(emitted->second,out.meshes);
                // An ordinary object starts child effects on the next tick.
                // Reject back edges here, before they can grow across ticks.
                auto& list=definition.effects;
                list.erase(std::remove_if(list.begin(),list.end(),[&](size_t index){
                    const auto& child=definition.model.nodes[index].name;
                    if(loading.count(child)){
                        out.issues.push_back(name+": recursive emitted child "+child);
                        return true;
                    }
                    visit(child);return false;
                }),list.end());
                out.data->objects.emplace(name,std::move(definition));
            }
            catch(const std::exception& error){out.issues.push_back(emitted->second.nodes.at(0).source+":"+std::to_string(emitted->second.nodes.at(0).sourceLine)+": "+name+": "+error.what());}return;
        }
        auto i=objects.find(name);if(i==objects.end()){out.issues.push_back("Missing original visual effect: "+name);return;}auto& object=i->second;
        for(auto& [field,arg]:object.properties){
            if(arg.size()<5||(arg.front()!='C'&&arg.front()!='c'))continue;
            const auto token=canonical(arg.substr(0,arg.find('/')));
            if(token.rfind("crd_",0)!=0||token=="crd_none"||token=="crd_uniform"||
               token=="crd_normal"||token=="crd_exponential")continue;
            // Unknown distribution selector, but the numeric fields may
            // still be valid. Retain the constant component without adding
            // any random draws or guessing a probability distribution.
            if(auto sep=arg.find('/');sep!=std::string::npos){
                out.issues.push_back(name+": "+field+" uses unknown "+token+", retained constant component");
                arg="crd_none"+arg.substr(sep);
            }
        }
        const auto& p=object.properties;
        // DummyObject children are authored bounds/slot markers, with no emitter.
        if(object.type=="dummyobject")return;
        try{
            if(object.type=="lensflare"){
                if(!bindings||!bindings->flares.count(name))return;
                const auto& flare=bindings->flares.at(name);
                bool ready=false;
                for(const auto& part:flare->parts)if(!part.texture.empty()){
                    try{loadTexture(part.texture);ready=true;}
                    catch(const std::bad_alloc&){throw;}
                    catch(const std::exception& e){out.issues.push_back(name+": "+e.what());}
                }
                if(ready)out.data->optical[name].flare=flare;
            }else if(object.type=="light"){
                // Light::ctor 0x56f9c0 initializes each component to 0.25.
                V3 rgb=p.count("setambient")?vector(p.at("setambient")):V3{.25f,.25f,.25f};
                if(simd::any(rgb>V3{1,1,1}))rgb/=255.f;
                for(int i=0;i<3;++i)rgb[i]=std::clamp(rgb[i],0.f,1.f);
                out.data->optical[name].ambient=rgb;
            }else if(object.type=="supplydepot"){
                if(models.damageDepots.count(name))out.data->supplies.insert(name);
            }else if(object.type=="effectbundle"||object.type=="bundle"){// lodDistance's console accessor is Emitter-only (0x993d0),
            // so authored bundle occurrences do not set a bundle spawn gate.
            // Inertia is a SimpleObjectTemplate setting. A geometry-free
            // emitter or effect bundle here has no mobile rigid body on which
            // to apply it. Explicit physics construction remains separate.
            // The attachment owner resolves engine messages. The ordinary
            // particle start path still receives message 0 (0x88050).
            // A bundle has no angular physics node. Its emitters provide
            // the independent per-particle spin distributions.
            // A geometry-free bundle here has no separate physics or render
            // bounds. Its cullRadiusScale never changes child sprite sizes.
            // A geometryless Bundle grouping depots inherits its parent's
            // pose. There is no additional collision shape on that node.
            if(object.type=="effectbundle"&&value(p,"hasmobilephysics")!=0)
                out.issues.push_back(name+": mobile effect bundle physics");
            checkProperties(p,"timetolive hasresponsephysics inertiamodifier rotationalspeed hascollisionphysics saveinseparatefile loadsoundscript loddistance cullradiusscale hasmobilephysics startatcreation setstartoneffects setstoponeffects mindistanceunderwatersurface maxdistanceunderwatersurface",name,out.issues);BundleDefinition b;b.children=object.children;b.workOnMaterials=object.workOnMaterials;
            // EffectBundle::init0x879b0 follows the first-child chain, not all
            // siblings, and sends message0 when it reaches startAtCreation.
            const Object* first=&object;std::set<std::string> chain;
            while(!first->children.empty()) {
                const auto& name=first->children.front().name;
                if(!chain.insert(name).second){
                    out.issues.push_back(name+": cyclic first-child effect reference");
                    break; // Only the start-at-creation probe ends here.
                }
                auto found=objects.find(name);if(found==objects.end())break;first=&found->second;
                if(first->type=="emitter"&&value(first->properties,"startatcreation")!=0)b.startsAtCreation=true;
            }
            b.declaresLifetime=p.count("timetolive")!=0;
            b.lifetime=dist(p,"timetolive",object.type=="bundle"?-1:1);b.minimumDepth=value(p,"mindistanceunderwatersurface",-1);b.maximumDepth=value(p,"maxdistanceunderwatersurface",-1);if(b.minimumDepth>=0&&b.maximumDepth<b.minimumDepth)out.issues.push_back(name+": original underwater interval is empty (missing maximum retains -1)");
            // Nested water gates are checked at the child boundary in
            // State::add. Valid siblings still use the outer depth gate.
            if(value(p,"mindistancefromterrain",-1)>=0)throw std::runtime_error("terrain-height start gate");out.data->bundles[name]=b;for(auto& child:b.children)visit(child.name);}
            else if(object.type=="emitter") {checkProperties(p,"template isspawneffect inertiamodifier cullradiusscale usecameraorientation hascollisionphysics destroyed timetoliveafterdeath fadeattimetoliveafterdeath removeatrestart size delay timetolive intensity intensityovertime looping addemitterspeed emitterspeedscale intensityatspeed startprobability loddistance hasoverdamage startrotation relativepositionindof relativepositioninup relativepositioninright positionalspeedindof positionalspeedinup positionalspeedinright rotationalspeedindof rotationalspeedinup rotationalspeedinright addchild nophysics startatcreation showinfirstperson showinthirdperson movetowatersurface",name,out.issues);EmitterDefinition e;auto target=p.find("template");
                // Empty trigger emitters can carry startAtCreation for a
                // sound-only bundle. They have no particles to schedule.
                if(target==p.end()||target->second.empty())return;
                e.startsAtCreation=value(p,"startatcreation")!=0;
                e.noPhysics=value(p,"nophysics")!=0;
                e.cameraOriented=value(p,"usecameraorientation")!=0;
                e.target=canonical(target->second);e.delay=dist(p,"delay");e.lifetime=dist(p,"timetolive",10);e.intensity=dist(p,"intensity",1);e.intensityCurve=curve(p,"intensityovertime");e.looping=value(p,"looping")!=0;e.inheritSpeed=value(p,"addemitterspeed")!=0;e.emitterSpeedScale=value(p,"emitterspeedscale",1);e.intensityAtSpeed=value(p,"intensityatspeed");e.startProbability=value(p,"startprobability",1);e.lodDistance=value(p,"loddistance",300);e.overDamage=value(p,"hasoverdamage")!=0;e.addChild=value(p,"addchild")!=0;e.startRotation=dist(p,"startrotation");e.showInFirstPerson=value(p,"showinfirstperson")!=0;e.showInThirdPerson=value(p,"showinthirdperson")!=0;e.moveToWaterSurface=value(p,"movetowatersurface")!=0;
                const std::array<std::string,3> axes={"dof","up","right"};for(size_t axis=0;axis<3;++axis){e.position[axis]=dist(p,"relativepositionin"+axes[axis]);e.speed[axis]=dist(p,"positionalspeedin"+axes[axis]);e.angularSpeed[axis]=dist(p,"rotationalspeedin"+axes[axis]);}
                for(const char* unsupported:{"emitfromterrain","emitfromcamera","addtoobject","hasrelativeposition","hastarget"})if(value(p,unsupported)!=0)throw std::runtime_error(std::string("emitter ")+unsupported);
                if(loading.count(e.target))throw std::runtime_error("recursive emitted target "+e.target);
                e.vehicle=value(p,"isspawneffect")!=0&&models.weaponTargets.count(e.target);
                if(!e.vehicle)visit(e.target);
                if(out.data->objects.count(e.target))
                    demand(!e.addChild&&!e.noPhysics,"Attached/no-physics ordinary object emitter is not recovered");
                out.data->emitters[name]=e;
            }else if(object.type=="spriteparticle") {checkProperties(p,"texture alphatestref cullradiusscale timetolive gravitymodifier drag size xysizeratio initrotation rotationspeed initanimationframe animationspeed colorvariation numanimationframes hasstaticcolor sizeovertime xysizeratioovertime gravitymodifierovertime dragovertime rotationspeedovertime animationspeedovertime colorrgbaovertime srcblendmode destblendmode alphatestrefovertime usemipmaps useuvrotation hasprojectedlightmap haslighting hasstretchtomovement followemitter hasphysicalcollision hascollisionphysics hasresponsephysics turnsinmovingdirection",name,out.issues);SpriteDefinition s;auto tex=p.find("texture");demand(tex!=p.end(),"Particle lacks original texture");s.texture=canonical(tex->second);if(s.texture.rfind("texture/",0)!=0&&s.texture.rfind("bf1942/levels/",0)!=0)s.texture="texture/"+s.texture;s.lifetime=dist(p,"timetolive",10);s.lifetime.second=s.lifetime.first;s.lifetime.signedValue=false; // ParticleSystemTemplate::build.
                s.gravity=dist(p,"gravitymodifier",1);s.drag=dist(p,"drag");s.size=dist(p,"size",1);s.aspect=dist(p,"xysizeratio",1);s.rotation=dist(p,"initrotation",1);s.rotationSpeed=dist(p,"rotationspeed",1);s.frame=dist(p,"initanimationframe",1);s.animationSpeed=dist(p,"animationspeed",1);s.colorOffset=dist(p,"colorvariation");s.frames=unsigned(value(p,"numanimationframes"));s.staticColor=value(p,"hasstaticcolor")!=0;
                s.sizeCurve=curve(p,"sizeovertime");s.aspectCurve=curve(p,"xysizeratioovertime");s.gravityCurve=curve(p,"gravitymodifierovertime");s.dragCurve=curve(p,"dragovertime");s.rotationCurve=curve(p,"rotationspeedovertime");s.animationCurve=curve(p,"animationspeedovertime");s.color=colorCurve(p);
                auto blend=p.find("destblendmode");std::string dest=blend==p.end()?"bminvsourcealpha":canonical(blend->second);demand(dest=="bmone"||dest=="bminvsourcealpha"||dest=="bmdestalpha","Unrecovered particle destination blend");s.additive=dest=="bmone";s.destinationAlpha=dest=="bmdestalpha";
                auto src=p.find("srcblendmode");std::string source=src==p.end()?"bmsourcealpha":canonical(src->second);if(source=="bmone")s.sourceBlend=ParticleSprite::SourceBlend::One;
                else if(source=="bmsourcecolor")s.sourceBlend=ParticleSprite::SourceBlend::Color;
                else if(source=="bminvsourcealpha")s.inverseSourceAlpha=true;
                else demand(source=="bmsourcealpha","Unrecovered particle source blend");
                // useMipMaps writes SpriteParticleNewTemplate+0x3c only
                // (0xaa24c), and makeScript serializes it (0xc0398).
                // Sprite construction reads the separate geometry template at
                // +0x40; ParticleSystemTemplate::build0x321048..3210c8 loads
                // its texture with a constant temporary mip skip of zero.
                // Both authored values therefore use this same Mac path.
                (void)value(p,"usemipmaps",1);
                // The renderer projects individual billboards and has no
                // per-sprite object frustum test. cullRadiusScale affects
                // bounds only and must never multiply the drawn sprite size.
                s.alphaReference=dist(p,"alphatestref");
                s.alphaCurve=curve(p,"alphatestrefovertime");
                s.turnWithVelocity=value(p,"turnsinmovingdirection")!=0;
                s.rotateUV=value(p,"useuvrotation")!=0;
                for(const char* unsupported:{"hasprojectedlightmap","haslighting","hasstretchtomovement","followemitter","hasphysicalcollision","hascollisionphysics","hasresponsephysics"})if(value(p,unsupported)!=0)throw std::runtime_error(std::string("sprite ")+unsupported);
                loadTexture(s.texture);
                out.data->sprites[name]=std::move(s);
            }else if(object.type=="particle") {
                checkProperties(p,"geometry removeatrestart initrotation rotationspeed turnsinmovingdirection cullradiusscale timetolive size gravitymodifier drag sizemodifier sizeovertime gravitymodifierovertime dragovertime alphaovertime",name,out.issues);
                auto geometry=p.find("geometry");demand(geometry!=p.end(),"Mesh Particle lacks original geometry");
                const auto geometryName=canonical(geometry->second);
                auto foundGeometry=geometries.find(geometryName);
                if(foundGeometry==geometries.end()){
                    const auto file=implicitStandardMeshFile(v,v.levelPrefix(),geometryName);
                    demand(file.has_value(),("Missing original Particle geometry: "+geometry->second).c_str());
                    foundGeometry=geometries.emplace(geometryName,Geometry{"standardmesh",*file}).first;
                }
                const auto& g=foundGeometry->second;demand(g.type=="standardmesh","Unsupported Particle geometry type");
                MeshParticleDefinition d;d.mesh=resolveGeometryFile(v,v.levelPrefix(),g.file);d.geometryScale=g.scale;
                d.rotation=dist(p,"initrotation");d.spin=dist(p,"rotationspeed");
                d.turnWithVelocity=value(p,"turnsinmovingdirection")!=0;
                d.lifetime=dist(p,"timetolive",10);d.size=dist(p,"size",1);d.gravity=dist(p,"gravitymodifier",1);d.drag=dist(p,"drag");
                if(p.count("sizemodifier"))d.sizeModifier=vector(p.at("sizemodifier"));
                d.sizeCurve=curve(p,"sizeovertime");d.gravityCurve=curve(p,"gravitymodifierovertime");d.dragCurve=curve(p,"dragovertime");
                d.alphaCurve=curve(p,"alphaovertime");d.hasAlphaCurve=p.count("alphaovertime");
                loadMesh(d.mesh);
                if(d.drag.kind!=ParticleDistribution::None||d.drag.first!=0){
                    demand(simd::all(simd::isfinite(g.scale))&&simd::all(g.scale!=V3{}),"Undefined initial mesh Particle drag scale");
                    const auto bounds=out.meshes.at(d.mesh).bounds;
                    d.initialPointRadius=bounds.originRadius();
                    demand(std::isfinite(d.initialPointRadius)&&d.initialPointRadius>0,"Degenerate mesh Particle drag radius");
                    if(simd::any(d.sizeModifier!=V3{}))d.resizablePointBounds=bounds;
                }
                out.data->meshes[name]=std::move(d);
            }else out.issues.push_back("Unported original visual component: "+name+" ("+object.type+")");
        }catch(const std::exception& e){out.issues.push_back(name+": "+e.what());}
    };for(auto& name:needed)visit(name);
    for(auto& [parent,placement]:creationAttachments)if(out.startsAtCreation(placement.effect))
        out.data->attached[parent].push_back(std::move(placement));
    // An unsupported emitter target is skipped independently, preserving sibling layers.
    return out;
}
ArmorParticleSelection ParticleEffects::select(const VehicleNode& n,float hp,int material,bool water)const {ArmorParticleSelection result;if(!data)return result;auto found=data->armor.find(canonical(n.name));if(found==data->armor.end())return result;auto at=originalArmorEffectStage(found->second,hp,material,water);if(at!=found->second.end()){result.key=at->first;result.effects=at->second;}return result;}
const std::vector<ParticleEffectPlacement>& ParticleEffects::attached(const VehicleNode& node)const{
    static const std::vector<ParticleEffectPlacement> empty;
    if(!data)return empty;
    auto i=data->attached.find(node.name);
    return i==data->attached.end()?empty:i->second;
}
const std::vector<int>& ParticleEffects::workOnMaterials(const std::string& effect)const{
    static const std::vector<int> empty;if(!data)return empty;auto found=data->bundles.find(canonical(effect));
    return found==data->bundles.end()?empty:found->second.workOnMaterials;
}
bool ParticleEffects::startsAtCreation(const std::string& name)const{
    if(!data)return false;
    auto key=canonical(name);
    if(data->optical.count(key))return true;
    if(auto i=data->emitters.find(key);i!=data->emitters.end())return i->second.startsAtCreation;
    auto found=data->bundles.find(key);
    return found!=data->bundles.end()&&found->second.startsAtCreation;
}
size_t ParticleEffects::emittedObjectDefinitions()const{return data?data->objects.size():0;}
size_t ParticleEffects::meshDefinitions()const{return data?data->meshes.size():0;}
void ParticleEffects::setDistantRange(const std::string& name,float range){
    if(data&&std::isfinite(range)&&range>0)
        if(auto it=data->sprites.find(name);it!=data->sprites.end())it->second.distantRange=range;
}
size_t ParticleEffects::emitterDefinitions()const{return data?data->emitters.size():0;}size_t ParticleEffects::spriteDefinitions()const{return data?data->sprites.size():0;}
struct ParticleScene::State {
    struct RigidSource { M4 pose;V3 root,linear,angular; };
    std::unordered_map<uint64_t,RigidSource> rigidSources;
    uint64_t nextDetached=uint64_t(0xf3)<<56;
    struct Emitter {uint64_t owner;const EmitterDefinition* definition;M4 relative,pose;V3 velocity,previous;float damage=0,delay=0,lifetime=0,elapsed=-1,next=0,bundleLife=-1,firstPersonFov=-1;bool active=true;uint64_t gate=0;bool renderTracked=false;uint64_t visibleUntil=0;bool scenery=false;unsigned team=0;};
    struct Particle {const SpriteDefinition* definition;V3 position,velocity;double age=0;float lifetime=0,gravity=0,drag=0,size=1,aspect=1,rotation=0,rotationSpeed=0,frame=0,animationSpeed=0,damage=0,colorOffset=0,renderStep=0,alphaRef=0;uint64_t birthStep=0,streamOwner=0;};
    struct MeshAttachment {
        uint64_t owner;M4 relative;
        // Only attached particles with active physics need a second transform.
        // Keep the common static muzzle attachment free of per-frame inversions.
        std::unique_ptr<M4> inverse;
        V3 rootPosition={0,0,0};
    };
    struct GeometryParticle {uint64_t owner=0;const MeshParticleDefinition* definition=nullptr;M4 world=matrix_identity_float4x4;PositionalPhysics body;V3 scale={1,1,1};float age=0,lifetime=0,size=1,gravity=1,drag=0,stepGravity=1,stepDrag=0,pointRadius=0,spin=0;uint8_t alpha=255;uint64_t birthStep=0;std::optional<MeshAttachment> attachment;float firstPersonFov=-1;};
    static void follow(GeometryParticle& p,const M4& pose){
        auto& attachment=*p.attachment;
        p.world=originalMatrixMultiply(attachment.relative,pose);
        attachment.rootPosition=pose.columns[3].xyz;
        if(attachment.inverse){
            *attachment.inverse=originalRigidInverse(pose);
            p.body.position=p.world.columns[3].xyz;
        }
    }
    struct Optical {
        uint64_t owner,gate;
        const OpticalDefinition* definition;
        M4 relative,world;
        float life;
        bool attached;
    };
    std::vector<Optical> optical;
    struct VehicleEmission {std::string name;M4 pose;V3 velocity,angular;unsigned team;};
    std::vector<VehicleEmission> vehicles;
    struct Gate {uint64_t owner=0,id=0;std::string name;M4 relative,pose;V3 velocity;float damage=0,lifetime=-1;bool emitting=false;unsigned team=0;};
    std::shared_ptr<EmittedObjectWorld> ordinaryObjects=std::make_shared<EmittedObjectWorld>();std::function<V3(uint64_t)> angularVelocityAt;
    std::vector<GeometryParticle> geometryParticles;std::vector<Gate> gates;uint64_t nextGate=1;
    M4 lastCamera=matrix_identity_float4x4;bool hasCamera=false;
    float waterLevel=0;uint64_t renderGeneration=0,simulationStep=0;std::shared_ptr<ParticleDefinitions> definitions;std::function<V3(uint64_t,V3)> velocityAt;
    std::function<float(V3)> waterSurface;
    float waterAt(V3 point) const {return waterSurface?waterSurface(point):waterLevel;}
    ParticleRandom ownedRandom;ParticleRandom& random;std::vector<Emitter> emitters;std::vector<Particle> particles;
    std::function<void(const std::string&,const std::string&)> report;
    std::set<std::string> reported;
    std::array<const BundleDefinition*,32> ancestors{};
    void rejected(const std::string& name,const std::exception& reason){
        if(report&&reported.insert(name).second)report(name,reason.what());
    }
    ~State(){ordinaryObjects->clear();}
    State(const ParticleEffects& c,uint32_t seed):definitions(c.data),ownedRandom(seed),random(ownedRandom){}
    State(const ParticleEffects& c,ParticleRandom& shared):definitions(c.data),random(shared){}
    void add(uint64_t owner,const std::string& name,M4 relative,M4 pose,V3 velocity,float damage,float life,unsigned depth,uint64_t gateId=0,unsigned team=0)try{
        if(!definitions)return;
        demand(depth<ancestors.size(),"Recursive original effect graph");auto bundle=definitions->bundles.find(name);
        if(bundle!=definitions->bundles.end()){
            const auto* definition=&bundle->second;
            demand(std::find(ancestors.begin(),ancestors.begin()+depth,definition)==ancestors.begin()+depth,
                   "Cycle in visual child graph");
            ancestors[depth]=definition;
            float limit=random.sample(bundle->second.lifetime);if(limit>0&&(life<0||limit<life))life=limit;
            if(bundle->second.minimumDepth>=0){demand(gateId==0,"Nested underwater EffectBundle lifecycle is not recovered");gates.push_back({owner,nextGate++,name,relative,pose,velocity,damage,life,false,team});return;}
            for(auto& child:bundle->second.children)add(owner,child.name,originalMatrixMultiply(placementTransform(child.position,child.rotation),relative),pose,velocity,damage,life,depth+1,gateId,team);return;}
        if(definitions->supplies.count(name)){
            if(ordinaryObjects->makeSupply)if(auto supply=ordinaryObjects->makeSupply(name)){
                supply->owner=owner;supply->gate=gateId;supply->life=life;
                supply->relative=relative;supply->object.world=originalMatrixMultiply(relative,pose);
                ordinaryObjects->supplies.push_back(std::move(supply));
            }
            return;
        }
        if(auto it=definitions->optical.find(name);it!=definitions->optical.end()){
            optical.push_back({owner,gateId,&it->second,relative,originalMatrixMultiply(relative,pose),life,true});
            return;
        }
        auto found=definitions->emitters.find(name);if(found==definitions->emitters.end())return;
        auto& d=found->second;if(!definitions->canEmit(d))return;
        if(d.startProbability<1&&d.startProbability<=random.uniform())return;auto transform=originalMatrixMultiply(relative,pose);Emitter e{owner,&d,relative,pose,velocity,transform.columns[3].xyz};e.damage=damage;e.delay=random.sample(d.delay);e.lifetime=random.sample(d.lifetime);e.bundleLife=life;e.gate=gateId;e.team=team;emitters.push_back(e);
    }catch(const std::bad_alloc&){throw;}
    catch(const std::exception& error){rejected(name,error);}
    float interval(Emitter& e){auto& d=*e.definition;float speed=d.intensityAtSpeed<1.1920928955078125e-7f?1:simd::length(e.velocity)/d.intensityAtSpeed;float intensity=speed*(d.intensityCurve.at(e.elapsed/e.lifetime)*random.sample(d.intensity));if(!std::isfinite(intensity))intensity=100;return std::fabs(intensity)<1.1920928955078125e-7f?100:std::fabs(1/intensity);}
    void emit(Emitter& e,M4& transform,float within,float dt,float worldGravity){auto& d=*e.definition;const bool meshParticle=definitions->meshes.count(d.target)!=0,ordinaryObject=d.vehicle||definitions->objects.count(d.target)!=0;float forward=random.sample(d.speed[0]),up=random.sample(d.speed[1]),right=random.sample(d.speed[2]);V3 speed=basis(transform,forward,up,right);
        V3 center=e.previous+(transform.columns[3].xyz-e.previous)*(within/dt);forward=random.sample(d.position[0]);up=random.sample(d.position[1]);right=random.sample(d.position[2]);center+=basis(transform,forward,up,right);center+=speed*within;
        float rotation=random.sample(d.startRotation);if(!d.addChild&&rotation!=0){simd::float3x3 axes{transform.columns[0].xyz,transform.columns[1].xyz,transform.columns[2].xyz};axes=originalRotateAboutAxis(axes,axes.columns[2],rotation);for(unsigned n=0;n<3;++n)transform.columns[n].xyz=axes.columns[n];} // The mutated basis survives later emissions in this same update.
        // Emitter+0x461 snaps sprite origin after its sampled offset/speed;
        // the geometry-only up-basis rebuild is skipped by SpriteParticle.
        if(!d.addChild&&d.moveToWaterSurface){
            if(meshParticle||ordinaryObject){
                // Emitter0x8a2c0: up=(0,1,0), normalize retained DOF, then
                // right=up x DOF; rebuild DOF and up with normalized crosses.
                V3 upAxis{0,1,0},forwardAxis=transform.columns[2].xyz;transform.columns[1].xyz=upAxis;
                if(meshParticleNormalize(upAxis)&&meshParticleNormalize(forwardAxis)){
                    transform.columns[2].xyz=forwardAxis;V3 rightAxis=meshParticleCross(upAxis,forwardAxis);
                    if(meshParticleNormalize(rightAxis)){transform.columns[0].xyz=rightAxis;forwardAxis=meshParticleCross(rightAxis,upAxis);meshParticleNormalize(forwardAxis);transform.columns[2].xyz=forwardAxis;
                        upAxis=meshParticleCross(forwardAxis,rightAxis);meshParticleNormalize(upAxis);transform.columns[1].xyz=upAxis;}
                }
            }
            center.y=waterAt(center)+0.20000000298023224f;
        }
        if(d.inheritSpeed){
            V3 inherited=e.velocity;
            if(ordinaryObject){
                if(auto source=rigidSources.find(e.owner);source!=rigidSources.end()){
                    const auto& body=source->second;inherited=rootTangentSpeed(center,body.root,body.linear,body.angular);
                }else if(velocityAt)inherited=velocityAt(e.owner,center);
            }
            speed+=inherited*d.emitterSpeedScale;speed.y-=float(2.f/30)*worldGravity;}
        if(auto source=definitions->optical.find(d.target);source!=definitions->optical.end()){
            float life=e.lifetime-e.elapsed;
            if(e.bundleLife>0)life=std::min(life,e.bundleLife);
            M4 world=transform;world.columns[3]={center.x,center.y,center.z,1};
            M4 relative=e.relative;
            if(d.addChild){
                const V3 offset=basis(e.relative,forward,up,right);
                relative.columns[3].xyz+=offset;
            }
            if(life>0)optical.push_back({e.owner,e.gate,&source->second,relative,world,life,d.addChild});
            return;
        }
        if(ordinaryObject){
            // Ordinary object constructor does not sample Particle properties.
            // Angular distributions follow positional-speed installation.
            float forwardAngular=random.sample(d.angularSpeed[0]),upAngular=random.sample(d.angularSpeed[1]),rightAngular=random.sample(d.angularSpeed[2]);
            V3 angular=basis(transform,forwardAngular,upAngular,rightAngular);
            if(d.inheritSpeed){
                if(auto source=rigidSources.find(e.owner);source!=rigidSources.end())angular+=source->second.angular*d.emitterSpeedScale;
                else if(angularVelocityAt)angular+=angularVelocityAt(e.owner)*d.emitterSpeedScale;
            }
            M4 world=transform;world.columns[3]={center.x,center.y,center.z,1};
            if(d.vehicle){
                if(ordinaryObjects->spawnVehicle)vehicles.push_back({d.target,world,speed,angular,e.team});
            }else ordinaryObjects->spawn(definitions->objects.at(d.target),world,speed,angular);
            return;
        }
        if(meshParticle){
            const auto& definition=definitions->meshes.at(d.target);GeometryParticle p;p.owner=e.owner;p.definition=&definition;p.birthStep=simulationStep;
            p.world=transform;p.world.columns[3]={center.x,center.y,center.z,1};p.body.position=center;p.body.velocity=d.noPhysics?V3{}:speed;p.scale=definition.geometryScale;
            // Particle ctor0xbd448..bd5d8 samples TTL, size, gravity, drag in
            // this order, using the complete distributions (not sprite build).
            p.lifetime=random.sample(definition.lifetime);p.size=random.sample(definition.size);p.gravity=random.sample(definition.gravity);p.drag=random.sample(definition.drag);
            p.firstPersonFov=e.firstPersonFov;
            const float roll=random.sample(definition.rotation)*.01745329238474369f;
            p.spin=random.sample(definition.spin)*.01745329238474369f;
            if(d.addChild){
                // Emitter +78 calls BCompositeObject::addChild, which puts the
                // child at identity relative to the emitter. Then +6c/+70
                // read/rotate/write that relative matrix (0x8a770..0x8a878).
                M4 local=matrix_identity_float4x4;
                const auto basis=originalRotateAboutAxis(matrix_identity_float3x3,local.columns[2].xyz,rotation+roll);
                for(unsigned i=0;i<3;++i)local.columns[i].xyz=basis.columns[i];
                p.attachment=MeshAttachment{e.owner,originalMatrixMultiply(local,e.relative),{}};
                if(!d.noPhysics)p.attachment->inverse=std::make_unique<M4>();
                follow(p,e.pose);
            }else{
                if(roll!=0){
                    const simd::float3x3 axes{p.world.columns[0].xyz,p.world.columns[1].xyz,p.world.columns[2].xyz};
                    auto basis=originalRotateAboutAxis(axes,axes.columns[2],roll);
                    for(unsigned n=0;n<3;++n)p.world.columns[n].xyz=basis.columns[n];
                }
                // The point node ignores angular velocity, but the unattached
                // physics branch still consumes its angular distribution draws.
                for(const auto& distribution:d.angularSpeed)(void)random.sample(distribution);
            }
            // A zero-life child expires at creation. Consume the original
            // distribution draws first, including the unattached spin.
            if(!(p.lifetime>0&&std::isfinite(p.lifetime)))return;
            p.pointRadius=definition.initialPointRadius;
            if((!p.attachment||p.attachment->inverse)&&p.drag!=0&&definition.resizablePointBounds){
                // The awake childless Particle's first normal update scales geometry before
                // the drag pass queries its dirty composite radius. Later IScale calls
                // update the mesh radius, but never dirty the object's cached radius.
                const auto scale=meshParticleScale(definition,p.size,0);
                p.pointRadius=definition.resizablePointBounds->rescaled(definition.geometryScale,scale).originRadius();
                // A collapsed mesh cannot supply a finite original drag solution.
                if(!(p.pointRadius>0&&std::isfinite(p.pointRadius)))return;
            }
            geometryParticles.push_back(std::move(p));return;
        }
        const auto& s=definitions->sprites.at(d.target);Particle p;p.birthStep=simulationStep;p.definition=&s;p.position=center;p.velocity=speed;p.lifetime=random.sample(s.lifetime);p.gravity=random.sample(s.gravity);p.drag=random.sample(s.drag);p.rotation=random.sample(s.rotation)*.01745329238474369f;p.rotationSpeed=random.sample(s.rotationSpeed);p.frame=random.sample(s.frame);p.animationSpeed=random.sample(s.animationSpeed);p.size=random.sample(s.size);p.aspect=random.sample(s.aspect);p.colorOffset=random.sample(s.colorOffset);p.alphaRef=random.sample(s.alphaReference);p.damage=d.overDamage?e.damage:0;
        if(d.looping&&d.inheritSpeed&&d.intensityAtSpeed>0&&s.additive&&p.lifetime<=.5f)
            p.streamOwner=e.owner;
        if(p.lifetime>0&&std::isfinite(p.lifetime))particles.push_back(p);
    }
};
ParticleScene::ParticleScene(const ParticleEffects& c,uint32_t seed):state(std::make_unique<State>(c,seed)){}ParticleScene::~ParticleScene()=default;ParticleScene::ParticleScene(ParticleScene&&)noexcept=default;ParticleScene& ParticleScene::operator=(ParticleScene&&)noexcept=default;
ParticleScene::ParticleScene(const ParticleEffects& c,ParticleRandom& shared):state(std::make_unique<State>(c,shared)){}
void ParticleScene::onVisualError(std::function<void(const std::string&,const std::string&)> handler){
    state->report=std::move(handler);
}
void ParticleScene::start(uint64_t owner,const std::string& effect,M4 pose,V3 velocity,float damage,unsigned team){
    stop(owner);state->add(owner,canonical(effect),matrix_identity_float4x4,pose,velocity,damage,-1,0,0,team);
}
void ParticleScene::startScenery(const Scene& scene){
    if(!state->definitions)return;
    // Scene::load has already chosen each numbered child and composed its
    // world pose. Use the selected emitter once, even below nested bundles.
    struct Container {bool running=false;float lifetime=-1;};
    std::vector<Container> containers(scene.objects.size());
    // Scenery is already expanded into individual leaves. Sample an authored
    // limit once per placed parent, without consuming the shared gameplay RNG.
    ParticleRandom limits=state->random;
    for(size_t i=0;i<scene.objects.size();++i){
        const auto& item=scene.objects[i];
        if(!item.visible)continue;
        const auto parent=item.parent>=0&&size_t(item.parent)<i?containers[item.parent]:Container{};
        const bool inherited=parent.running;
        containers[i].lifetime=parent.lifetime;
        if(item.type=="effectbundle"){
            const auto bundle=state->definitions->bundles.find(item.name);
            if(bundle==state->definitions->bundles.end())continue;
            auto& placed=containers[i];
            placed.running=inherited||bundle->second.startsAtCreation;
            if(bundle->second.declaresLifetime){
                const float limit=limits.sample(bundle->second.lifetime);
                if(limit>0&&(placed.lifetime<0||limit<placed.lifetime))placed.lifetime=limit;
            }
            continue;
        }
        if(item.type=="light"||item.type=="lensflare"){
            if(inherited||item.parent<0||(size_t(item.parent)<i&&scene.objects[item.parent].type!="effectbundle"))
                state->add((uint64_t(0xf2)<<56)|item.objectId,item.name,matrix_identity_float4x4,item.world,V3{},0,parent.lifetime,0);
            continue;
        }
        if(item.type!="emitter")continue;
        const auto declaration=state->definitions->emitters.find(item.name);
        if(declaration==state->definitions->emitters.end()||(!inherited&&!declaration->second.startsAtCreation))continue;
        const auto first=state->emitters.size();
        state->add((uint64_t(0xf2)<<56)|item.objectId,item.name,matrix_identity_float4x4,item.world,V3{},0,parent.lifetime,0);
        for(size_t index=first;index<state->emitters.size();++index){
            auto& emitter=state->emitters[index];
            emitter.scenery=true;emitter.renderTracked=true;
        }
    }
}
void ParticleScene::setView(const M4& camera){
    state->lastCamera=camera;state->hasCamera=true;
}
void ParticleScene::startSampledEmitter(uint64_t owner,const std::string& name,const M4& pose,V3 previous,float delay,float lifetime,bool visible){
    const auto& definitions=state->definitions;
    if(!definitions)return;
    auto found=definitions->emitters.find(canonical(name));
    if(found==definitions->emitters.end())return;
    const auto& d=found->second;
    if(!definitions->canEmit(d))return;
    // Restart the emitter clock. Particles from the preceding shot keep
    // their own lifetimes, including meshes still attached to the station.
    for(auto& old:state->emitters)if(old.owner==owner)old.active=false;
    State::Emitter emitter{owner,&d,matrix_identity_float4x4,pose,{},previous};
    emitter.delay=delay;emitter.lifetime=lifetime;
    emitter.renderTracked=definitions->sprites.count(d.target)!=0;
    emitter.visibleUntil=visible?state->renderGeneration+100:0;
    state->emitters.push_back(emitter);
}
void ParticleScene::followRigidBody(uint64_t owner,const M4& pose,V3 root,V3 linear,V3 angular){
    state->rigidSources.insert_or_assign(owner,State::RigidSource{pose,root,linear,angular});
}
void ParticleScene::moveAttached(uint64_t owner,const M4& pose){
    for(auto& light:state->optical)if(light.attached&&light.owner==owner)
        light.world=originalMatrixMultiply(light.relative,pose);
    for(auto& mesh:state->geometryParticles)if(mesh.attachment&&mesh.attachment->owner==owner)
        State::follow(mesh,pose);
}
bool ParticleScene::hasAttachment(uint64_t owner)const{
    for(auto& source:state->optical)if(source.attached&&(!owner||source.owner==owner))return true;
    for(auto& p:state->geometryParticles)if(p.attachment&&(!owner||p.attachment->owner==owner))return true;
    return false;
}
bool ParticleScene::hasSource(uint64_t owner)const{
    for(auto& supply:state->ordinaryObjects->supplies)if(supply->owner==owner)return true;
    for(auto& e:state->emitters)if(e.active&&e.owner==owner)return true;
    for(auto& g:state->gates)if(g.owner==owner)return true;
    return hasAttachment(owner);
}
void ParticleScene::move(uint64_t owner,M4 pose,V3 velocity,float damage){
    moveAttached(owner,pose);
    for(auto& supply:state->ordinaryObjects->supplies)if(supply->owner==owner)
        supply->object.world=originalMatrixMultiply(supply->relative,pose);
    for(auto& e:state->emitters)if(e.owner==owner){e.pose=pose;e.velocity=velocity;e.damage=damage;}for(auto& g:state->gates)if(g.owner==owner){g.pose=pose;g.velocity=velocity;g.damage=damage;}}
void ParticleScene::setVelocityProvider(std::function<V3(uint64_t,V3)> provider){state->velocityAt=std::move(provider);}
void ParticleScene::setAngularVelocityProvider(std::function<V3(uint64_t)> provider){state->angularVelocityAt=std::move(provider);}
bool originalEmitterVisible(float fov,bool first,bool third){return fov<=0?!first:!third;}
void ParticleScene::setFirstPersonFov(uint64_t owner,float fov){
    for(auto& mesh:state->geometryParticles)if(mesh.attachment&&mesh.attachment->owner==owner)mesh.firstPersonFov=fov;
    for(auto& emitter:state->emitters)if(emitter.owner==owner)emitter.firstPersonFov=fov;}
void ParticleScene::initializeRenderVisibility(uint64_t owner,V3 cameraPosition){
    demand(simd::all(simd::isfinite(cameraPosition)),"Invalid emitter initial camera position");
    for(auto& e:state->emitters)if(e.owner==owner){e.renderTracked=state->definitions->sprites.count(e.definition->target)!=0;
        const V3 delta=cameraPosition-e.previous;
        float square=std::fma(delta.x,delta.x,delta.y*delta.y);square=std::fma(delta.z,delta.z,square);
        e.visibleUntil=square<e.definition->lodDistance*e.definition->lodDistance?state->renderGeneration+100:0;}
}
void ParticleScene::visualUpdate(uint64_t owner,float distance){
    demand(std::isfinite(distance)&&distance>=0,"Invalid emitter visual distance");
    for(auto& e:state->emitters)if(e.owner==owner){e.renderTracked=state->definitions->sprites.count(e.definition->target)!=0;
        e.visibleUntil=distance<=e.definition->lodDistance?state->renderGeneration+100:0;}
}
void ParticleScene::setWaterLevel(float value){demand(std::isfinite(value),"Invalid particle water level");state->waterLevel=value;}
void ParticleScene::setWaterSurface(std::function<float(V3)> source){state->waterSurface=std::move(source);}
void ParticleScene::releaseOwner(uint64_t owner){
    // A burst can start on the same tick that its parent is removed. Keep
    // finite branches in place under a private ID, even for mixed bundles.
    // Already emitted sprites, debris and ordinary objects have their own clocks.
    const uint64_t detached=state->nextDetached++;
    for(auto& e:state->emitters)
        if(e.owner==owner&&(e.bundleLife>=0||!e.definition->looping))e.owner=detached;
    for(auto& gate:state->gates)if(gate.owner==owner&&gate.lifetime>=0)gate.owner=detached;
    for(auto& source:state->optical)if(source.owner==owner&&source.life>=0)source.owner=detached;
    for(auto& mesh:state->geometryParticles)if(mesh.owner==owner){
        mesh.owner=detached;
        if(mesh.attachment)mesh.attachment->owner=detached;
    }
    for(auto& s:state->ordinaryObjects->supplies)if(s->owner==owner&&s->life>=0)s->owner=detached;
    stop(owner);
}
void ParticleScene::stop(uint64_t owner){
    state->rigidSources.erase(owner);
    auto& supplies=state->ordinaryObjects->supplies;
    supplies.erase(std::remove_if(supplies.begin(),supplies.end(),[&](const auto& s){return s->owner==owner;}),supplies.end());
    auto& optical=state->optical;
    optical.erase(std::remove_if(optical.begin(),optical.end(),[&](const auto& source){
        return source.owner==owner&&source.attached;
    }),optical.end());
    auto& meshes=state->geometryParticles;
    meshes.erase(std::remove_if(meshes.begin(),meshes.end(),[&](const auto& mesh){
        return mesh.attachment&&mesh.attachment->owner==owner;}),meshes.end());
    for(auto& e:state->emitters)if(e.owner==owner)e.active=false;state->gates.erase(std::remove_if(state->gates.begin(),state->gates.end(),[&](const auto& g){return g.owner==owner;}),state->gates.end());}
void ParticleScene::update(float dt,float worldGravity,V3 wind){demand(std::isfinite(dt)&&dt>0&&dt<=1&&std::isfinite(worldGravity),"Invalid particle simulation clock");
    // Keep particles alive through their creation step, independently of how
    // often a view is rendered. The render counter is only a visibility stamp.
    ++state->simulationStep;
    auto& supplies=state->ordinaryObjects->supplies;
    supplies.erase(std::remove_if(supplies.begin(),supplies.end(),[&](auto& s){
        if(s->life>=0&&(s->life-=dt)<=0)return true;
        if(s->health)s->health->update(dt);
        if(auto rigid=state->rigidSources.find(s->owner);rigid!=state->rigidSources.end())
            s->object.world=originalMatrixMultiply(s->relative,rigid->second.pose);
        return !s->active();
    }),supplies.end());
    auto& optical=state->optical;
    optical.erase(std::remove_if(optical.begin(),optical.end(),[&](auto& source){
        if(source.life>=0&&(source.life-=dt)<=0)return true;
        if(source.attached)if(auto rigid=state->rigidSources.find(source.owner);rigid!=state->rigidSources.end())
            source.world=originalMatrixMultiply(source.relative,rigid->second.pose);
        return false;
    }),optical.end());
    // EffectBundle ordinary update precedes its children. The gated bundle
    // persists outside water; crossing the inclusive range starts/stops children.
    for(size_t i=0;i<state->gates.size();++i){auto& gate=state->gates[i];
        if(auto source=state->rigidSources.find(gate.owner);source!=state->rigidSources.end()){
            gate.pose=source->second.pose;gate.velocity=source->second.linear;
        }
        // A countdown that lands exactly on zero is still finite. Only
        // negative values at entry mean that no lifetime was supplied.
        bool expired=false;if(gate.lifetime>=0){gate.lifetime-=dt;expired=gate.lifetime<0;}
        const auto& definition=state->definitions->bundles.at(gate.name);
        const auto location=originalMatrixMultiply(gate.relative,gate.pose).columns[3].xyz;
        float depth=state->waterAt(location)-location.y;
        bool active=!expired&&depth>=0&&depth>=definition.minimumDepth&&depth<=definition.maximumDepth;
        if(active!=gate.emitting){gate.emitting=active;
            if(active){const auto copy=gate;state->ancestors[0]=&definition;for(const auto& child:definition.children)state->add(copy.owner,child.name,
                originalMatrixMultiply(placementTransform(child.position,child.rotation),copy.relative),copy.pose,copy.velocity,copy.damage,copy.lifetime,1,copy.id,copy.team);}
            else{
                supplies.erase(std::remove_if(supplies.begin(),supplies.end(),[&](const auto& s){return s->gate==gate.id;}),supplies.end());
                optical.erase(std::remove_if(optical.begin(),optical.end(),[&](const auto& s){return s.gate==gate.id;}),optical.end());
                for(auto& emitter:state->emitters)if(emitter.gate==gate.id){
                    if(emitter.definition->looping)(void)state->random.sample(emitter.definition->lifetime);
                    emitter.active=false;
                }
            }
        }
        if(expired)gate.id=0;
    }
    state->gates.erase(std::remove_if(state->gates.begin(),state->gates.end(),[](const auto& g){return g.id==0;}),state->gates.end());
    // The particle object receives the same simulation step as emitter objects.
    for(auto& e:state->emitters)try{
        if(!e.active)continue;
        if(e.bundleLife>=0){e.bundleLife-=dt;if(e.bundleLife<0){e.active=false;continue;}}
        float seconds=dt;if(e.delay>0){e.delay-=seconds;if(e.delay>=0)continue;seconds+=e.delay;e.delay=0;}if(e.elapsed>=0)e.elapsed+=seconds;else e.elapsed=0;
        const auto rigid=state->rigidSources.find(e.owner);
        if(rigid!=state->rigidSources.end())e.pose=rigid->second.pose;
        M4 transform=originalMatrixMultiply(e.relative,e.pose);
        if(e.definition->cameraOriented&&state->hasCamera)
            for(int axis=0;axis<3;++axis)transform.columns[axis]=state->lastCamera.columns[axis];
        if(rigid!=state->rigidSources.end()){
            const auto& body=rigid->second;e.velocity=rootTangentSpeed(transform.columns[3].xyz,body.root,body.linear,body.angular);
        }
        auto& d=*e.definition;if(e.lifetime<=e.elapsed||e.lifetime==0){if(!d.looping){e.active=false;continue;}e.delay=state->random.sample(d.delay);e.lifetime=std::max(state->random.sample(d.lifetime),.01f);e.elapsed=0;e.next=state->interval(e);}
        if(e.scenery){
            // Static mesh emitters need the same distance gate as billboards.
            // Expired LOD stamps resume the existing clock, never a new source.
            if(state->hasCamera){
                const auto delta=state->lastCamera.columns[3].xyz-transform.columns[3].xyz;
                e.visibleUntil=simd::dot(delta,delta)<=d.lodDistance*d.lodDistance?state->renderGeneration+100:0;
            }
        }else if(rigid==state->rigidSources.end()&&state->velocityAt)e.velocity=state->velocityAt(e.owner,transform.columns[3].xyz);
        // Original visibility gate follows lifetime advancement. Suppressed
        // looping emitters discard overdue emissions only after a 1.5s lag.
        if((e.renderTracked&&(e.visibleUntil==0||e.visibleUntil<state->renderGeneration))||
           !originalEmitterVisible(e.firstPersonFov,d.showInFirstPerson,d.showInThirdPerson)){
            if(d.looping&&e.next+1.5f<e.elapsed)while(e.next<e.elapsed){
                const auto next=e.next+state->interval(e);
                demand(next>e.next,"Hidden emitter clock stopped advancing");e.next=next;
            }
            continue;
        }
        float within=0;
        while(e.next<=e.elapsed){
            state->emit(e,transform,within,seconds,worldGravity);
            float interval=state->interval(e);
            demand(e.next+interval>e.next,"Emitter clock stopped advancing");
            within+=interval;e.next+=interval;
        }
        e.previous=transform.columns[3].xyz;
    }catch(const std::bad_alloc&){throw;}
    catch(const std::exception& error){
        e.active=false;
        state->rejected(e.definition->target,error);
    }
    state->emitters.erase(std::remove_if(state->emitters.begin(),state->emitters.end(),[](const auto& e){return !e.active;}),state->emitters.end());
    // Emission (including every random sample) has finished. Each particle
    // integrates its own state and the stable removal pass runs after join.
    auto integrate=[&](size_t a,size_t b){
        for(size_t i=a;i<b;++i){
            auto& p=state->particles[i];
            if(p.birthStep!=state->simulationStep)p.age+=dt;
            if(p.age>=p.lifetime)continue;
            const auto& s=*p.definition;
            float age=float(p.age/p.lifetime);
            V3 drag=(p.velocity-wind)*p.drag;
            drag*=s.dragCurve.at(age);
            V3 accel=-drag;
            accel.y+=-9.819999694824219f*p.gravity*s.gravityCurve.at(age);
            V3 delta=accel*dt;
            V3 mid=p.velocity+delta*.5f;
            p.position+=mid*dt;p.velocity+=delta;p.renderStep=dt;
        }
    };
    const auto count=state->particles.size();
#ifdef __ANDROID__
    if(auto* pool=FrameWorkers::current();pool&&count>=1536)
        pool->run(FrameWorkers::Stage::Particles,count,128,unsigned(1+count/3072),integrate);
    else
#endif
    integrate(0,count);
    state->particles.erase(std::remove_if(state->particles.begin(),state->particles.end(),[](const auto& p){return p.age>=p.lifetime;}),state->particles.end());
    // Geometry Particle::handleUpdate writes drag/gravity and render curves
    // at PRE-increment age, then ages and destroys after its creation frame.
    for(auto& p:state->geometryParticles){
        if(p.attachment)if(auto source=state->rigidSources.find(p.attachment->owner);source!=state->rigidSources.end())
            State::follow(p,source->second.pose);
        const auto& definition=*p.definition;float fraction=p.age/p.lifetime;
        p.stepGravity=p.gravity*definition.gravityCurve.at(fraction);p.stepDrag=p.drag*definition.dragCurve.at(fraction);
        p.scale=meshParticleScale(definition,p.size,fraction);
        if(definition.hasAlphaCurve){
            float opacity=definition.alphaCurve.at(fraction);
            // The creation frame is guaranteed, but the next update culls
            // after advancing age. A short fade-in can therefore have only
            // the transparent t=0 sample. Integrate its piecewise-linear
            // curve for that single draw without extending particle life.
            if(opacity==0&&p.birthStep==state->simulationStep&&p.lifetime<=2*dt){
                const auto& samples=definition.alphaCurve.samples;
                float sum=.5f*(samples.front()+samples.back());
                for(size_t i=1;i+1<samples.size();++i)sum+=samples[i];
                opacity=sum/float(samples.size()-1);
            }
            p.alpha=uint8_t(int(255.f*opacity)&255);
        }
        p.age+=dt;
    }
    state->geometryParticles.erase(std::remove_if(state->geometryParticles.begin(),state->geometryParticles.end(),[&](const auto& p){return p.age>=p.lifetime&&p.birthStep!=state->simulationStep;}),state->geometryParticles.end());
    // A newly registered vehicle can start further emitters. Publish only
    // after advancing all current sources so no iterator can be invalidated.
    if(!state->vehicles.empty()){
        std::vector<State::VehicleEmission> pending;
        pending.swap(state->vehicles);
        for(const auto& spawn:pending)if(state->ordinaryObjects->spawnVehicle)
            state->ordinaryObjects->spawnVehicle(spawn.name,spawn.pose,spawn.velocity,spawn.angular,spawn.team);
    }
    state->ordinaryObjects->updateNormal(dt);
    // PhysicsNodeManager's mobile list is newest first; queue gravity after
    // the original four positional substeps. Drag is sampled at the same
    // pre-increment age as gravity in Particle::handleUpdate.
    bool rejectedMesh=false;
    for(auto i=state->geometryParticles.rbegin();i!=state->geometryParticles.rend();++i){auto& p=*i;if(p.attachment&&!p.attachment->inverse)continue;
        try{
            originalPointPhysicsStep(p.body,dt,worldGravity,p.stepGravity,wind,p.stepDrag,1,p.pointRadius,0);
            p.world.columns[3]={p.body.position.x,p.body.position.y,p.body.position.z,1};
            if(p.spin!=0){
                const simd::float3x3 axes{p.world.columns[0].xyz,p.world.columns[1].xyz,p.world.columns[2].xyz};
                auto basis=originalRotateAboutAxis(axes,axes.columns[2],p.spin*dt);
                for(unsigned n=0;n<3;++n)p.world.columns[n].xyz=basis.columns[n];
            }
            if(p.definition->turnWithVelocity){
                V3 direction=p.body.velocity;
                if(meshParticleNormalize(direction)){
                    V3 right=meshParticleCross(p.world.columns[1].xyz,direction);
                    if(!meshParticleNormalize(right))right=meshParticleCross(p.world.columns[0].xyz,direction);
                    if(meshParticleNormalize(right)){
                        p.world.columns[0].xyz=right;p.world.columns[1].xyz=meshParticleCross(direction,right);
                        p.world.columns[2].xyz=direction;
                    }
                }
            }
            // Keep the integrated displacement in the parent's frame so a
            // later move() does not snap a mobile child back to the emitter.
            if(p.attachment)p.attachment->relative=originalMatrixMultiply(p.world,*p.attachment->inverse);
        }catch(const std::bad_alloc&){throw;}
        catch(const std::exception& error){
            p.lifetime=0;rejectedMesh=true;state->rejected(p.definition->mesh,error);
        }
    }
    if(rejectedMesh){
        auto& meshes=state->geometryParticles;
        meshes.erase(std::remove_if(meshes.begin(),meshes.end(),[](const auto& p){return p.lifetime==0;}),meshes.end());
    }
}
void ParticleScene::integrateObjects(float seconds,float gravity,V3 wind){state->ordinaryObjects->integrate(seconds,gravity,wind);}
size_t ParticleScene::activeObjects()const{return state->ordinaryObjects->size();}
std::weak_ptr<EmittedObjectWorld> ParticleScene::emittedObjectWorld()const{return state->ordinaryObjects;}
std::array<V2,4> originalParticleUV(unsigned frames,float frame) {
    unsigned grid=frames?unsigned(std::sqrt(double(frames))):1;if(frames&&frames%grid)++grid;
    unsigned tile=frames?unsigned(std::max(0.f,frame*float(grid)))%(grid*grid):0;
    float scale=1.f/grid,u=float(tile%grid)*scale,v=float(tile/grid)*scale;
    return {V2{u,v},V2{u+scale,v},V2{u+scale,v+scale},V2{u,v+scale}};
}
std::vector<ParticleSprite> ParticleScene::sprites(M4 camera){
    setView(camera);
    const size_t n=state->particles.size();
    const auto eye=camera.columns[3].xyz,forward=camera.columns[2].xyz;
    auto project=[&](size_t first,size_t last,std::vector<ParticleSprite>& output){
        for(size_t i=first;i<last;++i){
            auto& p=state->particles[i];
            const auto& s=*p.definition;
            float depth=simd::dot(p.position-eye,forward);
            float age=float(p.age/p.lifetime),alpha=s.color[3].at(age);
            if(depth<=0||alpha<=8){p.renderStep=0;continue;}
            ParticleSprite sprite;
            sprite.streamOwner=p.streamOwner;sprite.texture=s.texture;sprite.center=p.position;
            sprite.additive=s.additive;sprite.inverseSourceAlpha=s.inverseSourceAlpha;
            sprite.sourceBlend=s.sourceBlend;
            sprite.alphaTestRef=std::clamp(p.alphaRef*s.alphaCurve.at(age),0.f,1.f);
            sprite.viewDepth=depth;sprite.distantRange=s.distantRange;sprite.destinationAlpha=s.destinationAlpha;
            for(size_t j=0;j<3;++j){
                float color=s.color[j].at(s.staticColor?p.damage:age);
                if(!s.staticColor)color+=p.colorOffset;
                sprite.color[j]=float(int(std::min(color,255.f))&255)/255.f;
            }
            sprite.color.w=float(int(std::min(alpha,255.f))&255)/255.f;
            p.rotation+=.01745329238474369f*(p.rotationSpeed*p.renderStep*s.rotationCurve.at(age));
            if(s.frames)p.frame+=(p.animationSpeed*p.renderStep*s.animationCurve.at(age))/float(s.frames);
            p.renderStep=0;
            float y=p.size*s.sizeCurve.at(age),x=y*p.aspect*s.aspectCurve.at(age);
            float sin=std::sin(std::clamp(p.rotation,-1000.f,1000.f)),cos=std::cos(std::clamp(p.rotation,-1000.f,1000.f));
            if(s.turnWithVelocity){
                const float vx=simd::dot(p.velocity,camera.columns[0].xyz);
                const float vy=simd::dot(p.velocity,camera.columns[1].xyz);
                const float square=vx*vx+vy*vy;
                if(square>1.e-8f){
                    const float inv=1.f/std::sqrt(square);
                    cos=vy*inv;sin=-vx*inv;
                }
            }
            std::array<V2,4> corners={V2{-x,y},V2{x,y},V2{x,-y},V2{-x,-y}};
            sprite.uv=originalParticleUV(s.frames,p.frame);
            if(s.rotateUV){
                // Use the centre of the selected tile, not the entire atlas.
                // Texture V increases downward, opposite to billboard Y.
                sprite.offsets=corners;
                const V2 center=(sprite.uv[0]+sprite.uv[2])*.5f;
                for(auto& uv:sprite.uv){
                    const V2 d=uv-center;
                    uv=center+V2{std::fma(d.x,cos,-d.y*sin),std::fma(d.x,sin,d.y*cos)};
                }
            }else for(size_t j=0;j<4;++j)
                sprite.offsets[j]={std::fma(corners[j].x,cos,-corners[j].y*sin),std::fma(corners[j].x,sin,corners[j].y*cos)};
            output.push_back(std::move(sprite));
        }
    };
    std::vector<ParticleSprite> output;
#ifdef __ANDROID__
    // Projection advances each sprite's own presentation clocks only.
    // Compact in index order so equal-depth blending stays stable even when
    // tasks finish out of order. Emission and its random stream stay serial.
    if(auto* pool=FrameWorkers::current();pool&&n>=768&&pool->allows(FrameWorkers::Stage::Particles)&&pool->capacity()){
        constexpr size_t chunk=128;
        std::vector<std::vector<ParticleSprite>> ranges((n+chunk-1)/chunk);
        pool->run(FrameWorkers::Stage::Particles,ranges.size(),1,unsigned(1+n/1536),
            [&](size_t a,size_t b){
                for(;a<b;++a){
                    ranges[a].reserve(chunk);
                    project(a*chunk,std::min(n,(a+1)*chunk),ranges[a]);
                }
            });
        size_t size=0;
        for(const auto& block:ranges)size+=block.size();
        output.reserve(size);
        for(auto& block:ranges)for(auto& sprite:block)output.push_back(std::move(sprite));
    }else
#endif
    project(0,n,output);
    // Project local flares at their actual source depth. They share the
    // billboard pass's scene depth test, including the terrain and vehicles.
    // A sun belongs to the separate sky pass.
    for(const auto& source:state->optical){
        const auto* flare=source.definition->flare.get();
        if(!flare||flare->isSun)continue;
        const V3 center=source.world.columns[3].xyz;
        const V3 ray=center-eye;
        const float depth=simd::dot(ray,forward);
        if(!(depth>0))continue;
        const float distance=simd::length(ray);
        const float t=flare->scaleDistance>0?std::min(1.f,distance/flare->scaleDistance):0.f;
        const float angle=std::atan2(simd::dot(ray,camera.columns[1].xyz),simd::dot(ray,camera.columns[0].xyz));
        for(const auto& part:flare->parts){
            if(part.texture.empty())continue;
            auto color=(part.color*(1-t)+part.color2*t)/255.f;
            color.w*=std::clamp(1-part.fadeAngleFactor*(1-depth/distance),0.f,1.f);
            const auto size=(part.size*(1-t)+part.size2*t)*depth;
            if(!(color.w>0&&size.x>0&&size.y>0))continue;
            const float rotation=part.corona?0:angle*part.rotation;
            const V2 x={std::cos(rotation)*size.x,std::sin(rotation)*size.x};
            const V2 y={-std::sin(rotation)*size.y,std::cos(rotation)*size.y};
            ParticleSprite sprite;
            sprite.texture=part.texture;sprite.color=color;sprite.additive=true;
            sprite.center=center;sprite.viewDepth=depth;
            sprite.uv=originalParticleUV(0,0);
            sprite.offsets={y-x,y+x,x-y,-x-y};
            output.push_back(std::move(sprite));
        }
    }
    std::stable_sort(output.begin(),output.end(),[](const auto& a,const auto& b){return a.viewDepth>b.viewDepth;});
    ++state->renderGeneration;
    return output;
}
std::vector<ParticleMeshVisual> ParticleScene::meshes()const{std::vector<ParticleMeshVisual> out;out.reserve(state->geometryParticles.size());
    for(const auto& particle:state->geometryParticles){
        ParticleMeshVisual visual{particle.definition->mesh,particle.world,particle.scale,particle.alpha,particle.firstPersonFov};
        if(particle.firstPersonFov>0&&particle.attachment)
            visual.attachmentOffset=particle.world.columns[3].xyz-particle.attachment->rootPosition;
        // Light.setAmbient is local to this effect. Keep overlapping
        // definitions from brightening an unrelated emitter or the world.
        for(const auto& source:state->optical)if(source.owner==particle.owner&&!source.definition->flare)
            for(unsigned i=0;i<3;++i)
                visual.ambient[i]=std::max(visual.ambient[i],source.definition->ambient[i]);
        out.push_back(std::move(visual));
    }
    for(const auto& object:state->ordinaryObjects->visuals())out.push_back({object.mesh,object.world,object.scale,object.alpha});return out;}
void ParticleScene::reset(){state->hasCamera=false;state->rigidSources.clear();state->ordinaryObjects->clear();state->emitters.clear();state->particles.clear();state->geometryParticles.clear();state->optical.clear();state->vehicles.clear();state->gates.clear();}size_t ParticleScene::activeParticles()const{return state->particles.size()+state->geometryParticles.size();}size_t ParticleScene::activeEmitters()const{return state->emitters.size();}
}
