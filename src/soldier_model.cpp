// SPDX-License-Identifier: GPL-3.0-or-later
#include "soldier_model.hpp"
#include "ai_startup.hpp"
#include "level_object_scripts.hpp"
#include <mutex>
#include "soldier_kit_geometry.hpp"
#include "geometry_scale.hpp"
#include "binary.hpp"
#include "collision_transform.hpp"
#include "vehicle_model.hpp"
#include <algorithm>
#include <set>
#include <sstream>
#pragma STDC FP_CONTRACT OFF
namespace bf {
namespace {
void demand(bool ok,const std::string& reason){if(!ok)throw std::runtime_error(reason);}
std::vector<std::string> words(const std::string& text){std::istringstream in(text);std::vector<std::string> out;std::string s;while(in>>s)out.push_back(s);return out;}
float number(const std::string& text){size_t n;float f=std::stof(text,&n);demand(n==text.size()&&std::isfinite(f),"Nonliteral soldier visual number");return f;}
int integer(const std::string& text){size_t n;int i=std::stoi(text,&n);demand(n==text.size(),"Nonliteral soldier visual integer");return i;}
V3 vector(std::string text){std::replace(text.begin(),text.end(),'/',' ');auto v=words(text);demand(v.size()==3,"Invalid soldier visual vector");return {number(v[0]),number(v[1]),number(v[2])};}
struct Child {SoldierVisualPart part;V3 position={0,0,0},rotation={0,0,0};};
struct Object {std::string type,geometry,skeleton,source;std::vector<Child> children;std::map<std::string,std::string> properties;};
void applySoldierProperty(Object& o,const std::string& prop,const std::string& args,
        const std::vector<std::string>& w,const std::string& path){
    if(prop=="createskeleton")o.skeleton=canonical(args);
    else if(prop=="geometry"||prop=="setgeometry")o.geometry=canonical(args);
    else if(prop=="addtemplate") {Child ch;ch.part.name=canonical(args);ch.part.source=path;ch.part.childIndex=o.children.size();o.children.push_back(ch);}
    else if(prop=="setposition"||prop=="setrotation"||prop=="setisfirstpersonpart"||prop=="setlodvalue"||prop=="setrandomgeometries"||prop=="bindtoskeletonpart") {
        demand(!o.children.empty(),"Soldier child property without child");auto& ch=o.children.back();
        if(prop=="setposition")ch.position=vector(args);
        else if(prop=="setrotation")ch.rotation=vector(args);
        else if(prop=="setisfirstpersonpart"){ch.part.firstPerson=integer(args);demand(ch.part.firstPerson>=0&&ch.part.firstPerson<=2,"Unknown first-person part selector");}
        else if(prop=="setlodvalue")ch.part.lodValue=number(args);
        else if(prop=="setrandomgeometries"){int count=integer(args);demand(count>0&&count<256,"Invalid random geometry count");ch.part.randomVariants=unsigned(count);}
        else {demand(w.size()==2,"Invalid skeleton binding");ch.part.boundBone=canonical(w[0]);std::replace(ch.part.boundBone.begin(),ch.part.boundBone.end(),'_',' ');ch.part.boundBoneCount=integer(w[1]);demand(ch.part.boundBoneCount>=0,"Negative skeleton binding count");}
    }else o.properties[prop]=args; // Retain gameplay properties without evaluating them.
}
struct Geometry {std::string type,file,skin;V3 scale={1,1,1};bool dynamicShadow=false;};
}
struct SoldierSourceCache {
    std::mutex mutex;
    std::shared_ptr<const SoldierObjectSources> result;
    LevelScriptMode mode;
    std::string serverName,defaults;
};
std::shared_ptr<const SoldierObjectSources> soldierObjectSources(Vfs& assets){
    // Parallel consumers share the same immutable snapshot. Archive mounts
    // reset the owner, so data from a previous map cannot be used here.
    auto cache=std::atomic_load(&assets.soldierSources_);
    if(!cache){
        auto fresh=std::make_shared<SoldierSourceCache>();
        if(std::atomic_compare_exchange_strong(&assets.soldierSources_,&cache,fresh))cache=std::move(fresh);
    }
    std::lock_guard<std::mutex> guard(cache->mutex);
    const auto& mode=assets.levelScriptMode;
    if(cache->result&&cache->mode.role==mode.role&&cache->mode.gameplay==mode.gameplay&&
       cache->serverName==mode.serverName&&cache->defaults==assets.levelScriptDefaults)return cache->result;
    auto result=std::make_shared<SoldierObjectSources>();
    // Project only declarations. The console owns comments, conditionals
    // and nested runs. A comment in one file cannot hide another soldier.
    AiStartupConsole index([&](const std::string& path)->std::optional<std::string>{
        if(assets.contains(path))return assets.text(path);
        return {};
    },[&](const AiStartupCommand& c){
        if(c.args.size()==2&&canonical(c.name)=="objecttemplate.create"){
            const auto key=canonical(c.args[1]),path=originalArchivePath(c.source.file);
            auto add=[&](auto& table){
                auto& paths=table[key];
                if(std::find(paths.begin(),paths.end(),path)==paths.end())paths.push_back(path);
            };
            add(result->declarations);
            if(canonical(c.args[0])=="bfsoldier")add(result->soldiers);
        }
        return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
    });
    index.relativePaths=true;index.constant=originalAiStartupConstant;
    index.projectCommand=[](const auto& key){return key=="objecttemplate.create";};
    index.readProperty=[&](const auto& key){return mode.readProperty(key);};
    runLevelObjectScripts(assets,assets.levelPrefix(),index);
    std::vector<AiObjectConEntry> files;
    for(const auto& file:assets.names())if(file.rfind("objects/",0)==0)files.push_back({file,true});
    for(const auto& file:originalAiObjectConOrder("",files,false))index.run({file,{"client"}});
    runLevelStaticObjects(assets,assets.levelPrefix(),index);
    cache->mode=mode;cache->serverName=mode.serverName;cache->defaults=assets.levelScriptDefaults;
    return cache->result=std::move(result);
}
SoldierVisualDefinition SoldierVisualDefinition::load(Vfs& assets,const std::string& requested) {
    SoldierVisualDefinition out;out.name=canonical(requested);
    out.rig->sources=soldierObjectSources(assets);
    const auto& declarationSources=out.rig->sources->declarations;
    const auto& soldiers=out.rig->sources->soldiers;
    const auto found=soldiers.find(out.name);
    demand(found!=soldiers.end(),"BFSoldier declaration not found: "+requested);
    out.source=found->second.front();
    std::map<std::string,Object> objects;std::map<std::string,Geometry> geometries;
    std::string activeObject,activeGeometry;
    // Run the same scoped CON interpreter as the game. The visual hierarchy
    // follows the client branch; host-only trigger objects belong to gameplay.
    std::vector<AiStartupCommand> declarations;
    AiStartupConsole console([&](const std::string& path)->std::optional<std::string>{
        auto file=canonical(std::filesystem::path(path).lexically_normal().generic_string());
        if(assets.contains(file))return assets.text(file);
        return {};
    },[&](const AiStartupCommand& command){
        declarations.push_back(command);
        return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
    });
    console.relativePaths=true;console.constant=originalAiStartupConstant;
    console.readProperty=[&](const auto& key){return assets.levelScriptMode.readProperty(key);};
    console.retainExternalConstantNames=true;
    console.projectCommand=[](const std::string& key){
        return key.rfind("objecttemplate.",0)==0||key.rfind("geometrytemplate.",0)==0;
    };
    console.sourceOpened=[&](const std::string& path,const std::string&,bool){
        out.scripts.push_back(canonical(std::filesystem::path(path).lexically_normal().generic_string()));
    };
    auto visit=[&](const std::string& entry){
        declarations.clear();
        demand(console.run({entry,{"client"}}),"Missing soldier declaration: "+entry);
        for(const auto& c:declarations)try {
            auto path=canonical(std::filesystem::path(c.source.file).lexically_normal().generic_string());
            auto key=canonical(c.name);
            const auto& w=c.args;
            std::string args;
            for(const auto& token:w){if(!args.empty())args+=' ';args+=token;}
            if(key=="objecttemplate.create") {
                demand(w.size()==2,"Invalid soldier object declaration");activeObject=canonical(w[1]);
                demand(!objects.count(activeObject),"Repeated soldier visual object declaration: "+activeObject);
                objects[activeObject].type=canonical(w[0]);objects[activeObject].source=path;continue;
            }
            if(key=="objecttemplate.active"){activeObject=canonical(args);demand(objects.count(activeObject),"Unknown active soldier object");continue;}
            if(key=="geometrytemplate.create") {
                demand(w.size()==2,"Invalid soldier geometry declaration");activeGeometry=canonical(w[1]);
                geometries[activeGeometry].type=canonical(w[0]);continue;
            }
            if(key=="geometrytemplate.active"){activeGeometry=canonical(args);demand(geometries.count(activeGeometry),"Unknown active soldier geometry");continue;}
            if(key.rfind("geometrytemplate.",0)==0) {
                demand(!activeGeometry.empty(),"Soldier geometry property without target");auto& g=geometries.at(activeGeometry);
                if(key=="geometrytemplate.file"){if(!args.empty())g.file=canonical(args);}
                else if(key=="geometrytemplate.setskin")g.skin=canonical(args);
                else if(key=="geometrytemplate.scale")g.scale=originalGeometryTemplateScale(args);
                else if(key=="geometrytemplate.hasdynamicshadow")g.dynamicShadow=number(args)!=0;
                else demand(key=="geometrytemplate.setlodrange"||key=="geometrytemplate.setlodpercent"||
                            key=="geometrytemplate.cullfactor","Unsupported soldier geometry property: "+key);
                continue;
            }
            if(key.rfind("objecttemplate.",0)==0) {
                demand(!activeObject.empty(),"Soldier object property without target");auto& o=objects.at(activeObject);auto prop=key.substr(15);
                applySoldierProperty(o,prop,args,w,path);
                continue;
            }
        }catch(const std::exception& e){
            throw std::runtime_error(c.source.file+":"+std::to_string(c.source.line)+": "+e.what());
        }
    };
    auto geometryFile=canonical((std::filesystem::path(out.source).parent_path()/"geometries.con").generic_string());
    // Shared authored EntryPoint/Camera declarations precede the per-soldier
    // templates. The rendering projection formerly left these external; Control
    // needs the real Camera declaration instead of an invented eye transform.
    const std::string commonObjects="objects/soldiers/common/objects.con";
    demand(assets.contains(commonObjects),"Missing shared soldier component declarations");
    visit(commonObjects);
    // Some national uniforms reuse the global geometry templates of a
    // different soldier. The per-part resolver below looks those up by name.
    if(assets.contains(geometryFile))visit(geometryFile);
    visit(out.source);
    const auto& root=objects.at(out.name);out.skeleton=root.skeleton;demand(!out.skeleton.empty(),"Soldier has no authored skeleton");
    if(auto net=root.properties.find("networkableinfo");net!=root.properties.end())out.networkableInfo=net->second;
    if(auto material=root.properties.find("material");material!=root.properties.end())out.material=integer(material->second);
    if(auto ai=root.properties.find("aitemplate");ai!=root.properties.end())out.aiTemplate=ai->second;
    if(auto offset=root.properties.find("setnametagoffset");offset!=root.properties.end())out.nameTagOffset=vector(offset->second);
    // External equipment may be a Bundle containing further templates.
    // Follow the authored links for AI, keeping the same CON role and child
    // order as the body. Never merge two disagreeing declarations.
    std::map<std::string,Object> externalAiObjects;
    console.sourceOpened={};
    auto externalObject=[&](const std::string& name)->const Object*{
        if(auto cached=externalAiObjects.find(name);cached!=externalAiObjects.end())return &cached->second;
        const auto sources=declarationSources.find(name);
        if(sources==declarationSources.end())return nullptr;
        for(const auto& path:sources->second){
            declarations.clear();
            if(!console.run({path,{"client"}}))continue;
            Object object;object.source=path;bool active=false;
            for(const auto& c:declarations){
                const auto& w=c.args;const auto key=canonical(c.name);
                if(key=="objecttemplate.create"){
                    active=object.type.empty()&&w.size()==2&&canonical(w[1])==name;
                    if(active){
                        object.type=canonical(w[0]);
                    }
                    continue;
                }
                if(key=="objecttemplate.active"){active=w.size()==1&&canonical(w[0])==name;continue;}
                if(!active||key.rfind("objecttemplate.",0)!=0)continue;
                std::string args;
                for(const auto& token:w){if(!args.empty())args+=' ';args+=token;}
                applySoldierProperty(object,key.substr(15),args,w,c.source.file);
            }
            if(object.type.empty())continue;
            // The rendering path and ObjectTemplate registry both use the
            // first active external definition. A later same-name model may
            // differ in geometry without invalidating the registered child.
            return &externalAiObjects.emplace(name,std::move(object)).first->second;
        }
        return nullptr;
    };
    std::set<std::string> aiStack;
    std::function<void(const std::string&,size_t,const std::string&,size_t,unsigned,unsigned)> aiChildren;
    aiChildren=[&](const std::string& name,size_t parent,const std::string& source,size_t childIndex,unsigned variant,unsigned variantCount){
        demand(aiStack.size()<64&&aiStack.insert(name).second,"Recursive soldier authored AI hierarchy: "+name);
        const size_t index=out.aiHierarchy.size();SoldierAiHierarchyNode node;node.templateName=name;node.parentIndex=parent;node.source=source;
        node.childIndex=childIndex;node.variant=variant;node.variantCount=variantCount;
        const auto found=objects.find(name);
        const Object* object=found==objects.end()?externalObject(name):&found->second;
        if(object){
            node.resolved=true;node.type=object->type;node.source=object->source;
            if(auto ai=object->properties.find("aitemplate");ai!=object->properties.end())node.aiTemplate=ai->second;
        }
        out.aiHierarchy.push_back(std::move(node));
        if(object)for(const auto& child:object->children){
            if(child.part.randomVariants)for(unsigned n=1;n<=child.part.randomVariants;++n)
                aiChildren(child.part.name+std::to_string(n),index,child.part.source,child.part.childIndex,n,child.part.randomVariants);
            else aiChildren(child.part.name,index,child.part.source,child.part.childIndex,0,0);
        }
        aiStack.erase(name);
    };
    aiChildren(out.name,SIZE_MAX,out.source,SIZE_MAX,0,0);
    if(auto radio=root.properties.find("setradiolanguage");radio!=root.properties.end())out.radioLanguage=radio->second;
    out.portalPassing=PortalPassingDefinition::fromProperties(root.properties);
    out.center1pHands=vector(root.properties.at("center1phands"));out.characterHeight=number(root.properties.at("setcharacterheight"));
    out.firstPersonFov=number(root.properties.at("set1pfov"));
    const auto lying=words(root.properties.at("setliepointupdownangle"));
    demand(lying.size()==2,"Invalid soldier lying look bounds");
    out.lyingLookBounds={number(lying[0]),number(lying[1])};
    // Retain real camera children before the rendering-only projection below.
    // Nested cameras require the original hierarchy/PCO lookup, not an assumed
    // composition through a visual skeleton. Fail if such a declaration occurs.
    std::set<std::string> cameraStack;
    std::function<void(const std::string&,unsigned)> cameraChildren=[&](const std::string& owner,unsigned depth){
        demand(depth<64&&cameraStack.insert(owner).second,"Recursive soldier camera hierarchy");
        const auto& declaration=objects.at(owner);
        for(const auto& ch:declaration.children){auto found=objects.find(ch.part.name);if(found==objects.end())continue;
            const auto& child=found->second;
            if(child.type=="camera"){
                demand(depth==0&&ch.part.boundBone.empty(),"Unsupported nested/skeleton-bound soldier camera: "+ch.part.name);
                SoldierCameraDefinition c;c.name=ch.part.name;c.source=ch.part.source;c.childIndex=ch.part.childIndex;
                c.relative=placementTransform(ch.position,ch.rotation);
                if(auto i=child.properties.find("cameraid");i!=child.properties.end())c.cameraId=integer(i->second);
                if(auto i=child.properties.find("pcoid");i!=child.properties.end())c.pcoId=integer(i->second);
                out.cameras.push_back(std::move(c));
            }
            if(!child.children.empty())cameraChildren(ch.part.name,depth+1);
        }
        cameraStack.erase(owner);
    };
    cameraChildren(out.name,0);
    std::stable_sort(out.cameras.begin(),out.cameras.end(),[](const auto& a,const auto& b){return a.cameraId<b.cameraId;});
    auto& levelGeometries=out.rig->geometryDeclarations;
    auto bindGeometry=[&](SoldierVisualPart& p,const Object& o){
        p.type=o.type;p.skeleton=o.skeleton;
        auto g=geometries.find(o.geometry);
        if(g==geometries.end()){
            // GeometryTemplateManager resolves by global template name. A mod can
            // equip a soldier with an animated mesh declared by another archetype.
            if(!levelGeometries)levelGeometries=SoldierKitGeometryCatalog::load(assets);
            const auto external=levelGeometries->definitions.find(o.geometry);
            demand(external!=levelGeometries->definitions.end(),"Unresolved soldier geometry: "+o.geometry);
            const auto& model=external->second;
            g=geometries.emplace(o.geometry,Geometry{model.type,model.file,model.skin,model.scale,false}).first;
        }
        const bool rigid=g->second.type=="standardmesh"&&(p.type=="simpleobject"||p.type=="bundle")&&p.firstPerson==0;
        demand(rigid||g->second.type=="animatedmesh","Unsupported soldier visual geometry type: "+g->second.type);
        p.skin=g->second.skin;p.scale=g->second.scale;p.mesh=g->second.file;p.dynamicShadow=g->second.dynamicShadow;
        if(auto shadow=o.properties.find("hasdynamicshadow");shadow!=o.properties.end())p.dynamicShadow=number(shadow->second)!=0;
        if(p.mesh.rfind("standardmesh/",0)!=0)p.mesh="standardmesh/"+p.mesh;
        if(std::filesystem::path(p.mesh).extension()!=".sm")p.mesh+=".sm";
        demand(rigid||!p.skin.empty(),"Animated soldier geometry has no skin");
    };
    // The named child can be the AnimatedBundle itself or a geometry-free
    // Bundle. Follow the same active declarations and transforms as the rig.
    auto canopy=[&](auto&& self,SoldierVisualPart p,unsigned depth)->void{
        demand(depth<64,"Recursive parachute hierarchy");
        auto found=objects.find(p.name);
        const auto* obj=found==objects.end()?externalObject(p.name):&found->second;
        if(!obj)return;
        if(auto state=obj->properties.find("setanimationstate");state!=obj->properties.end())
            out.rig->parachuteState=state->second;
        if(!obj->geometry.empty()&&(obj->type=="animatedbundle"||obj->type=="simpleobject"||obj->type=="bundle")){
            // Resolve the child's sibling file before the global fallback.
            // Looking up a radio language must not rescan all mounted assets.
            if(!geometries.count(obj->geometry)){
                auto file=canonical((std::filesystem::path(obj->source).parent_path()/"geometries.con").generic_string());
                if(assets.contains(file))visit(file);
            }
            bindGeometry(p,*obj);
            out.rig->parachute.push_back({p,depth!=0});
        }
        for(const auto& child:obj->children){
            auto part=child.part;
            part.relative=originalMatrixMultiply(placementTransform(child.position,child.rotation),p.relative);
            self(self,std::move(part),depth+1);
        }
    };
    for(const auto& ch:root.children) {
        auto p=ch.part;p.relative=placementTransform(ch.position,ch.rotation);
        auto object=objects.find(p.name);
        if(p.randomVariants) {
            out.unresolved.push_back("Random geometry selection requires original spawn draw: "+p.name);
            out.parts.push_back(p);continue;
        }
        if(p.name=="parachute"){
            canopy(canopy,p,0);
            out.parts.push_back(std::move(p));continue;
        }
        if(object==objects.end())if(auto leaf=externalObject(p.name);leaf&&(leaf->type=="simpleobject"||(leaf->type=="bundle"&&!leaf->geometry.empty())))
            object=objects.emplace(p.name,*leaf).first;
        if(object==objects.end()) {out.unresolved.push_back("Nonvisual/external child declaration: "+p.name);out.parts.push_back(std::move(p));continue;}
        if(object->second.geometry.empty())continue;
        bindGeometry(p,object->second);out.parts.push_back(std::move(p));
    }
    return out;
}
bool soldierVisualPartVisible(const SoldierVisualPart& part,bool firstPerson,bool parented,float lodMetric) {
    demand(std::isfinite(lodMetric),"Nonfinite soldier LOD metric");
    if(firstPerson)return part.firstPerson==1&&!parented;
    bool visible=part.firstPerson==0;
    if(part.lodValue>=0) {if(lodMetric>part.lodValue)visible=false;}
    else visible=lodMetric>-part.lodValue;
    return visible;
}
std::optional<bool> soldierFirstPersonRenderEnabled(bool firstPerson,bool hasItem,uint32_t flags) {
    if(!firstPerson||!hasItem)return {};
    return (flags&2)==0;
}
V3 soldierHandOffsetStep(V3 current,V3 target) {
    for(unsigned i=0;i<3;++i){float delta=target[i]-current[i];float increment=delta*.25f;current[i]=current[i]+increment;}return current;
}
float soldierFovModifierStep(float current,float target) {
    demand(std::isfinite(current)&&std::isfinite(target),"Nonfinite soldier FOV modifier");
    if(current==target)return current;
    if(std::abs(current-target)<=.001f)return target;
    float weightedTarget=.3f*target;
    return std::fma(.7f,current,weightedTarget); // 0xd4488 fmuls, 0xd448c fmadds.
}
M4 soldierSkeletonBasis() {
    // Original static initializer 0xe0604..0xe06b8, float -pi/2 at0x8f00e0.
    constexpr float angle=-1.5707963705062866f;
    float c=float(std::cos(double(angle))),s=float(std::sin(double(angle)));
    M4 m=matrix_identity_float4x4;m.columns[1].xyz={0,c,-s};m.columns[2].xyz={0,s,c};return m;
}
M4 soldierFirstPersonRoot(const M4& camera,const M4& shake,V3 center,V3 handOffset) {
    M4 out=originalMatrixMultiply(shake,camera);V3 offset=center+handOffset;
    // 0xcf12c..0xcf1bc uses separate products/adds, unlike generic matrix FMA.
    for(unsigned i=0;i<3;++i) {
        float x=out.columns[0][i]*offset.x,y=out.columns[1][i]*offset.y,z=out.columns[2][i]*offset.z;
        float sum=y+x;sum=sum+z;out.columns[3][i]=out.columns[3][i]+sum;
    }
    return originalMatrixMultiply(soldierSkeletonBasis(),out);
}
SoldierFirstPersonModel::SoldierFirstPersonModel(Vfs& v,SoldierVisualDefinition d):assets(&v),definition(std::move(d)) {
    bindPose=decodeSkeleton(v.read(definition.skeleton));pose=bindPose;
    setSpawnParts(definition);
}
void SoldierFirstPersonModel::setSpawnParts(const SoldierVisualDefinition& instance) {
    parts.clear();
    for(const auto& p:instance.parts)if(p.firstPerson==1&&!p.mesh.empty()) {
        demand(p.randomVariants==0&&p.boundBone.empty()&&p.skeleton.empty(),"Unresolved nested first-person skeleton");
        for(unsigned axis=0;axis<4;++axis)
            demand(simd::all(p.relative.columns[axis]==matrix_identity_float4x4.columns[axis]),"Unrecovered first-person child transform");
        demand(simd::all(p.scale==V3{1,1,1}),"Unrecovered first-person geometry scale");
        auto source=loadVehicleMesh(*assets,p.mesh);parts.push_back({p,SkinnedMesh(source,decodeTrackSkin(assets->read(p.skin)),pose)});
    }
    demand(!parts.empty()||std::any_of(instance.parts.begin(),instance.parts.end(),[](const auto& p){
        return p.firstPerson==1&&p.randomVariants;
    }),"No authored first-person soldier meshes");
}
const BoneAnimation& SoldierFirstPersonModel::animation(const AnimationClip& clip) {
    auto path=canonical(clip.path);if(std::filesystem::path(path).extension()!=".baf")path+=".baf";
    auto i=clips.find(path);if(i==clips.end())i=clips.emplace(path,decodeBoneAnimation(assets->read(path))).first;return i->second;
}
void SoldierFirstPersonModel::apply(const AnimationInstance& state) {
    // ASM instance updateAnimations0x3a89bc applies previous before current.
    if(!state.canSample(1))return;
    if(auto previous=state.previousAnimationClip())animation(*previous).apply(pose,state.previousPhase,1.f-state.blend,previous->loop);
    if(auto current=state.activeClip())animation(*current).apply(pose,state.phase,state.blend,current->loop);
}
void SoldierFirstPersonModel::reset(){
    // setFirstPerson restores local pose; only BFSoldier::enter clears IK.
    const auto targets=std::move(pose.ikTargets);pose=bindPose;pose.ikTargets=targets;sampledPose=false;
}
bool SoldierFirstPersonModel::applyIk(const std::string& name,const SkeletalPose::IkTarget& target){
    const int bone=pose.find(name);if(bone<0)return false;
    pose.applyIk(size_t(bone),target.position,target.orientation);return true;
}
void SoldierFirstPersonModel::update(const AnimationInstance& upper,const M4& camera,const M4& shake,V3 handOffset,const AnimationInstance* overlay) {
    apply(upper);if(overlay)apply(*overlay);
    auto sampled=[](const AnimationInstance& state){return state.canSample(1)&&
        (state.activeClip()||state.previousAnimationClip());};
    sampledPose|=sampled(upper)||(overlay&&sampled(*overlay));
    pose.transform(soldierFirstPersonRoot(camera,shake,definition.center1pHands,handOffset));
#ifndef __ANDROID__
    for(auto& p:parts)p.geometry.update(pose);
#endif
    // Android consumes the same skeleton in its viewmodel pass and skins
    // on demand only when hardware skinning cannot be used.
}
}
