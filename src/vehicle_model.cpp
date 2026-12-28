// SPDX-License-Identifier: GPL-3.0-or-later
#include "object_template_classes132.hpp"
#include "object_distance_lod.hpp"
#include "vehicle_entry_radius.hpp"
#include "object_spring151.hpp"
#include "vehicle_model.hpp"
#include "lens_flare.hpp"
#include "asset_spelling.hpp"
#ifdef OPENBF42_COMPONENT_TEST
#include "vehicle_audit.hpp"
#include "terrain.hpp"
#include <iostream>
#endif
#include "bundle_child_variant.hpp"
#include "conquest.hpp"
#include "original_object_template_methods160.hpp"
#include "template_mask_console.hpp"
#include "console_vector.hpp"
#include "console_reused_float.hpp"
#include "object_rotational149.hpp"
#include "geometry_scale.hpp"
#include "geometry_reference.hpp"
#include "template_child_transform.hpp"
#include "console_arguments.hpp"
#include "level_textures.hpp"
#include "standard_mesh_material.hpp"
#include "sound_script_path.hpp"
#include "level_object_scripts.hpp"
#include "collision_transform.hpp"
#include "collision_geometry.hpp"
#include <algorithm>
#include <cctype>
#include <functional>
#include <iostream>
#include <regex>
#include <set>
#include <sstream>
#include <unordered_map>
namespace bf {
bool vehicleDistanceInteriorLeaf(const VehicleDistanceRender& visual,size_t selected){
    return selected==0&&visual.levels.size()>1&&(visual.nearInstrument||
        (!visual.levels.front().mesh.empty()&&std::all_of(visual.levels.begin()+1,visual.levels.end(),
            [](const auto& node){return node.mesh.empty()&&node.seatedParts.empty();})));
}
namespace {
void demand(bool ok,const std::string& reason){if(!ok)throw std::runtime_error(reason);}
using Commands=std::vector<std::pair<std::string,std::string>>;
bool crosshairIconCommand(std::string_view key){
    return key=="objecttemplate.crosshairicon"||key=="objecttemplate.setcrosshairicon"||key=="objecttemplate.getcrosshairicon";
}
Commands commands(const std::string& text,std::vector<size_t>* sourceLines=nullptr) {
    Commands out;std::istringstream in(text);std::string line;bool block=false;size_t lineNumber=0;
    while(std::getline(in,line)) {
        ++lineNumber;
        std::istringstream ls(line);std::string key,args;ls>>key;key=canonical(key);
        if(key=="beginrem"){block=true;continue;}if(key=="endrem"){block=false;continue;}
        if(block||key.empty()||key=="rem")continue;
        std::getline(ls,args);auto first=args.find_first_not_of(" \t\r");
        if(first==std::string::npos){if(key!="objecttemplate.setsoldierexitlocation"&&key!="else"&&key!="endif")continue;args.clear();}
        else args=args.substr(first,args.find_last_not_of(" \t\r")-first+1);
        if(key=="objecttemplate.addtemplate"){
            auto words=originalConsoleArguments(args);if(words.size()!=1)continue;
            args=std::move(words.front());
        }else if(key!="objecttemplate.setposition"&&key!="objecttemplate.setsoldierexitlocation"&&!crosshairIconCommand(key)&&args.size()>1&&args.front()=='"'&&args.back()=='"')args=args.substr(1,args.size()-2);
        out.emplace_back(key,args);
        if(sourceLines)sourceLines->push_back(lineNumber);
    }return out;
}
V3 vec(std::string text) {
    std::replace(text.begin(),text.end(),'/',' ');std::istringstream in(text);float x,y,z;std::string rest;
    demand(bool(in>>x>>y>>z)&&!(in>>rest)&&std::isfinite(x)&&std::isfinite(y)&&std::isfinite(z),"Invalid vehicle vector: "+text);return {x,y,z};
}
bool isRotationalTemplate(const std::string& type) {
    return type=="rotationalbundle"||type=="landinggear"||type=="engine"||type=="wing"||type=="floatingbundle";
}
std::optional<V3> rotationMaximum(const std::string& argument) {
    // ConsoleClass187::setArgFromString0x185228 reuses one float. A failed
    // FIRST read leaves it unwritten; the original nevertheless sets all axes.
    // Explicit compatibility repair: ignore that assignment as a whole, keeping
    // the preceding maximum (or RotationalBundleTemplate's zero default).
    std::istringstream input(argument);input.imbue(std::locale::classic());float first;
    if(!(input>>first))return {};
    const auto axes=originalConsoleReusedFloatComponents<3>(argument,"maxRotation");
    return V3{axes[0],axes[1],axes[2]};
}
struct Object {TemplatePlacementHistory transforms;std::map<int,std::string> teamGeometry;std::string type,geometry,source,authoredName;std::vector<Placement> children;std::vector<std::string> muzzlePositions;std::map<size_t,int> childVariants;std::map<std::string,std::string> properties;std::vector<std::string> soundScripts;std::vector<std::pair<std::string,std::string>> areaCommands;std::vector<size_t> animationBoneChildren;std::vector<int> pcoPositionIds;uint32_t collisionGroups=0,seatFlags=0;std::optional<SupplyDepotDefinition> supply;std::optional<ObjectSpawnerDefinition> spawner;std::vector<SkeletonIKDeclaration> skeletonIK;size_t sourceLine=0;};
struct Geometry {std::string type,file;V3 scale={1,1,1};std::string skin,authoredFile;};
struct Catalog {
    int activeMember=0;
    std::vector<std::string> consoleWarnings;
    std::set<std::string> armorEffectResources;
    VehicleModels::EffectBindings effects;
    std::map<std::string,OriginalConsoleBoolArgument> templateBoolArguments;
    std::map<std::string,std::string> templateStringArguments;
    std::map<std::string,float> engineArguments;
    TemplateMaskConsole symbols;
    std::string spawnFile;
    bool modeScope=false;
    std::map<std::string,std::string> modeSpawners;
    std::vector<std::string> modeDeclarations;
    const Vfs& files;
    explicit Catalog(Vfs& assets):symbols(assets),files(assets){}
    std::map<std::string,Object> objects;std::map<std::string,Geometry> geometries;
    std::map<std::string,std::string> invalid;
    std::map<std::string,uint32_t> selectors;
    std::map<std::string,size_t> selectorDistances;
    std::map<std::string,std::vector<float>> selectorDistanceValues;
    std::map<std::string,std::string> selectorPaths;
    std::map<std::string,std::vector<float>> selectorComparisons;
    std::set<std::string> destroyedSelectors;
    struct Active {std::string object,geometry,selector;};
    void apply(const AiStartupCommand& command,Active& active){
        auto& [object,geometry,selector]=active;
        const auto source=originalArchivePath(command.source.file);
        const auto sourceLine=command.source.line;
        const auto key=canonical(command.name);
        if(command.args.empty()&&key!="objecttemplate.setsoldierexitlocation"&&key!="objecttemplate.initlensflares")return;
        if(key=="objecttemplate.addtemplate"&&command.args.size()!=1){
            consoleWarnings.push_back(source+":"+std::to_string(sourceLine)+": addTemplate requires one child");
            return;
        }
        // Preserve quoting for multiword names and console setters with
        // explicit child indices. Never substitute a first-created node
        // solely because another module uses the same spelling.
        auto args=command.args.size()==1&&key!="objecttemplate.setposition"&&
            key!="objecttemplate.setsoldierexitlocation"&&!crosshairIconCommand(key)?
            command.args.front():levelCommandArguments(command.args);
        try {
        if(key=="objecttemplate.seatflags"||key=="objecttemplate.addtocollisiongroup"){
            auto mask=symbols.execute({source,sourceLine},key,args,!object.empty(),consoleWarnings);
            if(!mask)return;
            auto& current=objects[object];
            if(key=="objecttemplate.seatflags")current.seatFlags|=mask->bits;
            else current.collisionGroups|=mask->bits;
            current.properties[key.substr(15)]=mask->text;
            return;
        }
        if(key=="lodselectortemplate.create") {
            originalConsoleArgumentCount(command.args.size(),2,2);
            const auto type=canonical(command.args[0]);selector=canonical(command.args[1]);
            // Like geometry and object creation, the first registered
            // selector owns its children. A lower-priority declaration
            // cannot reverse the order of a replacement cockpit.
            if(selectors.count(selector)){selector.clear();return;}
            selectors[selector]=originalLodSelectorClass(type);
            selectorDistances[selector]=0;selectorDistanceValues[selector].clear();selectorPaths[selector].clear();selectorComparisons[selector].clear();destroyedSelectors.erase(selector);
        }else if(key=="lodselectortemplate.addloddistance"&&!selector.empty()) {
            ++selectorDistances[selector];auto& distances=selectorDistanceValues[selector];float d=std::stof(args);
            demand(std::isfinite(d),"Nonfinite authored LOD distance");
            if(selectors.at(selector)==distanceCompareLodSelectorClass)distances.assign(1,d);
            else distances.insert(std::upper_bound(distances.begin(),distances.end(),d),d);
        }else if((key=="lodselectortemplate.setpath"||key=="lodselectortemplate.path")&&!selector.empty())selectorPaths[selector]=args;
        else if(key=="lodselectortemplate.addlodcomparison"&&!selector.empty())selectorComparisons[selector].push_back(std::stof(args));
        else if(key=="lodselectortemplate.hasdestroyedlod"&&!selector.empty()) {
            if(args=="1")destroyedSelectors.insert(selector);else destroyedSelectors.erase(selector);
        }else if(key=="objecttemplate.create") {
            originalConsoleArgumentCount(command.args.size(),2,2);
            const auto& type=command.args[0];const auto& authoredName=command.args[1];object=canonical(authoredName);
            // A map may give its spawner the same public name as the
            // vehicle it creates. Resolve map placements in their own
            // scope while leaving child references in the vehicle scope.
            if((modeScope||source==spawnFile)&&canonical(type)=="objectspawner"&&objects.count(object)&&
               objects.at(object).source!=source){
                auto handle=spawnFile+"/"+object;
                modeSpawners.emplace(object,handle);object=handle;
            }
            // ObjectTemplateManager::create0x18ec80 clears active on a
            // duplicate; it never replaces the existing name/class.
            if(objects.count(object)){
                consoleWarnings.push_back(source+":"+std::to_string(sourceLine)+": duplicate object template "+object+"; retaining original declaration");
                object.clear();return;
            }
            Object declaration;declaration.authoredName=authoredName;declaration.type=canonical(type);declaration.source=source;declaration.sourceLine=sourceLine;
            objects[object]=std::move(declaration);
            if(modeScope)modeDeclarations.push_back(object);
            if(canonical(type)=="supplydepot")objects[object].supply.emplace();
            if(canonical(type)=="objectspawner")objects[object].spawner.emplace();
        }else if(key=="objecttemplate.active"){
            object=canonical(args);
            if((modeScope||source==spawnFile)&&modeSpawners.count(object))object=modeSpawners.at(object);
            if(!objects.count(object))object.clear();
        }
        else if(key=="geometrytemplate.create") {
            originalConsoleArgumentCount(command.args.size(),2,2);
            const auto& type=command.args[0];geometry=canonical(command.args[1]);
            if(geometries.count(geometry)){geometry.clear();return;}
            geometries[geometry]={canonical(type),"",{1,1,1},"",""};
        }else if(key=="geometrytemplate.active"){
            geometry=canonical(args);if(!geometries.count(geometry))geometry.clear();
        }
        else if(key=="geometrytemplate.file"&&!geometry.empty()&&!args.empty()){
            geometries[geometry].authoredFile=args;geometries[geometry].file=canonical(args);
        }
        else if(key=="geometrytemplate.scale"&&!geometry.empty())geometries[geometry].scale=originalGeometryTemplateScale(args);
        else if(key=="geometrytemplate.setskin"&&!geometry.empty())geometries[geometry].skin=canonical(args);
        else if(key.rfind("objecttemplate.",0)==0&&!object.empty()) {
            auto& o=objects[object];auto property=key.substr(15);
            if(o.type=="engine"&&projectOriginalEngineScalar149(property,command,engineArguments,o.properties,consoleWarnings))return;
            if(o.type=="lensflare"){
                auto& flare=effects.flares[object];
                if(!flare){flare=std::make_shared<LensFlareDefinition>();flare->name=object;}
                try{
                    auto result=applyLensFlareProperty(*flare,command,[](const std::string& path){return path;});
                    if(result.status==AiStartupCommandStatus::Applied)return;
                }catch(const std::bad_alloc&){throw;}
                catch(const std::exception& e){
                    // A rejected legacy or malformed part has no bearing
                    // on the rest of the object or the weapon that owns it.
                    consoleWarnings.push_back(source+":"+std::to_string(sourceLine)+": "+key+": "+e.what());
                    return;
                }
            }
            if(property=="attachtolistener"||property=="setattachtolistener"||property=="getattachtolistener"){
                originalConsoleArgumentCount(command.args.size(),0,1);
                if(!command.args.empty())o.properties["setattachtolistener"]=
                    templateBoolArguments["attachtolistener"].extract(command.args.front())?"1":"0";
                return;
            }
            if(property=="setmaterial")property="material";
            if(o.type=="spring"&&property=="setgrip")property="grip";
            if(o.type=="spring"&&(property=="strength"||property=="setstrength"||property=="getstrength"||
                property=="damping"||property=="setdamping"||property=="getdamping")){
                // These retail console names all address two SpringTemplate
                // fields. Preserve write order if a mod mixes spellings.
                const auto words=originalConsoleArguments(args);
                originalConsoleArgumentCount(words.size(),0,1);
                if(!words.empty())o.properties[property.find("strength")!=std::string::npos?"setstrength":"setdamping"]=words.front();
                return;
            }
            // Module_World registration0x170e08/0x170e0c requires one
            // argument. An empty setter reports an arity error and leaves
            // the prior/default ID intact, rather than storing empty text.
            if(o.type=="spawnpoint"&&property=="setspawnid")
                originalConsoleArgumentCount(originalConsoleArguments(args).size(),1,1);
            if(property=="addworkonmaterial"&&o.type=="effectbundle"){
                originalConsoleArgumentCount(command.args.size(),1,1);
                effects.definitions[object].materials.push_back(std::stoi(command.args.front()));
                return;
            }
            if(property=="addarmoreffect"){
                const auto& words=command.args;
                originalConsoleArgumentCount(words.size(),3,3);
                try{
                    const auto name=canonical(words[1]);
                    const auto position=originalConsoleVector3(words[2]);
                    effects.damage[object].push_back({std::stoi(words[0]),name,position});
                    if(name!="none")armorEffectResources.insert(name);
                }catch(const std::exception& error){
                    consoleWarnings.push_back(source+":"+std::to_string(sourceLine)+": "+object+" "+key+": "+error.what());
                }
            }
            if(property=="createinvisible"){
                if(!args.empty())o.properties[property]=templateBoolArguments[property].extract(args)?"1":"0";
                return;
            }
            if(o.supply){
                // Keep the same per-command arity check as the console
                // registry. Reject a bad row before changing depot state.
                if(property=="addvehicletype"||property=="addammotype"||property=="sethealth"){
                    const size_t arity=property=="sethealth"?3:4;
                    originalConsoleArgumentCount(originalConsoleArguments(args).size(),arity,arity);
                }
                o.supply->command(property,args);
            }
            if(o.spawner){
                const auto member=originalObjectTemplateMember(property);
                if(member=="spawndelayatstart"||member=="holdobject"||member=="teamonvehicle")
                    args=templateBoolArguments[std::string(member)].extract(args)?"1":"0";
                o.spawner->command(property,args);
                if(property=="objecttemplate"||property=="setobjecttemplate")return;
            }
            // Both console spellings occur in the supplied vehicle data.
            // Preserve execution order when a template writes either form.
            if(property=="sethascollisionphysics"||property=="sethasresponsephysics"||
                    property=="sethasmobilephysics"||property=="sethaspointphysics")property=property.substr(3);
            if(o.type=="firearms"&&property=="addfirearmsposition"){
                const auto words=originalConsoleArguments(args);
                originalConsoleArgumentCount(words.size(),2,2);
                o.muzzlePositions.push_back(words[0]);return;
            }
            if(o.type=="firearms"&&(property=="visibledummyprojectiletemplate"||property=="setvisibledummyprojectiletemplate")){
                const auto words=originalConsoleArguments(args);
                originalConsoleArgumentCount(words.size(),0,1);
                if(!words.empty())o.properties["visibledummyprojectiletemplate"]=canonical(words[0]);
                return;
            }
            // Retail setter ignores its argument and restores the ordinary
            // 10-second lifetime / 8-second fade start (0x19c45c).
            if(property=="sinkintolandafterdeathspeed"){o.properties["timetoliveafterdeath"]="10";o.properties["timetostartfadeafterdeath"]="8";o.properties["fadeattimetoliveafterdeath"]="1";}
            if(o.type=="playercontrolobject"&&(property=="vehiclefov"||property=="setvehiclefov"||property=="getvehiclefov")){
                auto words=originalConsoleArguments(args);
                originalConsoleArgumentCount(words.size(),0,1);
                if(!words.empty())o.properties["vehiclefov"]=words.front();
                return;
            }
            if(o.type=="playercontrolobject"&&crosshairIconCommand(key)){
                const auto words=originalConsoleArguments(args);
                originalConsoleArgumentCount(words.size(),0,1);
                if(!words.empty())o.properties["setcrosshairicon"]=originalRetainedConsoleWord(templateStringArguments,"pco.crosshairicon",words.front());
                return;
            }
            if(property=="setpcoid"||property=="setcameraid"||property=="setsaveinseparatefile")property=property.substr(3);
            if((property=="lesseryawatspeed"||property=="setlesseryawatspeed")&&
                    (isRotationalTemplate(o.type)||o.type=="camera")){
                // RotationalBundleTemplate::setLesserYawAtSpeed0x199b24
                // writes the threshold and enabled byte ONLY for >0.
                // A later zero/negative assignment retains the prior value.
                const float value=originalConsoleScalar(args,"lesserYawAtSpeed");
                if(value<=0)return;
                property="setlesseryawatspeed";
            }
            if(property=="setmaxrotation"&&isRotationalTemplate(o.type)&&!rotationMaximum(args)){
                consoleWarnings.push_back(source+":"+std::to_string(sourceLine)+": "+object+".maxRotation: malformed first component; retaining prior/default maximum instead of original unwritten value");
                return;
            }
            if(property=="setsoldierexitlocation"&&o.type=="playercontrolobject"){
                // ConsoleClass4800x104b64 requires exactly two arguments;
                // invocation0x139654 has no one-argument/default-rotation path.
                // Reject the whole assignment, preserving prior/default exit.
                const auto words=originalConsoleArguments(args);
                originalConsoleArgumentCount(words.size(),2,2);
                try{
                    (void)originalConsoleVector3(words[0]);(void)originalConsoleVector3(words[1]);
                    o.properties[property]=words[0]+" "+words[1];
                }catch(const std::runtime_error& error){
                    consoleWarnings.push_back(source+":"+std::to_string(sourceLine)+": "+object+" "+error.what());
                }
                return;
            }
            if(o.type=="areaobject"&&(property=="addlinepoint"||property=="triggerradius"))
                o.areaCommands.emplace_back(property,args);
            if(property=="loadsoundscript")o.soundScripts.push_back(objectSoundScriptPath(files,source,args));
            if(property=="addpcoposid"){size_t end;int id=std::stoi(args,&end);demand(end==args.size(),"Invalid PCO position ID");o.pcoPositionIds.push_back(id);}
            else if(property=="setteamgeometry") {std::istringstream in(args);int team;std::string geometry;if(in>>team>>geometry)o.teamGeometry[team]=canonical(geometry);}
            else if(property=="geometry"||property=="setgeometry") {
                // ConsoleObjects::getConsoleObject0x3917b8 strips the set
                // prefix for writable properties. Both spellings call
                // SimpleObjectTemplate::setGeometry0x8073a0 in script order.
                originalConsoleArgumentCount(command.args.size(),0,1);
                if(!command.args.empty())o.geometry=canonical(command.args.front());
            }
            else if(property=="addtemplate"){o.children.push_back({canonical(args)});activeMember=int(o.children.size())-1;}
            else if(property=="removetemplate"){
                originalConsoleArgumentCount(command.args.size(),1,1);
                if(auto member=removeTemplateChild(canonical(args),activeMember,o.children)){
                    o.transforms.remove(*member);
                    remapChildMetadata(*member,o.childVariants,o.skeletonIK);
                    auto& bones=o.animationBoneChildren;
                    bones.erase(std::remove(bones.begin(),bones.end(),*member),bones.end());
                    for(auto& index:bones)if(index>*member)--index;
                }
            }
            else if(property=="setactivetemplate"){
                originalConsoleArgumentCount(command.args.size(),1,1);
                selectTemplateChild(command.args,activeMember,o.children.size());
            }else if(property=="setrandomgeometries") {
                const auto& words=command.args;
                originalConsoleArgumentCount(words.size(),1,2);
                const auto integer=[](const std::string& text){int value;std::istringstream in(text);in.imbue(std::locale::classic());demand(bool(in>>value),"Unresolved child variant/member integer: "+text);return value;};
                const int value=integer(words[0]);
                const int member=words.size()==2?integer(words[1]):activeMember;
                if(member>=0&&size_t(member)<o.children.size()){
                    o.childVariants[size_t(member)]=value;
                    o.children[size_t(member)].variants=unsigned(std::max(0,value));
                }
            }
            else if(property=="addskeletonik") {
                // The validator at 0x121690 calls getActiveTemplate's
                // queryImplementation(CID_AnimatedBundleTemplate). These
                // four registered classes expose that implementation.
                if(o.type!="animatedbundle"&&o.type!="controlpoint"&&o.type!="firearms"&&o.type!="handfirearms"){
                    if(originalObjectTemplateClass132(o.type))
                        throw OriginalConsoleRejectedCommand("Active template does not support AnimatedBundle skeleton IK");
                    throw std::runtime_error("Unrecovered IK template class: "+o.type);
                }
                std::istringstream values(args);std::string bone,position,rotation,extra;
                demand(bool(values>>bone>>position>>rotation)&&!(values>>extra),"Invalid skeleton IK declaration");
                std::replace(bone.begin(),bone.end(),'_',' ');
                o.skeletonIK.push_back({bone,vec(position),vec(rotation),int(o.children.size())-1,{},source,sourceLine});
            }
            else if(property=="useasbone"){demand(!o.children.empty(),"Bone marker has no child");o.animationBoneChildren.push_back(o.children.size()-1);}
            else if(property=="setposition"||property=="setrotation"){
                originalConsoleArgumentCount(command.args.size(),1,2);
                o.transforms.assign(property=="setposition",command.args,activeMember,o.children,source+":"+std::to_string(sourceLine)+": ");
            }
            else if(property!="setobjecttemplate")o.properties[property]=args;
        }
        }catch(const OriginalConsoleRejectedCommand& e){
            consoleWarnings.push_back(source+":"+std::to_string(sourceLine)+": "+key+": "+e.what());
        }catch(const std::exception& e){
            auto reason=source+":"+std::to_string(sourceLine)+": "+e.what();
            if(key=="objecttemplate.setposition"||key=="objecttemplate.setrotation"||key=="objecttemplate.setactivetemplate"){
                // A rejected overwrite preserves the prior value. A first
                // invalid field may still be repaired by a later command.
                consoleWarnings.push_back(reason+" ("+object+" "+key+" "+args+")");
            }else invalid[object.empty()?geometry:object]=reason;
        }
    }
};
// A variant can ship the common far body and wreck but refer to an absent
// near mesh pair. Use only an unambiguous, complete near branch from the
// same two authored LODs. Keep the target's controllers and camera transform.
void recoverBodyDetail(Catalog& catalog,Vfs& files,const std::string& level){
    using Family=std::pair<std::string,std::string>;
    struct Detail {Object* selector;Object* outside;Object* inside;V3 eye;};
    std::map<Family,std::vector<Detail>> groups;
    auto node=[&](const Placement& child)->Object*{
        auto it=catalog.objects.find(child.name);
        return it==catalog.objects.end()||catalog.invalid.count(child.name)?nullptr:&it->second;
    };
    auto selector=[&](const Object& o){
        auto it=o.properties.find("lodselector");
        return it==o.properties.end()?std::string{}:canonical(it->second);
    };
    auto neutral=[](const Placement& child){
        return simd::all(child.rotation==V3{})&&simd::all(child.scale==V3{1,1,1});
    };
    for(auto& [id,object]:catalog.objects){
        if(object.type!="lodobject"||object.children.size()!=3||!object.childVariants.empty())continue;
        const auto lod=selector(object);
        if(!catalog.destroyedSelectors.count(lod)||catalog.selectorDistances.at(lod)!=1||
           catalog.selectors.at(lod)!=distanceCompare2LodSelectorClass)continue;
        auto* nearBody=node(object.children[0]);auto* farBody=node(object.children[1]);auto* wreck=node(object.children[2]);
        if(!nearBody||!farBody||!wreck||nearBody->type!="bundle"||nearBody->children.size()<2||
           farBody->geometry.empty()||wreck->geometry.empty()||farBody->geometry==wreck->geometry)continue;
        const auto& slot=nearBody->children[0];const auto& camera=nearBody->children[1];
        auto* views=node(slot);auto* eye=node(camera);
        if(!views||!eye||eye->type!="camera"||!neutral(camera)||!neutral(slot)||views->type!="lodobject"||
           views->children.size()!=2||!views->childVariants.empty())continue;
        auto type=catalog.selectors.find(selector(*views));
        if(type==catalog.selectors.end()||type->second!=distanceCompareLodSelectorClass)continue;
        auto& exterior=views->children[0];auto& interior=views->children[1];
        auto* outer=node(exterior);auto* inner=node(interior);
        if(!outer||!inner||!outer->children.empty()||!inner->children.empty()||
           !neutral(exterior)||!neutral(interior)||!simd::all(exterior.position==V3{})||
           !simd::all(interior.position==V3{}))continue;
        groups[{farBody->geometry,wreck->geometry}].push_back({views,outer,inner,camera.position-slot.position});
    }
    auto available=[&](const Object* o)->std::optional<bool>{
        auto g=catalog.geometries.find(o->geometry);
        if(g==catalog.geometries.end()||g->second.type!="standardmesh"||g->second.file.empty())return {};
        return files.contains(resolveGeometryFile(files,level,g->second.file));
    };
    for(const auto& [family,group]:groups){
        if(group.size()<2)continue;
        const Detail* donor=nullptr;
        for(const auto& item:group)if(available(item.outside)==true&&available(item.inside)==true){
            if(donor&&donor->selector!=item.selector){donor=nullptr;break;}
            donor=&item;
        }
        if(!donor)continue;
        // The full collision mesh must belong to the far model's own
        // geometry family. A shared wreck on its own is insufficient.
        const auto& low=family.first;
        if(low.size()<=3||low.compare(low.size()-3,3,"_l1")||
           donor->outside->geometry!=low.substr(0,low.size()-3)+"_m1")continue;
        for(const auto& item:group){
            if(available(item.outside)!=false||available(item.inside)!=false)continue;
            catalog.consoleWarnings.push_back("Resolved missing body pair "+item.outside->geometry+" "+item.inside->geometry+
                " via "+low+" "+family.second+" -> "+donor->outside->geometry+" "+donor->inside->geometry);
            item.outside->geometry=donor->outside->geometry;
            item.inside->geometry=donor->inside->geometry;
            // Offset the interior only, preserving its eye-relative origin.
            item.selector->children[1].position=item.eye-donor->eye;
        }
    }
}
void recoverGeometryNames(Catalog& catalog,Vfs& files,const std::string& level,
                          const std::vector<std::string>& assets,const std::set<std::string>& requested){
    if(requested.empty())return;
    SpellingIndex names,meshes;
    for(const auto& [id,geo]:catalog.geometries)names.record(id,id);
    const std::string base="standardmesh/",local=canonical(level)+"/"+base;
    for(const auto& path:assets){
        const size_t skip=path.rfind(base,0)==0?base.size():path.rfind(local,0)==0?local.size():0;
        if(!skip||path.size()<skip+4||path.compare(path.size()-3,3,".sm")!=0)continue;
        const auto id=path.substr(skip,path.size()-skip-3);
        meshes.record(id,id);
    }
    // A variant can prefix an entire module while sharing its donor's
    // geometry library. Require all three identifiers (folder, object and
    // geometry) to agree after the same removal.
    std::map<std::string,std::set<std::string>> inherited;
    for(const auto& [owner,item]:catalog.objects){
        if(!requested.count(item.geometry)||catalog.geometries.count(item.geometry))continue;
        const auto parent=std::filesystem::path(item.source).parent_path();
        const auto folder=parent.filename().string();
        if(folder.empty()||owner.rfind(folder,0)!=0||item.geometry.rfind(folder,0)!=0)continue;
        for(size_t n=1;n+2<folder.size();++n){
            const auto other=catalog.objects.find(owner.substr(n));
            if(other==catalog.objects.end()||other->second.geometry!=item.geometry.substr(n))continue;
            // A non-animated display copy may intentionally be a SimpleObject
            // in one variant. Only its geometry can be inherited, never its
            // component type, motion properties, attachment or child list.
            if(other->second.type!=item.type&&item.type!="simpleobject")continue;
            const auto donor=std::filesystem::path(other->second.source).parent_path();
            if(donor.parent_path()!=parent.parent_path()||donor.filename().string()!=folder.substr(n))continue;
            inherited[item.geometry].insert(other->second.geometry);
        }
    }
    std::map<std::string,Geometry> additions;
    for(const auto& id:requested){
        if(catalog.geometries.count(id)||id.find(':')!=std::string::npos||id.find("..")!=std::string::npos)continue;
        auto match=names.find(id);
        const auto it=inherited.find(id);
        if(match.empty()&&it!=inherited.end()&&it->second.size()==1)match=*it->second.begin();
        // A single variant letter can be attached to either token in a
        // two-part geometry name. Require independent declarations for both
        // the base and the variant pointing at exactly the same file.
        const auto sep=id.find('_'),end=id.rfind('_');
        if(match.empty()&&sep!=std::string::npos&&end>sep+2&&id.substr(end)=="_m1"){
            auto plain=id.substr(0,end-1)+id.substr(end);
            auto shifted=id.substr(0,sep)+id[end-1]+id.substr(sep,end-1-sep)+id.substr(end);
            auto a=catalog.geometries.find(plain),b=catalog.geometries.find(shifted);
            if(a!=catalog.geometries.end()&&b!=catalog.geometries.end()&&a->second.file==b->second.file&&
               a->second.type==b->second.type&&simd::all(a->second.scale==b->second.scale))match=shifted;
        }
        if(!match.empty()){
            auto entry=catalog.geometries.find(match);
            if(entry==catalog.geometries.end())continue;
            const auto& g=entry->second;
            if(g.type!="standardmesh"||g.file.empty()||!files.contains(resolveGeometryFile(files,level,g.file)))continue;
            additions.emplace(id,g);
        }else{
            auto file=meshes.find(id);
            if(file.empty()&&id.size()>3&&id.compare(id.size()-3,3,"_m1")==0)
                file=meshes.find(id.substr(0,id.size()-3));
            if(file.empty()||!files.contains(resolveGeometryFile(files,level,file)))continue;
            additions.emplace(id,Geometry{"standardmesh",file,{1,1,1},"",file});
            match=file+".sm";
        }
#ifdef OPENBF42_COMPONENT_TEST
        if(std::getenv("OB42_MAP_CHECK")||std::getenv("OB42_PARK_PROJECT"))
            std::cout<<"GEOMETRY_RESOLVED "<<id<<" "<<match<<"\n";
#endif
    }
    catalog.geometries.merge(additions);
}
// Recover a spelling only from mounted, fully declared roots. A similar
// label in the menu or another mod's archive is never sufficient evidence.
std::string unnumberedKit(const std::string& id){
    if(id.size()>1&&id[0]>='1'&&id[0]<='9'&&id[1]>='a'&&id[1]<='z')return id.substr(1);
    return id;
}
bool transposedAssetLetters(const std::string& a,const std::string& b){
    if(a.size()<5||a.size()!=b.size())return false;
    const auto i=size_t(std::mismatch(a.begin(),a.end(),b.begin()).first-a.begin());
    return i>0&&i+2<a.size()&&a[i]>='a'&&a[i]<='z'&&a[i+1]>='a'&&a[i+1]<='z'&&
           a[i]==b[i+1]&&a[i+1]==b[i]&&a.compare(i+2,std::string::npos,b,i+2,std::string::npos)==0;
}
bool droppedKitLetter(const std::string& a,const std::string& b){
    if(a.size()<12||b.size()!=a.size()+1)return false;
    const auto i=size_t(std::mismatch(a.begin(),a.end(),b.begin()).first-a.begin());
    return i>=5&&i+4<=a.size()&&b[i]>='a'&&b[i]<='z'&&a.compare(i,std::string::npos,b,i+1,std::string::npos)==0;
}
// Some spawners spell a single designation with a decimal digit while
// the actual template was registered using a Roman numeral. Require the
// rest of the identifier, including any variant suffix, to be identical.
bool sameNumericDesignation(const std::string& id,const std::string& registered){
    static constexpr const char* numerals[]={"","i","ii","iii","iv","v","vi","vii","viii","ix"};
    auto digit=id.find_first_of("0123456789");
    if(digit==std::string::npos||digit<3||id[digit]=='0'||id.find_first_of("0123456789",digit+1)!=std::string::npos)
        return false;
    return registered==id.substr(0,digit)+numerals[id[digit]-'0']+id.substr(digit+1);
}
bool matchingPeer(const std::string& requested,const std::string& id,const Object& item,VehicleComponentBinding accepts){
    if(item.type=="playercontrolobject"){
        if(requested.size()<5||id.rfind(requested,0)!=0)return false;
        auto suffix=id.substr(requested.size());
        return !suffix.empty()&&suffix.find_first_not_of("ivx")==std::string::npos;
    }
    if(item.type!="kit")return false;
    // A mode-specific spelling must be confirmed both by the same team
    // slot in a sibling script and by a matching part in the peer kit.
    if(accepts&&accepts(requested.c_str(),id.c_str(),"kitpeer"))
        for(const auto& child:item.children)
            if(accepts(id.c_str(),child.name.c_str(),"kitpeeritem"))return true;
    auto slot=unnumberedKit(id);
    const auto sep=requested.find('_');
    if(sep==std::string::npos||sep<2||slot.compare(0,sep+1,requested,0,sep+1)!=0)return false;
    // Retain the affiliation and require the exact same role suffix on
    // the reference, the peer kit, and the kit's actual geometry name.
    const auto from=item.geometry.find('_'),to=item.geometry.rfind('_');
    if(from==std::string::npos||to<=from+3)return false;
    auto part=item.geometry.substr(from+1,to-from-1);
    const auto ends=[&](const std::string& s){return s.size()>=part.size()&&s.compare(s.size()-part.size(),part.size(),part)==0;};
    return ends(requested)&&ends(slot);
}
void recoverSpawnNames(Catalog& catalog,Vfs& files,const std::string& level,VehicleComponentBinding accepts){
    std::map<std::tuple<std::string,uint32_t,std::string>,std::string> resolved;
    const auto folder=canonical(level)+"/";
    const auto recover=[&](const std::string& needed,uint32_t side,const std::string& spawner){
        std::set<std::string> folded,variants,spelling;
        const auto token=compactAssetId(needed);
        const auto role=unnumberedKit(needed);
        for(const auto& [name,item]:catalog.objects){
            const bool kit=item.type=="kit";
            if(!kit&&item.type!="playercontrolobject")continue;
            if(item.children.empty())continue;
            // The spawner's side selects a slot. The kit keeps its own
            // authored affiliation, even for captured equipment.
            if(token==compactAssetId(name)){folded.insert(name);continue;}
            if(kit){
                if(unnumberedKit(name)==role)variants.insert(name);
                // Some kits add a nationality to the public template but
                // retain a directory named exactly like the old reference.
                if(name.size()>needed.size()+1&&name.compare(name.size()-needed.size(),needed.size(),needed)==0&&
                   name[name.size()-needed.size()-1]=='_'&&std::filesystem::path(item.source).parent_path().filename().string()==needed)
                    variants.insert(name);
                if(droppedKitLetter(needed,name))spelling.insert(name);
            }else if(needed.size()>5&&side>0&&side<=2&&needed[0]==char('0'+side)&&
                     needed.substr(1)==name&&item.properties.count("hasarmor")){
                variants.insert(name);
            }
            if(!kit&&item.properties.count("hasarmor")){
                if(sameNumericDesignation(needed,name))variants.insert(name);
                // A short designation also has to be a prefix of a child
                // declared in the same source, not just a suffix of the root.
                if(needed.size()>=5&&name.size()>needed.size()&&name.compare(name.size()-needed.size(),needed.size(),needed)==0){
                    auto prefix=name.substr(0,name.size()-needed.size());
                    if(prefix.size()>=2&&prefix.find_first_not_of("0123456789",1)==std::string::npos){
                        auto at=catalog.objects.lower_bound(needed);
                        for(;at!=catalog.objects.end()&&at->first.rfind(needed,0)==0;++at)
                            if(at->second.source==item.source&&at->second.type=="playercontrolobject"){variants.insert(name);break;}
                    }
                }
            }
            if(transposedAssetLetters(needed,name))spelling.insert(name);
        }
        if(!folded.empty())return folded.size()==1?*folded.begin():std::string{};
        if(!variants.empty()&&!spelling.empty())return std::string{};
        auto& choices=variants.empty()?spelling:variants;
        if(choices.size()==1)return *choices.begin();
        // When several slots supply the same kit, only an actual declaration
        // on this map for the same spawner and team can break the tie.
        if(choices.size()!=1){
            std::set<std::string> peers;
            for(const auto& other:{"singleplayer","conquest","coop"}){
                const auto path=folder+other+"/objectspawntemplates.con";
                if(!files.contains(path))continue;
                bool current=false;
                for(const auto& [key,args]:commands(files.text(path))){
                    std::istringstream words(args);std::string type,name;
                    if(key=="objecttemplate.create"){
                        current=bool(words>>type>>name)&&canonical(type)=="objectspawner"&&canonical(name)==spawner;
                    }else if(current&&key=="objecttemplate.setobjecttemplate"){
                        uint32_t team;
                        if(!(words>>team>>name)||team!=side)continue;
                        name=canonical(name);
                        auto found=catalog.objects.find(name);
                        if(found==catalog.objects.end())continue;
                        if(choices.count(name)||(choices.empty()&&matchingPeer(needed,name,found->second,accepts)))peers.insert(name);
                    }
                }
            }
            if(peers.size()==1)return *peers.begin();
        }
        return std::string{};
    };
    for(auto& [id,record]:catalog.objects){
        if(!record.spawner||record.source.rfind(folder,0)!=0)continue;
        auto& targets=record.spawner->templates;
        for(auto it=targets.begin();it!=targets.end();){
            auto& target=it->second;
            if(catalog.objects.count(target)){++it;continue;}
            if(target=="none"){
#ifdef OPENBF42_COMPONENT_TEST
                if(std::getenv("OB42_MAP_CHECK"))std::cout<<"EMPTY_SLOT "<<record.source<<" "<<id<<" "<<it->first<<" "<<target<<"\n";
#endif
                it=targets.erase(it);continue;
            }
            auto [slot,added]=resolved.try_emplace(std::make_tuple(target,it->first,id));
            if(added)slot->second=recover(target,it->first,id);
            if(!slot->second.empty()){
#ifdef OPENBF42_COMPONENT_TEST
                if(std::getenv("OB42_MAP_CHECK"))std::cout<<"SPAWN_RESOLVED "<<target<<" "<<slot->second<<" "<<record.source<<" "<<id<<" "<<it->first<<"\n";
#endif
                target=slot->second;
            }
            ++it;
        }
    }
}
Mesh mesh(Vfs& v,const std::string& path,bool partial,const LevelTexturePaths& levelTextures={},
          std::vector<StandardMeshBlend>* blends=nullptr) {
    // StandardMesh copies authored UV words verbatim, including unused NaNs
    // in retail vehicle consoles. Position, normal and index validation still
    // belongs to the shared decoder; the explicit partial projection may omit faces.
    const auto geometry=resolveLevelFile(v,v.levelPrefix(),path);
    // A level-specific material can have local textures or a different
    // alternative path even when the model is used on another map.
    std::optional<LevelTexturePaths> sourcePaths;
    if(geometry.rfind("bf1942/levels/",0)==0){
        auto slash=geometry.find('/',14);
        if(slash!=std::string::npos&&geometry.substr(0,slash)!=v.levelPrefix())
            sourcePaths.emplace(v,geometry.substr(0,slash));
    }
    const auto& textures=sourcePaths?*sourcePaths:levelTextures;
    if(std::filesystem::path(geometry).extension()==".tm"){
        auto result=decodeTreeMesh(v.read(geometry));
        for(auto& part:result.parts)part.texture=textures.resolve(v,part.texture);
        return result;
    }
    auto result=decodeStandardMesh(v.read(geometry),partial,NonfiniteMeshUv::PreserveOriginal);
    const auto rs=resolveLevelFile(v,v.levelPrefix(),path.substr(0,path.size()-3)+".rs");
    // Textureless helper geometry is also used by level-specific models.
    // Retain its authored mesh, bounds and collision when no .rs exists.
    applyStandardMeshMaterialScript(result,v,textures,v.contains(rs)?v.text(rs):std::string{},true,blends);
    return result;
}
}
VehicleModel materializeVehicleVariants(const VehicleModel& declaration,unsigned& ordinal) {
    if(declaration.variantTrees) {
        const auto& outcomes=declaration.variantTrees->outcomes;
        demand(!outcomes.empty(),"Empty vehicle child tree alternatives");
        originalBundleVariantName("",unsigned(outcomes.size()),ordinal);
        const auto& selected=outcomes.at(ordinal-1);
        ordinal=selected.finalOrdinal;
        auto model=selected.model;
        model.world=declaration.world;model.team=declaration.team;
        model.spawner=declaration.spawner;model.spawnPlacement=declaration.spawnPlacement;
        return model;
    }
    VehicleModel model=declaration;
    for(const auto& variants:declaration.leafVariants) {
        demand(!variants.alternatives.empty(),"Empty vehicle child variant declaration");
        const auto name=originalBundleVariantName(variants.baseName,unsigned(variants.alternatives.size()),ordinal);
        const auto& selected=variants.alternatives.at(ordinal-1);
        demand(selected.name==name,"Vehicle child variant ordinal/name mismatch");
        auto& slot=model.nodes.at(variants.node);const auto previous=slot;slot=selected;
        slot.parent=previous.parent;slot.relative=previous.relative;slot.model=previous.model;slot.authoredChildIndex=previous.authoredChildIndex;
        slot.seatedUntilExit=previous.seatedUntilExit;
        slot.seatedDistanceLimit=previous.seatedDistanceLimit;
        slot.seatedParts=previous.seatedParts;
        slot.seatedMesh=previous.seatedMesh;slot.seatedAlternative=previous.seatedAlternative;slot.seatedRelative=previous.seatedRelative;slot.seatedScale=previous.seatedScale;
    }
    return model;
}
VehicleModelIndex::VehicleModelIndex(const VehicleModel& model):entries(model.nodes.size()) {
    std::vector<std::vector<size_t>> children(entries.size());
    for(size_t i=0;i<entries.size();++i) {
        const auto& node=model.nodes[i];auto& entry=entries[i];
        if(node.properties.count("aitemplate"))declaredAI.push_back(i);
        demand(i==0?node.parent==-1:node.parent>=0&&size_t(node.parent)<i,"Vehicle model index requires one parent-first tree");
        if(node.parent>=0) {
            const auto parent=size_t(node.parent);children[parent].push_back(i);
            entry.owner=entries[parent].owner;
            entry.seatedUntilExitAncestor=entries[parent].seatedUntilExitAncestor||model.nodes[parent].seatedUntilExit;
            entry.seatedAncestor=entries[parent].seatedAncestor||model.nodes[parent].seatedAlternative||!model.nodes[parent].seatedMesh.empty();
        }
        if(node.type=="playercontrolobject")entry.owner=i;
    }
    // DFS intervals support interleaved parent-first input, not just contiguous
    // subtrees. The stack avoids a depth limit and never reorders runtime nodes.
    std::vector<std::pair<size_t,bool>> pending;if(!entries.empty())pending.push_back({0,false});size_t clock=0;
    while(!pending.empty()) {
        auto [i,leaving]=pending.back();pending.pop_back();
        if(leaving){entries[i].end=clock;continue;}
        entries[i].begin=clock++;pending.push_back({i,true});
        for(auto child=children[i].rbegin();child!=children[i].rend();++child)pending.push_back({*child,false});
    }
}
float VehicleNode::scalar(const std::string& key) const {
    if(type=="spring"&&(key=="setstrength"||key=="setdamping")&&!properties.count(key)){
        const ObjectSpringTemplate151 defaults;
        return key=="setstrength"?defaults.strength:defaults.damping;
    }
    if(type=="entrypoint"&&key=="setentryradius"){
        const auto authored=properties.find(key);
        return authored==properties.end()?originalEntryRadiusDefault:originalEntryRadiusArgument(authored->second);
    }
    const auto authored=properties.find(key);
    if(authored==properties.end())
        throw std::runtime_error(source+":"+std::to_string(sourceLine)+": "+name+" requires "+key);
    const auto& value=authored->second;
    if(!value.empty()&&std::isalpha(static_cast<unsigned char>(value.front()))){
        auto word=canonical(value);
        if(word=="c_true"||word=="true")return 1;
        if(word=="c_false"||word=="false")return 0;
        // Ordinary objects emitted as debris can share the particle writer's
        // fixed-value notation. Never reduce a random distribution to a scalar.
        if(word.rfind("crd_none/",0)==0&&(type=="simpleobject"||type=="bundle"||type=="animatedbundle")){
            const auto split=word.find('/',9);
            if(split!=std::string::npos&&(word.substr(split)=="/0/0"||word.substr(split)=="/0"))
                return originalConsoleScalar(word.substr(9,split-9),key.c_str());
        }
    }
    return originalConsoleScalar(value,key.c_str());
}
Mesh loadVehicleMesh(Vfs& assets,const std::string& path,bool partial,std::vector<StandardMeshBlend>* blends){
    return mesh(assets,path,partial,LevelTexturePaths(assets,assets.levelPrefix()),blends);
}
V3 defaultShaderSolidColor(const std::string& script) {
    V3 out={0,0,0}; // ShaderManager constructor230d80..8c.
    for(const auto& [key,value]:commands(script))if(key=="shadermanager.setdefaultshadersolidcolor") {
        const auto raw=vec(value);
        for(unsigned axis=0;axis<3;++axis) {
            demand(raw[axis]>=0&&raw[axis]<=1,"Unrecovered out-of-range default shader color");
            out[axis]=float(uint8_t(int(double(raw[axis])*255.0)))/255.0f;
        }
    }
    return out;
}
V3 VehicleNode::vector(const std::string& key) const {
    try{
        if(key=="setmaxrotation"&&isRotationalTemplate(type)){
            if(!properties.count(key))return {0,0,0}; // Constructor0x198d2c..34.
            const auto value=rotationMaximum(properties.at(key));
            demand(bool(value),"Unwritten original maxRotation input outside catalog repair");return *value;
        }
        if(key=="inertiamodifier"){
            // The Windows setter 0x512980 calls the shared vector extractor
            // 0x41ad50, reusing the same float for each component.
            const auto axes=originalConsoleReusedFloatComponents<3>(properties.at(key),key);
            return {axes[0],axes[1],axes[2]};
        }
        if(isRotationalTemplate(type)&&(key=="setminrotation"||key=="setpivotposition"||
            key=="setmaxspeed"||key=="setacceleration"||key=="setcontinousrotationspeed")){
            // Rotational template converters 0x184d80/1856d0/185b78/186020/
            // 1864c8 reuse one float, just like maxRotation. A shortened
            // value retains the last component; this is not zero padding.
            const auto axes=originalConsoleReusedFloatComponents<3>(properties.at(key),key);
            return {axes[0],axes[1],axes[2]};
        }
        return vec(properties.at(key));
    }
    catch(const std::exception& error){throw std::runtime_error(source+":"+std::to_string(sourceLine)+": "+name+"."+key+": "+error.what());}
}
size_t VehicleModel::find(const std::string& name) const {
    for(size_t i=0;i<nodes.size();++i)if(nodes[i].name==canonical(name))return i;
    throw std::runtime_error("Vehicle child not found: "+name);
}
void VehicleModel::updateTransforms() {
    for(size_t i=0;i<nodes.size();++i){auto& n=nodes[i];demand(n.parent<int(i),"Vehicle hierarchy is not parent-first");n.model=n.parent<0?n.relative:originalMatrixMultiply(n.relative,nodes[n.parent].model);}
    for(auto& alternative:destroyedRender)for(size_t i=0;i<alternative.nodes.size();++i) {
        auto& n=alternative.nodes[i];demand(n.parent<int(i),"Destroyed vehicle hierarchy is not parent-first");
        n.model=originalMatrixMultiply(n.relative,n.parent<0?nodes.at(alternative.lodNode).model:alternative.nodes.at(n.parent).model);
    }
}
namespace {
struct Spawn {Placement pose;std::optional<unsigned> team;int groupId=-1;};
std::vector<Spawn> modePlacements(const Catalog& catalog,const Commands& placementCommands){
    std::vector<Spawn> placements;
    for(const auto& [key,args]:placementCommands) {
        if(key=="object.create"){
            auto name=canonical(args);
            auto local=catalog.modeSpawners.find(name);
            placements.push_back({{local!=catalog.modeSpawners.end()?local->second:name},{}});
        }
        else if(!placements.empty()) {
            if(key=="object.absoluteposition")placements.back().pose.position=originalConsoleVector3(args);
            else if(key=="object.rotation")placements.back().pose.rotation=originalConsoleVector3(args);
            else if(key=="object.isvisible"||key=="object.setisvisible")
                placements.back().pose.visible=OriginalConsoleBoolArgument{}.extract(args);
            else if(key=="object.setteam")placements.back().team=unsigned(std::stoul(args));
            else if(key=="object.setosid")placements.back().groupId=std::stoi(args);
        }
    }
    return placements;
}
CaptureFlagDefinition flagDefinition(const Catalog& catalog,const Spawn& s,const Object& object){
    auto property=[](const Object& source,const std::string& key){
        auto it=source.properties.find(key);
        if(it==source.properties.end())it=source.properties.find("set"+key);
        if(it==source.properties.end())throw std::runtime_error(source.source+": missing "+key+" for "+source.authoredName);
        return it->second;
    };
    CaptureFlagDefinition d;
    d.base=s.pose.name;d.position=s.pose.position;d.rotation=s.pose.rotation;
    d.team=s.team?int(*s.team):std::stoi(property(object,"team"));
    d.flag=canonical(property(object,"flagtemplate"));
    auto target=catalog.objects.find(d.flag);
    demand(target!=catalog.objects.end()&&target->second.type=="flag",("Unknown flag "+d.flag+" on "+d.base).c_str());
    d.captureRadius=std::stof(property(object,"radius"));
    d.pickupRadius=std::stof(property(target->second,"radius"));
    d.returnSeconds=std::stof(property(target->second,"timetorespawn"));
    if(auto loc=object.properties.find("setflaglocation");loc!=object.properties.end()){
        const auto args=originalConsoleArguments(loc->second);
        originalConsoleArgumentCount(args.size(),2,2);
        d.flagOffset=originalConsoleVector3(args[0]);d.flagRotation=originalConsoleVector3(args[1]);
    }
    return d;
}

// Some levels also publish a second copy of the mode under GameTypes.
// Trust the running script unless both bases belong to the same faction.
// Only accept a complete pair at exactly the two authored sites, without
// executing a second set of spawners, control points or match settings.
void recoverFlagTeams(Vfs& files,const Catalog& catalog,const std::string& script,
                      std::vector<CaptureFlagDefinition>& bases){
    if(bases.size()!=2||bases.front().team!=bases.back().team)return;
    const auto main=std::filesystem::path(script);
    const auto copy=originalArchivePath((main.parent_path()/"GameTypes"/main.filename()).generic_string());
    if(!files.contains(copy))return;
    Commands commands;
    AiStartupConsole projection([&](const std::string& file)->std::optional<std::string>{
        if(originalArchivePath(file)!=copy)return std::string{};
        return files.text(copy);
    },[&](const AiStartupCommand& cmd){
        commands.emplace_back(canonical(cmd.name),cmd.args.size()==1?cmd.args.front():levelCommandArguments(cmd.args));
        return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
    });
    projection.constant=originalAiStartupConstant;
    projection.readProperty=[&](const std::string& key){return files.levelScriptMode.readProperty(key);};
    projection.projectCommand=[](const std::string& key){return key.rfind("object.",0)==0;};
    if(!projection.run({copy,{"host"}}))return;
    std::vector<CaptureFlagDefinition> pair;
    for(const auto& s:modePlacements(catalog,commands)){
        auto it=catalog.objects.find(s.pose.name);
        if(it!=catalog.objects.end()&&it->second.type=="flagbase")
            pair.push_back(flagDefinition(catalog,s,it->second));
    }
    if(pair.size()!=2||!((pair[0].team==1&&pair[1].team==2)||(pair[0].team==2&&pair[1].team==1)))return;
    if(simd::length(pair[0].position-bases[0].position)>0.001f)std::swap(pair[0],pair[1]);
    for(size_t i=0;i<2;++i)if(simd::length(pair[i].position-bases[i].position)>0.001f)return;
    bases=std::move(pair);
}
}
VehicleModels VehicleModels::load(Vfs& assets,const std::string& prefix) {
    return load(assets,prefix,"conquest");
}
VehicleModels VehicleModels::load(Vfs& assets,const std::string& prefix,const std::string& modeDirectory) {
    return load(assets,prefix,modeDirectory,ConquestCatalog{});
}
VehicleModels VehicleModels::load(Vfs& assets,const std::string& prefix,const std::string& modeDirectory,const ConquestCatalog& initialMode,bool hosting,const VehicleLoadBindings& bindings) {
    Catalog catalog(assets);
    const auto directory=(std::filesystem::path(prefix)/modeDirectory).generic_string();
    const auto spawners=assets.modeFile(directory,"objectspawntemplates.con");
    const auto spawns=assets.modeFile(directory,"objectspawns.con");
    const auto controlTemplates=assets.modeFile(directory,"controlpointtemplates.con");
    catalog.spawnFile=spawners;
    Commands placementCommands;
    // Keep one manager selection across script calls. A run establishes
    // local variables and an include shares its caller's scope. Both can
    // extend an existing object, including the current attachment index.
    Catalog::Active active;
    bool placing=false;
    std::shared_ptr<VehicleModels::LevelSpawns> executed;
    const auto aiEntry=originalArchivePath(prefix+"/ai.con");
#ifdef OPENBF42_COMPONENT_TEST
    std::ofstream projection;
    bool inLevelDeclarations=true;
    if(auto path=std::getenv("OB42_PARK_PROJECT")){
        projection.open(path);demand(projection.good(),"Cannot open level projection");
    }
#endif
    AiStartupConsole console([&](const std::string& path)->std::optional<std::string>{
        const auto key=originalArchivePath(path);
        if(catalog.modeScope&&key==aiEntry)return std::string{}; // AI starts in the hosted world.
        if(!assets.contains(key))return {};
        return assets.text(key);
    },[&](const AiStartupCommand& command){
#ifdef OPENBF42_COMPONENT_TEST
        if(projection.is_open()){
            const auto source=originalArchivePath(command.source.file);
            // An included fragment can live in the common archive while
            // extending the map's active object. Keep its real directory
            // for relative references, and record the execution scope.
            const bool commonInclude=inLevelDeclarations&&source.rfind(prefix+"/",0)!=0;
            if(commonInclude||catalog.modeScope||source.rfind(prefix+"/",0)==0||std::getenv("OB42_INCLUDE_GLOBALS")){
                if(commonInclude)projection<<"@level/";
                else if(catalog.modeScope)projection<<"@mode/";
                projection<<source<<'\t'<<command.source.line<<'\t'<<canonical(command.name);
                for(auto& word:command.args)projection<<'\t'<<word;
                projection<<'\n';
            }
        }
#endif
        const auto commandName=canonical(command.name);
        if(placing||(catalog.modeScope&&commandName.rfind("object.",0)==0)){
            const auto value=command.args.size()==1?command.args.front():levelCommandArguments(command.args);
            placementCommands.emplace_back(commandName,value);
        }else if(catalog.modeScope&&commandName.rfind("spawnpointmanager.",0)==0){
            executed->groups+=commandName+" "+levelCommandArguments(command.args)+"\n";
        }else catalog.apply(command,active);
        return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
    });
    console.relativePaths=true;
    console.constant=originalAiStartupConstant;
    console.retainExternalConstantNames=true;
    console.readProperty=[&](const std::string& key){return assets.levelScriptMode.readProperty(key);};
    console.projectCommand=[&](const std::string& key){
        if(placing)return key.rfind("object.",0)==0;
        if(catalog.modeScope&&(key.rfind("object.",0)==0||key.rfind("spawnpointmanager.",0)==0))return true;
        return key.rfind("objecttemplate.",0)==0||key.rfind("geometrytemplate.",0)==0||
               key.rfind("lodselectortemplate.",0)==0;
    };
    runLevelObjectScripts(assets,prefix,console);
#ifdef OPENBF42_COMPONENT_TEST
    inLevelDeclarations=false;
#endif
    auto run=[&](const std::string& path){
        TemplateMaskConsole::Scope scope(catalog.symbols);
        if(!console.run({path}))throw std::runtime_error("Missing object script: "+path);
    };
    // The level runs first. Use the same case-folded order as inventory,
    // effects and equipment. A .con may be a runner, a complete unit or a
    // fragment with a mod-specific basename. Standalone .inc files are
    // executed only where their owning script includes them.
    std::vector<AiObjectConEntry> files;
    const auto inventory=assets.names();
    for(const auto& file:inventory)if(file.rfind("objects/",0)==0)files.push_back({file,true});
#ifdef OPENBF42_COMPONENT_TEST
    if(std::getenv("OB42_GRAPH_RANGE"))if(auto sources=std::getenv("OB42_EXTRA_LEVEL_FILES")){
        std::istringstream paths(sources);
        for(std::string relative;paths>>relative;){
            demand(relative.rfind("objects/",0)==0&&relative.find("..")==std::string::npos,
                   "Invalid level inventory path");
            auto path=prefix+"/"+relative;
            if(assets.contains(path))run(path);
            else std::cout<<"UNMOUNTED_FILE "<<path<<std::endl;
        }
    }
#endif
    for(const auto& file:originalAiObjectConOrder("",files,false))run(file);
    runLevelStaticObjects(assets,prefix,console);
#ifdef OPENBF42_COMPONENT_TEST
    if(std::getenv("OB42_GRAPH_RANGE")&&std::getenv("OB42_FULL_CATALOG"))
        for(auto& file:files)if(file.relativeName.find("/ai/")==std::string::npos&&
           std::filesystem::path(file.relativeName).extension()==".inc"&&
           canonical(assets.text(file.relativeName)).find("playercontrolobject")!=std::string::npos)
            run(file.relativeName);
#endif
    if(hosting&&!initialMode.startupScript.empty()){
        // Re-enter the actual mode script against this mounted object view.
        // A single game mode can run common, team, size and custom placement
        // scripts, in that order. A missing or gated runner creates nothing.
        catalog.modeScope=true;
        executed=std::make_shared<VehicleModels::LevelSpawns>();
        console.relativePaths=true;
        TemplateMaskConsole::Scope scope(catalog.symbols);
        if(!console.run({initialMode.startupScript,{"host"}}))
            throw std::runtime_error("Missing selected game-mode script: "+initialMode.startupScript);
        for(const auto& invocation:initialMode.supplementalScripts)
            if(!console.run(invocation))throw std::runtime_error("Missing selected level script: "+invocation.file);
    }else if(hosting){
        // Standalone catalogue and object fixtures have no mode entry.
        if(assets.contains(spawners))run(spawners);
        if(assets.contains(controlTemplates))run(controlTemplates);
        placing=true;
        if(assets.contains(spawns))console.run({spawns,{"host"}});
    }
    for(const auto& diag:console.diagnostics)
        catalog.consoleWarnings.push_back(diag.source.file+":"+std::to_string(diag.source.line)+": "+diag.message);
    const LevelTexturePaths levelTextures(assets,prefix);
    // Some data sets use the mesh filename directly, without a matching
    // GeometryTemplate. Never override an explicit scale, skin or definition.
    std::set<std::string> geometryNames;
    for(auto& [id,o]:catalog.objects)
        if(!o.geometry.empty()&&!catalog.geometries.count(o.geometry))geometryNames.insert(o.geometry);
    for(const auto& id:geometryNames){
        const auto file=implicitStandardMeshFile(assets,prefix,id);
        if(!file)continue;
        catalog.geometries.emplace(id,Geometry{"standardmesh",*file,{1,1,1},"",*file});
#ifdef OPENBF42_COMPONENT_TEST
        if(std::getenv("OB42_MAP_CHECK"))std::cout<<"MESH_FILE "<<id<<"\n";
#endif
    }
    const std::string componentLinks="openbf42/geometrylinks.con";
    if(assets.contains(componentLinks)){
        std::istringstream rows(assets.text(componentLinks));
        for(std::string kind,id,dest;rows>>kind>>id>>dest;){
            auto entry=catalog.geometries.find(id);
            if(entry!=catalog.geometries.end()){
                // Respect declared empty anchors as well as usable files.
                if(entry->second.file.empty()||entry->second.type!="standardmesh"||
                   assets.contains(resolveGeometryFile(assets,prefix,entry->second.file)))continue;
            }else if(!geometryNames.count(id))continue;
            if(kind=="file"){
                if(dest.find("..")!=std::string::npos||!assets.contains(resolveGeometryFile(assets,prefix,dest)))continue;
                if(entry!=catalog.geometries.end()){
                    entry->second.file=dest;entry->second.authoredFile=dest;
                }else catalog.geometries.emplace(id,Geometry{"standardmesh",dest,{1,1,1},"",dest});
            }else if(kind=="frame"&&entry==catalog.geometries.end()){
                // This link explicitly denotes an articulated transform, with
                // the renderable owned by another node. Preserve the children.
                catalog.geometries.emplace(id,Geometry{"standardmesh","",{1,1,1},"",""});
            }else continue;
#ifdef OPENBF42_COMPONENT_TEST
            if(std::getenv("OB42_MAP_CHECK"))std::cout<<"MESH_LINK "<<id<<" "<<kind<<" "<<dest<<"\n";
#endif
        }
    }
    recoverGeometryNames(catalog,assets,prefix,inventory,geometryNames);
    recoverBodyDetail(catalog,assets,prefix);
    // Resolve legacy links once on the final, level-first catalogue.
    // The inherited target is also the key used by the factory and inventory.
    const std::string links="openbf42/spawnaliases.con";
    if(assets.contains(links)){
        std::map<std::string,std::string> aliases;
        std::istringstream rows(assets.text(links));
        for(std::string from,to;rows>>from>>to;)
            if(!catalog.objects.count(from)&&(to=="-"||catalog.objects.count(to)))aliases.emplace(from,to);
        for(auto& [id,record]:catalog.objects)if(record.spawner){
            auto& targets=record.spawner->templates;
            for(auto it=targets.begin();it!=targets.end();){
                auto alias=aliases.find(it->second);
                if(alias==aliases.end()){++it;continue;}
#ifdef OPENBF42_COMPONENT_TEST
                if(std::getenv("OB42_MAP_CHECK"))
                    std::cout<<"SPAWN_LINK "<<it->second<<" "<<alias->second<<" "<<id<<" "<<it->first<<"\n";
#endif
                // An explicitly empty side has no template. Retain the
                // spawner, its activation group and the opposite team's slot.
                if(alias->second=="-"){it=targets.erase(it);continue;}
                it->second=alias->second;++it;
            }
        }
    }
    recoverSpawnNames(catalog,assets,prefix,bindings.accepts);
    // Only the host materializes the mode's placements. A remote client
    // waits for server CreateObject events.
    auto placements=modePlacements(catalog,placementCommands);
    VehicleModels out;out.consoleWarnings=std::move(catalog.consoleWarnings);
    if(executed){
        // Keep the same command order for infantry and vehicles. Spawn and
        // control points are registered by their own lifecycle, not as bodies.
        auto firstRemoved=std::remove_if(placements.begin(),placements.end(),[&](const Spawn& s){
            const auto it=catalog.objects.find(s.pose.name);
            if(it==catalog.objects.end())return false;
            const auto& object=it->second;
            if(object.type=="spawnpoint")executed->soldiers.push_back({s.pose,object.properties});
            else if(object.type=="controlpoint")executed->controls.push_back({s.pose,object.properties});
            else if(object.type=="flagbase"&&initialMode.settings.captureTheFlag){
                executed->bases.push_back(flagDefinition(catalog,s,object));
            }
            else return false;
            return true;
        });
        placements.erase(firstRemoved,placements.end());
        recoverFlagTeams(assets,catalog,initialMode.startupScript,executed->bases);
        for(const auto& name:catalog.modeDeclarations){
            const auto& record=catalog.objects.at(name);
            auto& node=executed->hierarchy[name];node.type=record.type;
            if(auto ai=record.properties.find("aitemplate");ai!=record.properties.end())node.aiTemplate=ai->second;
            for(const auto& child:record.children)node.children.push_back(child.name);
        }
        out.levelSpawns=executed;
    }
    // Keep the authored placements, including repeated copies. Firearms,
    // projectile and emitter subtrees have independent lifetime owners.
    for(const auto& [key,owner]:catalog.objects){
        if(owner.type!="playercontrolobject"&&owner.type!="bundle"&&owner.type!="rotationalbundle"&&
           owner.type!="animatedbundle"&&owner.type!="simpleobject"&&owner.type!="spring"&&
           owner.type!="engine"&&owner.type!="obstacle")continue;
        for(const auto& child:owner.children){
            auto target=catalog.objects.find(child.name);
            if(target!=catalog.objects.end()&&(target->second.type=="effectbundle"||
               target->second.type=="lensflare"||target->second.type=="light"))
                catalog.effects.attached[key].push_back(child);
        }
    }
    for(const auto& [name,o]:catalog.objects){
        if(o.type!="effectbundle"&&o.type!="emitter"&&o.type!="spriteparticle"&&o.type!="particle"&&o.type!="dummyobject"&&o.type!="lensflare"&&o.type!="light")continue;
        auto& d=catalog.effects.definitions[name];
        d.type=o.type;d.properties=o.properties;d.children=o.children;d.soundScripts=o.soundScripts;
        if(!o.geometry.empty()){
            d.properties["geometry"]=o.geometry;
            if(auto i=catalog.geometries.find(o.geometry);i!=catalog.geometries.end()){
                auto& g=i->second;
                catalog.effects.geometries.try_emplace(o.geometry,VehicleModels::EffectBindings::Geometry{g.type,g.file,g.scale});
            }
        }
    }
    // Some timed effects group gameplay children under a plain Bundle.
    // Retain the selected subtree, including the authored per-child offsets.
    // Direct Armor -> SupplyDepot actions already have their own lifetime.
    std::set<std::string> effectGroups,scannedGroups;
    auto retainEffectServices=[&](auto&& visit,const std::string& name,unsigned depth)->bool{
        if(depth>=32)return false;
        if(effectGroups.count(name))return true;
        auto found=catalog.objects.find(name);if(found==catalog.objects.end())return false;
        const auto& o=found->second;
        if(o.supply){
            auto& node=out.damageDepots[name];
            node.name=name;node.type=o.type;node.supply=o.supply;node.properties=o.properties;
        }else if(o.type=="bundle"){
            if(!scannedGroups.insert(name).second)return false;
            bool active=false;
            for(const auto& child:o.children)active|=visit(visit,child.name,depth+1);
            if(!active)return false;
        }else return false;
        effectGroups.insert(name);
        auto& d=catalog.effects.definitions[name];
        d.type=o.type;d.properties=o.properties;d.children=o.children;d.soundScripts=o.soundScripts;
        return true;
    };
    if(hosting)for(const auto& [name,o]:catalog.objects)if(o.type=="effectbundle")
        for(const auto& child:o.children)retainEffectServices(retainEffectServices,child.name,0);
    // A script can declare paired Em_/Fx_ variants but use an incomplete
    // variant name on an emitter. Never rewrite a resolvable reference, cross
    // a script boundary or borrow another emitter's particle.
    for(auto& [name,emitter]:catalog.effects.definitions){
        if(emitter.type!="emitter"||name.rfind("em_",0)!=0)continue;
        auto target=emitter.properties.find("template");
        if(target==emitter.properties.end())continue;
        const auto ref=canonical(target->second);
        if(ref.size()<=3||ref.rfind("fx_",0)!=0||catalog.objects.count(ref)||catalog.geometries.count(ref))continue;
        auto id="fx_"+name.substr(3);
        if(id.rfind(ref,0)!=0)continue;
        const auto& origin=catalog.objects.at(name);
        if(id==ref){
            // A matching E_/Em_/Fx_ triple may omit a leading word in
            // the particle declaration. Require an actual parent link in
            // the same script and a single whole-word suffix candidate.
            const auto parent=catalog.objects.find("e_"+name.substr(3));
            if(parent==catalog.objects.end()||parent->second.type!="effectbundle"||
               parent->second.source!=origin.source||
               std::none_of(parent->second.children.begin(),parent->second.children.end(),
                   [key=std::string(name)](const auto& child){return child.name==key;}))continue;
            const auto& label=origin.authoredName;
            if(label.size()!=name.size())continue;
            std::string candidate;
            for(size_t i=4;i+3<=label.size();++i){
                if(label[i-1]!='_'&&!(std::islower(static_cast<unsigned char>(label[i-1]))&&
                                     std::isupper(static_cast<unsigned char>(label[i]))))continue;
                auto other=catalog.objects.find("fx_"+name.substr(i));
                if(other==catalog.objects.end()||other->second.source!=origin.source||
                   (other->second.type!="particle"&&other->second.type!="spriteparticle"))continue;
                if(!candidate.empty()){candidate.clear();break;}
                candidate=other->first;
            }
            if(candidate.empty())continue;
            id=std::move(candidate);
        }
        auto match=catalog.objects.find(id);
        if(match==catalog.objects.end()||origin.source.empty()||match->second.source!=origin.source||
           (match->second.type!="particle"&&match->second.type!="spriteparticle"))continue;
        const auto& defs=catalog.effects.definitions;
        const auto inUse=std::any_of(defs.begin(),defs.end(),[&](const auto& other){
            const auto& d=other.second;
            auto it=d.properties.find("template");
            return d.type=="emitter"&&it!=d.properties.end()&&canonical(it->second)==id;
        });
        if(inUse)continue;
        target->second=id;
        out.consoleWarnings.push_back(origin.source+":"+std::to_string(origin.sourceLine)+
            ": resolved paired particle for "+name+" ("+ref+" -> "+id+")");
    }
    for(const auto& [owner,entries]:catalog.effects.damage){
        const auto object=catalog.objects.find(owner);
        const bool soldier=object!=catalog.objects.end()&&object->second.type=="bfsoldier";
        for(const auto& entry:entries){
            if(soldier)catalog.effects.soldierDamage[owner][entry.threshold].push_back(entry);
            auto target=catalog.objects.find(entry.name);
            if(target==catalog.objects.end()||(!target->second.supply&&!target->second.spawner))continue;
            catalog.armorEffectResources.erase(entry.name);
            catalog.effects.actionTemplates.insert(entry.name);
            if(hosting)catalog.effects.actions[owner][entry.threshold].push_back(entry);
        }
        if(auto i=catalog.effects.actions.find(owner);i!=catalog.effects.actions.end())
            for(const auto& entry:entries)i->second.try_emplace(entry.threshold);
    }
    out.effectBindings=std::make_shared<VehicleModels::EffectBindings>(std::move(catalog.effects));
    const auto fighterFile=prefix+"/openbf42/cefighters.con";
    if(hosting&&assets.contains(fighterFile)){
        // The original sound-bank entry schedules both the motor and its
        // looping recording. Headless vehicle simulation needs the same delay.
        std::istringstream audio(assets.text(prefix+"/openbf42/cevehicleaudio.con"));
        std::map<std::string,unsigned> delays;
        for(std::string row;std::getline(audio,row);){
            std::istringstream fields(row);std::string kind,name;unsigned delay;
            if(fields>>kind&&kind=="controller"){
                demand(bool(fields>>name>>delay)&&delay<=65535,"Invalid imported ignition delay");
                demand(delays.emplace(canonical(name),delay).second,"Duplicate imported ignition delay");
            }
        }
        std::istringstream lines(assets.text(fighterFile));
        for(std::string row;std::getline(lines,row);){
            std::istringstream fields(row);
            std::string name,extra;
            if(!(fields>>name))continue;
            std::array<std::string,7> parts;
            for(auto& part:parts){
                demand(bool(fields>>part),"Incomplete imported aircraft rig");
                part=canonical(part);
            }
            std::set<std::string> unique(parts.begin(),parts.end());
            demand(unique.size()==parts.size(),"Duplicate imported aircraft rig member");
            std::string secondPropeller;
            if(fields>>extra){
                demand(extra=="bomber"&&bool(fields>>secondPropeller)&&!(fields>>extra),"Invalid imported bomber rig");
                secondPropeller=canonical(secondPropeller);
                demand(unique.insert(secondPropeller).second,"Duplicate imported bomber propeller");
            }
            const auto key=canonical(name);
            const auto found=delays.find(key);
            demand(found!=delays.end(),"Missing imported fighter ignition bank");
            demand(out.importedFighterParts.emplace(key,VehicleModels::ImportedFighterRig{parts,found->second,secondPropeller}).second,
                   "Duplicate imported aircraft rig");
        }
    }
    const auto helicopterFile=prefix+"/openbf42/cehelicopter.con";
    if(hosting&&assets.contains(helicopterFile)){
        std::istringstream rows(assets.text(helicopterFile));
        for(std::string line;std::getline(rows,line);){
            std::istringstream fields(line);
            std::string name,extra;
            if(!(fields>>name))continue;
            VehicleModels::ImportedHelicopterRig rig{};
            demand(bool(fields>>rig.delay)&&rig.delay<=65535,"Invalid helicopter ignition delay");
            for(auto& part:rig.parts){demand(bool(fields>>part),"Incomplete helicopter assembly");part=canonical(part);}
            demand(!(fields>>extra)&&std::set<std::string>(rig.parts.begin(),rig.parts.end()).size()==rig.parts.size(),
                   "Invalid helicopter assembly");
            demand(out.importedHelicopters.emplace(canonical(name),std::move(rig)).second,"Duplicate helicopter assembly");
        }
    }
    const auto truckFile=prefix+"/openbf42/cetrucks.con";
    if(hosting&&assets.contains(truckFile)){
        std::istringstream lines(assets.text(truckFile));
        for(std::string line;std::getline(lines,line);){
            std::istringstream fields(line);std::string name,extra;std::array<std::string,4> wheels;
            if(!(fields>>name))continue;
            for(auto& wheel:wheels){demand(bool(fields>>wheel),"Incomplete map truck wheel list");wheel=canonical(wheel);}
            ce::WheelSettings settings;
            if(fields>>extra){
                demand(extra=="v2"&&bool(fields>>settings.thrustFactor>>settings.steeringNumerator>>settings.ignitionTicks)&&
                       std::isfinite(settings.thrustFactor)&&settings.thrustFactor>0&&std::isfinite(settings.steeringNumerator)&&
                       settings.steeringNumerator>0&&settings.ignitionTicks<=65535,"Invalid imported wheel controller settings");
                for(auto& spring:settings.springs)
                    demand(bool(fields>>spring.flags>>spring.stiffness>>spring.damping)&&(spring.flags==6||spring.flags==14)&&
                           std::isfinite(spring.stiffness)&&spring.stiffness>0&&std::isfinite(spring.damping)&&spring.damping>=0,
                           "Invalid imported wheel suspension");
                if(fields>>extra){
                    demand(extra=="independentSteering" && !(fields>>extra),"Unknown imported wheel steering mode");
                    settings.independentSteering=true;
                }
            }
            demand(std::set<std::string>(wheels.begin(),wheels.end()).size()==4,"Invalid map truck wheels");
            out.importedWheelSettings.emplace(canonical(name),settings);
            demand(out.importedTruckWheels.emplace(canonical(name),wheels).second,"Duplicate map truck controller");
        }
    }
    out.spawnerEffectResources=initialMode.spawnerEffectResources;
    // On a remote client the server chooses vehicle templates after load.
    // Retain visual dependencies without running any host spawner scripts.
    if(!hosting){
        out.vehicleEffectResources=std::move(catalog.armorEffectResources);
        // Match startWeaponEffects' traversal even for a station that the
        // server first creates after the client has finished loading the map.
        std::set<std::string> visitedWeaponChildren;
        auto collectWeaponChild=[&](auto&& visit,const std::string& name)->void{
            if(!visitedWeaponChildren.insert(name).second)return;
            const auto child=catalog.objects.find(name);
            if(child==catalog.objects.end())return;
            const auto& object=child->second;
            if(object.type=="effectbundle"||object.type=="emitter"){
                out.vehicleEffectResources.insert(name);return;
            }
            if(object.type=="playercontrolobject"||object.type=="firearms"||object.type=="handfirearms")return;
            for(const auto& next:object.children)visit(visit,next.name);
        };
        for(const auto& [name,gun]:catalog.objects)if(gun.type=="firearms"){
            const auto barrel=gun.properties.find("visiblebarreltemplate");
            if(barrel!=gun.properties.end())collectWeaponChild(collectWeaponChild,canonical(barrel->second));
            for(const auto& placement:gun.children)collectWeaponChild(collectWeaponChild,placement.name);
        }
        for(const auto& entry:catalog.objects)for(const auto& child:entry.second.children){
            const auto effect=catalog.objects.find(child.name);
            if(effect!=catalog.objects.end()&&effect->second.type=="effectbundle"&&
                (entry.second.type=="spring"||effect->second.properties.count("mindistanceunderwatersurface")))
                out.vehicleEffectResources.insert(child.name);
        }
    }
    for(const auto& entry:catalog.objects){
        const auto& spawner=entry.second.spawner;
        if(spawner&&!spawner->effectOnSpawn.empty())out.spawnerEffectResources.insert(spawner->effectOnSpawn);
    }
    std::set<std::string> pendingSpawnTemplates,visitedSpawnTemplates,pendingWeaponTargets;
    // IsSpawnEffect denotes a hosted emitter. A PCO target goes through the
    // same template loader as a deployable vehicle. Never instantiate it while
    // loading assets or running client-only effects.
    if(hosting)for(const auto& [id,d]:out.effectBindings->definitions){
        if(d.type!="emitter")continue;
        auto isSpawn=d.properties.find("isspawneffect"),target=d.properties.find("template");
        if(isSpawn==d.properties.end()||isSpawn->second!="1"||target==d.properties.end())continue;
        auto object=catalog.objects.find(canonical(target->second));
        if(object!=catalog.objects.end()&&object->second.type=="playercontrolobject")
            pendingWeaponTargets.insert(object->first);
    }
    out.componentBinding=bindings.accepts;
    for(const auto& key:bindings.preloads){
        auto item=catalog.objects.find(key);
        if(item!=catalog.objects.end()&&item->second.spawner)pendingSpawnTemplates.insert(key);
    }
    auto placementFor=[&](const std::string& spawner,std::optional<unsigned> team,
        std::shared_ptr<const VehicleSpawnerPlacement> parentSpawn,size_t parentNode,M4 relative,int groupId) {
        const auto& s=catalog.objects.at(spawner);
        demand(s.type=="objectspawner","Expected an ObjectSpawner: "+spawner);
        if(catalog.invalid.count(spawner))throw std::runtime_error(catalog.invalid.at(spawner));
        auto placement=std::make_shared<VehicleSpawnerPlacement>();
        placement->name=spawner;placement->source=s.source;placement->parent=std::move(parentSpawn);
        placement->parentNode=parentNode;placement->relative=relative;
        demand(s.spawner.has_value(),"Missing ObjectSpawner definition: "+spawner);
        // Both template setters (team/setTeam, holdObject/setHoldObject, etc.)
        // already ran in order. Only an instance command can override their
        // result. Child spawners start from their own definition on every life.
        placement->definition=*s.spawner;
        placement->team=team?int(*team):s.spawner->team;placement->groupId=groupId;
        // ControlPoint::init -> control -> CPEnable sets matching spawners'
        // teams before their first frame creates anything (0xe294c/0xe3098).
        // Retain authored point order and neutral points' no-op behavior.
        if(!placement->parent&&groupId!=-1)for(const auto& point:initialMode.points)
            if(point.team!=0&&point.objectSpawnerGroup==groupId){placement->team=point.team;placement->active=true;}
        placement->spawnOffset=s.spawner->spawnOffset;
        placement->holdObject=s.spawner->holdObject;
        placement->teamOnVehicle=s.spawner->teamOnVehicle;
        placement->remaining=s.spawner->numberToSpawn;
        if(placement->remaining>0)--placement->remaining;
        return std::shared_ptr<const VehicleSpawnerPlacement>(placement);
    };
    auto preloadDamageAction=[&](const std::string& name){
        if(out.damageDepots.count(name)||out.damageSpawners.count(name))return;
        const auto& o=catalog.objects.at(name);
        if(o.supply){
            auto& node=out.damageDepots[name];node.name=name;node.type=o.type;
            node.supply=o.supply;node.properties=o.properties;
        }else if(o.spawner){
            out.damageSpawners[name]=placementFor(name,{},nullptr,0,matrix_identity_float4x4,-1);
            pendingSpawnTemplates.insert(name);
        }
    };
    std::map<std::string,bool> modelHasVariantTrees;
    std::map<std::string,std::shared_ptr<const VehicleVariantTrees>> sharedVariantTrees;
    auto hasVariantTrees=[&](const std::string& root) {
        if(auto found=modelHasVariantTrees.find(root);found!=modelHasVariantTrees.end())return found->second;
        std::set<std::string> visited;
        std::function<bool(const std::string&)> visit=[&](const std::string& name) {
            auto obj=catalog.objects.find(name);
            if(obj==catalog.objects.end()||!visited.insert(name).second)return false;
            const auto& o=obj->second;
            if(o.type=="objectspawner"||o.type=="effectbundle"||o.type=="emitter")return false;
            for(size_t index=0;index<o.children.size();++index) {
                const auto& child=o.children[index];auto variants=o.childVariants.find(index);
                if(variants!=o.childVariants.end()&&variants->second>0) {
                    // Two randomized cockpit slots consume the same bundle
                    // counter, in declaration order, even in external view.
                    if(o.type=="lodobject"&&index>0)return true;
                    const Object* first=nullptr;
                    for(unsigned i=1;i<=unsigned(variants->second);++i) {
                        auto alternative=catalog.objects.find(child.name+std::to_string(i));
                        if(alternative==catalog.objects.end()||alternative->second.type!="simpleobject"||!alternative->second.children.empty())return true;
                        // A visual leaf can still enable collision on only one
                        // alternative. In that case retain complete outcomes.
                        const auto& leaf=alternative->second;
                        if(!first)first=&leaf;
                        else if(leaf.properties!=first->properties||leaf.collisionGroups!=first->collisionGroups||
                                leaf.soundScripts!=first->soundScripts||leaf.seatFlags!=first->seatFlags||
                                leaf.pcoPositionIds!=first->pcoPositionIds)return true;
                    }
                }else if(visit(child.name))return true;
            }
            return false;
        };
        return modelHasVariantTrees[root]=visit(root);
    };
    // Traverse only reachable child spawners. Vehicle-mounted templates can
    // reference these as well as the kit-owned templates scanned below.
    std::set<std::string> visitedProjectileObjects;
    std::function<void(const std::string&)> projectileChildren=[&](const std::string& name){
        if(!visitedProjectileObjects.insert(name).second)return;
        auto found=catalog.objects.find(name);if(found==catalog.objects.end())return;
        const auto& object=found->second;
        if(object.type=="objectspawner"){pendingSpawnTemplates.insert(name);return;}
        for(const auto& child:object.children)projectileChildren(child.name);
    };
    std::function<void(std::shared_ptr<const VehicleSpawnerPlacement>,M4,unsigned,std::optional<std::string>,std::string,unsigned)> spawn;
    spawn=[&](std::shared_ptr<const VehicleSpawnerPlacement> placement,M4 world,unsigned depth,std::optional<std::string> templateOnly,std::string directTarget,unsigned directTeam) {
        demand(depth<16,"Vehicle spawner recursion");
        const unsigned team=placement?unsigned(placement->team):directTeam;const std::string spawner=placement?placement->name:std::string{};
        // A disabled zero-capacity placement has no slot zero to adopt.
        // Retain its identity and templates just like an empty team slot.
        if(!templateOnly&&placement&&(!placement->definition.maxSpawned||
            placement->definition.numberToSpawn==0||!placement->definition.templates.count(team))){
            out.unspawnedPlacements.push_back(std::move(placement));
            return;
        }
        if(!templateOnly&&placement)world=originalSpawnerVehiclePose(world,placement->spawnOffset);
        auto vehicleName=!directTarget.empty()?directTarget:templateOnly?*templateOnly:placement->definition.templates.at(team);
        if(auto nested=catalog.objects.find(vehicleName);nested!=catalog.objects.end()&&nested->second.spawner){
            // Map scripts can point a spawner at another spawner. Resolve
            // its team-specific target before creating the physical graph.
            if(!visitedSpawnTemplates.count(vehicleName))pendingSpawnTemplates.insert(vehicleName);
            if(!templateOnly){
                auto next=placementFor(vehicleName,team,{},0,world,placement?placement->groupId:-1);
                spawn(std::move(next),world,depth+1,{},"",0);
            }
            return;
        }
        VehicleModel model;
        if(placement&&!catalog.objects.count(vehicleName)){
            // ObjectSpawner constructor0x150940 skips unresolved template
            // pointers; the ObjectSpawner and its empty slot remain alive.
            if(out.absentSpawnTemplates.insert(vehicleName).second){
                const auto& declaration=catalog.objects.at(spawner);
#ifdef OPENBF42_COMPONENT_TEST
                std::cout<<"UNBOUND "<<vehicleName<<" "<<spawner<<" "<<declaration.source<<" "<<declaration.sourceLine<<" "<<team<<"\n";
#endif
                out.consoleWarnings.push_back(declaration.source+":"+std::to_string(declaration.sourceLine)+": "+spawner+
                    " references absent spawn template "+vehicleName+"; retaining empty spawner");
            }
            if(!templateOnly)out.unspawnedPlacements.push_back(std::move(placement));
            return;
        }
        struct Nested {std::string name;M4 pose;size_t parent;M4 relative;};std::vector<Nested> nested;
        const bool wreckVariants=bindings.accepts&&bindings.accepts(vehicleName.c_str(),"","destroyedvariants");
        const bool wholeTree=hasVariantTrees(vehicleName)||wreckVariants;
        // A directly placed bundle is a real parent, but is not itself
        // respawned. All its variants share an identity for child placement.
        auto parentIdentity=placement;
        auto buildTree=[&](unsigned& ordinal,unsigned& firstVariantCount) {
        model=VehicleModel{};model.name=vehicleName;model.spawner=spawner;model.team=team;model.world=world;
        model.componentBinding=bindings.accepts;
        if(!templateOnly)model.spawnPlacement=placement;
        nested.clear();
        std::map<int,std::string> seatedChildren;
        std::function<bool(const std::string&,std::set<std::string>&)> omittedVariant;
        omittedVariant=[&](const std::string& name,std::set<std::string>& visiting) {
            const auto found=catalog.objects.find(name);if(found==catalog.objects.end()||!visiting.insert(name).second)return false;
            const auto& source=found->second;
            for(const auto& [child,count]:source.childVariants){(void)child;if(count>0)return true;}
            for(const auto& child:source.children)if(omittedVariant(child.name,visiting))return true;
            return false;
        };
        std::function<void(const std::string&,int,M4,unsigned)> add;
        add=[&](const std::string& name,int parent,M4 relative,unsigned level) {
            // Long, acyclic instrument chains can exceed the old depth guard.
            demand(level<192,"Vehicle template recursion");
            if(level>=48)for(int ancestor=parent;ancestor>=0;ancestor=model.nodes.at(ancestor).parent)
                demand(model.nodes.at(ancestor).name!=name,"Cyclic vehicle template: "+name);
            auto it=catalog.objects.find(name);
            if(it==catalog.objects.end()){++out.omitted["missing template: "+name];return;}
            const auto& o=it->second;
            if(catalog.invalid.count(name))throw std::runtime_error(catalog.invalid.at(name));
            if(!out.effectBindings->actions.empty()){
                auto actions=out.effectBindings->actions.find(name);
                if(actions!=out.effectBindings->actions.end())
                    for(const auto& [hp,entries]:actions->second)
                        for(const auto& entry:entries)preloadDamageAction(entry.name);
            }
            // Emitters, particle effects, audio and soldier respawn controllers
            // have no static vehicle model and are not simulated by this loader.
            const bool dynamicLeaf=o.type=="effectbundle"||o.type=="emitter"||o.type=="spriteparticle"||
                o.type=="soldierspawn"||o.type=="sound"||o.type=="light"||o.type=="lensflare";
            if(dynamicLeaf){
                if(parent>=0&&(model.nodes[parent].type=="lodobject"||model.nodes[parent].type=="animatedbundle")){
                    // A meshless child can still select an authored LOD slot
                    // or provide a useAsBone attachment. Its emitter and audio
                    // are owned by the corresponding presentation systems.
                    VehicleNode leaf;leaf.authoredName=o.authoredName;leaf.name=name;leaf.type=o.type;leaf.source=o.source;leaf.sourceLine=o.sourceLine;
                    leaf.parent=parent;leaf.relative=relative;leaf.model=originalMatrixMultiply(relative,model.nodes[parent].model);
                    leaf.properties=o.properties;model.nodes.push_back(std::move(leaf));
                }
                return;
            }
            auto nodeModel=parent<0?relative:originalMatrixMultiply(relative,model.nodes[parent].model);
            if(o.type=="objectspawner"){
                demand(parent>=0,"Nested ObjectSpawner has no parent");
                nested.push_back({name,originalMatrixMultiply(nodeModel,world),size_t(parent),relative});return;
            }
            VehicleNode node;node.authoredName=o.authoredName;node.name=name;node.type=o.type;node.source=o.source;node.sourceLine=o.sourceLine;node.parent=parent;node.relative=relative;node.model=nodeModel;node.properties=o.properties;node.soundScripts=o.soundScripts;node.pcoPositionIds=o.pcoPositionIds;node.collisionGroups=o.collisionGroups;node.seatFlags=o.seatFlags;node.supply=o.supply;node.skeletonIKDeclarations=o.skeletonIK;
            // Some engines are just attachment frames for weather, audio
            // or a propeller animated by its own child controller. Keep
            // their children and scripts, but do not invent a drive type.
            if(node.type=="engine"&&!node.properties.count("setenginetype")&&
               !node.properties.count("hasmobilephysics")&&!node.properties.count("hasresponsephysics")&&
               !node.properties.count("hascollisionphysics")&&!node.properties.count("setinputtoroll")&&
               !node.properties.count("setinputtopitch")&&!node.properties.count("setinputtoyaw"))
                node.type="bundle";
            if(o.properties.count("lodselector")){
                const auto selector=canonical(o.properties.at("lodselector"));
                demand(catalog.selectors.count(selector),o.source+":"+std::to_string(o.sourceLine)+": vehicle "+vehicleName+" node "+name+" references missing LOD selector "+selector);
                node.lodSelectorClass=catalog.selectors.at(selector);
            }
            if(!o.geometry.empty()&&!catalog.geometries.count(o.geometry)){
                // GeometryTemplateManager::getTemplate 0x303a14 returns null
                // for an unknown plain name. A colon instead requests the
                // distinct createTemplate/IStringInit path, still unported.
                demand(o.geometry.find(':')==std::string::npos,o.source+":"+std::to_string(o.sourceLine)+": unrecovered dynamic geometry template "+o.geometry);
                ++out.omitted[o.source+":"+std::to_string(o.sourceLine)+": vehicle "+vehicleName+" node "+name+" references missing geometry "+o.geometry];
            }
            // setGeometry 0x1bbff4 returns false without binding a component if
            // the named template is absent. SimpleObject construction ignores
            // that result (0x193a4c) and retains the object and its children.
            if(!o.geometry.empty()&&catalog.geometries.count(o.geometry)) {
                const auto& g=catalog.geometries.at(o.geometry);
                if((g.type=="standardmesh"||g.type=="animatedmesh"||g.type=="treemesh")&&!g.file.empty()) {
                    if(g.type=="animatedmesh")node.animatedSkin=g.skin;
                    const auto path=resolveGeometryFile(assets,prefix,g.file,g.type=="treemesh");
                    if(!out.meshes.count(path))try{
                        auto loaded=mesh(assets,path,true,levelTextures);
                        if(loaded.omittedInvalidUvTriangles)out.omitted["triangles with nonfinite UV: "+path]=loaded.omittedInvalidUvTriangles;
                        out.meshes.emplace(path,std::move(loaded));
                    }catch(const std::exception& e){
                        ++out.omitted[path+": "+e.what()];
                    }
                    if(out.meshes.count(path)){
                        node.mesh=path;if(g.type=="standardmesh")node.standardGeometryFile=g.authoredFile;
                    }
                    node.meshScale=g.scale;
                }else if(g.type!="standardmesh"&&g.type!="animatedmesh"&&g.type!="treemesh")++out.omitted["geometry type: "+g.type];
                // An authored template with no file retains an empty geometry
                // slot, just like the established empty internal cockpit path.
                // It does not name the manufactured asset "standardmesh/.sm".
            }
            int index=int(model.nodes.size());model.nodes.push_back(std::move(node));
            size_t count=o.type=="lodobject"?std::min<size_t>(1,o.children.size()):o.children.size();
            for(size_t i=count;i<o.children.size();++i) {
                const auto variant=o.childVariants.find(i);std::set<std::string> visiting;
                const auto selector=o.properties.find("lodselector");
                if(i==1&&o.children.size()==2&&model.nodes[index].lodSelectorClass==distanceCompareLodSelectorClass&&
                   variant!=o.childVariants.end()&&variant->second>0)continue;
                if(wreckVariants&&selector!=o.properties.end()){
                    auto id=canonical(selector->second);
                    if(catalog.destroyedSelectors.count(id)&&catalog.selectorDistances.count(id)&&
                       i==catalog.selectorDistances.at(id)+1)continue;
                }
                demand((variant==o.childVariants.end()||variant->second<=0)&&!omittedVariant(o.children[i].name,visiting),
                    o.source+":"+std::to_string(o.sourceLine)+": variant construction in an unprojected LOD subtree requires full child construction: "+o.children[i].name);
            }
            for(size_t i=0;i<count;++i){
                if(o.transforms.unresolved(i)){
                    for(bool position:{false,true}){
                        auto it=o.transforms.invalid.find({i,position});
                        if(it!=o.transforms.invalid.end())++out.omitted[it->second];
                    }
                    continue;
                }
                const auto& child=o.children[i];size_t childNode=model.nodes.size();
                const M4 childRelative=placementTransform(child.position,child.rotation,child.scale);
                const auto variants=o.childVariants.find(i);
                if(wholeTree&&variants!=o.childVariants.end()&&variants->second>0) {
                    const unsigned count=unsigned(variants->second);
                    if(!firstVariantCount)firstVariantCount=count;
                    const auto selected=originalBundleVariantName(child.name,count,ordinal);
                    demand(catalog.objects.count(selected),o.source+":"+std::to_string(o.sourceLine)+": missing authored child variant "+selected);
                    add(selected,index,childRelative,level+1);
                } else if(variants!=o.childVariants.end()&&variants->second>0) {
                    VehicleModel::LeafVariants pending;pending.node=childNode;pending.baseName=child.name;
                    for(int choice=1;choice<=variants->second;++choice) {
                        const auto name=child.name+std::to_string(choice);const auto selected=catalog.objects.find(name);
                        demand(selected!=catalog.objects.end(),o.source+":"+std::to_string(o.sourceLine)+": missing authored child variant "+name);
                        const auto& leaf=selected->second;
                        demand(leaf.type=="simpleobject"&&leaf.children.empty()&&leaf.skeletonIK.empty()&&!leaf.supply&&!leaf.spawner,
                            o.source+":"+std::to_string(o.sourceLine)+": unsupported non-leaf child variant "+name);
                        add(name,index,childRelative,level+1);
                        demand(model.nodes.size()==childNode+1,"Child variant changed retained topology: "+name);
                        pending.alternatives.push_back(std::move(model.nodes.back()));model.nodes.pop_back();
                        const auto& first=pending.alternatives.front();const auto& current=pending.alternatives.back();
                        demand(current.type==first.type&&current.properties==first.properties&&current.soundScripts==first.soundScripts&&
                            current.collisionGroups==first.collisionGroups&&current.seatFlags==first.seatFlags&&current.pcoPositionIds==first.pcoPositionIds,
                            "Child variants change component metadata: "+child.name);
                    }
                    // Common component metadata is safe to retain, but no
                    // variant geometry or identity is selected by preloading.
                    auto placeholder=pending.alternatives.front();placeholder.name=child.name;placeholder.mesh.clear();placeholder.standardGeometryFile.reset();
                    placeholder.animatedSkin.clear();placeholder.meshScale={1,1,1};
                    model.nodes.push_back(std::move(placeholder));model.leafVariants.push_back(std::move(pending));
                } else add(child.name,index,childRelative,level+1);
                if(model.nodes.size()>childNode&&model.nodes[childNode].parent==index)
                    model.nodes[childNode].authoredChildIndex=int(i);
                if(std::find(o.animationBoneChildren.begin(),o.animationBoneChildren.end(),i)!=o.animationBoneChildren.end()) {
                    demand(model.nodes.size()>childNode&&model.nodes[childNode].parent==index,"Animated bone child was omitted: "+child.name);
                    model.nodes[index].animationBoneNodes.push_back(childNode);
                }
            }
            if(o.type=="lodobject"&&o.children.size()==2&&model.nodes[index].lodSelectorClass==distanceCompareLodSelectorClass){
                const auto variant=o.childVariants.find(1);
                if(variant!=o.childVariants.end()&&variant->second>0){
                    const auto choices=unsigned(variant->second);
                    if(!firstVariantCount)firstVariantCount=choices;
                    auto selected=originalBundleVariantName(o.children[1].name,choices,ordinal);
                    demand(catalog.objects.count(selected),"Missing internal cockpit variant "+selected);
                    seatedChildren.emplace(index,std::move(selected));
                }
            }
            // FireArms::createAllDummyProjectiles appends the children after
            // the authored hierarchy, using muzzle translation alone. A static
            // collision dummy must participate in ordinary world intersection.
            if(o.type!="firearms")return;
            const auto property=o.properties.find("visibledummyprojectiletemplate");
            if(property==o.properties.end())return;
            const auto dummy=catalog.objects.find(property->second);
            if(dummy==catalog.objects.end()||dummy->second.type!="simpleobject"||!dummy->second.children.empty())return;
            const auto& properties=dummy->second.properties;
            auto enabled=[&](const char* key){
                const auto it=properties.find(key);
                if(it==properties.end())return false;
                size_t used=0;const float value=std::stof(it->second,&used);
                demand(used==it->second.size()&&std::isfinite(value),"Invalid firearm dummy physics flag");
                return value==1;
            };
            // A response surface on a fixed dummy belongs to the already
            // mounted collision graph. It does not make the dummy mobile.
            if(!enabled("hascollisionphysics")||enabled("hasmobilephysics")||enabled("haspointphysics"))return;
            for(size_t n=0;n<std::max<size_t>(1,o.muzzlePositions.size());++n){
                M4 muzzle=matrix_identity_float4x4;
                if(!o.muzzlePositions.empty())muzzle.columns[3].xyz=originalConsoleVector3(o.muzzlePositions[n]);
                add(dummy->first,index,muzzle,level+1);
            }
        };
        add(vehicleName,-1,matrix_identity_float4x4,0);
        if(model.nodes.empty())throw std::runtime_error((placement?placement->source:catalog.objects.at(vehicleName).source)+": "+spawner+
            " could not instantiate a vehicle or object root for "+vehicleName);
        // Like the base object tree, a missing optional geometry leaves a
        // transform node. Keep siblings, LOD indices, and attached effects.
        auto bindVisualMesh=[&](VehicleNode& node,const Object& source,const char* branch){
            if(source.geometry.empty())return;
            auto report=[&](const std::string& reason){
                ++out.omitted[source.source+":"+std::to_string(source.sourceLine)+": "+branch+
                    " "+vehicleName+"/"+node.name+": "+reason];
            };
            auto found=catalog.geometries.find(source.geometry);
            if(found==catalog.geometries.end()){
                report("missing geometry "+source.geometry);return;
            }
            const auto& g=found->second;
            if(g.file.empty())return;
            if(g.type!="standardmesh"&&g.type!="treemesh"&&g.type!="animatedmesh"){report("unsupported geometry "+g.type);return;}
            if(g.type=="animatedmesh")node.animatedSkin=g.skin;
            const auto path=resolveGeometryFile(assets,prefix,g.file,g.type=="treemesh");
            if(!out.meshes.count(path))try{
                out.meshes.emplace(path,mesh(assets,path,true,levelTextures));
            }catch(const std::bad_alloc&){throw;}
            catch(const std::exception& e){report(path+": "+e.what());return;}
            node.mesh=path;node.meshScale=g.scale;
            if(g.type=="standardmesh")node.standardGeometryFile=g.authoredFile;
        };
        // PhysicsEngine::updatePhysics 0x4d418 examines only the first Engine
        // child. Retain its authored comparison alternatives for rendering;
        // the pre-existing highest-detail collision projection stays intact.
        for(size_t engine=0;engine<model.nodes.size();++engine) {
            const auto& component=model.nodes[engine];if(component.type!="engine")continue;
            auto type=component.properties.find("setenginetype");
            if(type==component.properties.end())continue;
            const auto engineType=canonical(type->second);
            // PhysicsEngine tests engineType bit1 (0x4d140), shared by the
            // recovered plane1/ship9/rocket17/torpedo25 enum values.
            if(engineType!="c_etplane"&&engineType!="c_etship"&&engineType!="c_etrocket"&&engineType!="c_ettorpedo")continue;
            size_t lod=engine+1;
            if(lod>=model.nodes.size()||model.nodes[lod].parent!=int(engine)||model.nodes[lod].type!="lodobject"||model.nodes[lod].lodSelectorClass!=compareLodSelectorClass)continue;
            const auto& originalChildren=catalog.objects.at(component.name).children;
            if(originalChildren.empty()||originalChildren.front().name!=model.nodes[lod].name)continue;
            const auto& object=catalog.objects.at(model.nodes[lod].name);
            const auto selector=canonical(object.properties.at("lodselector"));
            VehicleEngineRender render;render.engineNode=engine;render.lodNode=lod;render.comparisons=catalog.selectorComparisons.at(selector);
            demand(std::is_sorted(render.comparisons.begin(),render.comparisons.end()),"Unsorted engine comparison selector");
            demand(object.children.size()==render.comparisons.size()+1,"Engine comparison child count mismatch");
            std::function<void(const Placement&,std::vector<VehicleNode>&,int,unsigned)> addVisual;
            addVisual=[&](const Placement& placement,std::vector<VehicleNode>& nodes,int parent,unsigned depth) {
                demand(depth<48,"Engine visual template recursion");const auto& source=catalog.objects.at(placement.name);
                if(source.type=="emitter"||source.type=="spriteparticle"||source.type=="sound")return;
                VehicleNode n;n.authoredName=source.authoredName;n.name=placement.name;n.type=source.type;n.source=source.source;n.sourceLine=source.sourceLine;n.parent=parent;n.properties=source.properties;
                n.skeletonIKDeclarations=source.skeletonIK;
                n.relative=placementTransform(placement.position,placement.rotation,placement.scale);
                bindVisualMesh(n,source,"engine visual");
                int at=int(nodes.size());nodes.push_back(std::move(n));
                // ParticleEffects owns the effect subtree; retain its attachment
                // and selected LOD here instead of dropping the whole branch.
                if(source.type=="effectbundle")return;
                auto count=source.type=="lodobject"?std::min<size_t>(1,source.children.size()):source.children.size();
                for(size_t child=0;child<count;++child)addVisual(source.children[child],nodes,at,depth+1);
            };
            try {
                for(const auto& placement:object.children){render.levels.emplace_back();addVisual(placement,render.levels.back(),-1,0);demand(!render.levels.back().empty(),"Empty engine visual level");}
                model.engineRender.push_back(std::move(render));
            }catch(const std::exception& e){++out.omitted["engine render: "+std::string(e.what())];}
        }
        // DistLodSelector7cd7c consumes the actual camera/FOV at draw time.
        // Retain the full bounded leaf shape instead of drawing child0 forever.
        for(size_t lod=0;lod<model.nodes.size();++lod) {
            const auto& node=model.nodes[lod];
            if(node.type!="lodobject")continue;
            const bool compare2=node.lodSelectorClass==distanceCompare2LodSelectorClass;
            if(node.lodSelectorClass!=distanceLodSelectorClass&&!compare2)continue;
            const auto& object=catalog.objects.at(node.name);const auto selector=canonical(object.properties.at("lodselector"));
            if(compare2){
                // Close optical instruments may switch to a different
                // exterior model. Never flatten a live turret, a wreck
                // branch or a named controller into a static decoration.
                const auto& thresholds=catalog.selectorDistanceValues.at(selector);
                if(thresholds.size()!=1||thresholds.front()<=0||thresholds.front()>1||
                   catalog.destroyedSelectors.count(selector)||!catalog.selectorPaths.at(selector).empty()||
                   object.children.size()!=2)continue;
                auto stationary=[&](auto& self,const Placement& item,int depth)->bool{
                    auto it=catalog.objects.find(item.name);
                    if(depth>24||it==catalog.objects.end())return false;
                    const auto& part=it->second;
                    if(part.type!="bundle"&&part.type!="simpleobject")return false;
                    for(const auto& next:part.children)if(!self(self,next,depth+1))return false;
                    return true;
                };
                if(!stationary(stationary,object.children.front(),0)||
                   !stationary(stationary,object.children.back(),0))continue;
            }
            bool leaves=catalog.selectorPaths.at(selector).empty()&&!catalog.destroyedSelectors.count(selector)&&
                object.children.size()==catalog.selectorDistanceValues.at(selector).size()+1;
            bool nearTree=leaves&&object.children.size()>=2;
            for(const auto& child:object.children){const auto c=catalog.objects.find(child.name);
                if(&child!=&object.children.front())nearTree=nearTree&&c!=catalog.objects.end()&&
                    c->second.geometry.empty()&&c->second.children.empty();
                leaves=leaves&&c!=catalog.objects.end()&&c->second.children.empty()&&
                    (c->second.type=="simpleobject"||c->second.type=="bundle"||c->second.type=="animatedbundle")&&!catalog.invalid.count(child.name);}
            if(!leaves&&nearTree&&!compare2){
                // The first subtree is already present in the graph. Empty
                // alternative levels hide it without duplicating its parts.
                VehicleDistanceRender render;render.lodNode=lod;
                for(float distance:catalog.selectorDistanceValues.at(selector))render.squaredDistances.push_back(distance*distance);
                model.distanceRender.push_back(std::move(render));
                continue;
            }
            const bool tree=!leaves;
            if(tree&&(!catalog.selectorPaths.at(selector).empty()||catalog.destroyedSelectors.count(selector)||
                object.children.size()!=catalog.selectorDistanceValues.at(selector).size()+1)){
                ++out.omitted["invalid distance LOD selection: "+node.name];continue;
            }
            try { VehicleDistanceRender render;render.lodNode=lod;render.nearInstrument=compare2;
            for(float distance:catalog.selectorDistanceValues.at(selector))render.squaredDistances.push_back(distance*distance);
            for(const auto& child:object.children){const auto& source=catalog.objects.at(child.name);
                VehicleNode n;n.name=child.name;n.authoredName=source.authoredName;n.type=source.type;n.source=source.source;n.sourceLine=source.sourceLine;
                n.relative=placementTransform(child.position,child.rotation,child.scale);n.properties=source.properties;
                bindVisualMesh(n,source,"distance visual");
                // Child zero is the live hierarchy. The renderer retains
                // its independent controllers while close to the model.
                if(tree&&render.levels.empty()&&!compare2){
                    render.retainNearTree=true;
                }else if(tree){
                    std::set<std::string> stack;
                    auto append=[&](auto& self,const Placement& link,M4 parent)->void{
                        if(stack.size()>=48||!stack.insert(link.name).second)
                            throw std::runtime_error("Recursive visual branch "+link.name);
                        const auto& def=catalog.objects.at(link.name);
                        VehicleNode part;part.name=link.name;part.properties=def.properties;
                        M4 pose=originalMatrixMultiply(placementTransform(link.position,link.rotation,link.scale),parent);
                        if(part.initiallyVisible()&&!def.geometry.empty()){
                            bindVisualMesh(part,def,"distance visual");
                            if(!part.mesh.empty())n.seatedParts.push_back({part.mesh,pose,part.meshScale});
                        }
                        if(def.type!="effectbundle"&&def.type!="emitter"&&def.type!="playercontrolobject")
                            for(auto& c:def.children){self(self,c,pose);if(def.type=="lodobject")break;}
                        stack.erase(link.name);
                    };
                    for(auto& c:source.children)append(append,c,n.relative);
                }
                render.levels.push_back(std::move(n));
            }
            model.distanceRender.push_back(std::move(render));
            }catch(const std::exception& e){++out.omitted["distance LOD render: "+node.name+": "+e.what()];}
        }
        // findFirstChildOfCID (0x828efc) searches a node, its siblings, then
        // its children; encountering a PCO terminates that recursive branch.
        // Armor::status then checks that first LOD's selector class.
        // getLodLevelRelative selects distance-count+1 only for rendering;
        // physical collision selection remains the original intact tree.
        std::vector<int> firstChild(model.nodes.size(),-1),nextSibling(model.nodes.size(),-1),lastChild(model.nodes.size(),-1);
        for(size_t i=0;i<model.nodes.size();++i)if(int parent=model.nodes[i].parent;parent>=0) {
            if(firstChild[parent]<0)firstChild[parent]=int(i);else nextSibling[lastChild[parent]]=int(i);
            lastChild[parent]=int(i);
        }
        std::function<int(int)> firstLod=[&](int node)->int {
            if(node<0||model.nodes[node].type=="playercontrolobject")return -1;
            if(model.nodes[node].type=="lodobject")return node;
            int sibling=firstLod(nextSibling[node]);return sibling>=0?sibling:firstLod(firstChild[node]);
        };
        // PlayerControlObject::enter (0x154c94) matches the selector class
        // during a child-first search. A preceding distance LOD can therefore
        // make the camera and the occupied station select different objects.
        std::function<int(int)> occupiedLod=[&](int node)->int {
            if(node<0||model.nodes[node].type=="playercontrolobject")return -1;
            if(model.nodes[node].lodSelectorClass==distanceCompareLodSelectorClass)return node;
            const int child=occupiedLod(firstChild[node]);
            return child>=0?child:occupiedLod(nextSibling[node]);
        };
        auto loadSeatedAlternative=[&](int lod,bool untilExit) {
            try {
                const auto& source=catalog.objects.at(model.nodes[lod].name);
                auto selector=canonical(source.properties.at("lodselector"));
                demand(catalog.selectorComparisons.count(selector),"Missing occupied cockpit comparison: "+selector);
                // A single-child selector has no alternate to switch to.
                if(source.children.size()==1)return;
                const auto& thresholds=catalog.selectorComparisons.at(selector);
                demand(source.children.size()>=2&&!thresholds.empty()&&std::is_sorted(thresholds.begin(),thresholds.end()),
                       "Invalid occupied cockpit selector: "+model.nodes[lod].name);
                // Inside view publishes compare=1. Some packs provide
                // multiple thresholds with a single shared interior.
                const auto selected=size_t(originalCompareLodLevel(thresholds,1.f));
                const auto member=std::min(selected,source.children.size()-1);
                demand(!source.transforms.unresolved(member),"Unresolved cockpit placement: "+model.nodes[lod].name);
                auto placement=source.children[member];
                if(auto it=seatedChildren.find(lod);it!=seatedChildren.end())placement.name=it->second;
                demand(catalog.objects.count(placement.name),"Missing occupied cockpit template: "+placement.name);
                const auto& internal=catalog.objects.at(placement.name);
                demand(!catalog.invalid.count(placement.name),"Invalid interior node: "+placement.name);
                int external=firstChild[lod];
                // The selector switches whole children. Exterior geometry or
                // successful exterior material loading is not a prerequisite.
                demand(external>=0&&model.nodes[external].authoredChildIndex==0,
                       "Missing occupied cockpit external child: "+model.nodes[lod].name);
                std::string path;V3 scale={1,1,1};
                if(!internal.geometry.empty()){
                    if(auto g=catalog.geometries.find(internal.geometry);g!=catalog.geometries.end()){
                        demand(g->second.type=="standardmesh","Unsupported occupied cockpit geometry: "+g->second.type);scale=g->second.scale;
                        if(!g->second.file.empty()){
                            path=resolveGeometryFile(assets,prefix,g->second.file);
                            if(!out.meshes.count(path))out.meshes.emplace(path,mesh(assets,path,false,levelTextures));
                        }
                    }else ++out.omitted[internal.source+":"+std::to_string(internal.sourceLine)+": cockpit "+placement.name+" references missing geometry "+internal.geometry];
                }
                auto& node=model.nodes[external];node.seatedAlternative=true;node.seatedMesh=path;node.seatedScale=scale;
                node.seatedUntilExit=untilExit;
                const auto& distances=catalog.selectorDistanceValues.at(selector);
                // .5 is the retail occupancy-only fast path. A nonpositive
                // value or no distance also leaves the interior ungated.
                if(!originalBinaryDistCompare(thresholds)&&!distances.empty()&&distances.front()>0)
                    node.seatedDistanceLimit=distances.front();
                node.seatedRelative=placementTransform(placement.position,placement.rotation,placement.scale);
                node.seatedParts.clear();
                std::set<std::string> visiting;
                auto descend=[&](auto& self,const Placement& link,M4 parent)->void{
                    auto it=catalog.objects.find(link.name);
                    if(it==catalog.objects.end()||visiting.size()>=48||!visiting.insert(link.name).second){
                        ++out.omitted["cockpit visual link: "+vehicleName+"/"+link.name];return;
                    }
                    const auto& part=it->second;
                    M4 pose=originalMatrixMultiply(placementTransform(link.position,link.rotation,link.scale),parent);
                    VehicleNode child;child.name=link.name;child.properties=part.properties;
                    if(child.initiallyVisible()&&!part.geometry.empty()){
                        bindVisualMesh(child,part,"cockpit visual");
                        if(!child.mesh.empty())node.seatedParts.push_back({child.mesh,pose,child.meshScale});
                    }
                    if(part.type!="playercontrolobject"&&part.type!="effectbundle"&&part.type!="emitter"){
                        if(part.type=="lodobject"&&!part.children.empty()){
                            size_t level=0;
                            if(auto s=part.properties.find("lodselector");s!=part.properties.end()){
                                auto cmp=catalog.selectorComparisons.find(canonical(s->second));
                                if(cmp!=catalog.selectorComparisons.end())
                                    level=std::min(part.children.size()-1,size_t(std::count_if(cmp->second.begin(),cmp->second.end(),[](float v){return v<=1.f;})));
                            }
                            self(self,part.children[level],pose);
                        }else for(auto& next:part.children)self(self,next,pose);
                    }
                    visiting.erase(link.name);
                };
                for(auto& child:internal.children)descend(descend,child,node.seatedRelative);
            }catch(const std::exception& e){++out.omitted["cockpit render: "+vehicleName+"/"+model.nodes[lod].name+": "+e.what()];}
        };
        // Camera::setViewMode 0x1671f4..0x167288 repeatedly descends through
        // the first LOD until it finds DistCompareSelector, stopping at PCOs.
        // Mode 3 sets compare=1; other views/reset set 0. The one-.5 fast
        // path at 0x7b620..0x7b658 selects child 1/0 regardless of distance.
        // All of the interior's visual descendants follow the occupied
        // station. Their relative transforms are retained together.
        for(size_t owner=0;owner<model.nodes.size();++owner) {
            if(model.nodes[owner].type!="playercontrolobject")continue;
            int lod=firstLod(firstChild[owner]);
            while(lod>=0&&model.nodes[lod].lodSelectorClass!=distanceCompareLodSelectorClass)
                lod=firstLod(firstChild[lod]);
            if(lod>=0)loadSeatedAlternative(lod,false);
            const int entryLod=occupiedLod(firstChild[owner]);
            if(entryLod>=0&&entryLod!=lod)loadSeatedAlternative(entryLod,true);
        }
        for(size_t owner=0;owner<model.nodes.size();++owner) {
            if(!model.nodes[owner].properties.count("hasarmor")||model.nodes[owner].scalar("hasarmor")==0)continue;
            int selectedLod=firstLod(firstChild[owner]);if(selectedLod>=0) {
                size_t node=size_t(selectedLod);
                const auto& obj=catalog.objects.at(model.nodes[node].name);
                if(!obj.properties.count("lodselector"))continue;
                auto selector=canonical(obj.properties.at("lodselector"));
                if(catalog.selectors.at(selector)!=distanceCompare2LodSelectorClass||!catalog.destroyedSelectors.count(selector))continue;
                auto selected=catalog.selectorDistances.at(selector)+1;
                demand(selected<obj.children.size(),"Destroyed LOD child missing: "+model.nodes[node].name);
                VehicleDestroyedRender alternative;alternative.lodNode=node;alternative.armorNode=owner;
                std::function<void(const Placement&,int,unsigned)> addDestroyed;
                addDestroyed=[&](const Placement& placement,int parent,unsigned depth) {
                    demand(depth<48,"Destroyed vehicle template recursion");
                    auto found=catalog.objects.find(placement.name);demand(found!=catalog.objects.end(),"Destroyed template missing: "+placement.name);
                    const auto& source=found->second;
                    if(source.type=="effectbundle"||source.type=="emitter"||source.type=="spriteparticle"||source.type=="sound")return;
                    VehicleNode n;n.authoredName=source.authoredName;n.name=placement.name;n.type=source.type;n.source=source.source;n.sourceLine=source.sourceLine;n.parent=parent;n.properties=source.properties;
                    n.skeletonIKDeclarations=source.skeletonIK;
                    n.relative=placementTransform(placement.position,placement.rotation,placement.scale);
                    bindVisualMesh(n,source,"destroyed visual");
                    int at=int(alternative.nodes.size());alternative.nodes.push_back(std::move(n));
                    size_t count=source.type=="lodobject"?std::min<size_t>(1,source.children.size()):source.children.size();
                    for(size_t i=0;i<count;++i){
                        auto child=source.children[i];
                        auto variant=source.childVariants.find(i);
                        if(wreckVariants&&variant!=source.childVariants.end()&&variant->second>0){
                            unsigned size=unsigned(variant->second);
                            if(!firstVariantCount)firstVariantCount=size;
                            child.name=originalBundleVariantName(child.name,size,ordinal);
                        }
                        addDestroyed(child,at,depth+1);
                    }
                };
                try{addDestroyed(obj.children[selected],-1,0);model.destroyedRender.push_back(std::move(alternative));}
                catch(const std::exception& e){++out.omitted["destroyed render: "+std::string(e.what())];}
            }
        }
        for(const auto& n:nested){
            if(!templateOnly&&!parentIdentity)parentIdentity=std::make_shared<VehicleSpawnerPlacement>();
            pendingSpawnTemplates.insert(n.name);
            model.spawnChildren.push_back(placementFor(n.name,{},
                templateOnly?std::shared_ptr<const VehicleSpawnerPlacement>{}:parentIdentity,n.parent,n.relative,-1));
        }
        model.updateTransforms();
        for(const auto& node:model.nodes)if(node.type=="firearms"||node.type=="handfirearms"){
            const auto& properties=catalog.objects.at(node.name).properties;
            for(const auto* key:{"projectiletemplate","setprojectiletemplate"})if(auto p=properties.find(key);p!=properties.end()){
                const auto target=canonical(p->second);auto found=catalog.objects.find(target);
                if(found!=catalog.objects.end()&&found->second.type=="playercontrolobject")pendingWeaponTargets.insert(target);
                if(found!=catalog.objects.end()&&(found->second.type=="projectile"||found->second.spawner))
                    projectileChildren(target);
            }
        }
        };
        unsigned ordinal=0,count=0;
        if(const auto known=sharedVariantTrees.find(vehicleName);known!=sharedVariantTrees.end()) {
            model=known->second->outcomes.front().model;
            model.world=world;model.team=team;model.spawner=spawner;
            model.spawnPlacement=templateOnly?nullptr:placement;model.variantTrees=known->second;
        }else buildTree(ordinal,count);
        if(wholeTree&&count) {
            // After the first draw the ordinal is in [1,count]. Nested draws
            // use that value, so all outcomes require at most count builds.
            auto trees=std::make_shared<VehicleVariantTrees>();
            auto initialNested=nested;
            trees->outcomes.push_back({std::move(model),ordinal});
            for(unsigned seed=1;seed<count;++seed) {
                ordinal=seed;unsigned first=0;buildTree(ordinal,first);
                demand(first==count,"Vehicle child alternatives change their first draw: "+vehicleName);
                // A variant may select a different factory, not just a different
                // offset. Defer its initial slots until the real instance draws
                // its branch, just as we already do for respawned instances.
                if(initialNested.size()!=nested.size())trees->variantSpawners=true;
                for(size_t i=0;i<std::min(initialNested.size(),nested.size());++i) {
                    const auto& a=initialNested[i];const auto& b=nested[i];
                    if(a.name!=b.name){trees->variantSpawners=true;continue;}
                    if(a.parent==b.parent&&simd_equal(a.relative,b.relative)&&simd_equal(a.pose,b.pose))
                        model.spawnChildren[i]=trees->outcomes.front().model.spawnChildren[i];
                }
                trees->outcomes.push_back({std::move(model),ordinal});
            }
            nested=std::move(initialNested);
            // Placed spawners carry instance identities. Trees without them
            // share the same resources across placements and respawn templates.
            if(nested.empty())sharedVariantTrees.emplace(vehicleName,trees);
            model=trees->outcomes.front().model;model.variantTrees=std::move(trees);
        }
        if(templateOnly){
            if(placement)out.spawnTemplates.emplace(vehicleName,std::move(model));
            else out.weaponTargets.emplace(vehicleName,std::move(model));
            return;
        }
        if(model.variantTrees&&model.variantTrees->variantSpawners){
            out.vehicles.push_back(std::move(model));return;
        }
        auto children=model.spawnChildren;out.vehicles.push_back(std::move(model));
        for(size_t n=0;n<nested.size();++n)spawn(children[n],nested[n].pose,depth+1,{},"",0);
    };
#ifdef OPENBF42_COMPONENT_TEST
    if(!std::getenv("OB42_GRAPH_RANGE")&&std::getenv("OB42_FULL_CATALOG")){
        for(const auto& [id,o]:catalog.objects)if(o.type=="firearms"){
            for(const char* key:{"projectiletemplate","setprojectiletemplate"}){
                auto attr=o.properties.find(key);
                if(attr==o.properties.end())continue;
                auto target=catalog.objects.find(canonical(attr->second));
                if(target!=catalog.objects.end()&&target->second.type=="playercontrolobject")
                    pendingWeaponTargets.insert(target->first);
            }
        }
    }
    if(std::getenv("OB42_PARK_PROJECT")){
        for(const auto& diag:console.diagnostics)if(!diag.originalError||std::getenv("OB42_ALL_WARNINGS"))
            std::cout<<"CONSOLE "<<diag.source.file<<" "<<diag.source.line<<" "<<diag.message<<"\n";
        for(const auto& msg:out.consoleWarnings)if(msg.find("duplicate object template")==std::string::npos)
            std::cout<<"DECLARATION "<<msg<<"\n";
        for(const auto& [name,object]:catalog.objects)if(object.type=="playercontrolobject"){
            const auto& prop=object.properties;
            std::cout<<"OWNER "<<name<<" "<<object.source<<" ";
            for(auto& key:{"setvehiclecategory","setvehicletype","vehiclecategory","vehicletype","hasmobilephysics","hasarmor","aitype","aitemplate"})
                if(prop.count(key))std::cout<<key<<"="<<prop.at(key)<<" ";
            std::cout<<"\n";
        }
    }
    if(auto targets=std::getenv("OB42_VEHICLE_VIEWS")){
        std::istringstream list(targets);
        std::optional<Terrain> surface;
        if(std::getenv("OB42_SURFACE_PLACEMENT"))
            surface=Terrain::load(assets,std::filesystem::path(prefix).filename().string());
        unsigned next=0;
        for(std::string id;list>>id;){
            if(!catalog.objects.count(id)){std::cout<<"NO_TEMPLATE "<<id<<std::endl;continue;}
            auto pose=placementTransform(V3{450.f+120.f*(next%8),270.f,430.f+120.f*(next/8)},V3{});
            if(surface){
                const auto p=pose.columns[3].xyz;
                pose.columns[3].y=surface->facetedCollisionSurfaceAt(p.x,p.z).height+2.f;
                std::cout<<"SURFACE_PLACEMENT "<<id<<" y="<<pose.columns[3].y<<std::endl;
            }
            if(std::getenv("OB42_HULL_BOUNDS"))
                pose=placementTransform(V3{175.f+420.f*(next%5),370.f+180.f*((next/5)%2),180.f+410.f*(next/5)},V3{});
            spawn({},pose,0,id,"",2);
            auto copy=out.weaponTargets.at(id);copy.world=pose;copy.team=2;
            out.vehicles.push_back(std::move(copy));++next;
        }
    }
    if(auto requested=std::getenv("OB42_REQUIRE_TEMPLATES")){
        // Isolate an alternate carrier/kit branch in the original level
        // registry. This inventory run must not count as a natural spawn.
        std::istringstream names(requested);
        for(std::string id;names>>id;){
            auto definition=catalog.objects.find(id);
            demand(definition!=catalog.objects.end(),"Missing alternate branch "+id);
            spawn({},matrix_identity_float4x4,0,id,"",0);
            auto& result=out.weaponTargets.at(id);
            vehicle_audit::verify(result,out);
            size_t links=0;
            for(auto& pair:catalog.objects)if(pair.second.spawner)
                for(auto& side:pair.second.spawner->templates)links+=side.second==id;
            std::cout<<"ALTERNATE "<<id<<" "<<result.nodes.size()<<" "<<links<<" "<<definition->second.source<<std::endl;
        }
        return out;
    }
    const bool levelAudit=std::getenv("OB42_LEVEL_AUDIT");
    if(auto selection=levelAudit?"0":std::getenv("OB42_GRAPH_RANGE")){
        std::ofstream auditFile;
        if(auto path=std::getenv("OB42_RENDER_BINDINGS")){
            auditFile.open(path);
            demand(auditFile.good(),"Cannot record model bindings");
            auditFile<<std::setprecision(8);
        }
        size_t begin=std::strtoul(selection,nullptr,10),number=0;
        const size_t end=levelAudit?catalog.objects.size():begin+std::strtoul(std::getenv("OB42_GRAPH_COUNT"),nullptr,10);
        for(auto& [id,o]:catalog.objects)if(o.type=="playercontrolobject"){
            if((levelAudit||std::getenv("OB42_EXTRA_LEVEL_FILES"))&&o.source.rfind("bf1942/levels/",0)!=0)continue;
            const size_t index=number++;
            if(index<begin||index>=end)continue;
            try{
                spawn({},matrix_identity_float4x4,0,id,"",0);
                auto& result=out.weaponTargets.at(id);
                if(auditFile.is_open())vehicle_audit::geometry(auditFile,result,out);
                if(std::getenv("OB42_BELT_SCAN")){
                    vehicle_audit::beltMotion(assets,result,out);
                    if(result.variantTrees)for(size_t n=1;n<result.variantTrees->outcomes.size();++n)
                        vehicle_audit::beltMotion(assets,result.variantTrees->outcomes[n].model,out);
                }
                if(std::getenv("OB42_VALIDATE_VIEWS")){
                    vehicle_audit::verify(result,out);
                    if(result.variantTrees)for(auto& v:result.variantTrees->outcomes)vehicle_audit::verify(v.model,out);
                }
                size_t entries=0,stations=0,parts=0;
                for(auto& n:result.nodes){entries+=n.type=="entrypoint";stations+=n.type=="firearms";parts+=!n.mesh.empty();}
                std::cout<<"GRAPH "<<index<<" "<<id<<" "<<o.source<<" "<<result.nodes.size()<<" "<<entries<<" "<<stations<<" "<<parts<<"\n";
                out.weaponTargets.erase(id);
            }catch(const std::exception& e){std::cout<<"GRAPH_ERROR "<<index<<" "<<id<<" "<<o.source<<" "<<e.what()<<std::endl;}
            if((index+1)%64==0){out.meshes.clear();sharedVariantTrees.clear();std::cout<<std::flush;}
        }
        std::cout<<"GRAPHS "<<number<<" "<<begin<<" "<<std::min(end,number)<<std::endl;
        if(!levelAudit)return out;
    }
#endif
    // StaticObjects can attach factories below ordinary scenery. Keep that
    // scenery static and give only its factories to the world. This avoids
    // duplicating a large scenery collision mesh as a mobile vehicle body.
    if(bindings.staticScene)for(const auto& object:bindings.staticScene->objects){
        if(object.type!="objectspawner")continue;
        auto found=catalog.objects.find(object.name);
        if(found==catalog.objects.end()||!found->second.spawner)continue;
        pendingSpawnTemplates.insert(object.name);
        out.unspawnedPlacements.push_back(placementFor(object.name,{},{},0,object.world,-1));
    }
    // A directly placed structure has no synthetic spawner or respawn
    // timer. Its own spawners, Armor and attached supplies use the same
    // graph and runtime as all other directly placed objects.
    auto placeDirect=[&](const Placement& item,const M4& pose,unsigned team){
        const auto start=out.vehicles.size();
        spawn({},pose,0,{},item.name,team);
        // The direct model is inserted before its independently spawned
        // children. Leave those children, their spawners and physics intact.
        if(!item.visible&&start<out.vehicles.size())
            for(auto& node:out.vehicles[start].nodes)node.properties["createinvisible"]="1";
    };
    for(const auto& item:bindings.liveStructures){
        const auto pose=placementTransform(item.position,item.rotation,item.scale);
        demand(catalog.objects.count(item.name),"Missing live structure "+item.name);
        placeDirect(item,pose,0);
    }
    for(const auto& s:placements){
        auto pose=placementTransform(s.pose.position,s.pose.rotation,s.pose.scale);
        const auto placed=catalog.objects.find(s.pose.name);
        if(placed==catalog.objects.end()){
            out.consoleWarnings.push_back(spawns+": Object.create references undeclared template "+s.pose.name);
            continue;
        }
        if(placed!=catalog.objects.end()&&placed->second.type!="objectspawner"){
            placeDirect(s.pose,pose,s.team.value_or(0));continue;
        }
        pendingSpawnTemplates.insert(s.pose.name);
        auto placement=placementFor(s.pose.name,s.team,{},0,pose,s.groupId);
        try{spawn(std::move(placement),pose,0,{},"",0);}
        catch(const std::exception& error){throw std::runtime_error(spawns+": "+s.pose.name+": "+error.what());}
    }
    // HandFireArms create ordinary Projectile graphs through the same
    // factory. Retain reachable child-spawner target models for the actual
    // map's authored Kits, without creating instances during asset preload.
    std::set<std::string> visitedKitObjects;
    std::function<void(const std::string&)> kitChildren=[&](const std::string& name){
        if(!visitedKitObjects.insert(name).second)return;
        auto found=catalog.objects.find(name);if(found==catalog.objects.end())return;
        const auto& object=found->second;
        if(object.type=="handfirearms"||object.type=="firearms")for(const auto* key:{"projectiletemplate","setprojectiletemplate"})
            if(auto target=object.properties.find(key);target!=object.properties.end()){
                const auto id=canonical(target->second);auto p=catalog.objects.find(id);
                if(p!=catalog.objects.end()&&(p->second.type=="projectile"||p->second.spawner))projectileChildren(id);
                else if(p!=catalog.objects.end()&&p->second.type=="playercontrolobject"&&
                        (object.type=="firearms"||(bindings.accepts&&bindings.accepts(name.c_str(),id.c_str(),"itemvehicle"))))
                    pendingWeaponTargets.insert(id);
            }
        for(size_t i=0;i<object.children.size();++i){
            const auto& child=object.children[i];
            auto variants=object.childVariants.find(i);
            if(variants!=object.childVariants.end()&&variants->second>0){
                demand(variants->second<256,"Kit variant count exceeds native projection");
                for(int v=1;v<=variants->second;++v)kitChildren(child.name+std::to_string(v));
            }else kitChildren(child.name);
        }
    };
    auto placedKit=[&](const std::string& name){
        const auto it=catalog.objects.find(name);
        if(it!=catalog.objects.end()&&it->second.type=="kit")kitChildren(name);
    };
    for(const auto& model:out.vehicles)placedKit(model.name);
    for(const auto& name:bindings.preloads)placedKit(name);
    // Follow exactly the kit branches selected by this session. Their
    // projectile spawners use the same object catalogue as the placed kits.
    out.roster=initialMode.roster?initialMode.roster:LevelSoldierRoster::loadInit(assets,prefix);
    // Only now have Init, shared declarations, static objects and all mode
    // branches registered their templates. Keep Game's authored names, but
    // do not offer a nonexistent template to the HUD or spawn transaction.
    // Slots retain their original numbers, including valid extra classes.
    std::shared_ptr<LevelSoldierRoster> available;
    for(const auto& [slot,name]:out.roster->kits){
        const auto id=canonical(name);
        if(catalog.objects.count(id)){kitChildren(id);continue;}
        if(!available)available=std::make_shared<LevelSoldierRoster>(*out.roster);
        available->kits.erase(slot);
        out.consoleWarnings.push_back(prefix+": Game.setKit "+std::to_string(slot.first)+" "+
            std::to_string(slot.second)+" references undeclared template "+name);
    }
    if(available)out.roster=std::move(available);
#ifdef OPENBF42_COMPONENT_TEST
    // The archive audit constructs every firearm, including those not used
    // on this map. Follow their actual targets without spawning instances.
    if(std::getenv("OB42_AI_PROJECTILES"))
        for(const auto& [name,obj]:catalog.objects)
            if(obj.type=="firearms"||obj.type=="handfirearms")kitChildren(name);
#endif
    // Preload only alternatives referenced by the already loaded original
    // ObjectSpawner catalogue. This does not add initial world instances or
    // execute a second script scan. Nested spawner declarations remain inert.
    // A weapon can create a PCO which in turn has child or damage
    // spawners. Drain both queues until their transitive closure is loaded.
    while(!pendingSpawnTemplates.empty()||!pendingWeaponTargets.empty()){
        if(pendingSpawnTemplates.empty()){
            auto target=*pendingWeaponTargets.begin();pendingWeaponTargets.erase(pendingWeaponTargets.begin());
            if(!out.weaponTargets.count(target))spawn({},matrix_identity_float4x4,0,target,"",0);
            continue;
        }
        auto name=*pendingSpawnTemplates.begin();pendingSpawnTemplates.erase(pendingSpawnTemplates.begin());
        if(!visitedSpawnTemplates.insert(name).second)continue;
        const auto& object=catalog.objects.at(name);demand(bool(object.spawner),"Missing reachable spawner definition");
        for(const auto& [team,target]:object.spawner->templates)if(!out.spawnTemplates.count(target)){
            placedKit(target);
            spawn(placementFor(name,unsigned(team),{},0,matrix_identity_float4x4,-1),matrix_identity_float4x4,0,target,"",0);
        }
    }
    // Reuse this ordered declaration catalogue for ControlPoint render trees.
    // Geometry replacements are metadata; they do not spawn vehicles or add a
    // second object scanner. Only the host's selected bases request flags.
    std::set<std::string> flagTrees;
    for(const auto& point:initialMode.points)flagTrees.insert(canonical(point.name));
    if(out.levelSpawns){
        for(const auto& control:out.levelSpawns->controls)flagTrees.insert(control.pose.name);
        for(const auto& base:out.levelSpawns->bases){
            flagTrees.insert(base.base);flagTrees.insert(base.flag);
        }
    }
    // Standalone catalogues can be queried later without a chosen mode.
    // A hosted game instantiates only the actual placements. Shared scripts
    // often declare unused objectives for a different game mode.
    const bool allControls=!hosting||initialMode.startupScript.empty();
    for(const auto& [name,object]:catalog.objects)if((allControls&&object.type=="controlpoint")||flagTrees.count(name)) {
        VehicleModels::ControlPointRender render;render.model.name=name;
        auto geometryNode=[&](VehicleNode& node,const std::string& key) {
            if(key.empty())return;
            const auto found=catalog.geometries.find(key);
            if(found==catalog.geometries.end()) {
                // ControlPoint inherits the same SimpleObject constructor and
                // runtime geometry setter as ordinary vehicle objects. Unknown
                // plain names return false without replacing any component.
                demand(key.find(':')==std::string::npos,node.source+":"+std::to_string(node.sourceLine)+": unrecovered dynamic control-point geometry "+key);
                ++out.omitted[node.source+":"+std::to_string(node.sourceLine)+": control point "+render.model.name+" node "+node.name+" references missing geometry "+key];
                return;
            }
            const auto& g=found->second;
            const bool tree=g.type=="treemesh";
            demand(g.type=="standardmesh"||g.type=="animatedmesh"||tree,"Unsupported control-point geometry type: "+g.type+" "+key+" on "+node.name);
            const auto path=resolveGeometryFile(assets,prefix,g.file,tree);
            if(!out.meshes.count(path))out.meshes.emplace(path,mesh(assets,path,false,levelTextures));
            node.mesh=path;node.meshScale=g.scale;node.standardGeometryFile=g.type!="animatedmesh"?std::optional<std::string>{g.authoredFile}:std::nullopt;
            node.animatedSkin=g.type=="animatedmesh"?g.skin:std::string{};
        };
        std::function<void(const std::string&,int,M4,unsigned)> add;
        add=[&](const std::string& name,int parent,M4 relative,unsigned depth) {
            demand(depth<32,"Control-point template recursion");const auto& object=catalog.objects.at(name);
            if(catalog.invalid.count(name))throw std::runtime_error(catalog.invalid.at(name));
            demand(object.type=="controlpoint"||object.type=="flagbase"||object.type=="flag"||object.type=="animatedbundle"||object.type=="simpleobject"||object.type=="bundle"||object.type=="areaobject",("Unsupported control-point child: "+object.type).c_str());
            VehicleNode node;node.name=name;node.type=object.type;node.source=object.source;node.sourceLine=object.sourceLine;
            node.parent=parent;node.relative=relative;node.properties=object.properties;node.soundScripts=object.soundScripts;node.collisionGroups=object.collisionGroups;
            if(object.type=="areaobject")render.areas.emplace(render.model.nodes.size(),object.areaCommands);
            geometryNode(node,object.geometry);int index=int(render.model.nodes.size());render.model.nodes.push_back(std::move(node));
            for(const auto& child:object.children){
                if(!catalog.objects.count(child.name)){
                    ++out.omitted[object.source+":"+std::to_string(object.sourceLine)+": missing control-point child "+child.name+" on "+name];
                    continue;
                }
                add(child.name,index,placementTransform(child.position,child.rotation,child.scale),depth+1);
            }
        };
        add(name,-1,matrix_identity_float4x4,0);render.model.updateTransforms();
        if(render.model.nodes.size()>1&&render.model.nodes[1].type=="animatedbundle")for(const auto& [team,geometry]:object.teamGeometry) {
            auto replacement=render.model.nodes[1];geometryNode(replacement,geometry);
            render.teamGeometry.emplace(team,std::move(replacement));
        }
        out.controlPoints.emplace(name,std::move(render));
    }
    // Emitters also reference live rigid objects. Collect those explicitly
    // from the resolved templates, without treating arbitrary scenery as debris.
    std::set<std::string> rigidTargets;
    for(const auto& [id,def]:out.effectBindings->definitions)if(def.type=="emitter"){
        auto target=def.properties.find("template");
        if(target!=def.properties.end())rigidTargets.insert(canonical(target->second));
    }
    for(const auto& [name,object]:catalog.objects){
        const bool targeted=(object.type=="simpleobject"||object.type=="bundle"||object.type=="animatedbundle")
            &&rigidTargets.count(name);
        if(!targeted&&!object.properties.count("destroyed"))continue;
        // Destruction metadata on an emitter does not turn the emitter
        // itself into a rigid particle. Its template identifies the target.
        if(object.type=="emitter"||object.type=="effectbundle"||object.type=="spriteparticle"||
           object.type=="particle"||object.type=="dummyobject")continue;
        try {
            if(!targeted&&std::stof(object.properties.at("destroyed"))==0)continue;
            if(catalog.invalid.count(name))throw std::runtime_error(catalog.invalid.at(name));
            VehicleModel model;model.name=name;
            std::set<std::string> ancestry;
            std::function<void(const std::string&,int,const M4&)> append;
            append=[&](const std::string& id,int parent,const M4& relative){
                demand(ancestry.size()<32&&ancestry.insert(id).second,"Cycle in emitted object graph");
                struct Pop {
                    std::set<std::string>& stack;
                    const std::string& name;
                    ~Pop(){stack.erase(name);}
                } pop{ancestry,id};
                const auto& current=catalog.objects.at(id);
                const auto& type=current.type;
                const bool effect=type=="effectbundle"||type=="emitter";
                const bool ordinary=type=="simpleobject"||type=="bundle"||type=="animatedbundle";
                demand(ordinary||(parent>=0&&(effect||type=="floatingbundle"||type=="spring"||type=="dummyobject")),
                    ("Unsupported emitted component "+id+" ("+type+")").c_str());
                VehicleNode node;node.name=id;node.type=type;node.source=current.source;node.sourceLine=current.sourceLine;
                node.parent=parent;node.relative=relative;
                node.properties=current.properties;node.collisionGroups=current.collisionGroups;
                node.soundScripts=current.soundScripts;
                if(!current.geometry.empty()&&!effect){
                    auto match=catalog.geometries.find(current.geometry);
                    if(match==catalog.geometries.end()){
                        // Some original debris names refer directly to a mesh file.
                        for(auto it=catalog.geometries.begin();it!=catalog.geometries.end();++it){
                            if(it->second.type!="standardmesh"||it->second.file!=current.geometry)continue;
                            demand(match==catalog.geometries.end(),"Ambiguous emitted mesh filename: "+current.geometry);
                            match=it;
                        }
                        demand(match!=catalog.geometries.end(),"Missing emitted geometry: "+current.geometry);
                    }
                    const auto& geo=match->second;
                    demand(geo.type=="standardmesh"||geo.type=="animatedmesh","Unsupported emitted mesh: "+geo.type);
                    node.mesh=resolveGeometryFile(assets,prefix,geo.file);
                    demand(assets.contains(node.mesh),"Missing emitted mesh file: "+geo.file);
                    node.meshScale=geo.scale;
                    if(geo.type=="animatedmesh")node.animatedSkin=geo.skin;
                    else node.standardGeometryFile=geo.authoredFile;
                }
                const int index=int(model.nodes.size());
                model.nodes.push_back(std::move(node));
                // An effect owns its own emitter tree. Keep just its attachment
                // transform here so the particle graph creates each source once.
                if(!effect)for(const auto& child:current.children){
                    auto size=model.nodes.size();
                    try{append(child.name,index,placementTransform(child.position,child.rotation,child.scale));}
                    catch(const std::bad_alloc&){throw;}
                    catch(const std::exception& error){
                        model.nodes.resize(size);
                        out.consoleWarnings.push_back(id+" emitted child "+child.name+": "+error.what());
                    }
                }
            };
            append(name,-1,matrix_identity_float4x4);
            demand(model.nodes.size()>1||!model.nodes.front().mesh.empty(),"Emitted object has no authored geometry or effects");
            model.updateTransforms();
            out.emittedObjects.emplace(name,std::move(model));
        }catch(const std::exception& e){out.emittedObjectIssues[name]=object.source+":"+std::to_string(object.sourceLine)+": "+name+": "+e.what();}
    }
    return out;
}
}
