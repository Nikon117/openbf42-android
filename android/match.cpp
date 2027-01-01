// SPDX-License-Identifier: GPL-3.0-or-later
#include "match.hpp"
#include "visibility.hpp"
#include "track_visual.hpp"
#include "soldier_kit_model.hpp"
#include "map_kit_names.hpp"
#include "assist.hpp"
#include "environment.hpp"
#include "respawn_settings.hpp"
#include "retail_ai_curves.hpp"
#include "bfv_forest.hpp"
#include "combat_area.hpp"
#include <algorithm>
namespace bf {
void loadBfvForest(Scene&,Vfs&,const Terrain&,const LevelTexturePaths&,const std::function<BfvForestObject(const std::string&)>&){
    throw std::runtime_error("BF Vietnam maps are not supported by the Android client");
}
}
namespace mobile {

TouchProfile touchProfile(const JeepLiveWorld& w){
    auto id=w.drivenModel();
    if(!id)return Foot;
    if(w.occupiedControlMap()==VehicleControlMap::Air)return Flight;
    const auto& root=w.modelDefinition(*id).nodes.front();
    if(vehicleCategory(root)==1)return Water;
    const auto mobile=root.properties.find("hasmobilephysics");
    if(mobile==root.properties.end()||mobile->second=="0")return Fixed;
    return Ground;
}
bool hasVerticalControls(const JeepLiveWorld& w){
    // Some pilots use the LandSea map: throttle and rudder on the stick,
    // mouse for looking, and the two pitch keys on a vertical propeller.
    // Never transfer this input to a gunner sharing the same airframe.
    const auto id=w.drivenModel();
    const auto profile=touchProfile(w);
    if(!id||(profile!=Ground&&profile!=Water))return false;
    const auto owner=w.occupiedControlNode();
    if(!owner)return false;
    const auto& dynamics=w.dynamics(*id);
    if(profile==Water){
        const auto sub=dynamics.submarineState(*owner);
        if(sub&&sub->settings.position)return true;
    }
    const auto& graph=dynamics.graph;
    for(size_t i=0;i<graph.model.nodes.size();++i){
        const auto& n=graph.model.nodes[i];
        if(graph.modelIndex.controlOwner(i)!=owner)continue;
        auto usesPitch=[&](const char* key){
            const auto it=n.properties.find(key);
            return it!=n.properties.end()&&(it->second=="1"||canonical(it->second)=="c_pipitch");
        };
        // Landing ramps, elevators and diving planes can use the same keys
        // without declaring a submarine position on the station.
        if(profile==Water&&(n.type=="rotationalbundle"||n.type=="floatingbundle"||
           n.type=="wing"||n.type=="engine")&&
           (usesPitch("setinputtopitch")||usesPitch("setinputtoyaw")||usesPitch("setinputtoroll")))return true;
        if(n.type!="engine")continue;
        const auto type=n.properties.find("setenginetype");
        if(type==n.properties.end()||canonical(type->second)!="c_etplane"||!usesPitch("setinputtoroll"))continue;
        auto thrust=n.model.columns[2].xyz;
        if(std::fabs(thrust.y)>std::max(std::fabs(thrust.x),std::fabs(thrust.z)))return true;
    }
    return false;
}
bool tiltingLift(const JeepLiveWorld& w){
    auto model=w.drivenModel();
    if(!model)return false;
    const auto& nodes=w.modelDefinition(*model).nodes;
    for(const auto& n:nodes)if(n.type=="engine"&&n.parent>=0&&n.model.columns[2].y>.9f){
        const auto& pivot=nodes.at(n.parent);
        auto pitch=pivot.properties.find("setinputtopitch");
        if(pivot.type=="rotationalbundle"&&pitch!=pivot.properties.end()&&canonical(pitch->second)=="c_pipitch")return true;
    }
    return false;
}
JeepLiveInput Controls::sample(JeepLiveWorld& world) {
    JeepLiveInput in{};
    in.fire=(held|pressed)&Fire;
    in.altFire=(held|pressed)&Alt;
    in.use=pressed&Use;
    in.reload=pressed&Reload;
    in.nextItem=pressed&Next;
    in.pickup=pressed&Pickup;
    auto inv=world.soldierInventory();
    auto item=inv?inv->selectedItem():nullptr;
    const bool zoomed=item&&item->zoom().zoomed();
    const bool gyroActive=gyroMode==1||(gyroMode==2&&(zoomed||in.altFire));
    if(!gyroActive)gyroX=gyroY=0;
    const auto map=world.occupiedControlMap();
    const auto profile=map?touchProfile(world):Foot;
    const int steeringKey=stickSteering(profile);
    const auto slot=sensitivitySlot(profile,zoomed);
    const float gain=sensitivity[slot];
    const bool useTilt=gyroActive&&flightReady;
    const bool steering=profile==Flight&&!(held&FreeLook);
    const bool rotor=profile==Flight&&tiltingLift(world);
    // Keep the touch-only path usable on devices without motion sensors.
    // Do not arm feedback for an uncalibrated, idle seat or a free camera.
    auto* pilot=autoCenter&&steering?&world.dynamics(*world.drivenModel()):nullptr;
    if(!pilot||pilot!=flightBody||useTilt)touchPiloting=false;
    if(pilot&&!useTilt&&(forward!=0||strafe!=0||dx!=0||dy!=0))touchPiloting=true;
    auto* activeBody=(useTilt||touchPiloting)?pilot:nullptr;
    if(activeBody!=flightBody){flightBody=activeBody;yawTrim=0;trimPause=0;}
    gyroX=std::clamp(gyroX*gyroSensitivity[slot],-45.f,45.f);
    gyroY=std::clamp(gyroY*gyroSensitivity[slot],-45.f,45.f);
    if(map){
        AircraftControlKeys keys{forward>.2f,forward<-.2f,steeringKey>0,steeringKey<0,
            bool(held&Jump),bool(held&Crouch),false,false,bool(held&FreeLook)};
        in.freeLook=keys.freeLook;
        auto& settings=*map==VehicleControlMap::Air?air:land;
        float unit=soldierMouseAxis(1,1.f/30,settings.sensitivity);
        const bool flying=profile==Flight&&!in.freeLook;
        float gx=flying?0.f:gyroX/(3.f*unit),gy=flying?0.f:gyroY/(2.5f*unit);
        auto c=sampleVehicleControls(*map,keys,dx*gain+gx,dy*gain+(settings.invert?-gy:gy),
            1.f/30,settings.sensitivity,settings.invert).channels;
        // The button adapter quantizes W/S. The aircraft slider supplies
        // its own signed axis, including low power and reverse.
        if(flying&&(useTilt||activeBody)){
            auto axis=[&](float value){return useTilt&&std::isfinite(value)?std::clamp(value*gyroSensitivity[slot],-1.f,1.f):0.f;};
            float yaw=axis(flightYaw),pitch=axis(flightPitch),roll=axis(flightRoll);
            if(activeBody&&rotor){
                // Track the requested turn about world up and pitch about
                // the horizontal right axis. Resolve both into the actual
                // banked aircraft's controls, without writing physical state.
                const auto pose=world.modelWorld(*world.drivenModel(),0);
                const auto forward=pose.columns[2].xyz;
                V3 lateral={forward.z,0,-forward.x};
                const float length=simd::length(lateral);
                lateral=length>.1f?lateral/length:pose.columns[0].xyz;
                const auto target=V3{0,.78f*yaw,0}+lateral*(.60f*pitch);
                const auto error=target-activeBody->body.angular.velocity;
                const float yawError=simd_dot(error,pose.columns[1].xyz);
                const float pitchError=simd_dot(error,pose.columns[0].xyz);
                // Trim only slow persistent drift, never integrate a turn
                // command, a manual override or a saturated input.
                // Coast-down is not persistent drift. Pause trim learning
                // after either kind of yaw input, while rate damping continues.
                if(yaw||c.yaw)trimPause=150;
                else if(trimPause>0)--trimPause;
                else if(std::abs(yawError)<.18f)
                    yawTrim=std::clamp(yawTrim+yawError*(2.6f/30.f),-.65f,.65f);
                yaw=std::clamp(3.5f*yawError+yawTrim,-1.f,1.f);
                pitch=std::clamp(3.5f*pitchError,-1.f,1.f);
                // A right tilt, like a right swipe, lowers the right side.
                // Track the requested bank; on release retain automatic leveling.
                if(length>.1f){
                    const float bank=std::atan2(pose.columns[0].y,pose.columns[1].y);
                    const float rate=simd_dot(activeBody->body.angular.velocity,forward);
                    const float bankError=bank+.61086524f*roll; // up to 35 degrees
                    roll=std::abs(bankError)>.003f||std::abs(rate)>.003f
                        ?std::clamp(3.5f*(rate+bankError),-1.f,1.f):0.f;
                }
            }else if(activeBody&&roll==0&&c.roll==0){
                // Keep full manual bank authority. On release, level the
                // wings without forcing altitude, heading or pitch.
                const auto pose=world.modelWorld(*world.drivenModel(),0);
                const auto nose=pose.columns[2].xyz;
                if(std::abs(nose.y)<.98f){
                    const float bank=std::atan2(pose.columns[0].y,pose.columns[1].y);
                    const float rate=simd_dot(activeBody->body.angular.velocity,nose);
                    if(std::abs(bank)>.005f||std::abs(rate)>.01f)
                        roll=std::clamp(1.45f*bank+.54f*rate,-1.f,1.f);
                }
            }
            if(c.yaw==0)c.yaw=yaw;
            if(c.pitch==0)c.pitch=pitch;
            if(c.roll==0)c.roll=roll;
        }
        if(profile==Flight){
            c.throttle=std::clamp(forward,-1.f,1.f);
            // A pivoted vertical lift engine needs thrust plus rearward
            // cyclic to fly backwards. Let its authored controls move it.
            if(c.throttle<0&&rotor){
                if(!in.freeLook)c.pitch=std::clamp(c.pitch+.30f*c.throttle,-1.f,1.f);
                c.throttle=-c.throttle;
            }
        }
        in.aircraft={c.throttle,c.yaw,c.pitch,c.roll};
        in.landSea=c;
        in.soldier.jump=(held|pressed)&Jump; // c_PIAction on a mounted object.
        in.soldier.forward=c.throttle;in.soldier.strafe=c.yaw;
        in.soldier.mouseX=c.lookX;in.soldier.mouseY=c.lookY;
        if(pressed&Seat)in.seat=2;
        if(seatRequest){in.seat=seatRequest;seatRequest=0;}
        if(pressed&Next){in.seat=1;in.nextItem=false;}
    } else {
        // The original infantry path accepts only the three keyboard states.
        auto keyAxis=[](float value){return value>.32f?1.f:value<-.32f?-1.f:0.f;};
        in.soldier.forward=keyAxis(forward);
        in.soldier.strafe=keyAxis(strafe);
        if(auto lower=world.localPlayerOwner().soldier();lower&&lower->lowerAnimation()&&
            (lower->lowerAnimation()->flags()&8))in.soldier.strafe=0;
        const float precision=zoomed?.55f:1.f;
        in.soldier.mouseX=soldierMouseAxis(dx*gain,1.f/30,infantry.sensitivity)+precision*gyroX/3.f;
        in.soldier.mouseY=soldierMouseAxis(dy*gain,1.f/30,infantry.sensitivity,infantry.invert)+precision*gyroY/2.5f;
        in.soldier.jump=pressed&Jump;
        in.soldier.parachute=pressed&Parachute;
        in.soldier.prone=pressed&Prone;
        in.soldier.crouch=held&Crouch;
        in.soldier.walk=held&Walk;
    }
    dx=dy=gyroX=gyroY=0;pressed=0;
    return in;
}

Match::Match(const std::filesystem::path& level,int side,int chosen,unsigned count,const Progress& progress,const FrontMatchSettings* match,
        const GameModActivation* activeMod,std::array<uint32_t,2> display)
        :team(side),kit(chosen) {
    progress(1);
    initializeRetailValuesForLevel(level);
    // A mod may inherit a level from BF1942. Keep the selected mod's archives
    // first even when the file containing the level is in the base game.
    if(activeMod)activeMod->mountLevel(assets,level);else assets.mountLevel(level);
    const bool coop=match?match->versusAI:count>0;
    const std::string script=match?match->levelScript():(coop?"Coop.con":"Conquest.con");
    if(activeMod)overlay.mount(*activeMod,assets,script);
    const bool ctf=match&&match->captureTheFlag;
    const std::string placement=coop?"SinglePlayer":ctf?"Ctf":"Conquest";
    assets.levelScriptMode={LevelScriptMode::Role::ClientServer,coop?4u:ctf?1u:2u};
    if(match&&coop&&!match->cooperative)assets.levelScriptMode={LevelScriptMode::Role::Single,2};
    if(match)assets.levelScriptMode.serverName=match->serverName;
    terrain=Terrain::load(assets,level.stem().string());
    const auto& prefix=terrain.prefix;
    levelRender=LevelRenderSettings::load(assets,prefix);
    const auto& fog=levelRender.fog;
    assistReach=std::min(85.f,fog.enabled?std::min(fog.end*.92f,fog.viewDistance):fog.viewDistance);
    demand(assets.contains(prefix+"/"+canonical(script)),coop?"No co-op for this map. Choose 0 bots.":"Missing selected game mode script.");
    const auto common=assets.text("objects/soldiers/common/commonsoldierdata.inc");
    fov=VehicleViewSettings::load(assets.text("Settings/Default/Controls/Land.con"),assets.text("Settings/VideoDefault.con")).fieldOfView;
    vehicleFov=fov;
    auto settings=SoldierPreviewSettings::load(common);
    animations=loadArmedAnimations(assets,script);
    cameras=SoldierPoseCameras::load(common);
    limits=SoldierLookLimits::load(common);
    contacts=loadContactMaterials(assets,"bf1942/game/materialmanagerdefine.con");
    demand(contacts.complete(),"Incomplete contact materials");
    progress(2);
    auto bindings=overlay.vehicleBindings();
    scene=Scene::load(assets,prefix,&terrain,&bindings.liveStructures,levelRender.objectLightmaps,&variant);
    bindings.staticScene=&scene;
    scenery=std::make_unique<SceneAnimation>(scene);
    progress(3);
    conquest=ConquestCatalog::loadScript(assets,prefix,script,true);
    auto view=activeMod?overlay.vehicleView(*activeMod,assets,level):nullptr;
    {
        vehicles=VehicleModels::load(view?*view:assets,prefix,placement,conquest,true,bindings);
        if(ctf){
            demand(vehicles.levelSpawns&&!vehicles.levelSpawns->bases.empty(),"No flag bases in the selected capture-the-flag script");
            conquest.bases=vehicles.levelSpawns->bases;
            conquest.settings.scoreLimit=match->scoreLimit;
        }
        overlay.resolveSources(vehicles);
    }
    if(coop)std::stable_partition(vehicles.vehicles.begin(),vehicles.vehicles.end(),
        [](const auto& m){return !m.spawnPlacement||!m.spawnPlacement->parent;});
    kits=KitMenuProfile::load(assets,prefix,vehicles.roster);
    std::vector<std::string> names;
    for(auto& [id,list]:kits.teams)for(auto& [index,k]:list)names.push_back(k.objectTemplate);
    appendMapKitNames(names,vehicles);
    inventory=SoldierInventoryCatalog::load(assets,names);
    progress(4);
    {
        auto all=vehicles;
        auto add=[&](const auto& entry){
            if(std::none_of(all.vehicles.begin(),all.vehicles.end(),[&](const auto& v){return v.name==entry.first;}))
                all.vehicles.push_back(entry.second);
        };
        for(auto& p:vehicles.spawnTemplates)add(p);
        for(auto& p:vehicles.weaponTargets)add(p);
        std::set<std::string> visited;
        const auto n=all.vehicles.size();
        for(size_t i=0;i<n;i++){
            auto branches=all.vehicles[i].variantTrees;
            if(branches&&visited.insert(all.vehicles[i].name).second)
                for(size_t j=1;j<branches->outcomes.size();j++)all.vehicles.push_back(branches->outcomes[j].model);
        }
        shakes=CameraShakeDefinitions::forVehicles(assets,all);
        auto count=all.vehicles.size();
        auto hand=inventory.weaponProjection();
        all.vehicles.insert(all.vehicles.end(),hand.vehicles.begin(),hand.vehicles.end());
        weapons=VehicleWeaponCatalog::load(assets,all,[&](const std::string& id){return shakes.find(id)!=nullptr;});
        all.vehicles.resize(count);
        overlay.bindAttachments(weapons);
        if(auto binding=all.componentBinding)for(const auto& [id,def]:weapons.weapons){
            if(def.handheld||def.input!="c_pialtfire"||!binding("",id.c_str(),"previewcontrol"))continue;
            auto found=weapons.projectiles.find(def.projectile);
            if(found==weapons.projectiles.end()||found->second.model.nodes.empty())continue;
            const auto& root=found->second.model.nodes.front();
            auto mesh=weapons.meshes.find(root.mesh);if(mesh==weapons.meshes.end())continue;
            // Tiny, remote helper triangles enlarge the bbox. Measure the
            // marker body from the central 75 percent of rendered vertices.
            std::vector<float> radii;
            for(auto& part:mesh->second.parts)for(auto& v:part.vertices)
                radii.push_back(std::max(std::abs(v.position.x*root.meshScale.x),std::abs(v.position.y*root.meshScale.y)));
            if(radii.empty())continue;
            auto q=radii.begin()+radii.size()*3/4;
            std::nth_element(radii.begin(),q,radii.end());
            if(*q>.0001f&&std::isfinite(*q))previewObjects.emplace(def.projectile,2.f*(*q));
        }
        if(overlay.mountedTracers()){
            tracers.load(assets,weapons,overlay.muzzleSources());
            tracers.alignFlashOrigins(all,weapons);
        }
        loadEffects(all,view?*view:assets);
    }
    view.reset();
    damage=DamageMaterials::load(assets);
    auto spawns=SoldierSpawnCatalog::load(assets,prefix,vehicles,placement);
    demand(spawns.soldierTemplates.count(team)&&kits.teams.count(team),"Missing team spawn data");
    if(!kits.hasKit(team,kit))kit=kits.teams.at(team).begin()->first;
    progress(5);
    hands=std::make_unique<SoldierFirstPersonModel>(assets,SoldierVisualDefinition::load(assets,spawns.soldierTemplates.at(team)));
    for(auto& [name,item]:inventory.items){
        try{
            items[name]=std::make_unique<HandheldModel>(assets,
                HandheldVisualDefinition::load(assets,item.name,overlay.visualSource(item.source,item.name),inventory.geometryDeclarations),
                animations.definitions);
        }catch(const std::exception& e){LOGI("Optional %s: %s",name.c_str(),e.what());}
    }
    V3 origin={terrain.worldSize*.65f,0,terrain.worldSize*.60f};
    origin.y=terrain.facetedCollisionSurfaceAt(origin.x,origin.z).height+1;
    soldier=std::make_unique<SoldierPreview>(terrain,scene,contacts.materials,settings,
        origin,&animations.definitions,&cameras,-1.57f,&limits,true);
    soldier->configureHealth(common,damage);
    soldier->configureParachute(common);
    world=std::make_unique<JeepLiveWorld>(vehicles,terrain,scene,contacts.materials,&damage,&variant);
    overlay.bindWorld(*world);
    if(tracers.enabled()){
        world->mountedShot=[this](uint64_t id,const auto& weapon,const auto& shot,const M4& node,const std::string& parent){
            tracers.start(id,weapon,shot,node,parent);
        };
        world->handShot=[this](uint64_t id,const auto& weapon,const auto& shot,const M4& pose,int player){
            tracers.start(id,weapon,shot,pose,{},player);
        };
    }
    world->configureSceneAnimation(*scenery);
    world->localFireFeedback=[this]{haptics.fire(world->driving());};
    world->weaponEvent=[this](const VehicleWeaponEvent& event){
        if(tracers.enabled())tracers.event(event,world->frames());
        try{present(event);}catch(const std::exception& e){LOGI("Effect: %s",e.what());}
    };
    if(particles){
        world->configureParticleObjects(*particles);
        auto update=[this](float dt,bool integrate){
            if(!particles)return;
            float g=-14.729999542236328f;V3 wind{};
            if(world->modelCount()){
                auto& p=world->dynamics(0).parameters;g=p.gravity;wind=p.wind;
            }
            try{
                if(integrate)particles->integrateObjects(dt,g,wind);
                else{
                    retireArmorEffects();
                    updateEngineEffects();
                    updateAttachedEffects();
                    if(hasWearableEffects)updateWearableEffects(dt);
                    weather.update(dt,camera);
                    particles->setView(camera);
                    particles->update(dt,g,wind);
                }
            }catch(const std::exception& e){
                LOGI("Particle %s step: %s",integrate?"integration":"update",e.what());
            }
        };
        world->effectsUpdated=[update](float dt){update(dt,false);};
        world->effectsIntegrated=[update](float dt){update(dt,true);};
    }else world->effectsUpdated=[this](float){retireArmorEffects();};
    world->configureLifecycle(spawns,team);
    const bool hosted=match&&(!match->versusAI||match->cooperative);
    RespawnClock initial;
    if(hosted){initial.waitInterval=match->spawnTime;initial.fixedDelay=match->spawnDelay;}
    world->spawnClock()=loadRespawnSettings(assets,prefix,script,initial);
    world->configureCombatArea(CombatAreaSettings::load(assets,prefix));
    world->soldierSpawned=[this](SoldierPreview&){
        if(team!=world->playerState().team){
            team=world->playerState().team;
            if(!kits.hasKit(team,kit))kit=kits.teams.at(team).begin()->first;
            hands=std::make_unique<SoldierFirstPersonModel>(assets,SoldierVisualDefinition::load(assets,
                world->spawnCatalog().soldierTemplates.at(team)));
        }
        bindSoldier();
        world->chooseSoldierKit(kits.teams.at(team).at(kit).objectTemplate);
    };
    if(match){
        conquest.settings.maxPlayers=int(match->players);
        conquest.settings.ticketRatio=match->ticketRatio;
        conquest.settings.ticketLossPerDeath=match->ticketLossPerDeath;
        conquest.settings.timeLimitSeconds=match->timeLimit;
    }
    world->configureVehicleSpawners(conquest.settings.maxPlayers,1);
    const auto park=prefix+"/openbf42/vehiclepark.tsv";
    if(!coop&&match&&match->players==1&&activeMod&&activeMod->isTrainingLevel(level)&&assets.contains(park)){
        world->configureVehiclePark(assets.text(park));
        const auto index=prefix+"/openbf42/directory.tsv";
        if(assets.contains(index)){
            currentPage=activeMod->trainingPage;
            std::istringstream rows(assets.text(index));std::string line;
            std::getline(rows,line);
            std::set<std::string> seen;
            size_t used=0;
            while(std::getline(rows,line)){
                if(line.empty()||line=="\r")continue;
                ParkRow r{};std::istringstream in(line);
                demand(bool(in>>r.code>>r.label>>r.source>>r.page>>r.airStart)&&r.page<=1024&&
                       r.code.size()<=12&&r.label.size()<=128&&r.source.size()<=128&&
                       seen.insert(r.code).second,"Invalid paged vehicle directory");
                r.local=SIZE_MAX;
                if(r.page==currentPage){
                    const auto& bay=world->parkBays().at(used);
                    demand(bay.code==r.code&&bay.label==r.label&&bay.source==r.source,
                           "Vehicle park directory and page differ");
                    r.local=used++;
                }
                directory.push_back(std::move(r));
            }
            demand(used==world->parkBays().size(),"Incomplete park directory");
        }
    }
    world->conquestSpawnerChanged=[this](int group,int t,bool active){world->setVehicleSpawnerGroup(group,t,active);};
    world->conquestControlChanged=[this](const auto&,const auto& event){if(bots)bots->applyControlEvent(event);};
    world->configureConquest(conquest,hosted,hosted?std::optional<float>(match->startDelay):std::nullopt);
    random.seed=1;
    bindSoldier();
    world->beginInitialSpawn(*soldier);
    world->configureCameraShakes(shakes);
    world->configureWeapons(weapons,[this]{return random.next();},[]{
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    },&effects,coop?&identities:nullptr);
    world->configureSoldierInventory(inventory,common);
    world->bindLocalSoldierObject(*soldier);
    world->configureSoldierView(fov);
    // The local and hosted simulation share the same vehicle registry. Install
    // presentation callbacks on both the initial and all later generations.
    for(size_t i=0;i<world->modelCount();i++)bindVehicleEffects(i);
    world->vehicleSpawned=[this](size_t i){bindVehicleEffects(i);};
    progress(6);
    if(coop){
        bots=std::make_unique<AiHostedRound>(assets,level,terrain,vehicles,*world->conquestState(),
            *world,display,count,spawnSeed,25,&vehicleFov,match,&scene);
        world->hostedSoldiers=[this]{return bots->soldierActors();};
        world->appendHostedConquestPlayers=[this](auto& players){
            for(size_t i=0;i<bots->botCount();++i){
                auto& b=bots->bot(i);auto o=b.controlledObject();
                players.push_back({b.player.id,b.player.team,b.player.alive,o?o->worldPosition():V3{}});
            }
        };
        world->hostedVehicleStep=[this]{bots->step();};
    }
    LOGI("Level %s, %zu instances, %zu objects, %zu bots",prefix.c_str(),scene.instances.size(),
         world->modelCount(),bots?bots->botCount():0);
}

HandheldModel* Match::selected(){
    auto inv=world->soldierInventory();
    if(!inv||!inv->selectedItem())return nullptr;
    auto it=items.find(canonical(inv->itemName()));
    return it==items.end()?nullptr:it->second.get();
}

void Match::bindSoldier(){
    hands->resetForSpawn();
    hands->definition.rig->geometryDeclarations=inventory.geometryDeclarations;
    viewSerial=seatSerial=ikSerial=0;handsVisible=true;
    poseVehicle=nullptr;mounted.reset();
    body=std::make_unique<SoldierBodyVisualModel>(assets,hands->definition,animations.definitions,variant);
    if(std::any_of(hands->definition.parts.begin(),hands->definition.parts.end(),
        [](const auto& p){return p.firstPerson==1&&p.randomVariants;}))hands->setSpawnParts(body->definition);
    for(auto& p:items)p.second->reset();
    soldier->configureProjectileGeometry(assets,body->definition,[this]() -> const SkeletalPose& {
        return soldier->firstPersonAnimation()?hands->skeleton():body->body.skeleton();
    });
    soldier->configureSpeechAnimations(animations.speechConnections);
    soldier->observeBodyVisual([this](float seconds,const auto&){animate(seconds);});
    soldier->observeBoundVisual([this](float seconds,const auto& rng){
        bindItemPose();
        if(!soldier->firstPersonAnimation())body->updateBound(seconds,0,soldier->seated(),rng);
    });
    soldier->observeFaceAnimation([this](const std::string& state,const auto& rng){body->setFaceState(state,rng);});
    soldier->observeWeaponAnimation([this](const std::string& item,const std::string& state,const auto& rng){
        auto i=items.find(canonical(item));int target=animations.definitions.find(state);
        if(i!=items.end()&&target>=0)i->second->setAnimationState(target,rng);
    });
    soldier->observeWeaponVisual([this](const std::string& item,float seconds,const auto& rng){
        auto i=items.find(canonical(item));if(i!=items.end())i->second->advance(seconds,rng);
    });
}

void Match::mountedPose(MountedSoldierIkBindings::Phase phase){
    if(!soldier->seated()||soldier->dead())return;
    auto model=world->drivenModel(),control=world->occupiedControlNode();
    auto parent=soldier->state().object.parent;
    if(!model||!control||!parent)return;
    auto& graph=world->dynamics(*model).graph;
    if(poseVehicle!=&graph.model){
        mounted=std::make_unique<MountedSoldierIkBindings>(graph.model,weapons);
        poseVehicle=&graph.model;
    }
    mounted->update([&](const auto& bone,const auto& target){
        bool found=body->body.applyIk(bone,target);
        hands->applyIk(bone,target);
        return found;
    },control,graph.index(*parent),phase,soldier->state().object.worldTransform(),
    [&](size_t n){return world->modelWorld(*model,n);},[&](size_t n){
        for(auto* object=&graph.nodes[n]->object;object;object=object->parent)if(object->flags&1)return false;
        return !world->modelRemoved(*model);
    });
}
void Match::animate(float seconds){
    auto upper=soldier->upperAnimation();auto lower=soldier->lowerAnimation();
    if(!upper||!lower||soldier->removed())return;
    world->setSoldierWeaponWorld(std::nullopt);
    if(viewSerial!=soldier->visualResetSerial()){
        viewSerial=soldier->visualResetSerial();hands->reset();body->body.resetForViewChange();handsVisible=true;
    }
    if(seatSerial!=soldier->seatAnimationSerial()){
        seatSerial=soldier->seatAnimationSerial();body->body.setPelvisDisabled(soldier->pelvisAnimationDisabled());
    }
    if(ikSerial!=soldier->ikClearSerial()){
        ikSerial=soldier->ikClearSerial();hands->clearAllIk();body->body.clearAllIk();
    }
    mountedPose(MountedSoldierIkBindings::Phase::BeforeBody);
    auto zoom=world->soldierZoomView();
    auto inventory=world->soldierInventory();
    hands->advanceHandOffset(zoom?zoom->handOffsetTarget:(inventory?inventory->handOffsetTarget():V3{}));
    hands->advanceFovModifier(zoom?zoom->soldierFieldOfViewModifier:1.f);
    if(soldier->firstPersonAnimation()){
        hands->update(*upper,soldier->look().cameraRelative(soldier->cameraOffset()),
            soldier->cameraShakeTransform(),hands->currentHandOffset(),soldier->overlayAnimation());
    }else{
        body->updateBody(*lower,*upper,{soldier->look(),soldier->state().support.flags,seconds,false},soldier->overlayAnimation());
    }
    mountedPose(MountedSoldierIkBindings::Phase::AfterBody);
    bindItemPose();
}
void Match::bindItemPose(){
    if(soldier->removed()||soldier->seated())return;
    if(soldier->firstPersonAnimation()&&!hands->hasSampledPose())return;
    auto pose=soldier->firstPersonAnimation()?&hands->skeleton():&body->body.skeleton();
    if(auto item=selected()){
        int hand=pose->find("Bip01 R Hand");
        if(hand>=0){
            item->selectChildVariants(world->soldierInventory()->selectedItem()->childVariantNames());
            item->update(pose->world.at(hand));
            world->setSoldierWeaponRelative(item->root());
        }
    }
}

void Match::adjustAim(JeepLiveInput& input,float strength){
    const int prior=assistTarget;
    assistTarget=-1;
    if(!bots||strength<=0||!world->playerState().alive||soldier->dead()||world->driving()||
       soldier->seated()||soldier->removed()||!soldier->firstPersonAnimation())return;
    auto inv=world->soldierInventory();
    auto item=inv?inv->selectedItem():nullptr;
    if(!item||!item->enabled())return;
    auto& look=input.soldier;
    V2 delta={look.mouseX*3.f,look.mouseY*2.5f};
    bool zoom=item->zoom().zoomed();
    bool focused=input.altFire||input.fire||zoom;
    if((!focused&&simd_length_squared(delta)<.000625f)||simd_length_squared(delta)>16.f)return;
    auto view=soldier->cameraWorld();
    V3 eye=view.columns[3].xyz;
    auto zoomView=world->soldierZoomView();
    float ratio=zoom&&zoomView?std::clamp(zoomView->fieldOfView/fov,.24f,1.f):1.f;
    float radius=ratio*(focused?5.5f:3.5f);
    struct Candidate {size_t index;int id;float cost;V3 point;V2 error;};
    std::array<Candidate,64> candidates;
    unsigned count=0;
    for(size_t i=0;i<bots->botCount()&&count<candidates.size();i++){
        auto& b=bots->bot(i);auto* actor=b.soldier();
        if(!b.player.alive||b.player.team==world->playerState().team||!actor||actor->removed()||
           actor->dead()||actor->seated()||(actor->state().object.flags&1)||
           b.controlledObject()!=&actor->state().object)continue;
        V3 center=actor->state().object.worldPosition();
        V3 offset=center-eye;
        if(simd_length_squared(offset)>assistReach*assistReach||simd_dot(offset,view.columns[2].xyz)<.6f)continue;
        // Interpolate between the live body root and stance-dependent eye.
        V3 point=center+(actor->cameraObjectWorld().columns[3].xyz-center)*.48f;
        auto error=aimError(view,point,assistReach);
        if(!error)continue;
        float gap=simd_length(*error);
        if(gap>=radius)continue;
        float cost=gap*(b.player.id==prior?.66f:1.f)+.002f*simd_length(offset);
        candidates[count++]={i,b.player.id,cost,point,*error};
    }
    std::sort(candidates.begin(),candidates.begin()+count,[](auto& a,auto& b){return a.cost<b.cost;});
    for(unsigned i=0;i<std::min(count,3u);i++){
        auto& c=candidates[i];
        try{
            if(!bots->clearPlayerView(c.index,eye,c.point))continue;
        }catch(const std::exception& e){
            if(!sightDiagnostic)LOGI("Skipping unresolved sight test: %s",e.what());
            sightDiagnostic=true;continue;
        }
        auto next=assistedDelta(delta,c.error,strength,radius,focused);
        look.mouseX=next.x/3.f;look.mouseY=next.y/2.5f;
        assistTarget=c.id;
        return;
    }
}
M4 Match::vehicleVisualWorld(size_t i,size_t node)const{
    if(i<rigs.size())node=rigs[i].wheelSource(node);
    auto pose=world->modelWorld(i,node);
    auto& dynamics=world->dynamics(i);
    if(dynamics.runningGear)dynamics.runningGear->pose(dynamics.graph,node,pose);
    if(i<rigs.size()&&node<rigs[i].lift.size()&&rigs[i].lift[node]>0){
        const auto parent=world->modelDefinition(i).nodes[node].parent;
        pose.columns[3].xyz+=world->modelWorld(i,size_t(parent)).columns[1].xyz*rigs[i].lift[node];
    }
    return pose;
}
void Match::prepareTracks(){
    trackJobs.clear();
    // Multiple display frames may present one simulation tick. Springs,
    // terrain contacts and wheel travel cannot change between those draws.
    // Preserve the separate visual clock for engine-driven animations.
    const auto tick=world->frames();
    if(gearTick==tick&&!visualTrackClock&&rigs.size()==world->modelCount())return;
    gearTick=tick;visualTrackClock=false;
    rigs.resize(world->modelCount());
    for(size_t i=0;i<rigs.size();++i){
        auto& rig=rigs[i];
        if(world->modelRemoved(i)){
            if(rig.model)rig={};
            continue;
        }
        auto& model=world->modelDefinition(i);
        if(rig.parked&&world->parkedForInspection(i)&&rig.model==&model)continue;
        if(rig.model!=&model){
            rig={};rig.model=&model;
            std::map<size_t,Rig::Contact> supportByNode;
            for(size_t n=0;n<model.nodes.size();++n){
                auto& part=model.nodes[n];
                if(part.animatedSkin.empty()||part.mesh.empty()||part.type!="animatedbundle")continue;
                // A state-machine animation can attach effects to a bone
                // without using the spring-driven track skinning path.
                if(part.properties.count("setanimationstate")||part.properties.count("addskeletonik")||
                   part.properties.count("useskeletonpartasmain"))continue;
                if(part.animationBoneNodes.empty()&&(!part.properties.count("setanimatedtexturespeed")||
                   !part.properties.count("createskeleton")))continue;
                auto src=vehicles.meshes.find(part.mesh);
                if(src==vehicles.meshes.end())continue;
                rig.tracks.emplace(n,std::make_unique<VehicleTrackMesh>(assets,model,n,src->second));
                for(auto& [driver,samples]:rig.tracks.at(n)->treadSupports(model)){
                    auto& c=supportByNode[driver];c.spring=driver;
                    for(auto v:samples)c.depth=std::max(c.depth,float(v.y));
                    c.tread.insert(c.tread.end(),samples.begin(),samples.end());
                }
                auto contacts=contactWheelVisuals(model,vehicles,n);
                rig.contactVisuals.insert(rig.contactVisuals.end(),contacts.begin(),contacts.end());
            }
            // A mod may use a short contact mesh under a separately
            // modelled tyre. Measure geometry in the spring's local space.
            for(const auto& spring:world->dynamics(i).springs){
                const auto index=spring.first;
                const auto& part=model.nodes[index];
                if(!part.initiallyVisible()||part.parent<0)continue;
                if(std::find(rig.contactVisuals.begin(),rig.contactVisuals.end(),index)!=rig.contactVisuals.end())continue;
                const auto found=vehicles.meshes.find(part.mesh);
                if(found==vehicles.meshes.end())continue;
                const VisualBox box(found->second);
                if(!box.valid)continue;
                auto& c=supportByNode[index];c.spring=index;c.wheel=&found->second;
                c.low=box.low;c.high=box.high;c.scale=part.meshScale;
            }
            // A landing-gear assembly may give one Spring the visible
            // tyre, and a sibling at the same pivot the actual contact.
            // Copy the physical pose only for a unique matching rest frame.
            const auto& springs=world->dynamics(i).springs;
            if(!springs.empty())for(size_t n=1;n<model.nodes.size();++n){
                const auto& part=model.nodes[n];
                if(part.type!="spring"||!part.initiallyVisible()||springs.count(n)||part.parent<0)continue;
                const auto found=vehicles.meshes.find(part.mesh);
                if(found==vehicles.meshes.end())continue;
                const VisualBox box(found->second);
                if(!box.valid)continue;
                size_t source=SIZE_MAX;
                for(const auto& [j,spring]:springs){
                    const auto& other=model.nodes[j];
                    if(other.parent!=part.parent||!simd_equal(other.relative,part.relative))continue;
                    if(source!=SIZE_MAX){source=SIZE_MAX;break;}
                    source=j;
                }
                if(source==SIZE_MAX)continue;
                if(rig.wheelSources.empty())rig.wheelSources.resize(model.nodes.size(),SIZE_MAX);
                rig.wheelSources[n]=source;
                auto& support=supportByNode[source];support.spring=source;
                if(!support.wheel||std::abs((box.high.y-box.low.y)*part.meshScale.y)>
                   std::abs((support.high.y-support.low.y)*support.scale.y)){
                    support.wheel=&found->second;support.low=box.low;support.high=box.high;support.scale=part.meshScale;
                }
            }
            if(!supportByNode.empty())rig.lift.resize(model.nodes.size());
            auto& dynamics=world->dynamics(i);
            if(!supportByNode.empty()||!rig.tracks.empty())
                dynamics.runningGear=std::make_unique<VehicleRunningGear>(dynamics.graph.nodes[0]->object.worldTransform());
            const auto& root=model.nodes.front();
            const bool aircraft=!supportByNode.empty()&&root.type=="playercontrolobject"&&vehicleCategory(root)==2;
            for(auto& [node,contact]:supportByNode){
                auto response=dynamics.responses.find(node);
                if(contact.wheel&&response!=dynamics.responses.end()){
                    const auto grip=response->second.grip;
                    if(grip&(2u|4u|8u|32u)){
                        contact.rim=WheelEnvelope::measure(contact.low,contact.high,contact.scale);
                        if(contact.rim.radius>0)
                            dynamics.runningGear->wheel(dynamics.graph,node,contact.rim.radius,aircraft||(grip&8u)!=0);
                    }
                }
                rig.supports.push_back(std::move(contact));
            }
        }
        auto& d=world->dynamics(i);
        rig.parked=world->parkedForInspection(i);
        // Collision proxies often end inside the visible tread. Use the same
        // suspension axis for wheel and belt presentation. Airborne springs,
        // inverted bodies, damage, chassis and their collision remain intact.
        // An inset contact point can clear the soil even while the linked
        // belt touches it. Require actual ground contact elsewhere in this
        // suspension before correcting a non-contacting tread's lower edge.
        const bool supported=rig.parked||(!rig.tracks.empty()&&
            std::any_of(d.springs.begin(),d.springs.end(),[&](const auto& s){
                return d.graph.nodes[s.first]->terrainIntersection;
            }));
        for(const auto& support:rig.supports){
            const auto j=support.spring;
            auto& lift=rig.lift[j];lift=0;
            if(!rig.parked&&!d.graph.nodes[j]->terrainIntersection&&(!supported||support.tread.empty()))continue;
            const auto point=d.graph.nodes[j]->object.worldPosition();
            const auto& frame=d.graph.nodes[j]->object.parent->worldTransform();
            const auto up=frame.columns[1].xyz;
            if(up.y<=.5f||point.x<0||point.z<0||point.x>terrain.worldSize||point.z>terrain.worldSize)continue;
            const auto height=point.y-terrain.heightAt(point.x,point.z);
            if(height<=0)continue;
            float depth=support.depth*up.y;
            if(!support.tread.empty()&&(frame.columns[0].y!=0||frame.columns[2].y!=0)){
                const V3 axis{frame.columns[0].y,up.y,frame.columns[2].y};
                depth=0;
                for(auto v:support.tread)depth=std::max(depth,simd_dot(axis,v));
            }
            if(support.rim.radius>0){
                const auto axle=originalTransformDirection(frame,model.nodes[j].relative.columns[0].xyz);
                depth=std::max(depth,support.rim.below(axle));
            }else if(support.wheel){
                // A spring can carry a tilted wheel, an eccentric bogie or a
                // long skid. Project the current vertices on world Y rather
                // than sweeping the attachment through a hypothetical turn.
                const auto pose=world->modelWorld(i,j);
                const auto axis=V3{pose.columns[0].y,pose.columns[1].y,pose.columns[2].y}*support.scale;
                const auto lower=simd::min(axis*support.low,axis*support.high);
                if(lower.x+lower.y+lower.z < -std::max(height,depth)){
                    for(const auto& part:support.wheel->parts)for(const auto& v:part.vertices)
                        depth=std::max(depth,-simd_dot(v.position,axis));
                }
            }
            if(height<depth)lift=(depth-height)/up.y;
        }
        for(auto& [n,t]:rig.tracks){
            const auto local=[&](size_t child){
                auto pose=d.graph.nodes.at(child)->object.relativeTransform();
                if(child<rig.lift.size())pose.columns[3].y+=rig.lift[child];
                return pose;
            };
            VehicleTrackMesh::Update job{};
            if(t->followsGround())job=t->prepareTravel(local,d.runningGear->travel());
            else{
                visualTrackClock|=t->hasTextureClock();
                const auto rpm=d.trackEngineState(n);
                job=t->prepare(local,rpm.differentialRPM,rpm.ratio);
            }
            if(!job.positions&&!job.uv)continue;
            // One detailed belt can use more than one core. Geometry and UV
            // for a given vertex are always written by the same job.
            const size_t block=job.positions?1024:4096;
            for(size_t p=0;p<t->mesh.parts.size();++p){
                const size_t count=t->mesh.parts[p].vertices.size();
                for(size_t v=0;v<count;v+=block)
                    trackJobs.push_back({job,p,v,std::min(v+block,count)});
            }
        }
    }
}
void Match::frame(double dt,Controls& keys){
    auto visual=startFrame(dt,keys);
    visual.join();
}
FrameWorkers::Batch Match::startFrame(double dt,Controls& keys){
    FrameWorkers::Scope scope(workers);
    haptics.begin();
    soldier->setFirstPersonAnimation(!soldier->dead()&&world->firstPersonVehicleCamera());
    const bool vehicleInput=world->driving();
    world->update(dt,*soldier,[&](bool mounted){
        // A slow display frame can run several simulation steps before
        // Android switches the on-screen layout and resets the old stick.
        if(vehicleInput&&!mounted)keys.forward=keys.strafe=0;
        auto in=keys.sample(*world);
        adjustAim(in,keys.assist);
        return in;
    });
    if(!soldier->stoppedReason().empty())throw std::runtime_error(soldier->stoppedReason());
    world->holdVehicleObservation((keys.held&Controls::FreeLook)&&touchProfile(*world)!=Flight);
    if(world->driving())world->cameraWorld(float(dt));
    if(auto* sel=world->soldierWeaponSelection())sel->update(float(dt));
    camera=world->playerCamera(*soldier);
    world->updateVehicleCameraFov(vehicleFov);
    for(auto* p:world->retainedSoldiers())if(!p->removed())p->visualUpdate(float(dt));
    if(dt<=0)return {};
    faceJobs.clear();
    if(bots){
        // Body animation still finishes before bound bone copies. Resolve
        // facial clips and all random draws in the original player order.
        if(workers.allows(FrameWorkers::Stage::Animation)&&bots->botCount()>=96){
            SoldierBodyVisualModel::FaceBatch collect(faceJobs);
            bots->updateDisplayFrame(float(dt));
        }else bots->updateDisplayFrame(float(dt));
    }
    prepareTracks();
    // All random draws, clip lookups, suspension samples and texture clocks
    // are complete. Mesh spans and actor-local poses share a single queue.
    // Small updates stay inline. The owner can submit terrain in parallel.
    constexpr size_t facesPerJob=8;
    const auto faceBlocks=(faceJobs.size()+facesPerJob-1)/facesPerJob;
    size_t weight=faceJobs.size()*128;
    for(const auto& job:trackJobs)
        weight+=(job.last-job.first)*((job.update.positions?4:0)+(job.update.uv?1:0));
    const size_t blocks=trackJobs.size()+faceBlocks;
    const unsigned count=blocks>1&&weight>=12288?unsigned(1+weight/28672):0;
    return workers.start(FrameWorkers::Stage::Animation,blocks,1,count,[this](size_t a,size_t b){
        for(;a<b;++a){
            if(a<trackJobs.size()){
                const auto& span=trackJobs[a];
                span.update.run(span.part,span.first,span.last);
            }else{
                const size_t first=(a-trackJobs.size())*facesPerJob;
                const size_t end=std::min(first+facesPerJob,faceJobs.size());
                for(size_t i=first;i<end;++i)faceJobs[i].run();
            }
        }
    });
}
void Match::finish(float dt){
    if(bots)bots->finishDisplayFrame(dt);
    world->finishCameraFrame(dt);
    soldier->finishAnimationFrame();
    if(auto lower=soldier->lowerAnimation()){
        auto inv=world->soldierInventory();
        auto item=inv?inv->selectedItem():nullptr;
        if(auto visible=soldierFirstPersonRenderEnabled(soldier->firstPersonAnimation(),item!=nullptr,lower->flags()))
            handsVisible=*visible;
        if(soldier->firstPersonAnimation()&&item&&item->zoom().zoomed()&&item->zoom().parameters().useScope)
            handsVisible=false;
        soldier->setAnimationRootVisible(!soldier->firstPersonAnimation()||handsVisible);
    }
    for(auto* p:world->retainedSoldiers())p->finishAnimationFrame();
    world->finishSoldierWeaponFrame(dt);
}
unsigned Match::botLives() const {
    unsigned alive=0;
    if(bots)for(size_t i=0;i<bots->botCount();i++)alive+=bots->bot(i).player.alive;
    return alive;
}
}


namespace mobile {
void Match::loadEffects(VehicleModels& models,Vfs& resources){
    try{
        std::vector<std::string> roots(vehicles.spawnerEffectResources.begin(),vehicles.spawnerEffectResources.end());
        std::vector<uint32_t> materials;
        for(auto& [name,weapon]:weapons.weapons){
            if(!weapon.barrelEffect.empty())roots.push_back(weapon.barrelEffect);
            for(auto& p:weapon.childEffects)roots.push_back(p.effect);
        }
        for(auto& [name,p]:weapons.projectiles){
            materials.push_back(uint32_t(p.material));
            if(p.useMMOnEndEffect)materials.push_back(uint32_t(p.secondaryMaterial));
            if(!p.startEffect.empty())roots.push_back(p.startEffect);
            if(!p.endEffect.empty())roots.push_back(p.endEffect);
            for(auto& c:p.childEffects)roots.push_back(c.effect);
        }
        if(models.effectBindings)for(const auto& [name,stages]:models.effectBindings->soldierDamage)
            for(const auto& [threshold,entries]:stages)for(const auto& child:entries)
                if(child.name!="none"&&!models.effectBindings->actionTemplates.count(child.name))roots.push_back(child.name);
        std::set<std::string> wearableRoots,wearableSounds;
        for(const auto& [id,kit]:inventory.kits)for(const auto& [name,part]:kit.kitPartDefinitions){
            if(!part.active)continue;
            for(const auto& child:part.children)
                if(child.type=="effectbundle")wearableRoots.insert(child.name);
            wearableSounds.insert(part.soundScripts.begin(),part.soundScripts.end());
        }
        hasWearableEffects=!wearableRoots.empty()||!wearableSounds.empty();
        roots.insert(roots.end(),wearableRoots.begin(),wearableRoots.end());
        for(const auto& script:wearableSounds)soundBank.load(resources,script,"");
        roots.push_back("e_explgas");
        effectSounds=VehicleEffectSounds::load(resources,models,soundBank,materials,roots);
        for(auto id:materials){
            auto names=effectSounds.collisionTemplateNames(id);roots.insert(roots.end(),names.begin(),names.end());
        }
        roots.insert(roots.end(),vehicles.vehicleEffectResources.begin(),vehicles.vehicleEffectResources.end());
        // Ambient audio already owns scenery scripts. Only add the concrete
        // scene variants to the visual catalogue, without a second audio voice.
        std::set<std::string> sceneryEffects;
        for(const auto& item:scene.objects)if(item.visible&&(item.type=="effectbundle"||item.type=="emitter"||item.type=="light"||item.type=="lensflare"))
            sceneryEffects.insert(item.name);
        roots.insert(roots.end(),sceneryEffects.begin(),sceneryEffects.end());
        particleData=ParticleEffects::load(resources,models,roots);
        for(auto& [name,range]:overlay.distantEffects())particleData.setDistantRange(name,range);
        particles=std::make_unique<ParticleScene>(particleData,effects);
        particles->setWaterLevel(terrain.waterLevel);
        particles->onVisualError([](const std::string& source,const std::string& message){
            LOGI("Skipped effect component %s: %s",source.c_str(),message.c_str());
        });
        particles->startScenery(scene);
        weather.load(resources,levelRender.weatherCommands,particleData);
        LOGI("Particle sprites: %zu",particleData.spriteDefinitions());
    }catch(const std::exception& e){LOGI("Particle setup: %s",e.what());}
}
// The server's simulated hand object and Android's posed third-person model
// are separate. Use the same sampled hand matrix as Renderer::occupant.
// Never write the visual correction into the physics or AI object.
std::optional<M4> Match::remoteHandRoot(size_t i,const std::string& key)const{
    const auto& bot=bots->bot(i);
    auto* actor=bot.soldier();
    if(!actor||actor->removed()||actor->dead()||actor->seated()||!bot.hand.inventory)return {};
    auto* held=bot.hand.inventory->selectedItem();
    if(!held||!held->enabled()||canonical(held->definition().name)!=key)return {};
    auto model=items.find(key);auto* visual=bots->body(i);
    if(!visual||model==items.end())return {};
    auto& skeleton=visual->body.skeleton();
    int hand=skeleton.find("Bip01 R Hand");
    if(hand<0)return {};
    return originalMatrixMultiply(model->second->visualRoot(skeleton.world.at(hand)),actor->state().object.worldTransform());
}
std::optional<V3> Match::handPoint(int player,const std::string& name,V3 offset,float tanY)const{
    const auto key=canonical(name);
    if(player==world->playerState().id){
        auto inv=world->soldierInventory();
        if(!inv||!inv->selectedItem()||canonical(inv->itemName())!=key||world->driving()||!world->playerState().alive)return {};
        auto visual=items.find(key);if(visual==items.end())return {};
        auto root=originalMatrixMultiply(visual->second->root(),soldier->state().object.worldTransform());
        auto point=originalTransformPoint(root,offset);
        if(soldier->firstPersonAnimation()&&handsVisible&&hands->hasSampledPose()){
            // The hands use a different projection from the world. Map the
            // visual endpoint to the same pixel at the same view-space depth.
            auto local=originalTransformPoint(originalRigidInverse(camera),point);
            float handTan=std::tan(hands->currentFieldOfView()*.5f);
            if(local.z>.05f&&handTan>.001f){
                local.x*=tanY/handTan;local.y*=tanY/handTan;
                point=originalTransformPoint(camera,local);
            }
        }
        return point;
    }
    if(bots)for(size_t i=0;i<bots->botCount();++i)if(bots->bot(i).player.id==player){
        if(auto root=remoteHandRoot(i,key))return originalTransformPoint(*root,offset);
        break;
    }
    return {};
}
std::optional<M4> Match::heldEffectPose(uint64_t owner)const{
    const unsigned part=unsigned(owner&0xffff);
    if(!bots||!part||AiHostedRound::presentationId(owner)!=owner)return {};
    for(size_t i=0;i<bots->botCount();++i){
        const auto& bot=bots->bot(i);
        if(AiHostedRound::presentationId(bot.hand.presentationOwner|part)!=owner)continue;
        auto* actor=bot.soldier();
        if(!actor||actor->removed()||actor->dead()||actor->seated()||!bot.hand.inventory)return {};
        auto* held=bot.hand.inventory->selectedItem();
        if(!held||!held->enabled())return {};
        auto& children=held->firearms().definition().childEffects;
        if(part>children.size())return {};
        auto item=remoteHandRoot(i,canonical(held->definition().name));
        if(!item)return {};
        return originalMatrixMultiply(children[part-1].relative,*item);
    }
    return {};
}
void Match::refreshBotEffects(){
    if(!bots||!particles||!world->weaponEvent)return;
    for(const auto& [key,effect]:active){
        if(!key.first||!particles->hasAttachment(effect.id))continue;
        if(auto pose=heldEffectPose(key.second)){
            VehicleWeaponEvent ev;ev.owner=key.second;ev.kind=VehicleWeaponEvent::Kind::MuzzlePose;
            ev.world=*pose;world->weaponEvent(ev);
        }
    }
}
void Match::present(const VehicleWeaponEvent& e){
    using K=VehicleWeaponEvent::Kind;
    if(e.kind==K::Blast)return; // Damage and the associated end effect have their own dispatch.
    bool muzzle=e.kind==K::Muzzle||e.kind==K::MuzzleMove||e.kind==K::MuzzleStop||e.kind==K::MuzzlePose;
    auto key=std::make_pair(muzzle,e.owner);
    if(e.kind==K::MuzzleMove||e.kind==K::MuzzlePose){
        auto i=active.find(key);
        if(i==active.end())return;
        // Retire just the visual binding, never the weapon, an emitted
        // independent particle, or a still playing attached sound.
        if(e.kind==K::MuzzleMove&&i->second.sounds.empty()&&(!particles||!particles->hasSource(i->second.id))){
            active.erase(i);return;
        }
    }
    M4 pose=e.world;
    if(e.kind==K::Muzzle||e.kind==K::MuzzleMove)
        if(auto current=heldEffectPose(e.owner))pose=*current;
    auto setView=[&](uint64_t id){
        if(particles&&muzzle&&e.emitterParent.kind==WeaponEffectParent::Kind::Soldier)
            particles->setFirstPersonFov(id,soldier->firstPersonAnimation()?hands->currentFieldOfView():-1.f);
    };
    auto stop=[&](){
        auto i=active.find(key);if(i==active.end())return;
        if(particles)particles->stop(i->second.id);
        if(world->weaponSound)for(auto& sound:i->second.sounds){
            sound.event.stop=true;
            world->weaponSound(sound.event);
        }
        active.erase(i);
    };
    auto start=[&](const std::string& name,bool attached,bool hit){
        if(name.empty())return;
        ActiveEffect instance;instance.id=++serial;
        if(particles)try{
            particles->start(instance.id,name,pose,hit?V3{}:e.velocity);
            if(e.pooledChild)particles->initializeRenderVisibility(instance.id,camera.columns[3].xyz);
            setView(instance.id);
        }catch(const std::exception& error){LOGI("Visual %s: %s",name.c_str(),error.what());}
        if(world->weaponSound)for(auto& sound:effectSounds.effect(name)){
            GameplaySoundEvent s;s.owner=++serial;s.performance=sound.performance;
            s.pose=pose*sound.relative;s.position=s.pose->columns[3].xyz;
            if(hit){s.controls.engine=e.speed;s.controls.speed=s.controls.external1=e.angle;}
            if(!attached)s.playback=GameplaySoundEvent::Playback::Detached;
            world->weaponSound(s);
            if(attached)instance.sounds.push_back({std::move(s),sound.relative});
        }
        if(attached)active[key]=std::move(instance);
    };
    if(e.kind==K::WeaponSoundMove||e.kind==K::ProjectileMove)
        if(moveSound)moveSound(e.owner,e.world,e.kind==K::WeaponSoundMove?std::optional<bool>{e.attachToListener}:std::nullopt);
    switch(e.kind){
    case K::Muzzle:case K::ProjectileStart:stop();start(e.effect,true,false);break;
    case K::MuzzleStop:stop();break;
    case K::ProjectileStop:stop();start(e.effect,false,false);break;
    case K::Impact:case K::EndEffect:{
        bool hit=e.kind==K::Impact;
        bool useMaterial=hit?e.effect.empty():(e.materialEffect||e.attackerMaterial!=UINT32_MAX);
        start(useMaterial?effectSounds.collisionTemplate(e.attackerMaterial,e.targetMaterial,e.effectSelectionAngle):e.effect,false,hit);
        break;
    }
    case K::ProjectileMove:case K::MuzzleMove:case K::MuzzlePose:
        if(auto i=active.find(key);i!=active.end()){
            if(particles){
                if(e.kind==K::MuzzlePose)particles->moveAttached(i->second.id,pose);
                else particles->move(i->second.id,pose,e.velocity);
            }
            setView(i->second.id);
            // Each sound may belong to a differently placed child bundle.
            if(moveSound)for(const auto& sound:i->second.sounds)
                moveSound(sound.event.owner,pose*sound.relative,std::nullopt);
        }
        break;
    default:break;
    }
}
}

namespace mobile {
void Match::updateEngineEffects(){
    if(!particles||engineEffects.empty())return;
    const auto eye=camera.columns[3].xyz;
    engineEffects.erase(std::remove_if(engineEffects.begin(),engineEffects.end(),[&](EngineEffect& e){
        auto stop=[&]{if(e.running){particles->stop(e.owner);e.running=false;}};
        if(e.model>=world->modelCount()||world->modelRemoved(e.model)){stop();return true;}
        auto& body=world->dynamics(e.model);
        const auto& def=body.graph.model.engineRender.at(e.visual);
        const auto& state=body.engineVisuals.engines.at(e.visual);
        if(state.selected!=e.level||body.destroyed(def.engineNode)){stop();return false;}
        const auto& source=def.levels[e.level][e.node];
        try{
            // The selected engine branch has a moving local basis. Resolve
            // only this attachment's ancestors without allocating per frame.
            M4 pose=matrix_identity_float4x4;
            for(int n=int(e.node);n>=0;){
                const auto& item=def.levels[e.level][n];
                if(!item.initiallyVisible()){stop();return false;}
                pose=originalMatrixMultiply(pose,item.parent<0?state.relative[e.level]:item.relative);
                n=item.parent;
            }
            pose=originalMatrixMultiply(pose,world->modelWorld(e.model,def.lodNode));
            const V3 position=pose.columns[3].xyz;
            auto velocity=rootTangentSpeed(position,body.graph.nodes.front()->object.worldPosition(),
                body.body.linear.velocity,body.body.angular.velocity);
            if(!e.running){
                particles->start(e.owner,source.name,pose,velocity);
                e.running=true;
                particles->initializeRenderVisibility(e.owner,eye);
            }else particles->move(e.owner,pose,velocity);
            particles->visualUpdate(e.owner,simd_distance(position,eye));
        }catch(const std::exception& error){
            LOGI("Engine effect %s: %s",source.name.c_str(),error.what());
            stop();return true;
        }
        return false;
    }),engineEffects.end());
}
// ActiveKitPart physics owns the trigger, cooldown and stance masks. Sample
// that state once per simulation tick for both the player and other soldiers.
void Match::updateWearableEffects(float dt){
    using K=VehicleWeaponEvent::Kind;
    auto stop=[&](WearableEffects& state){
        for(const auto& source:state.sources){
            VehicleWeaponEvent e;e.owner=source.owner;e.kind=K::ProjectileStop;present(e);
        }
        state.sources.clear();
    };
    for(auto& [id,state]:wearableEffects)state.seen=false;
    auto update=[&](size_t id,const auto& hand,const SoldierPreview* actor,const SoldierBodyVisualModel* visual){
        auto* inv=hand.inventory.get();
        if(!inv||!inv->hasActiveParts()||!actor||!visual||actor->removed()||actor->dead()||actor->seated())return;
        const auto& pose=visual->body.skeleton();
        const auto worldPose=actor->state().object.worldTransform();
        for(const auto& part:inv->activeParts()){
            const auto& def=*part.definition;
            const int bone=pose.find(def.bone);
            if(bone<0||size_t(bone)>=pose.world.size())continue;
            const auto root=originalMatrixMultiply(soldierRigidPartRoot(pose.world[bone]),worldPose);
            auto& state=wearableEffects[{id,part.slot}];
            if(state.kit!=hand.kitOwner){stop(state);state={};state.kit=hand.kitOwner;}
            const auto& properties=*def.active;
            const bool firing=part.state.mode==0;
            if(firing&&!state.firing){
                // Detached launch samples finish even for a single input tick.
                if(world->weaponSound)for(const auto& script:def.soundScripts){
                    GameplaySoundEvent s;s.owner=++serial;s.performance=script;
                    s.pose=root;s.position=root.columns[3].xyz;s.attachToListener=id==0;
                    s.playback=GameplaySoundEvent::Playback::Detached;world->weaponSound(s);
                }
                state.remaining=std::max(0.f,properties.burstTime.value_or(0.f));
            }
            state.firing=firing;state.seen=true;
            if(firing)state.remaining=std::max(state.remaining,properties.effectPersistenceFrames/30.f);
            const bool enabled=part.state.mode!=4&&(firing||state.remaining>0);
            if(enabled!=state.active){stop(state);state.active=enabled;}
            state.remaining=std::max(0.f,state.remaining-dt);
            const bool start=state.sources.empty();
            if(start)for(size_t i=0;i<def.children.size();++i){
                const auto& child=def.children[i];
                if(child.type!="effectbundle"||!inv->wearingChild(part.slot,i))continue;
                const bool idle=child.name==canonical(properties.defaultEffect);
                if(idle!=enabled)state.sources.push_back({i,++serial});
            }
            for(const auto& source:state.sources){
                const auto& child=def.children[source.child];
                VehicleWeaponEvent e;e.owner=source.owner;e.kind=start?K::ProjectileStart:K::ProjectileMove;
                if(start)e.effect=child.name;
                e.world=originalMatrixMultiply(child.relative,root);
                e.velocity=actor->state().physics.velocity;present(e);
            }
        }
    };
    update(0,world->localPlayerOwner().hand,soldier.get(),body.get());
    if(bots)for(size_t i=0;i<bots->botCount();++i){
        const auto& bot=bots->bot(i);
        if(bot.hand.inventory&&bot.hand.inventory->hasActiveParts())
            update(i+1,bot.hand,bot.soldier(),bots->body(i));
    }
    for(auto it=wearableEffects.begin();it!=wearableEffects.end();){
        if(it->second.seen){++it;continue;}
        stop(it->second);it=wearableEffects.erase(it);
    }
}
// The spring callback only latches a transition. Start, move and stop the
// emitters at the same simulation boundary as the other vehicle visuals.
void Match::updateAttachedEffects(){
    for(auto it=attachedEffects.begin();it!=attachedEffects.end();){
        const auto id=it->first;
        auto& item=it->second;
        auto stop=[&]{
            if(!item.running)return;
            particles->stop(id);
            if(world->weaponSound)for(auto& event:item.sounds){
                event.stop=true;world->weaponSound(event);
            }
            item.sounds.clear();
            item.running=false;
        };
        if(!item.requested||item.model>=world->modelCount()||world->modelRemoved(item.model)){
            stop();it=attachedEffects.erase(it);continue;
        }
        auto& body=world->dynamics(item.model);
        const auto& source=item.source;
        try{
            if(body.destroyed(item.node)){stop();it=attachedEffects.erase(it);continue;}
            if(source.engineControlled&&!body.engineState(item.node).running){
                stop();++it;continue;
            }
            const auto pose=originalMatrixMultiply(source.relative,body.graph.nodes[item.node]->object.worldTransform());
            const V3 position=pose.columns[3].xyz;
            const auto root=body.graph.nodes.front()->object.worldPosition();
            const auto eye=camera.columns[3].xyz;
            if(!item.running){
                item.running=true;
                if(world->weaponSound)for(const auto& sound:effectSounds.effect(source.effect)){
                    GameplaySoundEvent event;event.owner=++serial;event.performance=sound.performance;
                    event.pose=originalMatrixMultiply(sound.relative,pose);
                    event.position=event.pose->columns[3].xyz;
                    world->weaponSound(event);item.sounds.push_back(std::move(event));
                }
                auto velocity=rootTangentSpeed(position,root,body.body.linear.velocity,body.body.angular.velocity);
                particles->start(id,source.effect,pose,velocity);
                particles->initializeRenderVisibility(id,eye);
            }else{
                if(moveSound&&!item.sounds.empty()){
                    const auto& defs=effectSounds.effect(source.effect);
                    for(size_t i=0;i<item.sounds.size();++i)
                        moveSound(item.sounds[i].owner,originalMatrixMultiply(defs[i].relative,pose),std::nullopt);
                }
                particles->visualUpdate(id,simd_distance(position,eye));
            }
            particles->followRigidBody(id,pose,root,body.body.linear.velocity,body.body.angular.velocity);
        }catch(const std::exception& error){
            LOGI("Attached effect %s: %s",source.effect.c_str(),error.what());
            stop();it=attachedEffects.erase(it);continue;
        }
        ++it;
    }
}
static uint64_t armorEffectOwner(size_t model,size_t node,size_t slot) {
    return (uint64_t(model+1)<<40)|(uint64_t(node+1)<<20)|uint64_t(slot+1);
}
void Match::retireArmorEffects(size_t replacing){
    if(armorEffects.empty())return;
    auto it=replacing==SIZE_MAX?armorEffects.begin():armorEffects.lower_bound({replacing,0});
    while(it!=armorEffects.end()){
        const auto [model,node]=it->first;
        if(replacing!=SIZE_MAX&&model!=replacing)break;
        bool gone=model==replacing||model>=world->modelCount()||world->modelRemoved(model);
        if(!gone){
            const auto& body=world->dynamics(model);
            const auto& parts=body.graph.model.nodes;
            gone=node>=parts.size();
            // A destroyed hull is still a live wreck. Wait for actual disposal
            // of this armor component or any ancestor that owns its subtree.
            for(int i=int(node);!gone&&i>=0;i=parts[i].parent){
                const auto a=body.armor.find(size_t(i));
                gone=a!=body.armor.end()&&a->second.removed;
            }
        }
        if(!gone){++it;continue;}
        auto& stage=*it->second;
        if(particles)for(size_t n=0;n<stage.visual.effects.size();++n)
            particles->releaseOwner(armorEffectOwner(model,node,n));
        if(world->weaponSound)for(size_t n=0;n<stage.sound.sounds.size();++n){
            GameplaySoundEvent end;
            end.owner=armorEffectOwner(model,node,n);
            end.performance=stage.sound.sounds[n].performance;
            end.stop=true;end.playback=GameplaySoundEvent::Playback::Detached;
            world->weaponSound(end);
        }
        stage={};
        it=armorEffects.erase(it);
    }
}
void Match::bindVehicleEffects(size_t model){
    retireArmorEffects(model);
    auto* vehicle=&world->dynamics(model);
    if(particles){
        const auto& def=vehicle->graph.model;
        auto owner=[model](size_t node,size_t index){
            return (uint64_t(2)<<60)|(uint64_t(model+1)<<40)|(uint64_t(node+1)<<20)|uint64_t(index+1);
        };
        bool hasContacts=false;
        for(size_t i=0;i<def.nodes.size();++i){
            const auto& node=def.nodes[i];
            const auto& list=particleData.attached(node);
            if(list.empty())continue;
            if(node.type=="spring"){hasContacts=true;continue;}
            // Firearms and selected engine LOD branches already own their
            // emitters. Do not run the high-detail mesh's copy a second time.
            bool owned=false;
            for(int n=int(i);n>=0&&!owned;n=def.nodes[n].parent){
                const auto& part=def.nodes[n];
                if(part.type=="firearms"||part.type=="handfirearms"||part.type=="projectile")owned=true;
                else if(part.type=="lodobject")for(const auto& visual:def.engineRender)
                    if(visual.lodNode==size_t(n)){owned=true;break;}
            }
            if(owned)continue;
            for(size_t n=0;n<list.size();++n)
                attachedEffects.try_emplace(owner(i,n),AttachedEffect{model,i,list[n]});
        }
        if(hasContacts)vehicle->springEffectTransition=[this,model,vehicle,owner](size_t node,int previous,int material,bool absent){
            const auto& list=particleData.attached(vehicle->graph.model.nodes[node]);
            for(size_t n=0;n<list.size();++n){
                const auto& fx=list[n];
                const auto change=originalSpringEffectMessage(previous,material,absent,particleData.workOnMaterials(fx.effect));
                if(!change)continue;
                if(*change)attachedEffects.try_emplace(owner(node,n),AttachedEffect{model,node,fx}).first->second.requested=true;
                else if(auto it=attachedEffects.find(owner(node,n));it!=attachedEffects.end())it->second.requested=false;
            }
        };
    }
    if(particles)for(size_t i=0;i<vehicle->graph.model.engineRender.size();++i){
        const auto& levels=vehicle->graph.model.engineRender[i].levels;
        for(size_t l=0;l<levels.size();++l)for(size_t n=0;n<levels[l].size();++n){
            auto& node=levels[l][n];
            if(node.type=="effectbundle"&&particleData.startsAtCreation(node.name))
                engineEffects.push_back({model,i,l,n,++serial});
        }
    }
    vehicle->collisionSound=[this](const ObjectContact& contact){
        if(!world->weaponSound)return;
        auto controls=collisionEffectControls(contact.velocity,contact.normal);
        auto sounds=effectSounds.collision(contact.secondMaterial,contact.firstMaterial,controls.speed);
        if(sounds.empty())return;
        auto transform=collisionEffectTransform(contact.worldPoint,contact.normal);
        for(auto& sound:sounds){
            GameplaySoundEvent e;e.owner=++serial;e.performance=sound.performance;e.controls=controls;
            e.pose=transform*sound.relative;e.position=e.pose->columns[3].xyz;
            e.playback=GameplaySoundEvent::Playback::Detached;
            world->weaponSound(e);
        }
    };
    for(auto& [part,armor]:vehicle->armor){
        // A stage can have more than one attached sound. Preserve individual
        // owner IDs across updates and stop only the stage that changed.
        auto state=std::make_shared<ArmorEffectStage>();
        auto update=[this,vehicle,index=part,model,state](bool exploding){
            auto& a=vehicle->armor.at(index);
            const auto& node=vehicle->graph.model.nodes[index];
            const auto transform=vehicle->graph.nodes[index]->object.worldTransform();
            const bool destroyed=exploding||a.destroyed;
            const float hp=destroyed?0.f:a.hitpoints;
            const float fraction=a.maxHitpoints>0?std::clamp(1-hp/a.maxHitpoints,0.f,1.f):0.f;
            auto owner=[&](size_t n){return armorEffectOwner(model,index,n);};
            auto send=[&](const ArmorSoundSelection& stage,bool stop){
                if(!world->weaponSound)return;
                for(size_t n=0;n<stage.sounds.size();n++){
                    auto& sound=stage.sounds[n];
                    GameplaySoundEvent event;event.owner=owner(n);event.performance=sound.performance;
                    event.pose=transform*sound.relative;event.position=event.pose->columns[3].xyz;
                    event.stop=stop;world->weaponSound(event);
                }
            };
            if(!state->committed||!destroyed){
                auto next=effectSounds.select(node,hp,a.lastHitMaterial,a.collisionWithWater);
                // A few base-game vehicles have damage loops but no sound for
                // the final blast. Only an actual blast gets this stock cue.
                if(destroyed&&next.sounds.empty()&&a.parameters.explosionDamage>.001f&&a.parameters.explosionRadius>0){
                    next.sounds=effectSounds.effect("e_explgas");
                }
                if(!state->initialized||state->committed!=destroyed||next.key!=state->sound.key){
                    send(state->sound,true);
                    state->sound=std::move(next);send(state->sound,false);
                }
                if(particles)try{
                    auto visual=particleData.select(node,hp,a.lastHitMaterial,a.collisionWithWater);
                    if(!state->initialized||visual.key!=state->visual.key){
                        for(size_t n=0;n<state->visual.effects.size();n++)particles->stop(owner(n));
                        state->visual=std::move(visual);
                        for(size_t n=0;n<state->visual.effects.size();n++){
                            auto& fx=state->visual.effects[n];
                            particles->start(owner(n),fx.effect,transform*fx.relative,vehicle->body.linear.velocity,fraction,vehicle->graph.model.team);
                        }
                    }
                }catch(const std::exception& e){
                    LOGI("Vehicle visual %s: %s",node.name.c_str(),e.what());
                    for(size_t n=0;n<state->visual.effects.size();++n)particles->stop(owner(n));
                    state->visual={};
                }
                const bool active=!state->visual.effects.empty()||!state->sound.sounds.empty();
                if(active!=state->tracked){
                    const auto key=std::make_pair(model,index);
                    if(active)armorEffects.emplace(key,state);
                    else armorEffects.erase(key);
                    state->tracked=active;
                }
                state->initialized=true;state->committed=destroyed;
            }
            if(moveSound)for(size_t n=0;n<state->sound.sounds.size();n++)
                moveSound(owner(n),transform*state->sound.sounds[n].relative,std::nullopt);
            if(particles)for(size_t n=0;n<state->visual.effects.size();n++)
                particles->move(owner(n),transform*state->visual.effects[n].relative,vehicle->body.linear.velocity,fraction);
        };
        armor.updateEffects=[update]{update(false);};
        // Armor invokes this callback before storing the new HP. Emit the
        // terminal stage even if the vehicle is removed before the next frame.
        auto previous=std::move(armor.explosion);
        armor.explosion=[previous=std::move(previous),update]{
            if(previous)previous();
            update(true);
        };
    }
}
}
