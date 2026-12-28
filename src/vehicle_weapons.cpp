// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle_weapons.hpp"
#include "vehicle_turret.hpp"
#include "geometry_reference.hpp"
#include "template_mask_console.hpp"
#include "collision_transform.hpp"
#include "level_object_scripts.hpp"
#include "console_arguments.hpp"
#include "console_reused_float.hpp"
#include "object_rotational149.hpp"
#include "console_vector.hpp"
#include "sound_script_path.hpp"
#include "standard_mesh_material.hpp"
#include "template_child_transform.hpp"
#include "geometry_scale.hpp"
#include "ai_startup.hpp"
#include "original_object_template_methods160.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <sstream>
#pragma STDC FP_CONTRACT OFF
namespace bf {
namespace {
void require(bool ok,const std::string& reason){if(!ok)throw std::runtime_error(reason);}
using Properties=std::map<std::string,std::string>;
float scalar(const std::string& s){
    return originalConsoleScalar(s,"weapon scalar");
}
float number(const Properties& p,const std::string& key,float fallback){auto i=p.find(key);return i==p.end()||i->second.empty()?fallback:scalar(i->second);}
std::string text(const Properties& p,const std::string& key){auto i=p.find(key);return i==p.end()?"":canonical(i->second);}
V3 vector(std::string s){std::replace(s.begin(),s.end(),'/',' ');std::istringstream in(s);float x,y,z;std::string extra;require(bool(in>>x>>y>>z)&&!(in>>extra),"Invalid weapon vector: "+s);return V3{x,y,z};}
V3 vector(const Properties& p,const std::string& key){auto i=p.find(key);return i==p.end()?V3{0,0,0}:vector(i->second);}
struct Definition {std::string name,authoredName,type,source,geometry;Properties properties;std::vector<Placement> children;std::vector<VehicleWeaponDefinition::Muzzle> muzzles;V3 projectilePosition{};std::vector<std::string> sounds;
    size_t sourceLine=0;
    uint32_t extraCollisionGroups=0;
    std::map<size_t,unsigned> childVariants;
    std::vector<VehicleWeaponDefinition::SkeletonIKDeclaration> skeletonIK;
    std::vector<VehicleWeaponDefinition::IgnoredLegacyCommand> ignoredLegacy;std::optional<ObjectSpawnerDefinition> spawner;
    std::optional<SupplyDepotDefinition> supply;};
struct Geometry {std::string type,file;V3 scale={1,1,1};std::string skin;};
// Recovered engine flags and PlayerInput IDs used by the shared physical
// components. Console expansion is numeric; those components currently retain
// symbolic bindings, so translate only at this projection's setter boundary.
const std::map<std::string,std::string> engineConstants{
    {"c_etplane","1"},{"c_etcar","2"},{"c_ettank","6"},
    {"c_etship","9"},{"c_etrocket","17"},{"c_ettorpedo","25"}};
const std::map<std::string,std::string> gripConstants{
    {"c_pgfnogrip","0"},{"c_pgfcontactgrip","1"},{"c_pgfrollgrip","2"},{"c_pgfenginegrip","4"},
    {"c_pgfrollgripwhenoccupied","8"},{"c_pgfdummygrip","32"},{"c_pgfenginedummygrip","36"}};
const std::map<std::string,std::string> physicalInputConstants{
    {"c_piyaw","0"},{"c_pipitch","1"},{"c_piroll","2"},{"c_pithrottle","3"},
    {"c_pimouselookx","4"},{"c_pimouselooky","5"},{"c_pifire","8"},{"c_pialtfire","23"},{"c_pinone","55"}};
std::string physicalSymbol(const std::map<std::string,std::string>& values,const std::string& value){
    for(const auto& [symbol,number]:values)if(value==number)return symbol;
    return value;
}
void forbid(const Properties& p,const std::string& key,float allowed=0){if(p.count(key))require(number(p,key,allowed)==allowed,"Unported vehicle weapon property "+key);}
void supported(const Properties& p,const std::set<std::string>& keys){for(const auto& [key,value]:p){(void)value;require(keys.count(key),"Unported vehicle weapon property "+key);}}
bool validMagazineCount(const VehicleWeaponDefinition& w){
    return w.magazines>0||w.magazines==-1||(w.magazines==0&&w.magazineType==0);
}
VehicleWeaponDefinition weapon(const Definition& source,const std::function<bool(const std::string&)>& cameraShakeSupported,VehicleComponentBinding extension){auto p=source.properties;VehicleWeaponDefinition w;w.name=source.name;w.authoredName=source.authoredName;w.source=source.source;w.muzzles=source.muzzles;w.soundScripts=source.sounds;
    w.handheld=source.type=="handfirearms";
    auto viewPosition=[&](const char* key,V3& position){
        if(auto it=p.find(key);it!=p.end()){
            const auto v=originalConsoleReusedFloatComponents<3>(it->second,it->first);
            position={v[0],v[1],v[2]};p.erase(it);
        }
    };
    viewPosition("soldiercameraposition",w.cameraPosition);
    viewPosition("soldierzoomposition",w.zoomPosition);
    if(auto it=p.find("zoomfov");it!=p.end()){
        w.zoomFov=scalar(it->second);p.erase(it);
    }
    if(!w.handheld&&p.count("material")){
        // The SimpleObject material remains on the mounted vehicle node.
        // The shell owns a separate material declaration.
        (void)number(p,"material",0);p.erase("material");
    }
    if(auto it=p.find("setattachtolistener");it!=p.end()){
        w.attachToListener=it->second=="1";
        p.erase(it); // Consumed by the sound component, independent of firing.
    }
    if(auto link=p.find("weaponlink");link!=p.end()){
        const bool valid=bool(std::istringstream(link->second)>>w.weaponLink);
        require(valid,"Unestablished FireArms integer argument");
        require(!w.handheld||w.weaponLink==-1||(w.weaponLink>0&&extension&&
                extension(w.name.c_str(),"","itemlink")),"HandFireArms weaponLink requires its soldier inventory");
        p.erase(link);
    }
    // ObjectTemplate::setCullRadiusScale0x807400 stores the inherited float
    // at +0x34. It is not a FireArms firing capability restriction.
    // VehicleModel keeps the authored property; this firing-only projection
    // validates its value without constructing a duplicate render component.
    if(p.count("cullradiusscale")){(void)number(p,"cullradiusscale",1);p.erase("cullradiusscale");}
    // Inherited SimpleObjectTemplate shadow bit0x20, wrapper0x178520.
    // It is rendering metadata for both FireArms families, not firing state.
    // Keep it in the declaration and validate this projection's bool subset.
    for(const auto* key:{"hasdynamicshadow","sethasdynamicshadow"})if(p.count(key)){
        const auto value=number(p,key,0);require(value==0||value==1,"Unported weapon shadow bool value");p.erase(key);
    }
    if(!w.handheld)for(const auto* key:{"hasmobilephysics","hascollisionphysics","hasresponsephysics"})if(p.count(key)){
        // Valid inherited SimpleObjectTemplate fields. VehicleCollisionGraph
        // and its shared dynamics already own these component declarations;
        // this firing projection must not construct a second weapon body.
        const auto value=number(p,key,0);require(value==0||value==1,"Unported mounted weapon physics bool value");p.erase(key);
    }
    // FireArmsTemplate validator0x12a95c accepts both firearm families.
    // SoldierAmmo::setSoldierAmmoData0x4337b4 reads this presentation byte;
    // it does not change the separate magazine construction/reload fields.
    const auto hasMag=number(p,"hasmag",1);require(hasMag==0||hasMag==1,"Unported weapon hasMag bool value");
    w.hasMag=hasMag!=0;p.erase("hasmag");
    w.magazineType=int(number(p,"magtype",0));require(w.magazineType>=0&&w.magazineType<=2,"Unported firearm magazine type");
    require(w.handheld||w.magazineType!=1,"Mounted resource magazine action is not integrated");p.erase("magtype");
    const auto once=number(p,"fireonce",0),altOnce=number(p,"altfireonce",0);
    require((once==0||once==1)&&(altOnce==0||altOnce==1),"Unported firearm once bool value");
    w.fireOnce=once!=0;w.altFireOnce=altOnce!=0;p.erase("fireonce");p.erase("altfireonce");
    // Actual FireArmsTemplate setter0x8231cc and ctor0xeb848, also used by
    // authored mounted scout callers. Preserve the GUI value separately.
    w.guiIndex=int(number(p,"guiindex",0));p.erase("guiindex");
    if(!w.handheld&&extension&&extension(w.name.c_str(),"","itemmetadata")){
        for(const char* field:{"itemindex","setitemindex","soldiercameraposition","setturndev","setspeeddev","setmiscdev","setdevmod"})
            p.erase(field);
    }
    if(w.handheld) {
        for(const auto& key:{"networkableinfo","fireonce","altfireonce","soldiercameraposition","soldierzoomposition","allowreloadonemptycliponly"})
            if(p.count(key)){p["set"+std::string(key)]=p.at(key);p.erase(key);}
        // Retained in HandWeaponDefinition/Kit and consumed there or by the
        // skeletal/HUD path. They are not mounted FireArms physics properties.
        for(const auto& key:{"itemindex","setitemindex","selectinhibitlink","setselectinhibitlink","createskeleton","useskeletonpartasmain",
            "setcantselectwhennoammo","setturndev","setspeeddev","setmiscdev","setdevmod",
            "cantselectwhennoammo","changeweaponwhennoammo","setchangeweaponwhennoammo",
            "setrecoilforceup","setrecoilforceleftright","sethasrecoilforce","setgobackonrecoil",
            "setfireonce","setaltfireonce","settimetonotallowchange","timetonotallowchange",
            "setsoldiercameraposition","setsoldierzoomposition","soldierzoomfov","setsoldierzoomfov",
            "zoomfov","setzoomfov","guiindex","setguiindex","sethudammotype","setammobar","setammobarfill",
            "usescope","setusescope","unzoombetweenfiretime","setunzoombetweenfiretime",
            "scopeicon","setscopeicon","sighticon","setsighticon","snipersight","setsnipersight",
            "setammobarsize","setamombarposx","setamombarposy","setamombartextposx","setamombartextposy",
            "setammobarposx","setammobarposy","setammobartextposx","setammobartextposy",
            "setammoicon","setcrosshairtype","setcrosshairicon","sethasmag",
            "mindamage","disttostartlosedamage","disttomindamage",
            "hasarmor","material","hitpoints","maxhitpoints","grip","setgrip"})
            p.erase(key);
        // The handheld definition preserves these inherited armor fields.
        // The equipped visual has no separately registered collision body;
        // thrown Projectile owns a separate armor component and template.
        // Damage falloff commands duplicated on retail HandFireArms scripts
        // are not FireArms fields; the actual projectile template owns them.
    }
    w.skeletonIKDeclarations=source.skeletonIK;w.ignoredLegacyCommands=source.ignoredLegacy;
    if(p.count("setfirecamerashakeanimationstate")){
        w.fireCameraShakeState=p.at("setfirecamerashakeanimationstate");
        if(!cameraShakeSupported||!cameraShakeSupported(w.fireCameraShakeState))w.fireCameraShakeState.clear();
    }
    // Fire0xe8258 skips projectile work when its resolved template is null,
    // after the same sound dispatch used by handheld and mounted FireArms.
    w.projectile=text(p,"projectiletemplate");w.barrelEffect=text(p,"visiblebarreltemplate");
    w.projectile2=text(p,"projectile2template");
    w.visibleDummy=text(p,"visibledummyprojectiletemplate");
    if(p.count("setprojectilevisible")){
        if(!number(p,"setprojectilevisible",1))w.visibleDummy.clear();
        p.erase("setprojectilevisible");
    }
    // projectile2Template is a registered FireArms field independent of
    // magazine type. Retain its link without firing an extra primary shot.
    if(p.count("settracertemplate")){std::istringstream in(p.at("settracertemplate"));std::string distribution;require(bool(in>>w.tracer>>distribution),"Invalid tracer template");w.tracer=canonical(w.tracer);w.tracerInterval=ParticleDistribution::parse(distribution);}
    w.projectilePosition=source.projectilePosition;w.rotationalSpeed=vector(p,"rotationalspeed");
    w.magazineSize=int(number(p,"magsize",30));w.magazines=int(number(p,"numofmag",3));w.ammoType=int(number(p,"ammotype",0));
    w.velocity=number(p,"velocity",200);w.roundsPerSecond=number(p,"roundoffire",10);
    w.reloadTime=number(p,"reloadtime",1);w.ejectClipTime=number(p,"setejectcliptime",number(p,"ejectcliptime",0));w.autoReload=number(p,"autoreload",0)!=0;
    // 0xeb6c4 initializes autoFire false. True has a separate update-phase
    // Fire(this,nullptr) route at0xe6e18, not ordinary held-input firing.
    w.autoFire=number(p,"autofire",0)!=0;
    const auto disableWhenFired=number(p,"disablewhenfired",0);
    require(disableWhenFired==0||disableWhenFired==1,"Unported disableWhenFired bool value");
    w.disableWhenFired=disableWhenFired!=0;
    w.delayToUse=number(p,"setdelaytouse",number(p,"delaytouse",0));
    w.destroyVehicleWhenNoAmmo=number(p,"setdestroyvehiclewhennoammo",number(p,"destroyvehiclewhennoammo",0))!=0;
    w.fireDelay=number(p,"setfiredelay",number(p,"firedelay",0));w.hideDuringFireTime=number(p,"sethideduringfiretime",number(p,"hideduringfiretime",0));
    w.velocityDependentOnHeat=number(p,"setvelocitydependentonheat",number(p,"velocitydependentonheat",0))!=0;
    w.startUnloaded=number(p,"setstartunloaded",number(p,"startunloaded",0))!=0;
    w.reloadOnlyWhenEmpty=number(p,"setallowreloadonemptycliponly",0)!=0;
    if(p.count("inputreload")){
        const float value=number(p,"inputreload",24);
        require(value>=-1&&value<=56&&std::trunc(value)==value,"Invalid firearm reload input");
        w.reloadInput=int(value);
        p.erase("inputreload");
    }
    w.recoilSpeed=number(p,"recoilspeed",0);w.recoilSize=number(p,"recoilsize",1);
    w.firingAcceleration=number(p,"setfireingforce",number(p,"fireingforce",0));
    w.fireInCameraDof=number(p,"fireincameradof",0)==1;
    w.minimumDeviation=number(p,"setmindev",number(p,"mindev",0));
    if(p.count("setfiredev")||p.count("firedev")){std::istringstream in(p.at(p.count("setfiredev")?"setfiredev":"firedev"));std::string a,b,c,extra;
        require(bool(in>>a>>b>>c)&&!(in>>extra),"Invalid fire deviation");w.maximumFireDeviation=scalar(a);w.fireDeviationIncrease=scalar(b);w.fireDeviationDecrease=scalar(c);}
    w.heatPerFire=number(p,"heataddwhenfire",0);w.coolingPerSecond=number(p,"cooldownpersec",0);w.overheatDelay=number(p,"settimedelayonoverheat",number(p,"timedelayonoverheat",0));
    w.addRootSpeed=number(p,"setaddrootspeed",1)!=0;w.asynchronous=number(p,"setasynchronyfire",0)!=0;w.blastAmmoCount=number(p,"setblastammocount",0)!=0;
    if(p.count("setinputfire")){
        // Console substitution supplies the original numeric input enum. Keep
        // this component's existing symbolic runtime representation.
        const auto value=text(p,"setinputfire");
        w.fireInput=VehicleTurretInput::channel(value);
        require(w.fireInput>=8,"Analog axis bound to a firearm trigger");
        w.input=w.fireInput==8?"c_pifire":w.fireInput==23?"c_pialtfire":value;
    }
    w.emptyItem=w.magazineSize==0&&extension&&extension(w.name.c_str(),"","emptyitem");
    w.repairAction=w.handheld&&w.magazineType==1&&(w.name=="repairpack"||canonical(text(p,"aitemplate"))=="repairpackai"||
        (extension&&extension(w.name.c_str(),"","itemrepair")));
    require(validMagazineCount(w)&&(w.magazineSize>0||w.magazineSize==-1||w.emptyItem),"Invalid original vehicle magazine configuration");require(w.roundsPerSecond>0,"Nonpositive original firing rate");
    require(w.reloadTime>=0&&w.ejectClipTime>=0,"Negative weapon reload/eject duration");
    require(w.handheld||w.ejectClipTime==0,"Mounted clip-ejection parent-message routing is not integrated");
    for(auto key:{"selfdestroy","sethasrecoilforce","type"})forbid(p,key);
    if(!w.handheld)for(auto key:{"hideduringfiretime","sethideduringfiretime"})forbid(p,key);
    supported(p,{"projectiletemplate","projectile2template","visiblebarreltemplate","visibledummyprojectiletemplate","setvisibledummyprojectiletemplate","settracertemplate","rotationalspeed","magsize","numofmag","ammotype","velocity","roundoffire","heataddwhenfire","cooldownpersec","settimedelayonoverheat","timedelayonoverheat","setaddrootspeed","setasynchronyfire","setblastammocount","setinputfire","setnetworkableinfo","aitemplate","loadsoundscript","geometry",
        "reloadtime","ejectcliptime","setejectcliptime","autoreload","autofire","disablewhenfired","magtype","recoilspeed","recoilsize","setallowreloadonemptycliponly","saveinseparatefile",
        "delaytouse","setdelaytouse","destroyvehiclewhennoammo","setdestroyvehiclewhennoammo","fireincameradof","setfireonce","setaltfireonce","velocitydependentonheat","setvelocitydependentonheat","hideduringfiretime","sethideduringfiretime","fireingforce","setfireingforce","firedelay","setfiredelay","selfdestroy","startunloaded","setstartunloaded","sethasrecoilforce","setfiredev","firedev","mindev","setmindev","type","setfirecamerashakeanimationstate"});
    // Older declarations can omit the optional delay. Keep the catalogue's
    // existing zero initialization and preserve the authored cooldown.
    return w;
}
VehicleProjectileDefinition projectile(const Definition& source){const auto& p=source.properties;VehicleProjectileDefinition d;d.name=source.name;d.source=source.source;
    d.collisionGroups|=source.extraCollisionGroups;
    if(p.count("timetolive"))d.lifetime=ParticleDistribution::parse(p.at("timetolive"));
    d.startEffect=text(p,"starteffecttemplate");d.endEffect=text(p,"endeffecttemplate");d.networkableInfo=text(p,p.count("setnetworkableinfo")?"setnetworkableinfo":"networkableinfo");
    d.useMMOnEndEffect=number(p,"setusemmonendeffect",number(p,"usemmonendeffect",0))!=0;
    d.addToProjectileList=number(p,"setaddtoprojectilelist",number(p,"addtoprojectilelist",0))!=0;
    d.projectileType=int(number(p,"setprojectiletype",number(p,"projectiletype",-1)));
    d.gravityModifier=number(p,"gravitymodifier",1);d.drag=number(p,"drag",0);d.mass=number(p,"mass",1);d.radius=number(p,"radius",10);d.force=number(p,"forceonexplosion",150);d.yModifier=number(p,"ymodonexplosion",1);
    d.material=int(number(p,"material",-1));d.secondaryMaterial=int(number(p,"material2",-1));d.damageType=int(number(p,"damagetype",2));
    d.minimumDamage=number(p,"mindamage",1);d.startLoseDamage=number(p,"disttostartlosedamage",0);d.distanceToMinimumDamage=number(p,"disttomindamage",0);d.tracerScale=number(p,"tracerscaler",0);
    d.timeToRemoveTK=number(p,"settimetoremovetk",number(p,"timetoremovetk",-1));
    d.explodeNearEnemyDistance=number(p,"explodenearenemydistance",-1);d.proximityFusePrimer=number(p,"proximityfuseprimer",-1);
    d.pointPhysics=number(p,"haspointphysics",1)!=0;d.collisionEffect=number(p,"hascollisioneffect",0)!=0;d.onTimeEffect=number(p,"hasontimeeffect",0)!=0;
    d.collisionPhysics=number(p,"hascollisionphysics",1)!=0;
    d.dieAfterCollision=number(p,"dieaftercoll",1)!=0;d.dieAtObjectHit=number(p,"dieatobjecthit",0)!=0;d.stopAtEndEffect=number(p,"stopatendeffect",0)!=0;
    d.invisible=number(p,"invisible",0)!=0;d.detonateOnWater=number(p,"detonateonwatercollision",1)!=0;d.sticky=number(p,"issticky",0)!=0;d.damageOwner=number(p,"damageowner",0)!=0;
    d.invisibleAtEndEffect=number(p,"invisibleatendeffect",0)!=0;

    return d;
}
}
bool supportsLocalPooledProjectileBody(const VehicleProjectileDefinition& d){
    const auto extension=d.model.componentBinding;
    if(d.pointPhysics&&d.collisionPhysics&&d.collisionEffect&&d.dieAfterCollision&&!d.sticky&&
        d.model.nodes.size()==1&&d.model.spawnChildren.empty()&&
        (d.childEffects.empty()||d.aiVisualChildRadius.has_value())&&
        d.lifetime.kind==ParticleDistribution::None&&!d.lifetime.signedValue&&extension&&
        extension(d.name.c_str(),"","poolpoint"))return true;
    if(!d.pointPhysics&&!d.model.nodes.empty()&&extension&&d.lifetime.kind==ParticleDistribution::None&&!d.lifetime.signedValue&&
        ((d.sticky&&d.onTimeEffect&&extension(d.name.c_str(),"","contactattachment"))||
         extension(d.name.c_str(),"","persistentbody")))return true;
    // The same terminal message resets a timed body without detonating it
    // when hasOnTimeEffect is false (originalProjectileMessage below).
    if(d.pointPhysics||d.lifetime.kind!=ParticleDistribution::None||d.lifetime.signedValue||
        d.model.nodes.empty()||(!d.childEffects.empty()&&!d.poolSpriteChildren)||!d.model.spawnChildren.empty())return false;
    // spawnMultipleObjects0x3e5abc constructs/initializes the whole template
    // once. createProjectile0xea080 reuses that same graph; collision flags
    // do not select a separate pooling path. The existing full-body solver
    // owns these nonvisual floating components throughout activation/reset.
    for(size_t i=1;i<d.model.nodes.size();++i){
        const auto& node=d.model.nodes[i];
        if(node.parent<0||size_t(node.parent)>=i)return false;
        if(node.type=="floatingbundle"&&node.parent==0&&node.mesh.empty()&&node.soundScripts.empty())continue;
        // Static attachments share the parent's lifetime. They do not add
        // a physics body, independent sound source or local spawn lifecycle.
        auto enabled=[&](const char* key){return node.properties.count(key)&&node.scalar(key)!=0;};
        if(enabled("hasmobilephysics"))return false;
        // Collision and response on a rigid child use the owning body.
        // Require its actual mesh for contact tracing across pool resets.
        const bool rigid=node.type=="simpleobject"||node.type=="bundle"||node.type=="obstacle";
        if((enabled("hascollisionphysics")||enabled("hasresponsephysics"))&&(!rigid||node.mesh.empty()))return false;
        if(node.type=="supplydepot")continue;
        if(!node.soundScripts.empty()||(!rigid&&node.type!="animatedbundle"&&node.type!="rotationalbundle"))return false;
    }
    return true;
}
VehicleWeaponCatalog VehicleWeaponCatalog::load(Vfs& assets,const VehicleModels& models,const std::function<bool(const std::string&)>& cameraShakeSupported,SceneAiHierarchies* missingHierarchy,bool remoteStations){VehicleWeaponCatalog out;std::map<std::string,Definition> objects;std::map<std::string,Geometry> geometries;std::map<std::string,std::string> invalid;
    std::set<std::string> geometryOnlyMeshes,networkableDeclarations;
    OriginalConsoleBoolArgument listenerArgument,springInvisible;
    std::map<std::string,float> engineArguments;
    std::map<std::string,OriginalConsoleBoolArgument> spawnBoolArguments;
    // ObjectTemplate.active can override a reference in a different file.
    // Keep the last successful write separate from the target declaration.
    std::map<std::pair<std::string,std::string>,AiStartupSource> referenceOrigins;
    auto origin=[&](const Definition& gun,const std::string& property){
        const auto it=referenceOrigins.find({gun.name,property});
        if(it==referenceOrigins.end())return gun.source+":"+std::to_string(gun.sourceLine);
        return it->second.file+":"+std::to_string(it->second.line);
    };
    std::string active,geometry;int activeMember=0;
    auto read=[&](const AiStartupCommand& command){
            const auto& file=command.source.file;const auto line=command.source.line;
            const auto key=canonical(command.name);const auto& args=command.args;
            std::string value;for(const auto& arg:args){if(!value.empty())value+=' ';value+=arg;}
            if(key=="networkableinfo.createnewinfo"){networkableDeclarations.insert(canonical(value));return;}
            try{
            if(key=="objecttemplate.create"){
                require(args.size()==2,"ObjectTemplate.create requires class and name");const auto name=canonical(args[1]);
                // ObjectTemplateManager0x18e78c: preserve the existing object
                // and its invalid-state evidence; duplicate creation clears active.
                if(objects.count(name)){active.clear();return;}
                active=name;Definition definition;definition.name=active;definition.authoredName=args[1];definition.type=canonical(args[0]);definition.source=file;definition.sourceLine=line;
                if(definition.type=="objectspawner")definition.spawner.emplace();
                if(definition.type=="supplydepot")definition.supply.emplace();
                objects.emplace(active,std::move(definition));
            }
            else if(key=="objecttemplate.active"){require(args.size()==1,"ObjectTemplate.active requires a name");active=canonical(value);if(!objects.count(active))active.clear();}
            else if(key=="geometrytemplate.create"){
                require(args.size()==2,"GeometryTemplate.create requires class and name");const auto name=canonical(args[1]);
                if(geometries.count(name)){geometry.clear();return;}
                geometry=name;geometries.emplace(geometry,Geometry{canonical(args[0]),""});
            }
            else if(key=="geometrytemplate.active"){require(args.size()==1,"GeometryTemplate.active requires a name");geometry=canonical(value);if(!geometries.count(geometry))geometry.clear();}
            else if(key=="geometrytemplate.file"&&!geometry.empty()&&!args.empty()){require(args.size()==1,"GeometryTemplate.file requires a path");geometries.at(geometry).file=canonical(value);}
            else if(key=="geometrytemplate.setskin"&&!geometry.empty()&&args.size()==1){geometries.at(geometry).skin=canonical(args.front());}
            else if(key=="geometrytemplate.scale"&&!geometry.empty()){require(args.size()==1,"GeometryTemplate.scale requires a vector");geometries.at(geometry).scale=originalGeometryTemplateScale(value);}
            else if(!active.empty()&&key.rfind("objecttemplate.",0)==0){auto& o=objects.at(active);std::string prop=key.substr(15);
                if(o.type=="engine"&&projectOriginalEngineScalar149(prop,command,engineArguments,o.properties,out.consoleWarnings))return;
                if(o.type=="spring"){
                    // Projectile components use the same suspension and contact
                    // readers as vehicles. Keep aliases in script execution order.
                    const auto field=originalObjectTemplateMember(prop);
                    if(field=="strength"||field=="damping"||field=="grip"||field=="createinvisible"){
                        originalConsoleArgumentCount(args.size(),0,1);
                        if(args.empty())return;
                        if(field=="grip")o.properties["grip"]=physicalSymbol(gripConstants,value);
                        else if(field=="createinvisible")o.properties["createinvisible"]=springInvisible.extract(value)?"1":"0";
                        else o.properties["set"+std::string(field)]=value;
                        return;
                    }
                }
                if(prop=="addtocollisiongroup"){
                    originalConsoleArgumentCount(args.size(),1,1);
                    o.extraCollisionGroups|=TemplateMaskConsole::parse(key,args.front()).bits;
                    return;
                }
                if(o.type=="spawnpoint"&&prop=="setspawnid")originalConsoleArgumentCount(args.size(),1,1);
                if(prop=="setmaterial")prop="material";
                if(o.type=="firearms"||o.type=="handfirearms"){
                    const auto field=originalObjectTemplateMember(prop);
                    // The console rejects a command on the wrong template
                    // before extracting values. Keep the rest of the gun.
                    if(o.type=="firearms"&&(field=="itemindex"||field=="itemtype"||field=="cantselectwhennoammo"||
                        field=="changeweaponwhennoammo"||prop=="setturndev"||prop=="setspeeddev"||
                        prop=="setmiscdev"||prop=="setdevmod"))
                        throw OriginalConsoleRejectedCommand("Requires HandFireArms or item interface");
                    // Win32 validators 0x4dc7a0 and 0x4d8b00 query the
                    // Projectile (0x9495) and FireArmsBundle (0x9499)
                    // interfaces. A plain gun implements neither of them.
                    if(field=="gravitymodifier"||field=="timetolive"||field=="material2")
                        throw OriginalConsoleRejectedCommand("Method is not active on a FireArms template");
                    if(field=="fireallatonce")throw OriginalConsoleRejectedCommand("Requires FireArmsBundle");
                    if(prop=="settracertemplate"){
                        originalConsoleArgumentCount(args.size(),2,2);
                        referenceOrigins[{active,prop}]=command.source;
                    }
                    if(field=="visibledummyprojectiletemplate"||field=="projectiletemplate"||
                       field=="projectile2template"||field=="numofmag"||field=="magsize"){
                        originalConsoleArgumentCount(args.size(),0,1);
                        if(args.empty())return;
                        if(field!="magsize"&&(field!="numofmag"||value=="0"))
                            referenceOrigins[{active,std::string(field)}]=command.source;
                        o.properties[std::string(field)]=value;
                        return;
                    }
                    if(o.type=="handfirearms"&&(field=="crosshairicon"||field=="crosshairtype")){
                        originalConsoleArgumentCount(args.size(),0,1);
                        if(args.empty())return;
                        prop="set"+std::string(field);
                    }
                    // Handheld child selection is performed once by the
                    // inventory at construction, then shared by both views.
                    if(o.type=="handfirearms"&&prop=="setrandomgeometries"){
                        const auto child=originalTemplateChildMember(args,activeMember,o.children.size());
                        if(!child)return;
                        const auto count=std::stoi(args.front());
                        require(count>=0&&count<256,"Invalid handheld variant count");
                        if(count)o.childVariants[*child]=unsigned(count);else o.childVariants.erase(*child);
                        return;
                    }
                    if(field=="inputfire"||field=="inputreload"||field=="networkableinfo"||field=="soldiercameraposition"||
                       field=="soldierzoomposition"||field=="zoomfov"||field=="hasmag"||field=="asynchronyfire"||field=="allowreloadonemptycliponly"){
                        originalConsoleArgumentCount(args.size(),0,1);
                        if(args.empty())return;
                        prop=(field=="inputfire"||field=="networkableinfo"||field=="asynchronyfire"||field=="allowreloadonemptycliponly"?"set":"")+std::string(field);
                    }
                }
                if(prop=="attachtolistener"||prop=="setattachtolistener"||prop=="getattachtolistener"){
                    originalConsoleArgumentCount(args.size(),0,1);
                    if(!args.empty())o.properties["setattachtolistener"]=listenerArgument.extract(args.front())?"1":"0";
                    return;
                }
                if(prop=="weaponlink"||prop=="setweaponlink"||prop=="getweaponlink"){
                    if(o.type!="firearms"&&o.type!="handfirearms")throw OriginalConsoleRejectedCommand("Method is not active!");
                    originalConsoleArgumentCount(args.size(),0,1);
                    if(!args.empty())o.properties["weaponlink"]=args[0];
                    return;
                }
                if(prop=="projectileposition"||prop=="getprojectileposition"||prop=="setprojectileposition"){
                    if(o.type!="firearms"&&o.type!="handfirearms")throw OriginalConsoleRejectedCommand("Method is not active!");
                    originalConsoleArgumentCount(args.size(),0,1);
                    if(!args.empty()){
                        const auto v=originalConsoleReusedFloatComponents<3>(args[0],"projectilePosition");
                        o.projectilePosition={v[0],v[1],v[2]};
                    }
                    return;
                }
                if((o.type=="firearms"||o.type=="handfirearms")&&prop=="setprimaryammobar"){
                    // ConsoleClass491 validator0x13ac78 requires the actual
                    // PlayerControlObjectTemplate implementation (CID0xc4c2).
                    // FireArms does not inherit that class. Retail rejects this
                    // authored command before argument conversion and continues.
                    o.ignoredLegacy.push_back({prop,value,int(o.children.size())-1,file,line});
                    out.consoleWarnings.push_back(file+":"+std::to_string(line)+": "+o.name+"."+prop+
                        ": command unavailable for "+o.type+" (requires PlayerControlObjectTemplate)");return;
                }
                if((o.type=="firearms"||o.type=="handfirearms")&&(prop=="automaticreset"||prop=="setautomaticreset")){
                    // Property validator0x187404 requires RotationalBundleTemplate.
                    // FireArms/HandFireArms query chains do not implement it.
                    // OldConsole0x2967e4 rejects before conversion and continues.
                    o.ignoredLegacy.push_back({prop,value,int(o.children.size())-1,file,line});
                    out.consoleWarnings.push_back(file+":"+std::to_string(line)+": "+o.name+"."+prop+
                        ": command unavailable for "+o.type+" (requires RotationalBundleTemplate)");return;
                }
                if((o.type=="firearms"||o.type=="handfirearms")&&
                    (prop=="autofire"||prop=="setautofire"||prop=="disablewhenfired"||prop=="setdisablewhenfired"||prop=="hasmag"||prop=="sethasmag"||
                     prop=="fireonce"||prop=="setfireonce"||prop=="altfireonce"||prop=="setaltfireonce"||prop=="magtype"||prop=="setmagtype"||prop=="guiindex"||prop=="setguiindex")){
                    // Registered properties have zero-argument getters and
                    // one-argument setters; a getter must not replace a value.
                    originalConsoleArgumentCount(args.size(),0,1);if(args.empty())return;
                    if(prop.rfind("set",0)==0)prop=prop.substr(3);
                }
                if(o.supply&&o.supply->command(prop,value)){
                    o.properties[prop]=value;
                    return;
                }
                if(o.spawner){
                    const auto field=originalObjectTemplateMember(prop);
                    if(field=="spawndelayatstart"||field=="holdobject"||field=="teamonvehicle"){
                        originalConsoleArgumentCount(args.size(),0,1);
                        if(args.empty())return;
                        const std::string key(field);
                        value=spawnBoolArguments[key].extract(args.front())?"1":"0";prop=key;
                    }
                    if(o.spawner->command(prop,value)){o.properties[prop]=value;return;}
                }
                if(prop=="addtemplate"){
                    originalConsoleArgumentCount(args.size(),1,1);
                    o.children.push_back({canonical(args.front())});activeMember=int(o.children.size())-1;
                }else if(prop=="removetemplate"){
                    if(args.size()==1)if(auto member=removeTemplateChild(canonical(args.front()),activeMember,o.children))
                        remapChildMetadata(*member,o.childVariants,o.skeletonIK);
                }else if(prop=="setactivetemplate")selectTemplateChild(args,activeMember,o.children.size());
                else if(o.type=="projectile"&&prop=="setrandomgeometries"&&!o.children.empty()){
                    auto child=originalTemplateChildMember(args,activeMember,o.children.size());
                    if(!child)return;
                    int count=std::stoi(args.front());require(count>=0&&count<=64,"Invalid child variant count");
                    if(count)o.childVariants[*child]=unsigned(count);else o.childVariants.erase(*child);
                }else if(prop=="setposition"||prop=="setrotation"){
                    originalConsoleArgumentCount(args.size(),1,2);
                    try{applyTemplateChildTransform(prop,args,activeMember,o.children);}
                    catch(const std::runtime_error& e){
                        out.consoleWarnings.push_back(file+":"+std::to_string(line)+": "+active+" "+key+": "+e.what());
                    }
                }
                else if(prop=="addfirearmsposition"){
                    // ConsoleClass3700x12ee88 requires exactly two arguments.
                    // Missing rotation does not inherit a zero/default muzzle.
                    if(args.size()!=2){o.ignoredLegacy.push_back({prop,value,int(o.children.size())-1,file,line});return;}
                    const auto angles=originalConsoleReusedFloatComponents<3>(args[1],prop);
                    o.muzzles.push_back({originalConsoleVector3(args[0]),{angles[0],angles[1],angles[2]}});
                }
                else if(prop=="addskeletonik"){
                    require(args.size()==3,"Invalid weapon skeleton IK declaration");auto bone=args[0];
                    std::replace(bone.begin(),bone.end(),'_',' ');o.skeletonIK.push_back({bone,vector(args[1]),vector(args[2]),int(o.children.size())-1,{},file,line});}
                else if(prop=="adddevfire"||prop=="adddevjump"||prop=="adddevpitch"||prop=="adddevrun"||
                    prop=="adddevstrafe"||prop=="adddevwalk"||prop=="adddevyaw"||
                    prop=="mindevstanding"||prop=="mindevcrouching"||prop=="mindevlying"||
                    prop=="subdevstanding"||prop=="subdevcrouching"||prop=="subdevlying"||prop=="subdev"||
                    prop=="projectilevisible"||prop=="projectilerotation"||prop=="setinputid"||prop=="startoneffects"||
                    prop=="mindeviation"||prop=="maxdeviation"||((o.type=="handfirearms"||o.type=="firearms")&&prop=="forceonexplosion")){
                    // This executable has no legacy addDev*/minDevStanding/
                    // subDev*, projectileRotation, projectileVisible/template setInputId
                    // binding (the last exists only in a script output string); startOnEffects
                    // is not setStartOnEffects (which is EffectBundle-only).
                    // Console lookup does not add a set prefix, and script
                    // execution continues after its unknown-method result.
                    // min/maxDeviation have no bindings; forceOnExplosion's
                    // validator requires ProjectileTemplate (0x133128).
                    o.ignoredLegacy.push_back({prop,value,int(o.children.size())-1,file,line});}
                else {
                    // The original console reports unknown names and proceeds with
                    // the next line. Keep registered but unimplemented properties
                    // visible to the strict projection check below.
                    if((o.type=="firearms"||o.type=="handfirearms")&&!originalObjectTemplateMethod(prop))
                        throw OriginalConsoleRejectedCommand("Unknown ObjectTemplate method");
                    if(prop=="geometry")o.geometry=canonical(value);
                    if(prop=="loadsoundscript")o.sounds.push_back(objectSoundScriptPath(assets,file,value));
                    if(prop=="sethasmobilephysics"||prop=="sethascollisionphysics"||prop=="sethasresponsephysics")prop=prop.substr(3);
                    // Console property registration accepts the plain key;
                    // getConsoleObject also strips a supplied set prefix.
                    // Normalize at execution time so authored overrides retain
                    // their original order when both spellings are present.
                    if(prop=="sethaspointphysics")prop=prop.substr(3);
                    if((o.type=="firearms"||o.type=="handfirearms")&&prop=="addrootspeed")prop="setaddrootspeed";
                    if((o.type=="firearms"||o.type=="handfirearms")&&(prop=="setfireonce"||prop=="setaltfireonce"||prop=="setmagtype"||prop=="setguiindex"))prop=prop.substr(3);
                    if((o.type=="engine"||o.type=="wing")&&prop=="setenginetype")value=physicalSymbol(engineConstants,value);
                    if((o.type=="engine"||o.type=="wing"||o.type=="floatingbundle")&&(prop=="setinputtoyaw"||prop=="setinputtopitch"||prop=="setinputtoroll"))
                        value=physicalSymbol(physicalInputConstants,value);
                    o.properties[prop]=value;}
            }}catch(const OriginalConsoleRejectedCommand& e){
                if(!active.empty())objects.at(active).ignoredLegacy.push_back({key.substr(15),value,int(objects.at(active).children.size())-1,file,line});
                out.consoleWarnings.push_back(file+":"+std::to_string(line)+": "+key+": "+e.what());
            }catch(const std::exception& e){invalid[key.rfind("geometrytemplate.",0)==0?geometry:active]=file+":"+std::to_string(line)+": "+e.what();}
    };
    AiStartupConsole console([&](const std::string& file)->std::optional<std::string>{
        if(!assets.contains(file))return {};return assets.text(file);
    },[&](const AiStartupCommand& command){read(command);return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};});
    console.readProperty=[&assets](const std::string& name){return assets.levelScriptMode.readProperty(name);};
    console.relativePaths=true;console.constant=[](const std::string& name)->std::optional<std::string>{
        const auto key=canonical(name);
        if(auto i=engineConstants.find(key);i!=engineConstants.end())return i->second;
        if(auto i=physicalInputConstants.find(key);i!=physicalInputConstants.end())return i->second;
        return originalAiStartupConstant(name);
    };
    console.projectCommand=[&](const std::string& key){
        if(key=="include"||key=="objecttemplate.create"||key=="objecttemplate.active"||key=="geometrytemplate.create"||key=="geometrytemplate.active"||key=="networkableinfo.createnewinfo")return true;
        if(key=="geometrytemplate.file"||key=="geometrytemplate.scale"||key=="geometrytemplate.setskin")return !geometry.empty();
        if(key.rfind("objecttemplate.",0)!=0||active.empty())return false;
        const auto& type=objects.at(active).type;
        // Preserve graph/AI metadata for every parent class. Full properties
        // belong only to the component families this weapon projection reads.
        if(key=="objecttemplate.addtemplate"||key=="objecttemplate.removetemplate"||key=="objecttemplate.setactivetemplate"||key=="objecttemplate.aitemplate"||key=="objecttemplate.setposition"||key=="objecttemplate.setrotation"||key=="objecttemplate.geometry")return true;
        // Rigid attachments can provide surfaces and collision groups even
        // when the projectile root supplies all mobile physics.
        if(type=="bundle"||type=="obstacle"){
            const auto field=originalObjectTemplateMember(std::string_view(key).substr(15));
            return field=="hasmobilephysics"||field=="hascollisionphysics"||field=="hasresponsephysics"||
                field=="haspointphysics"||field=="material"||field=="cullradiusscale"||
                key=="objecttemplate.addtocollisiongroup"||key=="objecttemplate.loadsoundscript";
        }
        // Full-physics Projectile children are independently constructed
        // components, just as vehicle children are. Keeping only their type
        // and placement loses EngineTemplate/WingTemplate inputs before the
        // shared physics factories ever see them (e.g. original Katyusha).
        // Retain their authored commands in this ordered execution stream;
        // component capability validation remains in their actual factories.
        return type=="firearms"||type=="handfirearms"||type=="projectile"||type=="simpleobject"||type=="effectbundle"||type=="emitter"||type=="spriteparticle"||type=="animatedbundle"||type=="lodobject"||type=="engine"||type=="wing"||type=="floatingbundle"||type=="objectspawner"||
            type=="rotationalbundle"||type=="supplydepot"||type=="spring"||type=="spawnpoint";
    };
    // Game::load runs level Init object scripts before the sorted .con stream.
    // Do not reset manager active state at file boundaries or execute includes twice.
    runLevelObjectScripts(assets,assets.levelPrefix(),console);
    std::vector<AiObjectConEntry> files;for(const auto& file:assets.names())if(file.rfind("objects/",0)==0)files.push_back({file,true});
    for(const auto& file:originalAiObjectConOrder("",files,false))require(console.run({file}),"Cannot read weapon declarations in "+file);
    runLevelStaticObjects(assets,assets.levelPrefix(),console);
    for(const auto& diagnostic:console.diagnostics){
        auto message=diagnostic.source.file+":"+std::to_string(diagnostic.source.line)+": "+diagnostic.message;
        (diagnostic.originalError?out.consoleWarnings:out.issues).push_back(std::move(message));
    }
    // Some scenery templates reference nondrawable children (such as emitters).
    // Use the same first-created declarations already parsed here.
    if(missingHierarchy)for(const auto& [name,object]:objects){
        auto [it,inserted]=missingHierarchy->try_emplace(name);
        if(!inserted)continue;
        it->second.type=object.type;
        if(auto ai=object.properties.find("aitemplate");ai!=object.properties.end())it->second.aiTemplate=ai->second;
        for(const auto& child:object.children)it->second.children.push_back(child.name);
    }
    auto aiVisualChildRadius=[&](const Definition& source,const VehicleModel& model,
                                 const std::vector<ParticleEffectPlacement>& effects)->std::optional<float>{
        // The existing ParticleScene evaluates the water depth interval and
        // projects emitted sprites/meshes onto the surface during updates.
        // Neither property changes the initial bounds of the empty emitter.
        const std::set<std::string> bundleKeys{"saveinseparatefile","timetolive",
            "mindistanceunderwatersurface","maxdistanceunderwatersurface","loadsoundscript",
            "inertiamodifier","loddistance","setstartoneffects","setstoponeffects",
            "networkableinfo","setnetworkableinfo","cullradiusscale"};
        const std::set<std::string> emitterKeys{"template","looping","startatcreation","addemitterspeed","emitterspeedscale",
            "startprobability","loddistance","delay","timetolive","intensity","intensityovertime","intensityatspeed",
            "relativepositionindof","relativepositioninup","relativepositioninright","positionalspeedindof",
            "positionalspeedinup","positionalspeedinright","rotationalspeedindof","rotationalspeedinup",
            "rotationalspeedinright","startrotation","movetowatersurface",
            // These affect emitted particles only once the emitter is updated.
            "inertiamodifier","addchild","nophysics","hasoverdamage","showinfirstperson","showinthirdperson",
            "cullradiusscale"};
        auto inert=[&](const Definition& value,const std::set<std::string>& keys){
            // Sound-only bundle scripts use the existing effect event and
            // mixer. They do not create geometry during the AI bounds pass.
            if(!value.geometry.empty()||(!value.sounds.empty()&&value.type!="effectbundle")||invalid.count(value.name))return false;
            return std::all_of(value.properties.begin(),value.properties.end(),[&](const auto& p){return keys.count(p.first);});
        };
        auto rigid=[](const Placement& value){
            for(unsigned axis=0;axis<3;++axis)
                if(!std::isfinite(value.position[axis])||!std::isfinite(value.rotation[axis]))return false;
            return simd::all(value.scale==V3{1,1,1});
        };
        // BComposite radius loop at 0x7fdc34..0x7fdc74, in PPC operation
        // order. Each ancestor adds its own offset length to its child's
        // radius. Orientation is retained by the separate visual path.
        auto offsetLength=[](V3 p){
            float squared=std::fma(p.z,p.z,std::fma(p.x,p.x,p.y*p.y));
            return static_cast<float>(std::sqrt(static_cast<double>(squared)));
        };
        auto atParent=[&](const Definition& parent)->std::optional<float>{
            float radius=0;
            for(const auto& placement:parent.children){
                const auto& bundle=objects.at(placement.name);
                // These physical children are present in the actual shared graph
                // and bounds traversal; this proof concerns omitted visual nodes.
                if(bundle.type=="wing"||bundle.type=="engine"||bundle.type=="spring"||bundle.type=="floatingbundle"||
                   bundle.type=="simpleobject"||bundle.type=="rotationalbundle"||bundle.type=="animatedbundle"||
                   bundle.type=="supplydepot"||bundle.type=="bundle"||bundle.type=="obstacle"||
                   bundle.type=="spawnpoint"||bundle.spawner)continue;
                if(!rigid(placement)||bundle.type!="effectbundle"||!inert(bundle,bundleKeys))return {};
                // EffectBundle construction samples TTL even without a creation
                // message. Omitted inactive children must not skip a random draw.
                if(const auto ttl=bundle.properties.find("timetolive");ttl!=bundle.properties.end()){
                    try {const auto distribution=ParticleDistribution::parse(ttl->second);
                        if(distribution.kind!=ParticleDistribution::None||distribution.signedValue)return {};
                    }catch(const std::exception&){return {};}
                }
                // BObject constructs flags 0x02090400 with boundsDirty set.
                // The first query of a geometry-free leaf therefore returns 0.
                float bundleRadius=0;
                for(const auto& child:bundle.children){const auto& emitter=objects.at(child.name);
                    if(!rigid(child)||emitter.type!="emitter"||!emitter.children.empty()||!inert(emitter,emitterKeys))return {};
                    // A sound-only bundle can use an empty startAtCreation
                    // emitter. ParticleEffects does not schedule a target for it.
                    const auto name=text(emitter.properties,"template");
                    const auto target=objects.find(name);
                    // Emitter ctor892b8/init89484 and start-message8af80 do not
                    // construct the target. A mesh Particle is first constructed
                    // by ordinary handleUpdate, after the AI initializer has read
                    // bounds and queued this temporary projectile's destruction.
                    if(!name.empty()&&(target==objects.end()||(target->second.type!="spriteparticle"&&target->second.type!="particle")))return {};
                    bundleRadius=std::max(bundleRadius,offsetLength(child.position));
                }
                radius=std::max(radius,offsetLength(placement.position)+bundleRadius);
            }
            return radius;
        };
        auto radius=atParent(source);
        if(!radius)return {};
        // A nested emitter is anchored to its immediate body. Accumulate
        // the offsets in the same child-to-root order as the physical graph.
        std::set<size_t> visited;
        for(const auto& effect:effects){
            if(!effect.parentNode||!visited.insert(effect.parentNode).second)continue;
            auto child=atParent(objects.at(model.nodes.at(effect.parentNode).name));
            if(!child)return {};
            for(size_t n=effect.parentNode;n;){
                const auto& node=model.nodes.at(n);
                *child+=offsetLength(node.relative.columns[3].xyz);
                n=size_t(node.parent);
            }
            *radius=std::max(*radius,*child);
        }
        return radius;
    };
    auto effects=[&](const Definition& source){std::vector<ParticleEffectPlacement> out;
        for(size_t n=0;n<source.children.size();++n){
            // A variant prefix is not a template. Its selected LOD branch is
            // owned by HandheldModel, independently of fixed muzzle effects.
            if(source.type=="handfirearms"&&source.childVariants.count(n))continue;
            const auto& c=source.children[n];
            const auto child=objects.find(c.name);
            if(child==objects.end()){
                if(source.type!="handfirearms")throw std::runtime_error("Unresolved projectile or weapon child "+c.name+" on "+source.name);
                continue;
            }
            if(child->second.type=="effectbundle"||child->second.type=="emitter")
                out.push_back({c.name,placementTransform(c.position,c.rotation,c.scale)});
        }
        return out;};
    auto creationEffects=[&](const std::vector<ParticleEffectPlacement>& children){std::vector<ParticleEffectPlacement> out;
        for(const auto& placement:children){const auto& bundle=objects.at(placement.effect);
            if(bundle.type!="effectbundle")continue; // Emitter::init requires no parent.
            // EffectBundle::init follows getChild, not getSibling. In the
            // recovered flat graph it examines only the first authored child.
            // Nested creation/message ordering remains an explicit blocker.
            for(const auto& child:bundle.children){const auto& object=objects.at(child.name);
                require(object.type!="effectbundle"&&object.children.empty(),"Nested projectile child-effect initialization is not recovered");}
            if(bundle.children.empty())continue;const auto& first=objects.at(bundle.children.front().name);
            if(first.type=="emitter"&&number(first.properties,"startatcreation",0)!=0)out.push_back(placement);
        }return out;};
    auto model=[&](const std::string& root,bool invisiblePoint,bool decorativeDummy=false,const Definition* resolved=nullptr,std::vector<ParticleEffectPlacement>* nested=nullptr){VehicleModel result;result.name=root;
        result.componentBinding=models.componentBinding;
        std::function<void(const std::string&,int,M4,unsigned)> add=[&](const std::string& name,int parent,M4 relative,unsigned depth){require(depth<32,"Recursive projectile model");if(invalid.count(name))throw std::runtime_error(invalid.at(name));const auto& source=objects.at(name);VehicleNode node;node.name=name;node.type=source.type;node.source=source.source;node.parent=parent;node.relative=relative;node.properties=source.properties;node.soundScripts=source.sounds;node.supply=source.supply;
            if(source.type=="effectbundle"||source.type=="emitter"){
                if(parent==0)return;
                require(parent>0&&nested,"Projectile visual child requires a physical parent");
                const auto& owner=result.nodes.at(size_t(parent));
                const bool rigid=(owner.type=="obstacle"||owner.type=="bundle"||owner.type=="simpleobject")&&
                    (!owner.properties.count("hasmobilephysics")||owner.scalar("hasmobilephysics")==0);
                require(rigid||(models.componentBinding&&models.componentBinding(root.c_str(),name.c_str(),"attachedvisual")),
                    "Projectile visual child on an articulated component is not recovered");
                nested->push_back({name,relative,size_t(parent)});
                return;
            }
            node.collisionGroups=source.extraCollisionGroups;
            if(source.type=="projectile"){
                // ProjectileTemplate constructor0x15cfb4..15cfc4 enables
                // collision, response, mobile and point physics. The shared graph consumes
                // resolved template fields, including these inherited defaults.
                // emplace preserves either spelling's ordered explicit override.
                node.properties.emplace("hascollisionphysics","1");
                node.properties.emplace("hasresponsephysics","1");
                node.properties.emplace("hasmobilephysics","1");
                node.properties.emplace("haspointphysics","1");
            }
            node.model=parent<0?relative:originalMatrixMultiply(relative,result.nodes.at(size_t(parent)).model);
            auto geometry=geometries.find(source.geometry);
            if(geometry==geometries.end()&&!source.geometry.empty()){
                if(auto file=implicitStandardMeshFile(assets,assets.levelPrefix(),source.geometry))
                    geometry=geometries.emplace(source.geometry,Geometry{"standardmesh",*file}).first;
            }
            if(!source.geometry.empty()&&geometry==geometries.end())
                out.consoleWarnings.push_back(source.source+": "+source.name+": unresolved geometry "+source.geometry);
            // ProjectileTemplate::setGeometry 0x15d030 and the inherited
            // SimpleObject constructor keep the object when geometry is absent.
            // A zero-size SimpleGeom is an invisible point marker. Keep the
            // projectile, collision material and effects without an SM lookup.
            if(geometry!=geometries.end()&&geometry->second.type=="simplegeom"&&
               simd_length_squared(geometry->second.scale)==0)geometry=geometries.end();
            if(geometry!=geometries.end()){const auto& g=geometry->second;
                const bool tree=g.type=="treemesh";
                require(tree||g.type=="standardmesh"||g.type=="animatedmesh","Unported projectile geometry "+g.type);
                const auto path=resolveGeometryFile(assets,assets.levelPrefix(),g.file,tree);
                const auto material=path.substr(0,path.size()-3)+".rs";
                if(decorativeDummy&&!assets.contains(path)){
                    // This SimpleObject contributes no collision, response or
                    // live projectile. Retain its show/hide state even when
                    // the installed mod supplies no cosmetic mesh to draw.
                    out.consoleWarnings.push_back(name+": missing visible dummy mesh "+path);
                }else if(!tree&&invisiblePoint&&parent<0&&!assets.contains(material)){
                    // Retail Browning/MG42 bullet geometry has no RS. Its
                    // authored invisible flag clears render flags0x802 at
                    // activate0x15b680. Preserve geometry, omit GPU parts; no
                    // invented material or visible/full-physics fallback.
                    if(!out.meshes.count(path)){auto mesh=decodeStandardMesh(assets.read(path));mesh.parts.clear();out.meshes.emplace(path,std::move(mesh));geometryOnlyMeshes.insert(path);}
                }else if(!out.meshes.count(path)||geometryOnlyMeshes.count(path)){
                    if(tree||assets.contains(material))out.meshes[path]=loadVehicleMesh(assets,path);
                    else{
                        auto mesh=decodeStandardMesh(assets.read(path),false,NonfiniteMeshUv::PreserveOriginal);
                        applyStandardMeshMaterialScript(mesh,assets,LevelTexturePaths(assets,assets.levelPrefix()),"");
                        out.meshes[path]=std::move(mesh);
                        out.consoleWarnings.push_back(name+": default shader used for missing "+material);
                    }
                    geometryOnlyMeshes.erase(path);
                }
                if(out.meshes.count(path))node.mesh=path;
                node.meshScale=g.scale;
                if(g.type=="animatedmesh"&&!g.skin.empty())node.animatedSkin=resolveLevelFile(assets,assets.levelPrefix(),g.skin);
            }
            int index=int(result.nodes.size());result.nodes.push_back(std::move(node));
            if(source.spawner){
                require(source.children.empty(),"Weapon ObjectSpawner requires a leaf template");
                auto placement=std::make_shared<VehicleSpawnerPlacement>();
                placement->name=name;placement->source=source.source;placement->parentNode=size_t(index);
                placement->definition=*source.spawner;placement->team=source.spawner->team;
                placement->spawnOffset=source.spawner->spawnOffset;placement->holdObject=source.spawner->holdObject;
                // ObjectSpawner::spawnObject (0x151e2c..151f00) queries
                // the spawned object's PCO and writes the spawner team there.
                placement->teamOnVehicle=source.spawner->teamOnVehicle;
                result.spawnChildren.push_back(std::move(placement));
            }
            for(const auto& c:((depth==0&&resolved)?resolved->children:source.children))
                add(c.name,index,placementTransform(c.position,c.rotation,c.scale),depth+1);
        };add(root,-1,matrix_identity_float4x4,0);return result;};
    auto loadProjectile=[&](const std::string& target,const Definition& source,int magazineType){
        if(source.spawner){
            // Win32 FireArms resolves a general object template at +0x1b4.
            // 0x539d40 creates it via the template factory. Only class 0x9495
            // receives projectile-specific damage/owner fields after creation.
            // A directly launched static spawner is itself the anchor at node
            // zero. Its slot lifetime belongs to ObjectSpawnerState.
            VehicleProjectileDefinition d;
            d.name=target;d.source=source.source;d.model=model(target,false);
            auto& root=d.model.nodes.front();
            root.properties.emplace("hasmobilephysics","0");
            require(root.scalar("hasmobilephysics")==0&&number(root.properties,"hascollisionphysics",0)==0&&
                    number(root.properties,"hasresponsephysics",0)==0&&number(root.properties,"haspointphysics",0)==0,
                    "Launched ObjectSpawner requires a static anchor");
            d.pointPhysics=false;d.collisionPhysics=false;d.collisionGroups=0;
            d.invisible=root.mesh.empty();d.lifetime={ParticleDistribution::None,0,0,false};
            d.gravityModifier=0;d.radius=0;d.force=0;d.damageType=0;
            out.projectiles.emplace(target,std::move(d));
            return;
        }
        require(source.type=="projectile","Non-projectile weapon template "+target);auto d=projectile(source);
        require(!d.sticky||(!d.pointPhysics&&d.onTimeEffect),
            "Sticky projectiles require a full body with a timer");
        d.networkableRegistered=!d.networkableInfo.empty()&&networkableDeclarations.count(d.networkableInfo);
        require(d.networkableInfo.empty()||d.networkableRegistered,"Unresolved projectile NetworkableInfo "+d.networkableInfo);
        const bool scout=magazineType==2&&d.pointPhysics&&!d.collisionPhysics&&d.gravityModifier==0&&d.drag==0&&
            !d.sticky&&!d.onTimeEffect&&!d.collisionEffect&&d.lifetime.kind==ParticleDistribution::None&&!d.lifetime.signedValue;
        if(!source.childVariants.empty()){
            // Retain the complete component tree for every selectable bundle.
            auto trees=std::make_shared<VehicleVariantTrees>();
            for(unsigned option=0;option<source.childVariants.begin()->second;++option){
                auto selected=source;unsigned ordinal=option;
                for(auto [child,count]:source.childVariants){
                    auto& name=selected.children.at(child).name;
                    ordinal=ordinal>=count?1:ordinal+1;
                    name+=std::to_string(ordinal);
                    const auto variant=objects.find(name);
                    require(variant!=objects.end(),"Missing physical child variant "+name);
                    require(variant->second.type=="bundle"||
                        (variant->second.type=="simpleobject"&&variant->second.children.empty()),
                        "Unsupported physical child variant "+name);
                }
                auto selectedModel=model(target,d.invisible&&d.pointPhysics,false,&selected);
                if(!option){
                    d.childEffects=effects(selected);d.creationEffects=creationEffects(d.childEffects);
                    d.aiVisualChildRadius=aiVisualChildRadius(selected,selectedModel,d.childEffects);
                }
                trees->outcomes.push_back({std::move(selectedModel),ordinal});
            }
            d.model=trees->outcomes.front().model;d.model.variantTrees=std::move(trees);
        }else{
            d.childEffects=effects(source);
            d.model=model(target,d.invisible&&d.pointPhysics,false,nullptr,&d.childEffects);
            d.creationEffects=creationEffects(d.childEffects);
            d.aiVisualChildRadius=aiVisualChildRadius(source,d.model,d.childEffects);
        }
        if(d.networkableRegistered&&!d.childEffects.empty()&&d.aiVisualChildRadius){
            // The lifetime and bounds proof above covers flat effect bundles.
            // Only full-body pools retain sprite emitters across activations.
            // A point body's mesh and sprite emitters follow each live throw.
            d.poolSpriteChildren=std::all_of(d.childEffects.begin(),d.childEffects.end(),[&](const auto& placement){
                const auto& bundle=objects.at(placement.effect);
                return bundle.type=="effectbundle"&&std::all_of(bundle.children.begin(),bundle.children.end(),[&](const auto& child){
                    const auto& emitter=objects.at(child.name);
                    const auto name=text(emitter.properties,"template");
                    return name.empty()||objects.at(canonical(name)).type=="spriteparticle";
                });
            });
        }
        if(d.networkableRegistered)require(supportsLocalPooledProjectileBody(d)||(scout&&d.damageType==3),
            "Unported registered projectile local lifecycle");
        // Projectile::handleMessage0x15be04 selects the same detonate/
        // reset path from hasOnTimeEffect, independent of child count or
        // point/full physics. The shared graph and effect factories above
        // retain their own capability checks; a timer adds no new ones.
        if(magazineType==2)require(scout&&d.model.nodes.size()==1&&d.model.nodes.front().mesh.empty()&&d.childEffects.empty()&&d.startEffect.empty()&&d.endEffect.empty(),
            "Unported spotting projectile model or lifecycle");
        out.projectiles.emplace(target,std::move(d));
    };
    std::set<std::string> needed;
    auto requireModel=[&](const VehicleModel& vehicle){for(const auto& n:vehicle.nodes)if(n.type=="firearms"||n.type=="handfirearms")needed.insert(n.name);};
    for(const auto& vehicle:models.vehicles)requireModel(vehicle);
    // Already resolved ObjectSpawner alternatives share the same template
    // definitions; including them does not add another CON discovery pass.
    for(const auto& [name,vehicle]:models.spawnTemplates){(void)name;requireModel(vehicle);}
    for(const auto& [name,vehicle]:models.weaponTargets){(void)name;requireModel(vehicle);}
#ifdef OPENBF42_COMPONENT_TEST
    const bool levelAudit=std::getenv("OB42_LEVEL_AUDIT");
    if(levelAudit)needed.clear();
    for(const auto& [id,object]:objects)
        if((object.type=="firearms"||object.type=="handfirearms")&&
           (!levelAudit||object.source.rfind("bf1942/levels/",0)==0))needed.insert(id);
#endif
    // Kit projection contributes hand roots. Their own FireArms children
    // are independent triggers, not pickups or extra numbered weapon slots.
    std::map<std::string,std::vector<VehicleWeaponDefinition::ChildFirearm>> attached;
    for(const auto& id:needed){
        auto parent=objects.find(id);
        if(parent==objects.end()||parent->second.type!="handfirearms")continue;
        for(const auto& child:parent->second.children){
            auto it=objects.find(child.name);
            if(it==objects.end()||it->second.type!="firearms")continue;
            attached[id].push_back({child.name,placementTransform(child.position,child.rotation)});
            needed.insert(child.name);
        }
    }
    for(const auto& name:needed)try{if(invalid.count(name))throw std::runtime_error(invalid.at(name));auto w=weapon(objects.at(name),cameraShakeSupported,models.componentBinding);w.childEffects=effects(objects.at(name));
        if(auto it=attached.find(name);it!=attached.end())w.childFirearms=std::move(it->second);
        const auto& gun=objects.at(name);
        if(w.magazines==0&&w.weaponLink==-1&&!w.startUnloaded){
            // Win32 0x4d10d0 stores the count verbatim. With no linked or
            // initial magazine the constructor creates an empty container.
            out.consoleWarnings.push_back(origin(gun,"numofmag")+": "+name+": numOfMag 0 creates no active magazine");
        }
        for(auto& ik:w.skeletonIKDeclarations)if(ik.childIndex>=0){
            const auto& children=objects.at(name).children;
            require(size_t(ik.childIndex)<children.size(),"IK declaration child outside authored template");
            const auto& placement=children[size_t(ik.childIndex)];
            if(objects.at(name).childVariants.count(size_t(ik.childIndex)))continue;
            const auto& child=objects.at(placement.name);
            // EffectBundle::handleUpdate0x883f4 changes lifecycle/child
            // enablement, not its inherited child placement. Never project
            // an independently simulated anchor as a rigid attachment.
            if(child.type=="effectbundle"&&number(child.properties,"hasmobilephysics",0)==0&&
                number(child.properties,"sethasmobilephysics",0)==0)
                ik.rigidChildRelative=placementTransform(placement.position,placement.rotation,placement.scale);
        }
        if(auto primary=objects.find(w.projectile);primary!=objects.end()){
            const auto& target=primary->second;
            // initProjectilePool reads the target's lifetime distribution
            // for networked shots. A linked gun has no ProjectileTemplate
            // lifetime field. Report both ends without substituting its ammo.
            if((target.type=="handfirearms"||target.type=="firearms")&&
               !text(target.properties,"setnetworkableinfo").empty()){
                auto reason=origin(gun,"projectiletemplate")+": projectileTemplate "+target.authoredName+
                    " resolves to networked "+target.type+" at "+target.source+":"+std::to_string(target.sourceLine)+
                    " without a projectile lifetime";
                if(w.visibleDummy==w.projectile)reason+=". Also referenced by visibleDummyProjectileTemplate at "+
                    origin(gun,"visibledummyprojectiletemplate");
                throw std::runtime_error(reason);
            }
        }
        if(!w.visibleDummy.empty()&&!objects.count(w.visibleDummy)){
            // The vehicle graph also resolves this optional child by template.
            // A failed lookup creates no dummy; the actual firing template is
            // resolved independently below.
            out.consoleWarnings.push_back(origin(gun,"visibledummyprojectiletemplate")+": "+name+
                ": missing visible dummy template "+w.visibleDummy);
            w.visibleDummy.clear();
        }
        if(!w.visibleDummy.empty()){
            const auto& dummy=objects.at(w.visibleDummy);
            // Mounted static collision dummies are retained by the vehicle graph.
            // Do not silently substitute a simulated Projectile/Engine graph.
            const float collision=number(dummy.properties,"hascollisionphysics",0);
            require((dummy.type=="simpleobject"||dummy.type=="bundle")&&dummy.children.empty()&&(collision==0||collision==1)&&
                number(dummy.properties,"hasmobilephysics",0)==0&&
                (number(dummy.properties,"hasresponsephysics",0)==0||(collision==1&&dummy.type=="simpleobject"))&&
                number(dummy.properties,"haspointphysics",0)==0,
                "Unsupported visible projectile dummy lifecycle");
            w.visibleDummyModel=model(w.visibleDummy,false,collision==0);
        }
        // FireArms resolves primary, secondary and tracer separately. At
        // 0xe4e48..0xe4e98 each null manager result skips that reference.
        for(auto* target:{&w.projectile,&w.projectile2,&w.tracer}){
            if(target->empty()||objects.count(*target))continue;
            const auto* property=target==&w.projectile?"projectiletemplate":
                target==&w.projectile2?"projectile2template":"settracertemplate";
            out.consoleWarnings.push_back(origin(gun,property)+": "+name+": unresolved "+property+" "+*target);
            target->clear();
        }
        for(const auto& target:{w.projectile,w.tracer,w.projectile2})if(!target.empty()&&!out.projectiles.count(target)){const auto& source=objects.at(target);
            if(source.type=="playercontrolobject"){
                require(target==w.projectile&&(!w.handheld||(models.componentBinding&&
                    models.componentBinding(name.c_str(),target.c_str(),"itemvehicle"))),
                    "Unconnected secondary/handheld PCO weapon target "+target);
                const auto found=models.weaponTargets.find(target);
                require(found!=models.weaponTargets.end(),"Missing shared vehicle graph for PCO weapon target "+target);
                out.guidedTargets.emplace(target,found->second);w.guidedControlTarget=true;continue;
            }
            loadProjectile(target,source,w.magazineType);
        }
        for(const auto& target:{w.projectile,w.tracer,w.projectile2})if(!target.empty()&&out.projectiles.count(target)&&out.projectiles.at(target).networkableRegistered)
            require(w.magazineType==2||(w.magazineType==0&&w.magazines>0&&w.magazineSize>0),"Pooled timed projectile requires finite ordinary magazines");
        // The soldier caches the named medical template (Win32 0x4f609e).
        // An AI healing preference is separate from this identity. A resource
        // without an associated action keeps its magazine and does not heal.
        w.healingAction=w.handheld&&w.magazineType==1&&name=="medpack";
        // A kit can move an existing repair tool to another slot by copying
        // its HandFireArms declaration. Match its actual rig and tool model
        // against the active pack. A shared icon or AI preference is ambiguous.
        if(w.handheld&&w.magazineType==1&&!w.healingAction&&!w.repairAction){
            const auto& item=objects.at(name);
            const auto base=objects.find("repairpack");
            if(base!=objects.end()&&base->second.type=="handfirearms"&&
               !item.properties.count("projectiletemplate")&&!item.properties.count("projectile2template")){
                const auto& tool=base->second;
                const auto rig=text(item.properties,"createskeleton");
                if(!rig.empty()&&rig==text(tool.properties,"createskeleton")){
                    for(const auto& child:item.children){
                        if(child.name.empty()||!objects.count(child.name)||objects.at(child.name).type!="lodobject")continue;
                        if(std::any_of(tool.children.begin(),tool.children.end(),
                            [&](const auto& part){return part.name==child.name;})){
                            w.repairAction=true;
                            break;
                        }
                    }
                }
            }
        }
        if(w.handheld&&w.magazineType==1&&!w.healingAction&&!w.repairAction)
            out.consoleWarnings.push_back(w.source+": "+name+": resource has no named soldier action");
        out.weapons.emplace(name,std::move(w));
    }catch(const std::exception& e){out.issues.push_back(name+": "+e.what());}
#ifdef OPENBF42_COMPONENT_TEST
    for(const auto& [id,object]:objects)if(object.type=="projectile"&&!out.projectiles.count(id)&&
        (!levelAudit||object.source.rfind("bf1942/levels/",0)==0)){
        // A standalone spotter still has the type-2 camera lifecycle.
        try{loadProjectile(id,object,text(object.properties,"damagetype")=="3"?2:0);}
        catch(const std::exception& e){out.issues.push_back("projectile "+id+": "+e.what());}
    }
#endif
    if(remoteStations){
        // The server chooses the vehicles. Their guns can reference local bullets
        // that no player kit or map-placed vehicle brought into the render cache.
        // Project those references from the same active mod declaration table.
        std::set<std::string> localTargets;
        for(const auto& [name,gun]:objects){
            if(gun.type!="firearms")continue;
            auto bullet=text(gun.properties,"projectiletemplate");
            if(!bullet.empty())localTargets.insert(bullet);
            std::istringstream tracer(text(gun.properties,"settracertemplate"));
            if(tracer>>bullet)localTargets.insert(canonical(bullet));
        }
        for(const auto& target:localTargets){
            auto it=objects.find(target);
            if(it==objects.end()||it->second.type!="projectile"||out.projectiles.count(target))continue;
            const auto& properties=it->second.properties;
            if(!text(properties,properties.count("setnetworkableinfo")?"setnetworkableinfo":"networkableinfo").empty())continue;
            try{loadProjectile(target,it->second,0);}
            catch(const std::exception& e){out.issues.push_back(target+": "+e.what());}
        }
    }
    const auto mountFile=assets.levelPrefix()+"/openbf42/ceweaponmounts.con";
    if(assets.contains(mountFile)){
        out.eagleRocketSmoke=assets.contains(assets.levelPrefix()+"/openbf42/cetrail_smoke.dds");
        out.eagleBlastPresentation=assets.contains(assets.levelPrefix()+"/openbf42/ceblast_smoke.dds")&&
            assets.contains(assets.levelPrefix()+"/openbf42/ceblast_flash.dds");
        const std::map<std::string,EagleMountKind> kinds{{"cargun",EagleMountKind::CarGun},{"stationaryaa",EagleMountKind::StationaryAA},{"scoutgun",EagleMountKind::ScoutGun},
            {"scoutbomb",EagleMountKind::ScoutBomb},{"bombergun",EagleMountKind::BomberGun},{"bomberbomb",EagleMountKind::BomberBomb},{"planegun",EagleMountKind::RearGun},{"helirocket",EagleMountKind::HeliRocket}};
        std::istringstream lines(assets.text(mountFile));
        for(std::string row;std::getline(lines,row);){
            std::istringstream fields(row);std::string root,mount,type,extra;EagleWeaponMount profile{};
            if(!(fields>>root))continue;
            require(bool(fields>>mount>>type>>profile.speed>>profile.interval>>profile.damage)&&!(fields>>extra)&&
                    kinds.count(type)&&std::isfinite(profile.speed)&&profile.speed>0&&profile.interval>0&&profile.damage>=0,
                    "Invalid imported mounted weapon in "+mountFile);
            auto found=out.weapons.find(canonical(mount));
            if(found==out.weapons.end())continue; // This catalog can be the soldier-only projection.
            require(!found->second.eagleMount,"Duplicate imported mounted weapon");
            profile.kind=kinds.at(type);
            found->second.eagleMount=profile;
            const auto flash=canonical(mount)+"flash";
            if(objects.count(flash))found->second.visibleDummyModel=model(flash,false);
            out.projectiles.at(found->second.projectile).eagleWeapon=profile;
        }
    }
    return out;
}
std::deque<int> originalFirearmMagazines(const VehicleWeaponDefinition& d,int weaponLink){
    if(weaponLink!=-1)return {-1};
    if(d.magazines==-1)return {d.magazineSize};
    std::deque<int> magazines;
    if(d.startUnloaded)magazines.push_back(0);
    if(d.magazines>0)magazines.insert(magazines.end(),size_t(d.magazines),d.magazineSize);
    return magazines;
}
uint32_t originalFirearmTracerInterval(const VehicleWeaponDefinition& d,ParticleRandom& random){
    float value=random.sample(d.tracerInterval);
    if(!d.muzzles.empty())value*=float(d.muzzles.size());
    // __cvt_fp2unsigned at 0x7a4420, after the single-precision multiply.
    if(value<0)return 0;
    if(!(double(value)<4294967296.0))return UINT32_MAX;
    return uint32_t(value);
}
uint32_t VehicleWeaponState::nextTracerInterval(){return originalFirearmTracerInterval(definition_,sharedRandom_?*sharedRandom_:random_);}
VehicleWeaponState::VehicleWeaponState(VehicleWeaponDefinition d,uint32_t seed,ParticleRandom* sharedRandom,std::optional<uint32_t> constructedTracerCountdown):definition_(std::move(d)),random_(seed),sharedRandom_(sharedRandom){
    require(definition_.roundsPerSecond>0,"Invalid vehicle firing interval");
    require(validMagazineCount(definition_),"Invalid vehicle magazine count");
    require(definition_.magazineSize>0||definition_.magazineSize==-1||definition_.emptyItem,"Invalid vehicle magazine size");
    // Constructor 0xe4cb0..0xe4d8c creates one active magazine for an
    // unlimited count; finite startUnloaded prepends an extra empty magazine.
    magazines_=originalFirearmMagazines(definition_,definition_.handheld?-1:definition_.weaponLink);
    refillSoundAmmo_=totalAmmo(); // Constructor0xe4da4..e4db8.
    fireDelayRemaining_=definition_.fireDelay;
    // createAllDummyProjectiles0xea3cc: all dummy children start rendered.
    if(!definition_.visibleDummy.empty()){
        dummyVisible_.assign(std::max<size_t>(definition_.muzzles.size(),1),true);
        dummyDisabled_.assign(dummyVisible_.size(),false);
    }
    tracerCountdown_=constructedTracerCountdown?*constructedTracerCountdown:nextTracerInterval();updateInputDeviation();
}
V3 VehicleWeaponState::aiProjectileOrigin() const {
    const auto& barrels=definition_.muzzles;
    if(barrels.size()==1||(definition_.asynchronous&&!barrels.empty()))
        return definition_.projectilePosition*barrels.at(activeBarrel_).position;
    return definition_.projectilePosition;
}
void VehicleWeaponState::updateInputDeviation(){
    // 0xeb648..0xeb67c; the AI term is consumed once by input processing.
    fireDeviation_-=definition_.fireDeviationDecrease;if(fireDeviation_<0)fireDeviation_=0;
    deviation_=aiDeviation_+(definition_.minimumDeviation+fireDeviation_);aiDeviation_=0;
}
void VehicleWeaponState::setAiDeviation(float value,const std::function<void()>& updateDeviation){
    require(std::isfinite(value),"Nonfinite original AI weapon deviation");aiDeviation_=value;
    if(updateDeviation)updateDeviation();else updateInputDeviation();aiDeviation_=value;
}
int VehicleWeaponState::totalAmmo() const {
    if(definition_.magazines==-1||ammo()==-1)return -1;
    int total=0;for(int rounds:rounds())total+=rounds;return total;
}
bool VehicleWeaponState::spendLooseRound(){
    if(rounds().empty()||rounds().front()<=0)return false;
    --rounds().front();return true;
}
bool VehicleWeaponState::giveLooseRounds(unsigned amount,unsigned maximum){
    if(!amount||rounds().size()!=1||definition_.magazines!=1||ammo()<0)return false;
    const unsigned limit=std::min(maximum,unsigned(definition_.magazineSize));
    const unsigned current=unsigned(ammo());
    if(current>=limit)return false;
    rounds().front()+=int(std::min(amount,limit-current));
    return true;
}
unsigned VehicleWeaponState::reloadAmmo(unsigned amount,const std::function<void()>& forwardReloadMessage,const std::function<void()>& refillSound) {
    // 0xeb224..0xeb610. PPC integer additions wrap before signed comparison.
    // Keeping the bits explicit avoids undefined native signed overflow.
    auto add=[](int32_t rounds,unsigned extra) {
        uint32_t bits=uint32_t(rounds)+uint32_t(extra);int32_t value;
        std::memcpy(&value,&bits,sizeof value);return value;
    };
    const int size=definition_.magazineSize,count=definition_.magazines;
    if(size==0||size==-1||count==-1)return amount;
    if(amount) {
        if(count==1) {
            if(rounds().empty())rounds().push_back(0);
            rounds().front()=add(rounds().front(),amount);
            if(rounds().front()>size){amount=unsigned(rounds().front()-size);rounds().front()=size;}
            else amount=0;
        } else if(definition_.discardPartialMagazine) {
            if(rounds().size()<unsigned(count)) {
                reserveReloadRounds_=add(reserveReloadRounds_,amount);
                while(rounds().size()<unsigned(count)&&reserveReloadRounds_>=size) {
                    rounds().push_back(size);reserveReloadRounds_-=size;
                }
                if(rounds().size()==unsigned(count)){amount=unsigned(reserveReloadRounds_);reserveReloadRounds_=0;}
                else amount=0;
            }
        } else {
            for(int index=0;index<count;++index) {
                if(size_t(index)==rounds().size())rounds().push_back(0);
                if(index==0||rounds()[index]==size)continue;
                rounds()[index]=add(rounds()[index],amount);
                if(rounds()[index]<=size){amount=0;break;}
                amount=unsigned(rounds()[index]-size);rounds()[index]=size;
                if(!amount)break;
            }
        }
        // Original checks reload and fire clocks here, not the eject clock;
        // the forwarded message itself supplies the remaining reload gates.
        if(definition_.autoReload&&reloadRemaining_<=0&&fireRemaining_<=0&&ammo()==0&&rounds().size()>1) {
            if(forwardReloadMessage)forwardReloadMessage();
            else {require(!definition_.handheld,"Handheld ammo refill needs parent reload-message dispatch");reload(false);}
        }
    }
    // Virtual+16c is checkIfToTriggerRefillSound (not merely a cache refresh).
    // Cache changes only on an increase, even when no player/sound is present.
    const int total=totalAmmo();if(total>refillSoundAmmo_){if(refillSound)refillSound();refillSoundAmmo_=total;}
    return amount;
}
bool VehicleWeaponState::reload(bool localHumanPlayer,const std::function<void()>& reloadStarted){
    // handleMessage(9) 0xe797c..0xe7a84, then Reload 0xe7c18.
    localHumanMessage_=localHumanPlayer;
    if(reloadRemaining_>0||ejectRemaining_>0||fireRemaining_>0||definition_.magazineType==1)return false;
    if(ammo()==definition_.magazineSize||(rounds().size()<2&&definition_.magazines!=-1)||totalAmmo()==0)return false;
    if(definition_.reloadOnlyWhenEmpty&&ammo()>0)return false;
    reloadRemaining_=definition_.reloadTime;++reloadSerial_;if(reloadStarted)reloadStarted();return true;
}
bool VehicleWeaponState::ejectClip(){
    localHumanMessage_=false; // Normal update forwards message8 with no player.
    if(ejectRemaining_>0||fireRemaining_>0)return false;
    ejectRemaining_=definition_.ejectClipTime;clipCanEject_=false;return true;
}
void VehicleWeaponState::finishFiring(const std::function<void()>& destroyVehicle){
    const bool consumedPositiveAmmo=ammo()>0;
    if(consumedPositiveAmmo){unsigned count=!definition_.asynchronous&&!definition_.blastAmmoCount?std::max<size_t>(definition_.muzzles.size(),1):1;rounds().front()=std::max(0,ammo()-int(count));refillSoundAmmo_=std::max(0,refillSoundAmmo_-int(count));}
    // FireFinished0xe6228..e6390: after positive-ammo subtraction, the
    // retained total0x2a0 reaching zero requests lethal root-PCO damage.
    if(consumedPositiveAmmo&&definition_.destroyVehicleWhenNoAmmo&&refillSoundAmmo_==0&&destroyVehicle)destroyVehicle();
    firedPending_=false;fireRemaining_=0;
    // 0xe63a8..e6448: disable every dummy, preserving each render bit.
    // Ordinary single-barrel dummies instead regain their render bit here.
    if(definition_.disableWhenFired)std::fill(dummyDisabled_.begin(),dummyDisabled_.end(),true);
    else if(definition_.muzzles.size()<2)std::fill(dummyVisible_.begin(),dummyVisible_.end(),true);
    if(definition_.velocityDependentOnHeat){heat_=0;receivedFire_=false;}
}
bool VehicleWeaponState::recordFireMessage(bool alternate){
    (alternate?lastAltTime_:lastFireTime_)=inputTime_;
    return !(alternate?altLatch_:fireLatch_);
}
void VehicleWeaponState::enableMessageLatches(){
    fireLatch_=definition_.fireOnce;altLatch_=definition_.altFireOnce;
    if(fireLatch_)lastFireTime_=inputTime_;
    if(altLatch_)lastAltTime_=inputTime_;
}
bool VehicleWeaponState::updateMessageLatches(){
    const bool previous=fireLatch_;
    if(definition_.fireOnce)fireLatch_=inputTime_==lastFireTime_;
    if(definition_.altFireOnce)altLatch_=inputTime_==lastAltTime_;
    return previous&&!fireLatch_;
}
void VehicleWeaponState::update(float dt,float fps,const std::function<void()>& forwardEjectMessage,const VehicleWeaponUpdateCallbacks* callbacks){require(std::isfinite(dt)&&dt>=0&&std::isfinite(fps)&&fps>0,"Invalid vehicle weapon timestep");
    if(updateMessageLatches()&&callbacks&&callbacks->primaryReleased)callbacks->primaryReleased();
    // Reload expiry precedes firing expiry and leaves its negative remainder.
    // ReloadFinished discards (default) or rotates the existing magazine;
    // it never pools rounds from multiple clips.
    if(reloadRemaining_>0){reloadRemaining_-=dt;if(reloadRemaining_<=0){
        // ReloadFinished0xe7da0..e7e0c restores every dummy before clip changes.
        std::fill(dummyVisible_.begin(),dummyVisible_.end(),true);
        if(definition_.disableWhenFired)std::fill(dummyDisabled_.begin(),dummyDisabled_.end(),false);
        if(definition_.magazines==-1)rounds().front()=definition_.magazineSize;
        else if(rounds().size()>1){int old=rounds().front();rounds().pop_front();if(!definition_.discardPartialMagazine&&old!=0)rounds().push_back(old);}
        if(ammo()>0)clipCanEject_=true; // ReloadFinished0xe7f28..e7f44.
    }}
    // Eject countdown precedes firing expiry, and clamps to exactly zero.
    if(ejectRemaining_>0)ejectRemaining_=std::max(0.f,ejectRemaining_-dt);
    if(fireRemaining_>0){fireRemaining_-=dt;if(fireRemaining_<=0)finishFiring(callbacks?callbacks->destroyVehicleWhenNoAmmo:std::function<void()>{});}
    if(overheatRemaining_>0)overheatRemaining_-=dt;
    // 0xe6980..e6988 advances after the ordinary firing/reload clocks.
    inputTime_+=dt;
    // 0xe698c..e6a80: local human messages arm this request. The remote
    // replication flag+2a5 is outside the currently admitted native branch.
    if(localHumanMessage_&&definition_.ejectClipTime>0&&clipCanEject_&&ejectRemaining_<=0&&fireRemaining_<=0&&ammo()<1){
        require(bool(forwardEjectMessage),"Original clip-ejection message needs parent dispatch");forwardEjectMessage();
    }
    if(definition_.autoReload&&ejectRemaining_<=0&&reloadRemaining_<=0&&fireRemaining_<=0&&ammo()==0) {
        if(callbacks&&callbacks->forwardReloadMessage)callbacks->forwardReloadMessage();
        else reload(false,callbacks?callbacks->reloadStarted:std::function<void()>{});
    }
    // 0xe6bc0..0xe6c04: a dormant delay never ticks. Expiry calls Fire
    // directly with the retained player, then clears pending after return.
    if(delayedFire_&&fireDelayRemaining_>0){
        fireDelayRemaining_-=dt;
        if(fireDelayRemaining_<=0){
            require(callbacks&&callbacks->fire,"Delayed weapon fire needs current launch context");
            callbacks->fire(false);delayedFire_=false;
        }
    }
    // Hide expiry follows delayed Fire, so a newly assigned hide timer DOES
    // lose this same update's dt. The final delayed round finishes early.
    if(hideRemaining_>0){
        hideRemaining_-=dt;
        if(hideRemaining_<=0){
            hideRemaining_=0;
            if(definition_.fireDelay>0&&ammo()==1){
                finishFiring(callbacks?callbacks->destroyVehicleWhenNoAmmo:std::function<void()>{});
                // 0xe6cf0..e6d28 / 0xe6ddc..e6e14 only select when the
                // immediate parent is a BFSoldier. Standalone and mounted
                // FireArms still consume their final delayed round here.
                if(callbacks&&callbacks->selectBestLoadedWeapon)callbacks->selectBestLoadedWeapon();
            }
        }
    }
    // FireArms::update 0xe6e18 (Win32 0x53e649) calls Fire with a
    // null player after the normal delay/hide clocks. Input messages still
    // update latches, but must not generate a second shot in the same tick.
    if(definition_.autoFire&&reloadRemaining_<=0&&overheatRemaining_<=0&&fireRemaining_<=0&&
       !delayedFire_&&ammo()!=0){
        require(callbacks&&callbacks->fire,"Automatic fire needs the current world launch context");
        callbacks->fire(false);
    }
    // FireArms ordinary local recoil 0xe6f0c..0xe7190. The render frame does
    // not own this timer, and duration is the retail 3.14f, not mathematical pi.
    recoilSine_=0;
    if(definition_.recoilSpeed<=0)recoilRemaining_=0;
    else if(recoilRemaining_>0){float phase=std::clamp(recoilRemaining_*definition_.recoilSpeed,-1000.f,1000.f);recoilSine_=float(std::sin(double(phase)));recoilRemaining_-=dt;}
    if(definition_.velocityDependentOnHeat){
        // 0xe7194..0xe7288: strength changes once per ordinary update,
        // independent of dt. The release Fire call precedes soldier animation.
        if(!delayedFire_&&fireRemaining_<=0&&reloadRemaining_<=0){
            if(receivedFire_){heat_=std::min(1.f,heat_+definition_.heatPerFire);receivedFire_=false;}
            else if(heat_>.009999999776482582f){
                require(callbacks&&callbacks->fire,"Released weapon fire needs current launch context");
                callbacks->fire(true);
            }
        }
    }else if(fireRemaining_<=0&&overheatRemaining_<=0)heat_=std::max(0.f,heat_-definition_.coolingPerSecond/fps);
}
std::vector<VehicleWeaponShot> VehicleWeaponState::trigger(bool held,const M4& world,V3 rootSpeed,float gravity,float fps,const VehicleWeaponFireContext* context){std::vector<VehicleWeaponShot> out;
    if(!held)return out;
    return triggerMessage(definition_.input=="c_pialtfire",world,rootSpeed,gravity,fps,context);
}
std::vector<VehicleWeaponShot> VehicleWeaponState::triggerMessage(bool alternate,const M4& world,V3 rootSpeed,float gravity,float fps,const VehicleWeaponFireContext* context){std::vector<VehicleWeaponShot> out;
    localHumanMessage_=context&&context->localHumanPlayer;
    if(!recordFireMessage(alternate)||alternate!=(definition_.input=="c_pialtfire")||overheatRemaining_>0||reloadRemaining_>0)return out;
    if(definition_.velocityDependentOnHeat){heat_=1;receivedFire_=true;}
    if(fireRemaining_>0||definition_.autoFire)return out;
    return fire(world,rootSpeed,gravity,fps,context);
}
std::vector<VehicleWeaponShot> VehicleWeaponState::fireFromUpdate(const M4& world,V3 speed,float gravity,float fps,const VehicleWeaponFireContext* context){
    require(fakeFire_||deviation_<=.009999999776482582f||context,"Weapon dispersion requires the current original input index");
    VehicleWeaponFireContext retained=context?*context:VehicleWeaponFireContext{};retained.localHumanPlayer=deferredLocalHuman_;
    return fire(world,speed,gravity,fps,&retained);
}
std::vector<VehicleWeaponShot> VehicleWeaponState::fire(const M4& world,V3 rootSpeed,float gravity,float fps,const VehicleWeaponFireContext* context){std::vector<VehicleWeaponShot> out;
    localHumanMessage_=context&&context->localHumanPlayer;receivedFire_=false;
    if(heat_>=1&&!definition_.velocityDependentOnHeat){if(overheatRemaining_<=0)overheatRemaining_=definition_.overheatDelay;return out;}
    if(fireDelayRemaining_>0){delayedFire_=true;deferredLocalHuman_=context&&context->localHumanPlayer;return out;}
    fireDelayRemaining_=definition_.fireDelay;deferredLocalHuman_=false;
    if(ammo()>0||ammo()==-1)++fireSerial_;
    if(definition_.magazineType==2){
        if(context&&context->localHumanPlayer){
            require(bool(context->placeScoutCamera),"Original spotting fire requires the player's query/lifecycle context");
            context->placeScoutCamera();
        }
        return out;
    }
    // 0xe8258..e8264: a null resolved projectile skips projectile work,
    // firing countdown, recoil, deviation and heat. Fire's sound dispatch
    // above still occurs; there is no invented one-second detonator cooldown.
    if(definition_.projectile.empty())return out;
    hideRemaining_=definition_.hideDuringFireTime;
    if(ammo()<=0&&ammo()!=-1){if(definition_.autoReload){
        if(context&&context->forwardReloadMessage)context->forwardReloadMessage();
        else reload(false,context?context->reloadStarted:std::function<void()>{});
    }return out;}require(std::isfinite(fps)&&fps>0,"Invalid firing simulation rate");
    fireCallbacks_.erase(std::remove_if(fireCallbacks_.begin(),fireCallbacks_.end(),[](const auto& c){return c.expired();}),fireCallbacks_.end());
    require(fakeFire_||fireCallbacks_.empty()||(context&&context->realizeProjectiles),"AI Fire callback requires synchronous original projectile/effect realization");
    require(fakeFire_||deviation_<=.009999999776482582f||context,"Weapon dispersion requires the current original input index");
    require(!definition_.fireInCameraDof||(context&&context->cameraObjectWorld),"Camera-directed player fire requires the camera object's absolute transform");
    if(!definition_.fireCameraShakeState.empty()){
        require(context&&context->beforeProjectiles,"Weapon camera shake requires the original player/camera dispatch context");
        context->beforeProjectiles(definition_.fireCameraShakeState);
    }
    const M4& launchWorld=definition_.fireInCameraDof?*context->cameraObjectWorld:world;
    // e8570..e857c: local model recoil starts before the fake-fire gate and
    // projectile callbacks. Zero authored speed retains IEEE infinity here;
    // the ordinary update's nonpositive-speed branch clears it before use.
    recoilRemaining_=3.140000104904175f/definition_.recoilSpeed;
    // Fire0xe8580..e878c skips only the barrel/projectile branch when
    // +0x29d is set. In particular, it still invokes the real AI listeners
    // and completes the original timer/ammunition/heat/deviation path below.
    if(!fakeFire_){
    unsigned count=std::max<size_t>(definition_.muzzles.size(),1);if(definition_.asynchronous)count=1;else if(!definition_.blastAmmoCount&&ammo()!=-1)count=std::min(count,unsigned(ammo()));
    std::vector<VehicleWeaponShot> immediate;
    for(unsigned n=0;n<count;++n){int barrel=definition_.muzzles.empty()?-1:int(definition_.asynchronous?activeBarrel_:n);VehicleWeaponShot shot;shot.weapon=definition_.name;shot.projectile=definition_.projectile;shot.barrel=barrel;
        shot.damageTemplate=context&&context->projectileSourceTemplate?*context->projectileSourceTemplate:definition_.authoredName;
        // fireBarrel0xe9a40: a no-muzzle shot (-1) uses dummy zero.
        M4 basis=launchWorld;V3 offset=definition_.projectilePosition;if(barrel>=0){const auto& muzzle=definition_.muzzles.at(size_t(barrel));basis=originalMatrixMultiply(placementTransform(V3{0,0,0},muzzle.rotation),launchWorld);offset+=muzzle.position;
            shot.barrelEffect=definition_.barrelEffect;shot.barrelWorld=originalMatrixMultiply(placementTransform(muzzle.position,V3{0,0,0}),world);}
        if(context&&context->startBarrelEffect&&!shot.barrelEffect.empty())context->startBarrelEffect(shot);
        const size_t dummy=barrel<0?0:size_t(barrel);if(dummy<dummyVisible_.size())dummyVisible_[dummy]=false;
        shot.world=basis;
        // fireBarrel 0xe98c8..0xe99f4 deliberately differs from the shared
        // Mat4 point transform: t + z + y + x, with separate fmuls/fadds.
        for(unsigned axis=0;axis<3;++axis){float z=basis.columns[2][axis]*offset.z;float y=basis.columns[1][axis]*offset.y;float x=basis.columns[0][axis]*offset.x;float p=basis.columns[3][axis]+z;p+=y;shot.world.columns[3][axis]=p+x;}
        shot.guidedControl=definition_.guidedControlTarget;
        // fireBarrel0xe9aa4..e9bdc branches to the PCO factory before ordinary
        // Projectile creation/velocity/tracer work. PCO::enter supplies ForwardMod.
        if(!shot.guidedControl){
            shot.velocity=originalWeaponLaunchVelocity(basis,definition_.velocity,deviation_,context?context->inputIndex:0,barrel,definition_.velocityDependentOnHeat?heat_:1.f);
            shot.angularVelocity=originalTransformDirection(basis,definition_.rotationalSpeed);
            if(definition_.addRootSpeed){shot.velocity+=rootSpeed;shot.velocity.y=std::fma(-(2.f/fps),gravity,shot.velocity.y);}
            if(!definition_.tracer.empty()){unsigned barrels=unsigned(definition_.muzzles.size());if(tracerCountdown_>barrels)--tracerCountdown_;else{shot.projectile=definition_.tracer;shot.tracer=true;if(tracerCountdown_<2)tracerCountdown_=nextTracerInterval();else --tracerCountdown_;}}
        }
        // fireBarrel activates each projectile before the next barrel checks
        // its tracer countdown. Both operations can advance the world's Rand.
        if(count>1&&context&&context->realizeProjectiles){
            immediate.push_back(std::move(shot));
            context->realizeProjectiles(immediate);
            shot=std::move(immediate.front());immediate.clear();
            shot.realized=true;
        }
        out.push_back(std::move(shot));
    }
    if(count==1&&context&&context->realizeProjectiles){
        context->realizeProjectiles(out);out.front().realized=true;
    }
    if(definition_.asynchronous&&!definition_.muzzles.empty())activeBarrel_=(activeBarrel_+1)%definition_.muzzles.size();
    }
    fireRemaining_=1.f/definition_.roundsPerSecond;firedPending_=true;
    if(!definition_.asynchronous&&context&&context->fireChildren)context->fireChildren();
    // Fire0xe883c..e8870 follows fireBarrel and child muzzle dispatch. The
    // original AI callback only samples IAITimer; no synthetic fire-serial poll.
    for(const auto& weak:fireCallbacks_)if(auto callback=weak.lock())(*callback)();
    if(context&&context->applyFiringAcceleration)context->applyFiringAcceleration();
    fireDeviation_+=definition_.fireDeviationIncrease;if(fireDeviation_>definition_.maximumFireDeviation)fireDeviation_=definition_.maximumFireDeviation;
    if(definition_.velocityDependentOnHeat)heat_=0;else heat_+=definition_.heatPerFire;
    if(context&&context->calculateSoldierRecoil)context->calculateSoldierRecoil();
    return out;
}
VehicleWeaponState::FireCallback VehicleWeaponState::addFireCallback(std::function<void()> callback){
    require(bool(callback),"Empty original Fire callback");auto token=std::make_shared<std::function<void()>>(std::move(callback));fireCallbacks_.push_back(token);return token;
}
M4 VehicleWeaponState::recoilTransform(M4 current,V3 rest) const {
    if(definition_.recoilSpeed<=0)return current;
    for(unsigned axis=0;axis<3;++axis){float offset=current.columns[2][axis]*definition_.recoilSize;offset*=.05000000074505806f;offset*=-.5f;offset*=recoilSine_;current.columns[3][axis]=rest[axis]+offset;}
    return current;
}
V3 originalWeaponFiringAcceleration(const VehicleWeaponDefinition& d,const M4& world){
    return d.firingAcceleration>0?(-world.columns[2].xyz)*d.firingAcceleration:V3{0,0,0};
}
V3 originalWeaponLaunchVelocity(const M4& basis,float speed,float deviation,uint32_t inputIndex,int barrel,float forwardStrength){
    // 0xe950c..0xe9544 scales forward velocity after basis*speed; later
    // dispersion offsets retain the authored unscaled speed.
    V3 velocity=basis.columns[2].xyz*speed;velocity*=forwardStrength;if(deviation<=.009999999776482582f)return velocity;
    // This constexpr recipe reproduces every word of the retail seed table at
    // 0x8fc610 (verified against all1024 entries), plus its zero padding word.
    // It does not replace the distinct Random::getUniform algorithm below.
    static constexpr auto seeds=[] {std::array<uint32_t,1025> result{};uint32_t state=1;
        for(size_t i=0;i<1024;++i){state=state*214013u+2531011u;result[i]=(state>>16)&32767u;}return result;}();
    uint32_t first=(inputIndex+uint32_t(barrel))&1023u,second=first+512u;
    if(second>1024u)second-=1024u; // 0xe9658..0xe966c is strictly >, not >=.
    auto sample=[&](uint32_t index){ParticleRandom random((index+seeds[index])&0x7fffffffu);
        float minimum=-deviation;float width=deviation-minimum;return std::fma(width,random.uniform(),minimum);};
    float vertical=sample(first),horizontal=sample(second),scale=speed/100.f;
    // 0xe9754..0xe97dc uses fmuls/fadds here, never normalizes the result.
    for(unsigned axis=0;axis<3;++axis){float up=basis.columns[1][axis]*scale;up*=vertical;
        float right=basis.columns[0][axis]*scale;right*=horizontal;velocity[axis]+=up;velocity[axis]+=right;}
    return velocity;
}
float originalProjectileDamage(const VehicleProjectileDefinition& d,const DamageMaterials& materials,V3 start,V3 point,std::optional<uint32_t> fallback){auto cached=materials.materials.find(uint32_t(d.material));float damage=cached!=materials.materials.end()?cached->second.damage:materials.damageFor(fallback.value_or(uint32_t(d.material)));
    if(d.minimumDamage<1&&d.startLoseDamage>0){auto delta=point-start;float distance=float(std::sqrt(double(std::fma(delta.z,delta.z,std::fma(delta.x,delta.x,delta.y*delta.y)))));
        if(distance>d.startLoseDamage){if(distance>d.distanceToMinimumDamage)damage*=d.minimumDamage;else {float fraction=(d.distanceToMinimumDamage-distance)/(d.distanceToMinimumDamage-d.startLoseDamage);damage*=std::fma(1.f-d.minimumDamage,fraction,d.minimumDamage);}}}
    return damage;
}
VehicleProjectileCollisionAction originalProjectileCollision(const VehicleProjectileDefinition& d,bool active,bool objectHit,bool soldierHit,bool soldierImmune,int material){
    if(!active)return {false,false,true};if(!objectHit&&material==1&&!d.detonateOnWater)return {};if(soldierHit&&soldierImmune)return {};
    // Win32 0x542c00 attaches to the first object hit before testing
    // dieAtObjectHit. A terrain impact retains dieAfterColl/hasCollisionEffect.
    if(d.sticky&&objectHit){
        require(!d.pointPhysics&&d.onTimeEffect,"Invalid sticky projectile contact lifecycle");
        return {true,false,false};
    }
    bool reset=(objectHit&&d.dieAtObjectHit)||d.dieAfterCollision||d.collisionEffect;
    return {true,reset,!soldierHit&&(material!=1||reset)};
}
std::optional<CollisionCandidateRequest> originalProjectileProximityRequest(const VehicleProjectileDefinition& d,
    V3 position,double now,float activated,uint32_t mask,bool ended){
    // 0x15be88..0x15bea0 and 0x15bf9c..0x15bfcc. Equality at the
    // primer deadline does not arm it; this is not the message timer.
    if((mask&4)||ended||d.explodeNearEnemyDistance<=0||now-double(activated)<=double(d.proximityFusePrimer))return {};
    return CollisionCandidateRequest{CollisionCandidateRequest::Kind::Sphere,position,V3{0,0,0},d.explodeNearEnemyDistance,0x02000000};
}
bool originalProjectileProximityTarget(const VehicleProjectileDefinition& d,V3 position,float mass,float immersion,
    const VehicleProjectileProximityTarget& target){
    // ObjectFlagPredicator and 0x15c0f4..0x15c148. Armor presence is the
    // requirement; destroyed/disabled/friendly status is not tested here.
    if(!(target.flags&0x02000000)||!target.hasArmor||target.soldier||!target.hasPhysics)return false;
    if(immersion==0){
        // PPC dot order is fmuls(Y,Y), fmadds(X,X), fmadds(Z,Z).
        if(target.mass<=mass||target.mass>100000.f)return false;
        V3 delta=target.position-position;
        float distance=std::fma(delta.z,delta.z,std::fma(delta.x,delta.x,delta.y*delta.y));
        float radius=d.explodeNearEnemyDistance*d.explodeNearEnemyDistance;
        if(distance>radius)return false;
        const auto speed=target.velocity;
        return std::fma(speed.z,speed.z,std::fma(speed.x,speed.x,speed.y*speed.y))>=6.25f;
    }
    // The underwater branch deliberately has no narrow XYZ distance or
    // velocity test: only the earlier grid sphere and this vertical distance.
    if(target.mass<50000.f)return false;
    float vertical=position.y-target.position.y;
    return float(std::fabs(double(vertical)))<=d.explodeNearEnemyDistance;
}
VehicleProjectileMessageAction originalProjectileMessage(const VehicleProjectileDefinition& d,uint32_t message,bool ended){
    if(message==0x18)return VehicleProjectileMessageAction::Reset;
    if(ended||message!=0x16)return VehicleProjectileMessageAction::None;
    return d.onTimeEffect?VehicleProjectileMessageAction::Detonate:VehicleProjectileMessageAction::Reset;
}
VehicleProjectileEndEffectPlan originalUnattachedProjectileEndEffect(const VehicleProjectileDefinition& d,
    const DamageMaterials& materials,V3 position){
    VehicleProjectileEndEffectPlan out;out.effect=d.endEffect;out.position=position;
    // 0x15cbdc..0x15cd00. Unlike the collision branch, the ordinary
    // end effect handles type4 as well as type1 and uses the current position.
    if(d.damageType==1||d.damageType==4){ExplosionParameters blast;
        blast.position=position;blast.radius=d.radius;blast.damage=materials.damageFor(uint32_t(d.secondaryMaterial));
        blast.force=d.force;blast.yModifier=d.yModifier;out.blast=blast;out.blastMaterial=uint32_t(d.secondaryMaterial);
    }
    return out;
}
void originalPointProjectileStep(PositionalPhysics& body,const VehicleProjectileDefinition& d,float dt,float gravity){
    require(d.pointPhysics&&d.drag==0,"Nonzero-drag or geometry projectile requires original full physics graph");
    originalPointPhysicsStep(body,dt,gravity,d.gravityModifier);
}
VehicleTracerScale originalProjectileTracerScale(const VehicleProjectileDefinition& d,V3 velocity,double now,float activated){
    if(d.tracerScale<=0)return {};
    float squared=std::fma(velocity.z,velocity.z,std::fma(velocity.x,velocity.x,velocity.y*velocity.y));
    float speed=float(std::sqrt(double(squared))),maximum=speed/d.tracerScale;
    double distance=double(speed)*(now-double(activated));float length=float(20.0*distance);
    bool finished=length>maximum;if(finished)length=maximum;
    return {V3{10,10,length},finished};
}
}
