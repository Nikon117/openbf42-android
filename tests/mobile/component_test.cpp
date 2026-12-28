// SPDX-License-Identifier: GPL-3.0-or-later
// Android diagnostic executable, never linked into the client.
#include "front.hpp"
#include "player_score.hpp"
#include "vehicle_audit.hpp"
#include "conquest.hpp"
#include "soldier_lifecycle.hpp"
#include "vehicle_projectile_world.hpp"
#include "soldier_kit_geometry.hpp"
#include "ai_object_declarations.hpp"
#include "ai/decision/ai_bot_decisions.hpp"
#include "ai_soldier_armament_runtime.hpp"
#include "ai_pathfinding_setup.hpp"
#include "ai_path_geometry.hpp"
#include <iostream>
using namespace mobile;
static void checkMobileMap(Vfs& files,const VehicleModels& models,const Terrain& terrain,size_t index){
    auto scene=Scene::load(files,files.levelPrefix(),&terrain);
    AiPathfindingSetup nav(files,files.levelPrefix(),AiWorldMapSettings{terrain.worldSize,terrain.worldSize});
    AiAStarPool pool({[]{return 1u;},[]{return .5f;}});
    nav.bindAStarResources(pool);nav.mapSource(terrain,scene);
    AiStartupConsole console([&](const auto& path)->std::optional<std::string>{
        if(!files.contains(path))return {};return files.text(path);
    },[&](const auto& cmd){return nav.dispatch(cmd);});
    console.relativePaths=true;
    demand(console.run({files.levelPrefix()+"/aipathfinding.con",{"host"}})&&nav.loaded(),"Navigation script failed");
    const auto count=nav.vehicles().size();
    demand(index>=count&&count>0,"Expected a supplemental vehicle type");
    AiTemplateRegistry objects;AiWeaponTemplateRegistry weapons;
    loadAiObjectDeclarations(files,objects,&weapons);
    const auto original=nav.localVehicle(0);
    nav.supplyMobileMaps(models,objects);
    demand(nav.hasVehicle(index)&&nav.isVehicleUsed(int(index)),"Missing supplemental Mobile grid");
    const auto vehicle=nav.localVehicle(index);
    nav.supplyMobileMaps(models,objects);
    demand(nav.vehicles().size()==count&&nav.localVehicle(0).map==original.map&&
           nav.localVehicle(index).map==vehicle.map,"Mobile grid displaced a retained navigation provider");
    const auto& dry=original.map->level(original.minimumLevel);
    const auto& both=vehicle.map->level(vehicle.minimumLevel);
    AiLocalTerrain surface{
        [&](float x,float z){return terrain.heightAt(x,z);},
        [&](float x,float z){auto h=terrain.facetedCollisionSurfaceAt(x,z);return AiLocalTerrainSample{h.height,h.normal.y};}};
    const auto side=uint32_t(terrain.worldSize);
    unsigned land=0,water=0,blocked=0,paths=0;
    int resource=-1;demand(pool.require(resource),"No A* resources");
    for(uint32_t z=8;z+8<side;z+=4)for(uint32_t x=8;x+8<side;x+=4){
        const bool valid=nav.isValidPosition(int(index),{float(x),float(z)});
        demand(valid==!both.pixel(x,z),"Inconsistent local grid lookup");
        if(!dry.pixel(x,z)){demand(valid,"Lost a passable ground cell");++land;continue;}
        if(!valid){++blocked;continue;}
        ++water;
        if(paths>=8||dry.pixel(x+8,z))continue;
        AiMapPosition from,to;
        if(!originalAiEncodeMapPosition(*vehicle.strategicMap,both,{x,0,z},from)||
           !originalAiEncodeMapPosition(*vehicle.strategicMap,both,{x+8,0,z},to))continue;
        if(nav.localSearch(resource,index,from,to,0,surface,1.,[]{return 0.;})==AiSearchResult::Found)++paths;
    }
    pool.release(resource);
    std::cout<<"MOBILE_MAP index="<<index<<" levels="<<vehicle.map->levels.size()<<" ground="<<land
             <<" added_water="<<water<<" blocked="<<blocked<<" crossings="<<paths<<std::endl;
    demand(land&&blocked&&(!water||paths),"No valid amphibious transition");
}
// Use the real temporary AI projectile and local pool paths independently
// of which weapons happened to be selected by the bots on the sample map.
static void checkPointPool(VehicleProjectileWorld& world,const VehicleWeaponDefinition& w,
                           const VehicleProjectileDefinition& p,const Terrain& terrain){
    using Kind=VehicleWeaponEvent::Kind;
    std::map<uint64_t,V3> effects;
    size_t starts=0,stops=0,hits=0;
    world.event=[&](const VehicleWeaponEvent& e){
        if(!(e.owner&(uint64_t(1)<<61)))return;
        if(e.kind==Kind::ProjectileStart){
            demand(!e.pooledChild&&effects.emplace(e.owner,e.world.columns[3].xyz).second,"Duplicate point emitter");
            ++starts;
        }else if(e.kind==Kind::ProjectileStop){
            demand(effects.erase(e.owner)==1,"Unpaired point emitter stop");++stops;
        }else if(e.kind==Kind::ProjectileMove)demand(effects.count(e.owner),"Inactive point emitter moved");
    };
    world.impact=[&](auto&&...){++hits;};
    const auto count=world.prepareWeaponPool(1,w);
    demand(count&&effects.empty(),"Idle pool emitted particles");
    double clock=0;
    auto tick=[&](){clock+=1./30;world.updateNormal(1.f/30,clock,clock);};
    VehicleWeaponShot shot;shot.weapon=w.name;shot.projectile=p.name;
    auto launch=[&](V3 point){
        shot.world.columns[3].xyz=point;
        const auto id=world.spawn(p,shot,nullptr,clock,clock,1);
        for(size_t i=0;i<p.creationEffects.size();++i){
            const auto origin=point+p.creationEffects[i].relative.columns[3].xyz;
            demand(simd_length(effects.at(projectileChildEffectOwner(id,i))-origin)<.001f,"Stale launch transform");
        }
        return id;
    };
    const float mid=terrain.worldSize*.5f;
    const auto surface=std::max(terrain.facetedCollisionSurfaceAt(mid,mid).height,terrain.waterLevelAt(mid,mid));
    V3 pos={mid,surface+1.f,mid};
    shot.velocity={0,-25,0};
    launch(pos);
    for(unsigned i=0;i<24&&world.activeCount();++i){
        tick();world.integrate();world.gatherWorld();world.solveWorld();world.finishFrame();
    }
    demand(hits&&effects.empty()&&!world.activeCount(),"Point collision did not terminate the attached effects");
    tick();shot.velocity={1,0,0};pos.y+=100;
    // Wrap onto a live slot before the next normal update. The new lifetime
    // must survive the cancellation of messages for the previous launch.
    const auto first=launch(pos);
    for(size_t i=1;i<count;++i){pos.x+=1;launch(pos);}
    pos.x+=1;demand(launch(pos)==first,"Point pool did not reuse its first slot");
    for(int i=0;i<int(30*p.lifetime.first)+10;++i)tick();
    demand(!world.activeCount()&&effects.empty(),"Stale point emitter or lost TTL on rapid reuse");
    launch(pos);world.releaseWeaponPool(1);tick();
    demand(!world.activeCount()&&effects.empty()&&starts==stops,"Point pool release leaked an effect");
    std::cout<<"POINT_POOL "<<w.name<<" slots="<<count<<" starts="<<starts<<" stops="<<stops<<" hits="<<hits<<"\n";
    world.event={};world.impact={};
}
// Exercise the renderer metadata without a GPU. Captured gameplay runs
// independently check the first displayed frame against real flash events.
static void checkTracers(Vfs& files,const ModOverlay& patch,const VehicleWeaponCatalog& catalog){
    MountedTracers traces;
    if(patch.mountedTracers())traces.load(files,catalog,patch.muzzleSources());
    std::set<std::string> textures,assets;
    size_t declared=0,links=0,fired=0;
    for(auto& [id,p]:catalog.projectiles){
        if(p.invisible||p.model.nodes.empty())continue;
        auto it=catalog.meshes.find(p.model.nodes[0].mesh);
        if(it==catalog.meshes.end())continue;
        auto m=traces.material(id);
        for(const auto& part:it->second.parts){
            if(!part.transparent||part.texture.find("tracklight")==std::string::npos)continue;
            std::cout<<"SHADER "<<id<<" "<<p.model.nodes[0].mesh<<" "<<part.texture<<" active="<<bool(m)<<"\n";
            if(patch.mountedTracers())demand(m&&m->texture==part.texture,"Unmapped glow texture");
            else demand(!m,"Unexpected mod binding");
            textures.insert(part.texture);assets.insert(p.model.nodes[0].mesh);++declared;
        }
    }
    const auto mount=placementTransform(V3{42,37,193},V3{37,12,0});
    uint64_t owner=0;
    std::vector<MountedTracers::Draw> draws;
    for(const auto& [key,sibling]:patch.muzzleSources()){
        auto split=key.find('/');
        auto id=key.substr(split+1);auto group=key.substr(0,split);
        auto& w=catalog.weapons.at(id);auto& source=catalog.weapons.at(sibling);
        // Several authored pairs put the visible mesh on the ordinary
        // projectile and the invisible round in the interval slot.
        const auto& name=traces.material(w.tracer)?w.tracer:w.projectile;
        demand(traces.material(name),("Unrecognized shared tracer for "+id).c_str());
        auto& p=catalog.projectiles.at(name);
        unsigned exercised=0;
        for(int i=w.muzzles.empty()?-1:0;i<int(w.muzzles.size());++i){
            V3 relative=i<0?V3{}:w.muzzles.at(i).position;
            VehicleWeaponShot shot;shot.weapon=id;shot.projectile=p.name;shot.barrel=i;
            shot.barrelWorld=originalMatrixMultiply(placementTransform(relative,V3{}),mount);
            shot.world=shot.barrelWorld;
            shot.world.columns[3].xyz+=mount.columns[2].xyz*2;
            shot.velocity=mount.columns[2].xyz*600;
            traces.start(++owner,w,shot,mount,group);
            if(simd_length(relative)>128){demand(!traces.contains(owner),"Parked barrel shown");continue;}
            demand(traces.contains(owner),"Shared origin missing");
            VehicleWeaponEvent e;e.kind=VehicleWeaponEvent::Kind::ProjectileMove;e.owner=owner;
            e.world=shot.world;e.velocity=shot.velocity;e.world.columns[3].xyz+=e.velocity/30;
            traces.event(e,1);
            for(int frame=0;frame<4;frame++){
                traces.collect(draws,matrix_identity_float4x4,.57f,1080,1);
                demand(draws.size()==1&&draws.front().first,"Changed within one simulation step");
                auto& draw=draws.front();
                auto start=draw.transform.columns[3].xyz+draw.transform.columns[2].xyz*draw.material->back;
                float error=INFINITY;
                if(!source.barrelEffect.empty()&&i>=0&&size_t(i)<source.muzzles.size()){
                    auto actual=originalMatrixMultiply(placementTransform(source.muzzles[i].position,V3{}),mount);
                    error=simd_distance(start,actual.columns[3].xyz);
                }
                for(auto& child:source.childEffects)if(child.effect.find("muzz")!=std::string::npos){
                    auto point=originalMatrixMultiply(child.relative,mount).columns[3].xyz;
                    error=std::min(error,simd_distance(point,start));
                }
                demand(error<.002f,("Wrong sibling emitter in "+key).c_str());
            }
            e.world.columns[3].xyz+=e.velocity/30;traces.event(e,2);
            traces.collect(draws,matrix_identity_float4x4,.57f,1080,2);
            demand(draws.size()==1&&!draws.front().first,"Trace remained at muzzle");
            e.kind=VehicleWeaponEvent::Kind::ProjectileStop;traces.event(e,2);
            traces.collect(draws,matrix_identity_float4x4,.57f,1080,3);
            demand(draws.empty()&&!traces.activeCount(),"Stale tracer");
            ++exercised;
        }
        demand(exercised>0,"No active barrel in pair");
        ++links;fired+=exercised;
        std::cout<<"PAIR "<<group<<" "<<id<<" "<<sibling<<" barrels="<<exercised<<std::endl;
    }
    size_t hands=0,vehicles=0,replayed=0,alternate=0;
    for(const auto& [key,weapon]:catalog.weapons){
        const auto id=traces.material(weapon.tracer)?weapon.tracer:weapon.projectile;
        const auto* material=traces.material(id);
        if(!material){
            if(weapon.handheld&&!weapon.tracer.empty())std::cout<<"OTHER_MATERIAL "<<key<<" "<<weapon.tracer<<"\n";
            continue;
        }
        demand(material->mesh&&material->mesh->parts.size()==1,"Missing trail visual");
        const auto& face=material->mesh->parts.front();
        demand(face.indices.size()==6&&face.transparent&&face.texture==material->texture,"Unexpected glow strip");
        if(weapon.handheld)++hands;else ++vehicles;
        if(!traces.material(weapon.tracer))++alternate;
        auto actor=weapon.handheld?7:-1;
        VehicleWeaponShot sample;sample.weapon=key;sample.projectile=id;
        sample.world=sample.barrelWorld=mount;sample.velocity=V3{0,0,30};
        auto handle=++owner;
        traces.start(handle,weapon,sample,mount,{},actor);
        VehicleWeaponEvent event;event.owner=handle;event.kind=VehicleWeaponEvent::Kind::ProjectileMove;
        event.world=mount;event.world.columns[3].z+=6;event.velocity=sample.velocity;
        traces.event(event,7);
        auto posed=mount;posed.columns[3].x+=1.25f;
        auto resolver=[&,&itemName=weapon.name](int who,const auto& name,V3 offset)->std::optional<V3>{
            demand(who==actor&&name==itemName,"Trail rebound to another actor");
            return originalTransformPoint(posed,offset);
        };
        traces.collect(draws,matrix_identity_float4x4,.57f,1080,7,resolver);
        demand(draws.size()==1&&draws.front().first,"First segment missing");
        auto first=draws[0].from;
        if(weapon.handheld){
            float error=INFINITY;
            for(auto& c:weapon.childEffects)if(c.effect.find("muzz")!=std::string::npos)
                error=std::min(error,simd_distance(first,originalMatrixMultiply(c.relative,posed).columns[3].xyz));
            if(std::isfinite(error))demand(error<.001f,"Hand attachment mismatch");
        }
        posed.columns[3].x+=3;
        traces.collect(draws,matrix_identity_float4x4,.57f,1080,7,resolver);
        demand(draws.size()==1&&simd_distance(draws[0].from,first)<.001f,"Moving hands displaced previous trace");
        event.kind=VehicleWeaponEvent::Kind::ProjectileStop;traces.event(event,8);
        traces.collect(draws,matrix_identity_float4x4,.57f,1080,8,resolver);
        demand(draws.empty()&&!traces.activeCount(),"Stopped glow remained");
        ++replayed;
        std::cout<<"STRIP "<<key<<" hand="<<weapon.handheld<<" texture="<<material->texture
                 <<" indices="<<face.indices.size()<<" additive="<<material->additive<<"\n";
    }
    std::cout<<"STRIPS held="<<hands<<" mounted="<<vehicles<<" replayed="<<replayed<<" alternate="<<alternate<<std::endl;
    std::cout<<"MATERIAL_CHECK active="<<patch.mountedTracers()<<" definitions="<<declared
        <<" meshes="<<assets.size()<<" textures="<<textures.size()<<" pairs="<<links<<" barrels="<<fired<<std::endl;
}
#include "vehicle_projection_test.inc"
static void check(bool result){demand(result,"Animation script assertion failed");}
#include "../animation_script.hpp"
static void checkAnimations(Vfs& files){
    unsigned cases=0;
    animationScriptTests([&](const char* name,const auto& run){
        try{run();++cases;}
        catch(const std::exception& e){throw std::runtime_error(std::string(name)+": "+e.what());}
    });
    const auto script=loadArmedAnimations(files);
    std::set<std::string> assets;
    unsigned third=0,first=0,links=0,shake=0;
    for(const auto& f:script.scripts)std::cout<<"ANIM_SCRIPT "<<f<<"\n";
    for(const auto& diagnostic:script.diagnostics)std::cout<<"ANIM_DIAG "<<diagnostic<<"\n";
    for(const auto& state:script.definitions.states){
        if(!state.weaponState.empty()&&script.definitions.find(state.weaponState)>=0)++links;
        if(!state.cameraShake[0].empty()||!state.cameraShake[1].empty())++shake;
        std::cout<<"ANIM_STATE "<<state.name<<" flags="<<state.flags<<" weapon="<<state.weaponState;
        for(size_t i=0;i<state.clips.size();++i){
            const auto& clip=state.clips[i];if(!clip.present)continue;
            auto path=canonical(clip.path);
            if(std::filesystem::path(path).extension()!=".baf")path+=".baf";
            if(assets.insert(path).second)try{decodeBoneAnimation(files.read(path));}
            catch(const std::exception& e){throw std::runtime_error(path+": "+e.what());}
            ++(i?first:third);std::cout<<" slot"<<i<<"="<<path;
        }
        std::cout<<"\n";
    }
    const auto common=files.text("objects/soldiers/common/commonsoldierdata.inc");
    const auto config=SoldierPreviewSettings::load(common);
    const auto& rates=config.motion;
    SoldierMotion motion;motion.rates=rates;
    for(int n=0;n<8;++n)motion.advance(1,0);
    const float run=motion.velocity().forward,walk=motion.velocity(0,true).forward;
    demand(run>0&&std::fabs(walk-run*std::min(1.f,rates.walkFactor))<.0001f,"Incorrect standing walk scale");
    for(unsigned pose=0;pose<3;++pose)for(int direction:{1,-1}){
        motion.forwardState=127*direction;
        const auto velocity=motion.velocity(pose);
        const auto world=motion.worldVelocity({0,0,1},{1,0,0},pose);
        demand(std::fabs(velocity.forward-rates.directional[pose][direction<0]*direction)<.0001f&&
               std::abs(world.z-velocity.forward)<.0001f,"Pose speeds diverged");
    }
    const auto boosted=SoldierPreviewSettings::load(common+"\nSoldier.setWalkSpeedFactor 1.5\nSoldier.cameraShakeFactor 2\n");
    motion.rates=boosted.motion;motion.forwardState=63;
    const float slow=motion.velocity().forward,fast=motion.velocity(0,true).forward;
    demand(fast>slow&&std::abs(fast-1.5f*slow)<.0001f&&boosted.cameraShakeFactor==1,"Faster walk or shake clamp failed");
    demand(SoldierPreviewSettings::load(common).motion.walkFactor==rates.walkFactor,"Cross-level speed leak");
    std::cout<<"MOTION run="<<run<<" walk="<<walk<<" factor="<<rates.walkFactor<<" shake="<<config.cameraShakeFactor
             <<" boosted="<<fast/slow<<"\n";
    std::cout<<"ANIMATION_OK tests="<<cases<<" scripts="<<script.scripts.size()<<" states="<<script.definitions.states.size()
             <<" unique_baf="<<assets.size()<<" first="<<first<<" third="<<third<<" links="<<links<<" shake="<<shake<<std::endl;
}
// Exercises the same console and active mod that drive a level. No
// particular mod names or game data are required by the synthetic calls.
static void checkScriptContext(const std::filesystem::path& root,const std::string& id){
    const auto active=GameModCatalog::discover(root).activate(id);
    const auto& mod=active.mod();
    Vfs files;active.mountShared(files);
    auto& context=files.levelScriptMode;
    context={LevelScriptMode::Role::Single,2};
    context.serverName="Named room";
    const std::vector<std::pair<std::string,std::string>> properties={
        {"customgamename",mod.displayName},{"customgameversion",mod.version},
        {"customgameurl",mod.url},{"customgameinfo",mod.description},
        {"gamemode","GMSingle"},{"gameplaymode","GPM_CQ"}};
    for(const auto& [name,value]:properties)for(const auto* prefix:{"game.","game.set","game.get"})
        demand(context.readProperty(prefix+name)==value,"Incorrect console property or session mode");
    Vfs view;view.levelScriptMode=context;
    context={LevelScriptMode::Role::ClientServer,4};
    demand(view.levelScriptMode.readProperty("game.gamemode")=="GMSingle"&&
           context.readProperty("game.gameplaymode")=="GPM_COOP"&&
           context.readProperty("game.customgameinfo")==mod.description,"Leaked or stale script context");
    std::vector<std::vector<std::string>> records;
    AiStartupConsole console([](const std::string& path)->std::optional<std::string>{
        if(path=="parent.con")return R"(var v_keep = KEEP
server.ServerScoreLimit -> v_keep
controlMap.Nested.Axis -> v_keep
game.setEnvironmentMapping -> v_keep
game.CustomGameInfo -> v_info
game.ServerName -> v_host
record v_keep v_info v_host
run child a b c d e f g h
include child 1 2 3 4 5 6 7 8
run child 1 2 3 4 5 6 7 8 9
include child 1 2 3 4 5 6 7 8 9
)";
        if(path=="child.con"||path=="child.inc")return "record v_noarg v_arg1 v_arg5 v_arg8";
        return {};
    },[&](const auto& command){
        demand(command.name=="record","Unexpected console command");records.push_back(command.args);
        return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
    });
    console.readProperty=[&](const auto& key){return context.readProperty(key);};
    demand(console.run({"parent"})&&records==std::vector<std::vector<std::string>>{
        {"KEEP",mod.description,"Named room"},{"8","a","e","h"},{"8","1","5","8"}},"Bad redirects or argument limit");
    demand(console.diagnostics.size()==5,"Expected five rejected commands");
    for(const auto& d:console.diagnostics)demand(d.originalError&&d.source.line,"Lost original console error");
    console.executeLine({"probe",1},"game.unknownField -> v_test");
    demand(console.diagnostics.size()==6&&!console.diagnostics.back().originalError,"Unbound getter was masked");
    unsigned constructions=0;
    AiBehaviorRegistry behaviors([](const std::string& name){return name=="Infantery"?1:2;},
        [&](int,const AiBehaviorDeclaration&){++constructions;});
    AiStartupConsole declarations([](const std::string&)->std::optional<std::string>{
        return R"(aiSettings.setNBehaviours 2
aiSettings.setBehaviour 0 TakeCover
aiSettings.setBehaviour 1 Fire
aiSettings.createBehaviourModifiers Weights
aiSettings.createUCConstant Curve 1
aiSettings.setVehicleBehaviour Infantery TakeCover BBTakeCoverInfantry BBPTakeCoverInfantry 6 0 Curve Weights
aiSettings.setVehicleBehaviour Infantery TakeCover BBTakeCoverInfantery BBPTakeCoverInfantery 1 0 Curve Weights
aiSettings.setVehicleBehaviour Passenger TakeCover Unknown BBPTakeCover 1 0 Curve Weights
aiSettings.setVehicleBehaviour Passenger Fire BBFireUnarmed UnRelated 2 0 Curve Weights
)";
    },[&](const auto& cmd){return behaviors.dispatch(cmd);});
    demand(declarations.run({"behaviours"})&&declarations.diagnostics.size()==2&&
           declarations.diagnostics[0].originalError&&declarations.diagnostics[1].originalError&&
           constructions==2&&behaviors.vehicle(1).at(0).priority==6&&
           !behaviors.vehicle(2).count(0)&&behaviors.vehicle(2).at(1).planGenerator=="UnRelated",
           "Failed AI factory replaced an active behaviour or blocked a later valid row");
    PlayerScoreWeights nested;
    nested.applyScript(R"(if bad == good
 if 1 == 1 rem skipped
 ScoreManager.kill 4
 else rem skipped
 ScoreManager.kill 5
 endif
elseif yes == yes
 ScoreManager.kill 7
else
 ScoreManager.kill 9
endif
)","nested.con");
    demand(nested.kill==7,"Skipped nested branch leaked");
    std::cout<<"SCRIPT_CONTEXT mod="<<mod.id<<" root="<<mod.modPaths.at(0)<<" version="<<mod.version
             <<" info="<<mod.description.substr(0,40);
    for(unsigned mode:{2u,4u}){
        context.gameplay=mode;
        const auto weights=PlayerScoreWeights::load(files,mode);
        std::cout<<" mode="<<mode<<" kill="<<weights.kill<<" death="<<weights.death
                 <<" TK="<<weights.teamKill<<" capture="<<weights.flagCapture;
    }
    std::cout<<std::endl;
}
int main(int argc,char** argv){
    if(argc<4)return 2;
    try{
        if(std::string(argv[2])=="--console"){checkScriptContext(argv[1],argv[3]);return 0;}
        if(std::string(argv[2])=="--projection"){checkModelProjection(argv[1]);return 0;}
        Front f(argv[1],argv[2]);
        if(auto page=std::getenv("OB42_PARK_PAGE"))f.mod.trainingPage=unsigned(std::stoul(page));
        auto levels=f.mod.levelArchives();
        if(std::getenv("OB42_MAP_LIST")){
            for(auto& l:levels)std::cout<<"LEVEL "<<l.stem().string()<<"\n";
            return 0;
        }
        auto map=std::find_if(levels.begin(),levels.end(),[&](const auto& path){
            return canonical(path.stem().string())==canonical(argv[3]);
        });
        demand(map!=levels.end(),"Map unavailable");
        ModOverlay patch;Vfs files;
        f.mod.mountLevel(files,*map);
        bool solo=files.contains(files.levelPrefix()+"/singleplayerallied.con");
        if(std::getenv("OB42_CONQUEST_ONLY"))solo=false;
        std::string layout=solo?"SinglePlayer":"Conquest";
        std::string entry=solo?"SinglePlayerAllied.con":"Conquest.con";
        if(std::getenv("OB42_MAP_CHECK")&&std::getenv("OB42_AXIS_ONLY")){
            solo=true;layout="SinglePlayer";entry="SinglePlayerAxis.con";
        }else if(std::getenv("OB42_MAP_CHECK")&&std::getenv("OB42_COOP_ONLY")){
            solo=false;layout="SinglePlayer";entry="Coop.con";
        }else if(std::getenv("OB42_MAP_CHECK")&&!solo&&!files.contains(files.levelPrefix()+"/conquest.con")){
            if(files.contains(files.levelPrefix()+"/coop.con")){layout="SinglePlayer";entry="Coop.con";}
            else if(files.contains(files.levelPrefix()+"/objectivemode.con")){layout="ObjectiveMode";entry="ObjectiveMode.con";}
            else {std::cout<<"NO_VEHICLE_MODE"<<std::endl;return 0;}
        }
        patch.mount(f.mod,files,entry.c_str());
        // Validate the chosen mode after its overlay has been mounted, as
        // the live match does. Some add-ons supply a mode runner here.
        if(std::getenv("OB42_MAP_CHECK"))
            demand(files.contains(files.levelPrefix()+"/"+canonical(entry)),("Missing selected mode: "+entry).c_str());
        files.levelScriptMode={solo?LevelScriptMode::Role::Single:LevelScriptMode::Role::ClientServer,
                               entry=="Coop.con"?4u:layout=="ObjectiveMode"?5u:2u};
        files.levelScriptMode.serverName=solo?f.single.serverName:f.host.match(1).serverName;
        if(auto name=std::getenv("OB42_SERVER_NAME"))files.levelScriptMode.serverName=name;
        if(std::getenv("OB42_ANIMATION_CHECK")){checkAnimations(files);return 0;}
        auto view=patch.vehicleView(f.mod,files,*map);
        auto& data=view?*view:files;
        if(std::getenv("OB42_MAP_CHECK")){
            std::cout<<"LEVEL_SCRIPT "<<entry<<std::endl;
            ConquestCatalog catalog;
            if(layout!="ObjectiveMode")catalog=ConquestCatalog::loadScript(files,files.levelPrefix(),entry,true);
            auto loaded=VehicleModels::load(data,files.levelPrefix(),layout,catalog,true,patch.vehicleBindings());
            patch.resolveSources(loaded);
            if(std::getenv("OB42_PARK_SAMPLES")){
                const auto terrain=Terrain::load(files,map->stem().string());
                std::set<std::string> written;
                std::ofstream poses;
                if(auto path=std::getenv("OB42_PLACED_GRAPH")){
                    poses.open(path);demand(poses.good(),"Cannot write actual placed graphs");poses<<std::setprecision(8);
                }
                for(const auto& model:loaded.vehicles){
                    if(model.nodes.empty()||model.nodes.front().type!="playercontrolobject")continue;
                    if(poses.is_open()&&written.insert(model.name).second)vehicle_audit::geometry(poses,model,loaded);
                    if(model.spawnPlacement&&model.spawnPlacement->parent)continue;
                    const auto point=model.world.columns[3].xyz,angles=originalSoldierSpawnAngles(model.world);
                    const auto ground=terrain.heightAt(point.x,point.z);
                    std::cout<<"PLACEMENT "<<model.name<<" "<<point.y-ground<<" "<<point.y-terrain.waterLevel
                             <<" "<<angles.y<<" "<<angles.z<<" "<<model.team<<" "<<model.nodes.front().source
                             <<" "<<(model.spawnPlacement&&model.spawnPlacement->holdObject)<<"\n";
                }
            }
            vehicle_audit::audit(loaded);
            if(std::getenv("OB42_BELT_SCAN")){
                std::set<std::string> seen;
                auto inspect=[&](const VehicleModel& model){
                    if(!seen.insert(model.name).second)return;
                    vehicle_audit::beltMotion(data,model,loaded);
                    if(model.variantTrees)for(size_t n=1;n<model.variantTrees->outcomes.size();++n)
                        vehicle_audit::beltMotion(data,model.variantTrees->outcomes[n].model,loaded);
                };
                for(auto& model:loaded.vehicles)inspect(model);
                for(auto& [id,model]:loaded.spawnTemplates)inspect(model);
            }
            return 0;
        }
        // Activation probes need the same guided targets and child spawner
        // definitions that are built by a hosted round.
        const bool hosted=std::getenv("OB42_AI_PROJECTILES")!=nullptr;
        ConquestCatalog round;
        if(hosted&&layout!="ObjectiveMode")round=ConquestCatalog::loadScript(files,files.levelPrefix(),entry,true);
        auto models=VehicleModels::load(data,files.levelPrefix(),hosted?layout:"SinglePlayer",round,hosted,patch.vehicleBindings());
        if(hosted)patch.resolveSources(models);
        if(std::getenv("OB42_GRAPH_RANGE"))return 0;
        if(auto mobile=std::getenv("OB42_MOBILE_GRID")){
            checkMobileMap(files,models,Terrain::load(files,map->stem().string()),std::stoul(mobile));return 0;
        }
        auto catalog=VehicleWeaponCatalog::load(files,models);
        if(std::getenv("OB42_TRACER_MATERIALS")){
            checkTracers(files,patch,catalog);return 0;
        }
        if(std::getenv("OB42_HAND_MODELS")){
            // Use the same mounted visual-source index as Match. A standalone
            // geometry projection lacks LOD objects declared by sibling items.
            auto geometry=SoldierInventoryCatalog::load(files,{}).geometryDeclarations;
            auto animations=loadArmedAnimations(files);
            unsigned total=0,bad=0;
            for(const auto& [id,w]:catalog.weapons)if(w.handheld)try{
                auto& source=patch.visualSource(w.source,id);
                auto def=HandheldVisualDefinition::load(files,id,source,geometry);
                auto model=std::make_unique<HandheldModel>(files,def,animations.definitions);
                std::cout<<"MODEL_OK "<<id<<" "<<w.source<<" nodes="<<def.nodes.size()<<" warnings="<<def.unresolved.size()<<"\n";
                ++total;
            }catch(const std::exception& e){
                ++bad;std::cout<<"MODEL_ERROR "<<id<<" "<<w.source<<" "<<e.what()<<"\n";
            }
            std::cout<<"MODELS ok="<<total<<" failed="<<bad<<std::endl;
            return bad?1:0;
        }
        for(auto& msg:catalog.issues)std::cout<<"ISSUE "<<msg<<"\n";
        for(auto& msg:catalog.consoleWarnings)if(msg.find("unresolved projectile ")!=std::string::npos)
            std::cout<<"UNRESOLVED "<<msg<<"\n";
        for(auto& [id,p]:catalog.projectiles)
            std::cout<<"PROJECTILE "<<id<<" "<<p.source<<" nodes="<<p.model.nodes.size()<<" end="<<p.endEffect<<"\n";
        const auto terrain=Terrain::load(files,map->stem().string());
        const auto contacts=loadContactMaterials(files,"bf1942/game/materialmanagerdefine.con");
        ParticleRandom random;
        std::set<std::string> exercised;
        unsigned linked=0,errors=0,samples=0,attached=0;
        const bool checkAi=std::getenv("OB42_AI_PROJECTILES")!=nullptr;
        for(auto& [id,w]:catalog.weapons)try{
            if(checkAi&&w.attachToListener)++attached;
            if(checkAi&&w.handheld&&w.magazineType==1){
                demand(w.healingAction==(id=="medpack")&&!(w.healingAction&&w.repairAction),
                       "Resource action does not match the soldier's template identity");
                std::cout<<"RESOURCE "<<id<<" medical="<<w.healingAction<<" repair="<<w.repairAction<<"\n";
            }
            if(checkAi&&!w.projectile.empty()&&!w.guidedControlTarget){
                unsigned sideEffects=0;
                VehicleProjectileWorld trial(catalog,terrain,contacts.materials,&random);
                trial.event=[&](const auto&){++sideEffects;};
                trial.soundEvent=[&](const auto&){++sideEffects;};
                trial.detonation=[](uint64_t,const auto&,auto&){};
                trial.childSpawnersCreated=[&](uint64_t,const auto&,auto&){++sideEffects;};
                trial.childSpawnersRemoved=[](uint64_t){};
                auto init=trial.initializeAiWeaponProjectile(w,0,0);
                const auto& p=catalog.projectiles.at(canonical(w.projectile));
                demand(init&&std::isfinite(init->boundingRadius)&&init->boundingRadius>=0&&
                       std::isfinite(init->mass)&&(init->mass>0||(init->mass==0&&p.mass==0&&
                       p.drag==0&&init->drag==0)),"Invalid AI projectile sample");
                // Exercise the real IWeapon path, including instantaneous point
                // rounds that deliberately have no mass or drag.
                AiWeaponTemplate ai;AiUnitWeapon unit;VehicleWeaponState firearm(w);
                ai.activationInput=unit.activationInput;ai.fireInput=unit.fireInput;
                originalAiInitializeFireArm(ai,firearm,unit,[&](const auto&){return init;});
                demand(ai.initialized&&std::isfinite(ai.drag)&&(init->drag!=0||ai.drag==0)&&
                       ai.gravityModifier==p.gravityModifier&&ai.material==p.material,"Invalid AI ballistics");
                if(!init->mass)std::cout<<"DRAGLESS_MARKER "<<id<<"\n";
                trial.updateNormal(1.f/30,1./30,1./30);
                demand(!trial.activeCount(),"AI sample leaked an active projectile");
                demand(!sideEffects,"AI sample emitted a live effect, sound or object");
                trial.event={};trial.soundEvent={};trial.childSpawnersCreated=[](uint64_t,const auto&,auto&){};
                ++samples;
                if(p.networkableRegistered&&p.pointPhysics&&!p.creationEffects.empty())
                    checkPointPool(trial,w,p,terrain);
            }
            VehicleWeaponState state(w);
            if(w.handheld&&w.weaponLink>0){
                auto source=w;source.weaponLink=-1;
                VehicleWeaponState primary(source);
                state.linkMagazines(primary);
                demand(&state.magazineAmmo()==&primary.magazineAmmo(),"Linked item did not share rounds");
                ++linked;
            }
            VehicleWeaponFireContext context{};
            context.cameraObjectWorld=matrix_identity_float4x4;
            context.localHumanPlayer=true;
            context.placeScoutCamera=[]{};
            std::vector<VehicleWeaponShot> shots;
            VehicleWeaponUpdateCallbacks callbacks;
            callbacks.fire=[&](bool){shots=state.fireFromUpdate(matrix_identity_float4x4,{0,0,0},9.81f,30,&context);};
            const unsigned ticks=w.autoFire?unsigned(std::clamp(std::ceil(w.fireDelay*30.f)+3.f,900.f,36000.f)):900;
            for(unsigned i=0;i<ticks&&shots.empty();++i){
                context.inputIndex=i;
                state.update(1.f/30,30,{},&callbacks);
                if(!shots.empty()||state.fireSerial())break;
                // One-shot bindings must see an intervening released sample.
                if(i<3||i%6!=3)continue;
                if(!state.ammo()&&state.magazineCount()>1)state.reload();
                state.updateInputDeviation();
                shots=state.trigger(true,matrix_identity_float4x4,{0,0,0},9.81f,30,&context);
                demand(!w.autoFire||shots.empty(),"Automatic weapon fired from input");
            }
            if(w.autoFire&&state.totalAmmo()!=0&&!w.projectile.empty()&&w.fireDelay*30.f<ticks-2)
                demand(!shots.empty()&&state.fireSerial()==1,"Automatic weapon failed to fire on update");
            for(auto& shot:shots){
                demand(simd::all(simd::isfinite(shot.velocity)),"Invalid simulation velocity");
                for(auto& c:shot.world.columns)demand(simd::all(simd::isfinite(c.xyz)),"Invalid simulation transform");
            }
            std::cout<<(w.handheld?"HAND ":"MOUNT ")<<id<<" "<<w.source<<" shots="<<shots.size()
                <<" serial="<<state.fireSerial()<<" ammo="<<state.ammo()<<" primary="<<w.projectile<<" tracer="<<w.tracer<<" type="<<w.magazineType<<" audio="<<w.soundScripts.size()<<"\n";
        }catch(const std::exception& e){++errors;std::cout<<"ACTION_ERROR "<<id<<" "<<e.what()<<"\n";}
        for(auto& [id,p]:catalog.projectiles)try{
            // Callback captures must outlive the world's teardown on failure.
            VehicleWeaponShot shot;shot.projectile=id;
            shot.world.columns[3]={128,256,128,1};
            size_t slots=0,starts=0,stops=0,sounds=0,wrongPose=0,registered=0,removed=0;
            VehicleProjectileWorld trial(catalog,terrain,contacts.materials,&random);
            trial.detonation=[](uint64_t,const auto&,auto&){};
            trial.childSpawnersCreated=[&](uint64_t,const auto& m,auto&){
                ++registered;
                for(const auto& child:m.spawnChildren){
                    demand(child&&child->parentNode<m.nodes.size()&&
                           m.nodes[child->parentNode].type=="objectspawner"&&
                           m.nodes[child->parentNode].name==child->name,"Unbound projectile spawner");
                    const auto& def=child->definition;
                    std::cout<<"PROJECTILE_SPAWNER "<<child->name<<" targets="<<def.templates.size()<<"\n";
                    // A server-name branch may intentionally leave both teams
                    // unbound. It must create nothing, even with a ready slot.
                    for(int team:{1,2}){
                        ObjectSpawnerState state(def,1,16);state.setTeam(team,3);state.useTriggered=true;
                        ObjectSpawnerState::Calls calls;calls.players=1;calls.maxPlayers=16;
                        calls.lookup=[](uint64_t){return std::optional<ObjectSpawnerObject>{};};
                        unsigned creates=0;
                        calls.create=[&](const std::string& target,int side){
                            demand(side==team&&!target.empty()&&def.templates.at(side)==target,"Wrong spawner target");
                            ++creates;return std::optional<uint64_t>{1};
                        };
                        const bool ready=state.active&&state.remaining!=0&&!state.slots.empty();
                        state.frame(1.f/30,calls);
                        demand(creates==unsigned(ready&&def.templates.count(team)),"Invalid conditional spawner selection");
                    }
                }
            };
            trial.childSpawnersRemoved=[&](uint64_t){++removed;};
            trial.event=[&](const auto& event){
                if(event.kind==VehicleWeaponEvent::Kind::ProjectileStart){
                    ++starts;
                    if(!(event.owner&(uint64_t(1)<<61))&&
                       simd_length(event.world.columns[3].xyz-shot.world.columns[3].xyz)>.001f)++wrongPose;
                }else if(event.kind==VehicleWeaponEvent::Kind::ProjectileStop)++stops;
            };
            trial.soundEvent=[&](const auto& sound){
                if(sound.stop)return;
                ++sounds;
                if(simd_length(sound.position-shot.world.columns[3].xyz)>.001f)++wrongPose;
            };
            if(p.networkableRegistered){
                VehicleWeaponDefinition def;def.name="test";def.projectile=id;def.magazineSize=1;def.magazines=1;
                if(p.damageType==3)def.magazineType=2;
                slots=trial.prepareWeaponPool(1,def);
                demand(!starts&&!sounds,"Inactive projectile pool produced effects");
                if(def.magazineType==2){std::cout<<"SCOUT_POOL "<<id<<"\n";continue;}
            }
            if(p.sticky){
                const auto attached=originalProjectileCollision(p,true,true,false,false,0);
                const auto ground=originalProjectileCollision(p,true,false,false,false,0);
                demand(attached.notify&&!attached.reset&&!attached.continueResponse&&ground.notify&&
                       ground.reset==(p.dieAfterCollision||p.collisionEffect),"Incorrect sticky contact selection");
            }
            trial.spawn(p,shot,nullptr,0,0,1);
            trial.integrate();trial.finishFrame();
            demand(trial.activeCount()==1,"Expected one live instance");
            for(auto& v:trial.visuals(true))for(auto& c:v.world.columns)
                demand(simd::all(simd::isfinite(c.xyz)),"Nonfinite presentation");
            if(p.model.nodes.front().type=="objectspawner"){
                // Slot TTL and spawner lifetime are independent. A normal
                // object must not be removed by the projectile message clock.
                trial.updateNormal(1.f/30,1./30,1./30);trial.finishFrame();
                demand(registered==1&&!removed&&trial.activeCount()==1&&trial.visuals(true).empty(),
                       "Direct spawner was classified as a projectile");
                trial.clear();
                demand(removed==1&&!starts&&!stops&&!sounds&&!trial.activeCount(),"Unbalanced direct spawner");
                std::cout<<"SPAWNER_ROOT "<<id<<"\n";exercised.insert(id);continue;
            }
            // Cycle through the same pool slot with a different muzzle each time.
            for(size_t i=0;i<slots;++i){
                shot.world.columns[3].x+=2.f;
                trial.spawn(p,shot,nullptr,0,0,1);
            }
            trial.clear();demand(!trial.activeCount(),"Leaked active instance");
            demand(registered==removed,"Unbalanced projectile spawner registration");
            demand(!wrongPose,"Previous projectile position reused for launch");
            demand(starts==(slots+1)*(1+p.creationEffects.size())&&starts==stops,"Unbalanced projectile effects");
            demand(sounds==(slots+1)*p.model.nodes.front().soundScripts.size(),"Missing projectile launch sound");
            exercised.insert(id);
        }catch(const std::exception& e){++errors;std::cout<<"WORLD_ERROR "<<id<<" "<<e.what()<<"\n";}
        std::cout<<"EXERCISED "<<exercised.size()<<" links="<<linked<<std::endl;
        std::cout<<"CATALOG weapons="<<catalog.weapons.size()<<" projectiles="<<catalog.projectiles.size()<<" issues="<<catalog.issues.size()<<std::endl;
        if(checkAi){
            std::cout<<"AI_PROJECTILES samples="<<samples<<" attached="<<attached<<" errors="<<errors<<std::endl;
            if(errors||!catalog.issues.empty())return 1;
        }
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<std::endl;return 1;}
}
