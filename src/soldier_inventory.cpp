// SPDX-License-Identifier: GPL-3.0-or-later
#include "soldier_inventory.hpp"
#ifdef OPENBF42_KIT_TEST
#include <iostream>
#endif
#include "object_kit151.hpp"
#include "sound_script_path.hpp"
#include "template_child_transform.hpp"
#include "soldier_kit_world.hpp"
#include "soldier_kit_geometry.hpp"
#include "level_object_scripts.hpp"
#include <algorithm>
#include <set>
#include <sstream>
#include <cmath>
namespace bf {
namespace {
void require(bool ok,const std::string& reason){if(!ok)throw std::runtime_error(reason);}
struct Template {
    struct Child {std::string name;V3 position={0,0,0},rotation={0,0,0};int variants=0;};
    std::string name,type,source;size_t sourceLine=0;
    std::map<std::string,std::string> properties;
    std::vector<Child> children;
    std::shared_ptr<ActiveKitProperties> activeKit;
    std::map<unsigned,std::string> teamGeometry;
    std::vector<std::string> soundScripts;
    std::vector<std::string> icons;
};

}
SoldierInventoryCatalog SoldierInventoryCatalog::load(Vfs& assets,const std::vector<std::string>& names) {
    SoldierInventoryCatalog out;std::map<std::string,Template> templates;
    int activeChild=0;
    std::string active;std::map<std::string,std::string> kitArguments;
    auto warning=[&](const AiStartupSource& source,const std::string& message){
        out.consoleWarnings.push_back(source.file+":"+std::to_string(source.line)+": "+message);
    };
    AiStartupConsole console([&](const std::string& path)->std::optional<std::string>{
        if(!assets.contains(path))return {};return assets.text(path);
    },[&](const AiStartupCommand& command)->AiStartupCommandResult{
        const auto key=canonical(command.name);const auto& args=command.args;
        if(key=="objecttemplate.create") {
            require(args.size()==2,"ObjectTemplate.create requires class and name");
            const auto name=canonical(args[1]);
            // ObjectTemplateManager0x18e78c..18e7a4: duplicate create clears
            // active and preserves the first object, even across class names.
            if(auto previous=templates.find(name);previous!=templates.end()) {
                active.clear();warning(command.source,"ObjectTemplate already exists: "+args[1]+"; retaining "+
                    previous->second.source+":"+std::to_string(previous->second.sourceLine)+" and clearing active template");
            }else {
                Template value;value.name=args[1];value.type=canonical(args[0]);value.source=command.source.file;
                if(value.type=="activekitpart")value.activeKit=std::make_shared<ActiveKitProperties>();
                value.sourceLine=command.source.line;active=name;templates.emplace(name,std::move(value));
            }
        }else if(key=="objecttemplate.active") {
            require(args.size()==1,"ObjectTemplate.active requires a name");
            active=canonical(args[0]);if(!templates.count(active)){
                warning(command.source,"ObjectTemplate does not exist: "+args[0]+"; clearing active template");active.clear();
            }
        }else if(key.rfind("objecttemplate.",0)==0&&!active.empty()) {
            auto& t=templates.at(active);auto property=key.substr(15);
            if(t.type=="handfirearms"&&(property=="crosshairicon"||property=="setcrosshairicon"||
                property=="crosshairtype"||property=="setcrosshairtype")){
                if(args.size()!=1)return {AiStartupCommandStatus::Applied,{}};
                if(property.rfind("set",0)!=0)property="set"+property;
            }
            if(t.type=="kitpart"||t.type=="activekitpart"){
                if(property=="setteamgeometry"&&args.size()==2){
                    unsigned team=0;std::istringstream value(args.front());
                    if(value>>team)t.teamGeometry[team]=canonical(args[1]);
                    return {AiStartupCommandStatus::Applied,{}};
                }
                if(property=="loadsoundscript"&&args.size()==1){
                    t.soundScripts.push_back(objectSoundScriptPath(assets,command.source.file,args.front()));
                    return {AiStartupCommandStatus::Applied,{}};
                }
                if(const auto* binding=kitPartBindingSetter(property)){
                    // Bare and prefixed variable names address a single field.
                    // A no-argument query must preserve the previous assignment.
                    if(args.size()==1)t.properties[binding]=args.front();
                    else if(!args.empty())warning(command.source,active+" "+key+" requires one argument");
                    return {AiStartupCommandStatus::Applied,{}};
                }
            }
            if(t.activeKit&&applyActiveKitProperty(*t.activeKit,property,args,kitArguments))return {AiStartupCommandStatus::Applied,{}};
            std::string value;for(const auto& arg:args){if(!value.empty())value+=' ';value+=arg;}
            if(property=="addtemplate") {
                // ConsoleClass::addTemplate at 0x182f90 rejects the command
                // before changing the active child when the arity is wrong.
                if(args.size()==1){t.children.push_back({canonical(args.front())});activeChild=int(t.children.size())-1;}
                else warning(command.source,"addTemplate requires exactly one name");
            }
            else if(property=="removetemplate"){
                if(args.size()==1)removeTemplateChild(canonical(args.front()),activeChild,t.children);
            }
            else if(property=="setactivetemplate") {require(args.size()==1,"Bundle child index requires one argument");selectTemplateChild(args,activeChild,t.children.size());}
            else if(property=="setrandomgeometries") {
                require(args.size()==1||args.size()==2,"Bundle variant count requires an optional child index");
                const int member=args.size()==2?std::stoi(args[1]):activeChild;
                if(member>=0&&size_t(member)<t.children.size())t.children[size_t(member)].variants=std::stoi(args[0]);
            }
            else if(property=="addweaponicon") {require(args.size()==1,"Kit icon requires a name");t.icons.push_back(value);}
            else {
                if((t.type=="kit"||t.type=="kitpart"||t.type=="activekitpart"||t.type=="simpleobject"||t.type=="bundle")&&
                    (property=="setposition"||property=="setrotation"))
                    try{applyTemplateChildTransform(property,args,activeChild,t.children);}
                    catch(const std::runtime_error& e){warning(command.source,active+" "+key+": "+e.what());}
                t.properties[property]=value;
            }
        }
        return {AiStartupCommandStatus::Applied,{}};
    });
    console.readProperty=[&assets](const std::string& name){return assets.levelScriptMode.readProperty(name);};
    console.relativePaths=true;console.constant=originalAiStartupConstant;
    console.projectCommand=[&](const std::string& key){
        if(key=="include"||key=="objecttemplate.create"||key=="objecttemplate.active")return true;
        if(key.rfind("objecttemplate.",0)!=0||active.empty())return false;
        if(key=="objecttemplate.addtemplate"||key=="objecttemplate.removetemplate"||key=="objecttemplate.setactivetemplate"||key=="objecttemplate.setrandomgeometries")return true;
        const auto& type=templates.at(active).type;
        if(type=="spawnpoint")return true;
        if(type=="simpleobject"||type=="bundle")return key=="objecttemplate.geometry"||key=="objecttemplate.setposition"||key=="objecttemplate.setrotation";
        return type=="kit"||type=="handfirearms"||type=="kitpart"||type=="activekitpart";
    };
    // Match the original global declaration stream, not an Objects.con-only
    // scan. Init object scripts precede loadAllConFiles0x54f528; that routine
    // sorts all .con-containing file names and skips /ai/ in Conquest mode.
    runLevelObjectScripts(assets,assets.levelPrefix(),console);
    std::vector<AiObjectConEntry> files;
    for(const auto& path:assets.names())if(path.rfind("objects/",0)==0)files.push_back({path,true});
    for(const auto& path:originalAiObjectConOrder("",files,false))
        require(console.run({path}),"Cannot read Kit object declarations in "+path);
    runLevelStaticObjects(assets,assets.levelPrefix(),console);
    for(const auto& diagnostic:console.diagnostics)
        (diagnostic.originalError?out.consoleWarnings:out.issues).push_back(
            diagnostic.source.file+":"+std::to_string(diagnostic.source.line)+": "+diagnostic.message);
    std::map<std::string,int> startingRounds;
    const auto shellFile=assets.levelPrefix()+"/openbf42/loose-shells-v1";
    if(assets.contains(shellFile)){
        std::istringstream row(assets.text(shellFile));int count;std::string extra;
        demand(bool(row>>count)&&count>=0&&count<=50&&!(row>>extra),"Invalid imported shell grant");
        out.startingShells=unsigned(count);
    }
    const auto looseFile=assets.levelPrefix()+"/openbf42/loose-rounds-v1";
    if(assets.contains(looseFile)){
        std::istringstream rows(assets.text(looseFile));std::string row;
        while(std::getline(rows,row)){
            if(row.empty())continue;
            std::istringstream fields(row);std::string item,extra;int rounds;
            require(bool(fields>>item>>rounds)&&rounds>=0&&!(fields>>extra)&&
                startingRounds.emplace(canonical(item),rounds).second,"Invalid loose round grant in "+looseFile);
        }
    }
    // A mod can import a Kit from a parent that assigned the same item a
    // different slot. Resolve exact conflicts per Kit, keeping the shared
    // item definition intact for the mod's own Kits.
    std::map<std::pair<std::string,std::string>,std::pair<int,int>> fallbackSlots;
    const auto slotsFile=assets.levelPrefix()+"/openbf42/kit-slots-v1";
    if(assets.contains(slotsFile)){
        std::istringstream rows(assets.text(slotsFile));std::string row;
        while(std::getline(rows,row)){
            if(row.empty())continue;
            std::istringstream fields(row);std::string kit,item,extra;int from,to;
            require(bool(fields>>kit>>item>>from>>to)&&!(fields>>extra)&&from>0&&from<12&&to>0&&to<12&&
                fallbackSlots.emplace(std::make_pair(canonical(kit),canonical(item)),std::make_pair(from,to)).second,
                "Invalid Kit slot binding in "+slotsFile);
        }
    }
    auto geometry=SoldierKitGeometryCatalog::load(assets);
    for(const auto& [name,node]:templates)
        if(node.type=="lodobject"||node.type=="animatedbundle"||node.type=="bundle"||node.type=="simpleobject"||node.type=="rotationalbundle")
            geometry->visualSources.emplace(name,node.source);
    out.geometryDeclarations=std::move(geometry);
#ifdef OPENBF42_KIT_TEST
    // Test binary only. Enumerate after the original console has resolved
    // duplicate declarations, includes and level-specific replacements.
    std::set<std::string> requested(names.begin(),names.end());
    std::vector<std::string> selected;
    for(const auto& [name,t]:templates)if(t.type=="kit"){
        if(std::getenv("OB42_NAMED_KITS")&&!requested.count(name))continue;
        if(std::getenv("OB42_LOCAL_KITS")&&canonical(t.source).rfind("bf1942/levels/",0)!=0&&!requested.count(name))continue;
        const bool wearable=t.properties.count("geometry")!=0;
        if(!wearable&&t.source=="objects/items/basekit/objects.con"){
            std::cout<<"KIT_BASE "<<name<<" source="<<t.source<<std::endl;continue;
        }
        selected.push_back(name);
    }
    std::printf("DECLARED %zu\n",selected.size());
    for(const auto& name:selected)try {
#else
    for(const auto& name:names)try {
#endif
        const auto& source=templates.at(canonical(name));require(source.type=="kit","Not a Kit template "+name);
        SoldierKitDefinition kit;kit.name=source.name;kit.source=source.source;kit.weaponIcons=source.icons;
        if(auto i=source.properties.find("aitemplate");i!=source.properties.end())kit.aiTemplate=i->second;
        if(auto i=source.properties.find("settype");i!=source.properties.end())kit.type=i->second;
        if(auto i=source.properties.find("setkitteam");i!=source.properties.end())kit.team=unsigned(std::stoul(i->second));
        if(auto i=source.properties.find("setitemtype");i!=source.properties.end())kit.itemType=std::stoi(i->second);
        kit.worldGeometry=SoldierKitWorldGeometry::load(assets,source.source,source.properties,out.geometryDeclarations,&out.consoleWarnings);
        for(const auto* key:{"timetoliveafterdeath","settimetoliveafterdeath"})
            if(auto i=source.properties.find(key);i!=source.properties.end()){
                size_t used=0;kit.timeToLiveAfterDeath=std::stof(i->second,&used);
                require(used==i->second.size()&&std::isfinite(kit.timeToLiveAfterDeath),"Invalid Kit lifetime "+name);
            }
        // Imported kits may refer to items whose new slot indices overlap
        // or exceed their old HUD. Plan remaps up front so a displaced
        // earlier item cannot occupy a later item's intended slot.
        std::map<std::string,int> kitSlots;
        if(!kit.weaponIcons.empty()&&fallbackSlots.empty()){
            std::map<std::string,int> authored,proposed;
            std::set<int> taken;
            bool conflict=false;
            for(const auto& c:source.children){
                auto it=templates.find(c.name);
                if(c.variants>0||it==templates.end()||it->second.type!="handfirearms")continue;
                const auto& props=it->second.properties;
                auto idx=props.find("itemindex");if(idx==props.end())idx=props.find("setitemindex");
                int index=0;if(idx==props.end()||!(std::istringstream(idx->second)>>index)||index<=0)continue;
                if(!taken.insert(index).second)conflict=true;
                authored[c.name]=index;
            }
            if(conflict){
                for(const auto& [name,slot]:authored){
                    int choice=0;
                    for(size_t j=0;j<kit.weaponIcons.size()&&j<11;++j){
                        auto icon=canonical(kit.weaponIcons[j]);
                        const auto dot=icon.rfind('.');
                        if(dot!=std::string::npos)icon.resize(dot);
                        auto base=icon.substr(icon.rfind('/')+1);
                        if(base!=name&&base!="icon_"+name)continue;
                        if(choice){choice=0;break;}
                        choice=int(j)+1;
                    }
                    proposed[name]=choice?choice:slot;
                }
                taken.clear();
                bool unique=true;
                for(const auto& [name,slot]:proposed)if(!taken.insert(slot).second)unique=false;
                if(unique)kitSlots=std::move(proposed);
            }
        }
        for(const auto& child:source.children) {
            const int count=std::max(0,child.variants);
            const auto firstName=count?child.name+"1":child.name;
            auto first=templates.find(firstName);
            if(first==templates.end()){
                out.issues.push_back(source.source+": missing Kit child "+firstName);continue;
            }
            const auto& t=first->second;
            if(t.type=="handfirearms") {
                int slot=-1;
                for(int i=0;i<std::max(1,count);++i){
                    const auto name=count?child.name+std::to_string(i+1):child.name;
                    const auto entry=templates.find(name);
                    require(entry!=templates.end()&&entry->second.type=="handfirearms","Missing or unsupported Kit weapon "+name);
                    const auto& weapon=entry->second;
                    HandWeaponDefinition item;try {item=HandWeaponDefinition::fromProperties(weapon.name,weapon.source,weapon.properties);}
                    catch(const std::exception& e){throw std::runtime_error(weapon.name+" "+weapon.source+": "+e.what());}
                    if(const auto grant=startingRounds.find(name);grant!=startingRounds.end())item.startingLooseRounds=grant->second;
                    // Use the authored child path, not just its template name.
                    // The same subtree may appear twice with independent choices.
                    auto variants=[&](auto&& visit,const std::string& name,unsigned depth,const std::string& path,
                                      const std::string& parentKey,const std::string& parentChoice)->void{
                        require(depth<32,"Recursive item child declarations");
                        const auto found=templates.find(name);if(found==templates.end())return;
                        for(size_t n=0;n<found->second.children.size();++n){
                            const auto& child=found->second.children[n];
                            const auto key=path+"/"+std::to_string(n);
                            if(child.variants>0){
                                require(child.variants<256,"Item child variant count exceeds native projection");
                                item.childVariants.push_back({key,child.name,unsigned(child.variants),parentKey,parentChoice});
                                for(int v=1;v<=child.variants;++v){
                                    const auto option=child.name+std::to_string(v);
                                    require(templates.count(option),"Missing item child variant: "+option);
                                    visit(visit,option,depth+1,key,key,option);
                                }
                            }else visit(visit,child.name,depth+1,key,parentKey,parentChoice);
                        }
                    };
                    variants(variants,name,0,name,{},{});
                    require(item.itemIndex>0&&item.itemIndex<12,"Unsupported authored item index "+weapon.name);
                    require(slot<0||slot==item.itemIndex,"Alternate Kit weapons occupy different slots: "+child.name);
                    slot=item.itemIndex;out.items[name]=std::move(item);
                }
                if(auto it=kitSlots.find(firstName);it!=kitSlots.end())slot=it->second;
                if(kit.items.count(slot)){
                    auto binding=fallbackSlots.find({canonical(kit.name),firstName});
                    if(binding!=fallbackSlots.end()&&binding->second.first==slot&&!kit.items.count(binding->second.second))
                        slot=binding->second.second;
                }
                if(kit.items.count(slot)){
                    out.issues.push_back(source.source+": occupied Kit item slot "+std::to_string(slot)+" for "+t.name);continue;
                }
                kit.items[slot]=firstName;
                if(count)kit.weaponVariants.emplace(slot,SoldierKitDefinition::WeaponVariants{child.name,unsigned(count)});
                kit.itemRelative[slot]=placementTransform(child.position,child.rotation);
                kit.priority.push_back(slot);
            } else if(t.type=="kitpart"||t.type=="activekitpart") {
                kit.kitParts.push_back({child.name,unsigned(count),kit.priority.size(),placementTransform(child.position,child.rotation)});
                for(int index=0;index<std::max(1,count);++index) {
                    const auto name=count?child.name+std::to_string(index+1):child.name;
                    const auto entry=templates.find(name);
                    require(entry!=templates.end()&&(entry->second.type=="kitpart"||entry->second.type=="activekitpart"),
                        "Missing or unsupported worn Kit alternative "+name);
                    const auto& partSource=entry->second;
                    SoldierKitPartDefinition part;part.type=partSource.type;part.source=partSource.source;part.sourceLine=partSource.sourceLine;
                    if(auto i=partSource.properties.find("setbonename");i!=partSource.properties.end()) {
                        part.bone=canonical(i->second);
                        std::replace(part.bone.begin(),part.bone.end(),'_',' ');
                    }
                    if(auto i=partSource.properties.find("geometry");i!=partSource.properties.end())part.geometry=canonical(i->second);
                    if(auto i=partSource.properties.find("setcopylinkscount");i!=partSource.properties.end())part.copyLinksCount=std::stoi(i->second);
                    if(auto i=partSource.teamGeometry.find(kit.team);i!=partSource.teamGeometry.end())part.geometry=i->second;
                    part.active=partSource.activeKit;
                    part.soundScripts=partSource.soundScripts;
                    if(auto it=partSource.properties.find("overrideairmovementinhibitations");it!=partSource.properties.end())
                        part.overrideAirMovementInhibitations=it->second=="1";
                    std::set<std::string> parents;
                    auto children=[&](auto&& visit,const Template& parent,M4 root,size_t ancestor)->void{
                        require(parents.insert(parent.name).second,"Recursive worn object "+parent.name);
                        for(const auto& member:parent.children){
                            const auto matrix=originalMatrixMultiply(placementTransform(member.position,member.rotation),root);
                            const unsigned count=std::max(0,member.variants);
                            require(count<256,"Worn child variant count exceeds native projection");
                            for(unsigned option=1;option<=std::max(1u,count);++option){
                                const auto key=count?member.name+std::to_string(option):member.name;
                                auto found=templates.find(key);require(found!=templates.end(),"Missing worn child "+key);
                                const auto& decl=found->second;const auto ref=decl.properties.find("geometry");
                                const auto index=part.children.size();
                                part.children.push_back({key,decl.type,ref==decl.properties.end()?"":canonical(ref->second),
                                                         matrix,ancestor,count,option,{}});
                                if(decl.type=="spawnpoint")part.children.back().spawnProperties=decl.properties;
                                if(decl.type=="simpleobject"||decl.type=="bundle")visit(visit,decl,matrix,index);
                            }
                        }
                        parents.erase(parent.name);
                    };
                    children(children,partSource,matrix_identity_float4x4,SIZE_MAX);
                    kit.kitPartDefinitions.emplace(name,std::move(part));
                }
            }
            else out.issues.push_back(source.source+": unsupported Kit child "+t.name+" ("+t.type+")");
        }
        out.kits[canonical(name)]=std::move(kit);
    }catch(const std::exception& e){out.issues.push_back(name+": "+e.what());}
    return out;
}
VehicleModels SoldierInventoryCatalog::weaponProjection() const {
    VehicleModels out;
    for(const auto& [key,item]:items){VehicleModel model;model.name=key;VehicleNode node;node.name=key;node.type="handfirearms";node.source=item.source;node.properties=item.properties;model.nodes.push_back(std::move(node));out.vehicles.push_back(std::move(model));}
    return out;
}
SoldierInventory::SoldierInventory(const SoldierInventoryCatalog& d,const VehicleWeaponCatalog& w,unsigned* shared,ParticleRandom* random):definitions_(d),weapons_(w),sharedRandom_(random) {if(shared)bundleOrdinal_=shared;}
SoldierInventory::~SoldierInventory(){clearItems();}
void SoldierInventory::observeItems(std::function<void(HandWeaponState&)> created,std::function<void(HandWeaponState&)> removing){
    require(items_.empty()&&!kit_,"Item lifecycle hooks must precede original Kit construction");
    require(bool(created)==bool(removing),"Incomplete item lifecycle hooks");itemCreated_=std::move(created);itemRemoving_=std::move(removing);
}
void SoldierInventory::clearItems(){
    activeParts_.clear();
    // Native component removal is tied to the owned item, never deselection or
    // drop. The observer cannot retain a freed FireArms pointer after this call.
    if(itemRemoving_)for(auto& [slot,item]:items_){(void)slot;itemRemoving_(*item);}items_.clear();
    objectOwner_=nullptr;objectKit_=nullptr;wornPartNames_.clear();wornChildren_.clear();wornSpawns_.clear();
}
void SoldierInventory::constructItemObjectPoses(ObjectNode& kit){
    require(kit_&&!objectKit_,"Kit object pose construction lacks a fresh inventory");
    require(kit.templateClass==kitTemplateClass,"Item object pose requires the actual Kit object");
    for(auto& [slot,item]:items_)item->objectPose().constructInKit(kit,kit_->itemRelative.at(slot));
    objectKit_=&kit;
}
void SoldierInventory::bindItemObjectOwner(ObjectNode& soldier){
    require(objectKit_&&soldier.templateClass==0x9493,"Item object owner requires actual Kit and BFSoldier");
    require(!objectOwner_||objectOwner_==&soldier,"Held item object owner changed before dropping its Kit");
    objectOwner_=&soldier;
}
void SoldierInventory::putItemObjectsInKit(ObjectNode& kit){
    require(objectKit_==&kit,"Item object drop does not match its persistent Kit");
    for(int slot:kit_->priority)if(auto found=items_.find(slot);found!=items_.end()){
        auto& item=*found->second;require(!item.enabled(),"Kit object drop preceded item disable");
        auto& pose=item.objectPose();pose.detach();pose.attach(kit,HandWeaponObjectPose::Attachment::Kit);
    }
    objectOwner_=nullptr;
}
void SoldierInventory::constructKitItems(const std::string& name) {
    shells_=definitions_.startingShells;
    const auto found=definitions_.kits.find(canonical(name));
    if(found==definitions_.kits.end()){
        for(auto& issue:definitions_.issues)if(canonical(issue).rfind(canonical(name)+":",0)==0)throw std::runtime_error(issue);
        throw std::runtime_error("Kit not in active inventory: "+name);
    }
    const auto& next=found->second;clearItems();selected_=-1;kit_=&next;
    // Bundle constructs each child in authored order. Item subtree variants and
    // worn variants consume the same world ordinal. Retained pickup reuses both.
    size_t part=0;
    for(size_t i=0;i<=next.priority.size();++i){
        while(part<next.kitParts.size()&&next.kitParts[part].precedingItems==i){
            const auto& worn=next.kitParts[part++];
            wornPartNames_.push_back(originalBundleVariantName(worn.base,worn.variants,*bundleOrdinal_));
            const auto def=next.kitPartDefinitions.find(wornPartNames_.back());
            wornChildren_.emplace_back();
            if(def==next.kitPartDefinitions.end())continue;
            // Preorder traversal consumes an ordinal once per live declaration.
            // Alternatives under an unselected parent must not advance the stream.
            auto& live=wornChildren_.back();
            live.reserve(def->second.children.size());
            std::vector<unsigned> choices;
            for(const auto& child:def->second.children){
                bool on=child.parent==SIZE_MAX||live.at(child.parent);
                if(on&&child.variants){
                    const size_t scope=child.parent==SIZE_MAX?0:child.parent+1;
                    if(scope>=choices.size())choices.resize(scope+1);
                    if(child.option==1)choices[scope]=originalBundleVariantOrdinal(child.variants,*bundleOrdinal_);
                    on=choices[scope]==child.option;
                }
                live.push_back(on);
                if(on&&child.type=="spawnpoint")wornSpawns_.emplace_back(&child,originalMatrixMultiply(child.relative,worn.relative));
            }
            if(def->second.active)activeParts_.push_back({&def->second,ActiveKitState(*def->second.active),wornPartNames_.size()-1});
        }
        if(i==next.priority.size())break;
        const int slot=next.priority[i];auto key=next.items.at(slot);
        if(auto variants=next.weaponVariants.find(slot);variants!=next.weaponVariants.end())
            key=originalBundleVariantName(variants->second.base,variants->second.count,*bundleOrdinal_);
        if(auto weapon=weapons_.weapons.find(key);weapon!=weapons_.weapons.end()){
            auto def=definitions_.items.at(key);
            def.itemIndex=slot;
            auto item=std::make_unique<HandWeaponState>(std::move(def),weapon->second,sharedRandom_);
            item->constructChildVariants(*bundleOrdinal_);auto* actual=item.get();items_[slot]=std::move(item);
            if(itemCreated_)itemCreated_(*actual);
        }
    }
    // Resolve only after every slot and its selected variant have been built.
    for(auto& [slot,item]:items_){
        auto& state=item->firearms();
        const int link=state.definition().weaponLink;
        if(link<=0||link==slot)continue;
        if(auto source=items_.find(link);source!=items_.end())
            state.linkMagazines(source->second->firearms());
    }
}
std::optional<float> SoldierInventory::wornPartHeat() const {
    for(const auto& part:activeParts_)
        if(auto heat=part.state.displayedHeat(*part.definition->active))return heat;
    return {};
}
V3 SoldierInventory::updateActiveParts(uint64_t actions,uint32_t flags,const std::function<bool()>& room,bool& overrideAirMovement){
    V3 acceleration{};
    for(auto& part:activeParts_){
        const auto value=part.state.advance(*part.definition->active,actions,flags,room);
        if(simd_length_squared(value)>1.f)acceleration+=value;
        overrideAirMovement|=part.definition->overrideAirMovementInhibitations;
    }
    return acceleration;
}
void SoldierInventory::pickup(const std::string& name,double time,const std::function<uint32_t()>& resetAnimationDefaults) {
    constructKitItems(name);pickupRetained(time,0,resetAnimationDefaults);
}
void SoldierInventory::pickupRetained(double time,uint32_t lowerFlags,const std::function<uint32_t()>& resetAnimationDefaults,
    const std::function<void()>& beforeEnable) {
    require(kit_!=nullptr,"Retained pickup lacks an original Kit");
    for(const auto& [slot,item]:items_){(void)slot;require(!item->enabled(),"Retained pickup requires detached, disabled items");}
    selected_=-1;
    if(objectKit_){
        require(objectOwner_,"Actual item pickup lacks its BFSoldier object owner");
        // pickupKit removes every child before addItem/AI update/selection.
        for(int slot:kit_->priority)if(auto i=items_.find(slot);i!=items_.end()){
            auto& pose=i->second->objectPose();require(pose.parent()==objectKit_,"Actual pickup item is absent from its Kit");pose.detach();
        }
    }
    if(beforeEnable)beforeEnable();
    // pickupKit0xdc538..dc574 enables2, selects best loaded, then enables3.
    // Unsupported items retain authored slots in kit(), never shift positions.
    select(2,lowerFlags,time);
    for(int slot:kit_->priority)if(items_.count(slot)&&items_.at(slot)->firearms().totalAmmo()!=0){select(slot,lowerFlags,time);break;}
    // BFSoldier::pickupKit0xdc55c resets both body instances and FaceLook
    // between best-loaded selection and the final slot3 enable.
    if(resetAnimationDefaults)lowerFlags=resetAnimationDefaults();
    select(3,lowerFlags,time);
    if(objectKit_){objectKit_->setPhysicsPosition({0,0,0});objectKit_->updateFlags(1);}
    // 0xdc5dc..0xdc608 walks every carried FireArms, including an unselected AI weapon.
    for(auto& [slot,item]:items_)item->firearms().setFakeFire(false);
}
bool SoldierInventory::select(int index,uint32_t flags,double time,unsigned recoil) {
    if(index==selected_||(flags&2)||!items_.count(index))return false;
    if(auto* current=selectedItem();current&&!current->canChange(recoil))return false;
    auto* target=items_.at(index).get();int linked=target->definition().linkedItem;
    if(linked>0&&items_.count(linked)&&items_.at(linked)->firearms().ammo()>0){index=linked;target=items_.at(index).get();}
    if(!target->enable(time))return false;
    if(auto* current=selectedItem()){
        if(current->objectPose().initialized())current->objectPose().detach();
        current->disable(time);
    }
    selected_=index;
    if(target->objectPose().initialized()){
        require(objectOwner_,"Selected item lacks actual soldier object owner");
        auto& pose=target->objectPose();
        require(!pose.parent(),"Selected item was not removed from its previous parent");
        pose.attach(*objectOwner_,HandWeaponObjectPose::Attachment::Soldier);
    }
    if(selectionObserver_)selectionObserver_(index);
    return true;
}
void SoldierInventory::selectNumbered(int slot,uint32_t flags,double time,unsigned recoil) {
    require(slot>=1&&slot<=8,"Invalid numbered soldier item");
    if((flags&2)||recoil)return;
    if(const auto* current=selectedItem();current&&!current->canChange(recoil))return;
    select(slot,flags,time,recoil);
    if(slot==4&&selectedItem()&&canonical(itemName())!="exppack")select(11,flags,time,recoil);
}
bool SoldierInventory::selectBestLoaded(uint32_t flags,double time,unsigned recoil) {
    if(!kit_||kit_->priority.empty()||(flags&2))return false;
    // BFSoldier0xd71e8..d72bc: original Kit priority order, with first-slot
    // fallback if every available item has zero total ammunition.
    for(int slot:kit_->priority)if(auto i=items_.find(slot);i!=items_.end()&&i->second->firearms().totalAmmo()!=0)
        return select(slot,flags,time,recoil);
    return select(kit_->priority.front(),flags,time,recoil);
}
void SoldierInventory::disable(double time){for(auto& [slot,item]:items_){(void)slot;item->disable(time);}}
HandWeaponState* SoldierInventory::selectedItem(){auto i=items_.find(selected_);return i==items_.end()?nullptr:i->second.get();}
const HandWeaponState* SoldierInventory::selectedItem() const {auto i=items_.find(selected_);return i==items_.end()?nullptr:i->second.get();}
V3 SoldierInventory::handOffsetTarget() const {auto* item=selectedItem();return item?item->definition().cameraPosition:V3{0,0,0};}
std::string SoldierInventory::itemName() const {auto* item=selectedItem();return item?item->definition().name:"";}
void SoldierInventory::update(float dt,float fps,const std::function<void()>& forwardEjectMessage,const VehicleWeaponUpdateCallbacks* callbacks) {for(auto& [slot,item]:items_){(void)slot;item->update(dt,fps,forwardEjectMessage,callbacks);}}
}
