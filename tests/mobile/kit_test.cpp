// SPDX-License-Identifier: GPL-3.0-or-later
// Isolated Android inventory and pickup tests against the mounted CON stream.
#include "front.hpp"
#include "ai_object_declarations.hpp"
#include "ai_soldier_armament_runtime.hpp"
#include "soldier_kit_world.hpp"
#include "soldier_kit_model.hpp"
#include <iostream>
#include <sstream>
using namespace mobile;
int main(int argc,char** argv){
    if(argc<4)return 2;
    try{
        const auto activation=GameModCatalog::discover(argv[1]).activate(argv[2]);
        auto maps=activation.levelArchives();
        auto file=std::find_if(maps.begin(),maps.end(),[&](const auto& p){return canonical(p.stem().string())==canonical(argv[3]);});
        demand(file!=maps.end(),"Unknown map");
        ModOverlay patch;Vfs data;activation.mountLevel(data,*file);
        const bool tdm=std::getenv("OB42_TDM_ONLY");
        const bool solo=!tdm&&data.contains(data.levelPrefix()+"/singleplayerallied.con");
        const auto entry=solo?"SinglePlayerAllied.con":tdm?"TDM.con":"Conquest.con";
        patch.mount(activation,data,entry);
        data.levelScriptMode={solo?LevelScriptMode::Role::Single:LevelScriptMode::Role::ClientServer,tdm?3u:2u};
        std::vector<std::string> names;
        if(std::getenv("OB42_NAMED_KITS")){
            std::ifstream input(std::filesystem::path(argv[1])/"kits.txt");
            for(std::string name;input>>name;)names.push_back(canonical(name));
            demand(!names.empty(),"No named kits in test fixture");
        }else if(std::getenv("OB42_LOCAL_KITS")){
            const auto prefix=data.levelPrefix()+"/";
            for(auto& k:data.names())if(k.rfind(prefix,0)==0&&k.size()>4&&k.compare(k.size()-4,4,".con")==0){
                std::istringstream in(data.text(k));bool comment=false;
                for(std::string line;std::getline(in,line);){
                    std::istringstream row(line);std::string key,id,side,number;row>>key;
                    key=canonical(key);
                    if(key=="beginrem")comment=true;
                    if(key=="endrem")comment=false;
                    if(comment)continue;
                    if(key=="objecttemplate.setobjecttemplate")row>>side>>id;
                    else if(key=="objecttemplate.active"||key=="object.create")row>>id;
                    else if(key=="game.setkit")row>>side>>number>>id;
                    if(!id.empty())names.push_back(canonical(id));
                }
            }
        }
        auto catalog=SoldierInventoryCatalog::load(data,names);
        if(std::getenv("OB42_NAMED_KITS"))for(auto& name:names)if(!catalog.kits.count(name))
            std::cout<<"MISSING_KIT "<<name<<std::endl;
        for(auto& issue:catalog.issues)std::cout<<"KIT_NOTE "<<issue<<"\n";
        for(const auto& issue:catalog.consoleWarnings)if(issue.find("Missing Kit geometry file ")!=std::string::npos)
            std::cout<<"KIT_MESH_WARNING "<<issue<<"\n";
        std::cout<<"LOADED "<<catalog.kits.size()<<" items="<<catalog.items.size()<<std::endl;
        if(catalog.kits.empty())return catalog.issues.empty()?0:1;
        auto projection=catalog.weaponProjection();projection.componentBinding=patch.vehicleBindings().accepts;
        const auto common=data.text("objects/soldiers/common/commonsoldierdata.inc");
        const auto settings=SoldierPreviewSettings::load(common);
        auto animations=loadArmedAnimations(data);
        const auto cameras=SoldierPoseCameras::load(common);
        const auto limits=SoldierLookLimits::load(common);
        auto contacts=loadContactMaterials(data,"bf1942/game/materialmanagerdefine.con");
        auto terrain=Terrain::load(data,file->stem().string());
        Scene emptyScene;
        V3 origin={terrain.worldSize*.5f,0,terrain.worldSize*.5f};
        origin.y=terrain.facetedCollisionSurfaceAt(origin.x,origin.z).height+.1f;
        if(origin.y<terrain.waterLevel+2||terrain.facetedCollisionSurfaceAt(origin.x,origin.z).normal.y<.96f){
            for(int x=1;x<64;++x)for(int z=1;z<64;++z){
                V3 candidate={terrain.worldSize*x/64.f,0,terrain.worldSize*z/64.f};
                candidate.y=terrain.facetedCollisionSurfaceAt(candidate.x,candidate.z).height+.1f;
                if(terrain.facetedCollisionSurfaceAt(candidate.x,candidate.z).normal.y>.98f&&
                   (candidate.y>origin.y||terrain.facetedCollisionSurfaceAt(origin.x,origin.z).normal.y<.96f))origin=candidate;
            }
        }
        std::cout<<"SURFACE "<<origin.x<<"/"<<origin.y<<"/"<<origin.z<<" water="<<terrain.waterLevel<<std::endl;
        // Without a static deck the drop ray ends on the seabed. Give
        // the isolated test scene a dry platform only on open-ocean maps.
        const bool waterTest=std::getenv("OB42_WET_KIT")!=nullptr;
        if(std::getenv("OB42_DRY_PLATFORM")||origin.y<=terrain.waterLevelAt(origin)+1.f){
            const float y=terrain.waterLevelAt(origin)+(waterTest?-2.f:3.f);
            terrain.yScale=std::max(terrain.yScale,(y+1.f)/255.f);
            const auto sample=uint16_t(std::clamp(y*256.f/terrain.yScale,1.f,65535.f));
            const float height=sample*terrain.yScale/256.f;
            std::fill(terrain.heightSamples.begin(),terrain.heightSamples.end(),sample);
            std::fill(terrain.heights.begin(),terrain.heights.end(),height);
            origin.y=height+.1f;
            std::cout<<"TEST_PLATFORM "<<origin.y<<" wet="<<waterTest<<std::endl;
        }
        VehicleModels fixture;
        auto view=patch.vehicleView(activation,data,*file);
        auto bindings=patch.vehicleBindings();
        for(const auto& [id,kit]:catalog.kits)bindings.preloads.push_back(id);
        const char* audit=std::getenv("OB42_DEPLOY_AUDIT");
        const bool deployAudit=audit!=nullptr;
        const bool mounted=audit&&std::string_view(audit)=="mounted";
        ConquestCatalog mode;
        // TDM has no Conquest ticket setup. Replay its normal host entry
        // in the vehicle projection used to exercise the mounted factory.
        if(mounted&&tdm)mode.startupScript=data.levelPrefix()+"/"+entry;
        else if(mounted)mode=ConquestCatalog::loadScript(data,data.levelPrefix(),entry,true);
        auto models=VehicleModels::load(view?*view:data,data.levelPrefix(),solo?"SinglePlayer":tdm?"TDM":"Conquest",
            mode,mounted,bindings);
        if(mounted){
            patch.resolveSources(models);
            for(auto& vehicle:models.vehicles)projection.vehicles.push_back(std::move(vehicle));
        }
        projection.weaponTargets=std::move(models.weaponTargets);
        if(deployAudit)projection.spawnTemplates=models.spawnTemplates;
        auto weapons=VehicleWeaponCatalog::load(data,projection);
        for(auto& issue:weapons.issues)std::cout<<"ITEM_NOTE "<<issue<<"\n";
        unsigned references=0,unresolved=0;
        for(auto& [name,projectile]:weapons.projectiles)for(auto& p:projectile.model.spawnChildren){
            for(auto& [team,id]:p->definition.templates){
                bool ready=models.spawnTemplates.count(id);
                ++references;if(!ready)++unresolved;
                std::cout<<"CHILD "<<name<<" "<<p->name<<" "<<id<<" ready="<<ready<<" absent="<<models.absentSpawnTemplates.count(id)<<"\n";
            }
        }
        std::cout<<"CHILDREN "<<references<<" missing="<<unresolved<<std::endl;
        fixture.spawnTemplates=std::move(models.spawnTemplates);
        fixture.meshes=std::move(models.meshes);
        AiTemplateRegistry objects;AiWeaponTemplateRegistry ai;
        auto diagnostics=loadAiObjectDeclarations(data,objects,&ai);
        std::shared_ptr<SoldierPreview::SharedScene> sceneCache;
        unsigned good=0,bad=0,runs=0;
        if(deployAudit){
            auto damage=DamageMaterials::load(data);
            // Isolate spawner lifecycle from UI and object obstructions.
            for(auto& [id,p]:weapons.projectiles)if(!p.model.spawnChildren.empty()||
                std::any_of(p.model.nodes.begin(),p.model.nodes.end(),[](const auto& n){return bool(n.supply);}))try{
                auto owner=std::find_if(weapons.weapons.begin(),weapons.weapons.end(),[&projectile=id,mounted](auto& entry){
                    return entry.second.handheld!=mounted&&canonical(entry.second.projectile)==projectile;});
                if(owner==weapons.weapons.end())continue;
                if(argc>4&&id.find(argv[4])==std::string::npos)continue;
                double time=0;ParticleRandom rng;
                SoldierPreview actor(terrain,emptyScene,contacts.materials,settings,origin,&animations.definitions,&cameras,0,&limits,true,&sceneCache);
                JeepLiveWorld w(fixture,terrain,emptyScene,contacts.materials,&damage);
                w.configureWeapons(weapons,[]{return 1u;},[&]{return time;},&rng);
                w.configureSoldierInventory(catalog,common);w.bindLocalSoldierObject(actor);
                w.configureSoldierView(1.f);w.configureVehicleSpawners();
                VehicleWeaponShot shot;shot.weapon=owner->first;shot.projectile=id;
                if(!p.networkableInfo.empty())w.weaponProjectiles().prepareWeaponPool(111,owner->second);
                if(p.model.spawnChildren.empty()){
                    // Exercise the actual projectile pool, depot stocks and transforms.
                    auto& projectiles=w.weaponProjectiles();
                    for(int repeat=0;repeat<2;++repeat){
                        shot.world.columns[3].xyz=origin+V3{float(repeat)*10,2,13};
                        const auto key=projectiles.spawn(p,shot,&actor.state().object,time,time,111,w.localPlayerOwner().player.id);
                        unsigned visits=0;
                        projectiles.visitSupplies([&,name=id](SupplyDepotState& state,ObjectNode& node,bool destroyed){
                            ++visits;demand(!destroyed,"Newly deployed supply already destroyed");
                            const auto& d=state.definition();if(!d.workOnSoldiers)return;
                            ObjectNode soldier;soldier.flags=ObjectNode::rootFlag;
                            SupplyTarget t;t.object=&soldier;t.maxHitpoints=100;t.team=d.team;
                            float health=0;unsigned ammo=0;
                            t.heal=[&](float amount){health+=amount;};
                            for(const auto& a:d.ammunition)t.weapons.push_back({a.type,[&](unsigned n){ammo+=n;return 0u;}});
                            const double interval=std::max(1.,double(d.updateInterval)+.01);
                            auto tick=[&]{time+=interval;state.update(time,false,node,{t},{});};
                            soldier.world.columns[3].xyz=node.worldPosition()+V3{d.radius+2,0,0};
                            tick();
                            demand(!ammo&&!health,"Out-of-range supply");
                            soldier.world.columns[3].xyz=node.worldPosition();
                            if(d.team){t.team=3-d.team;tick();demand(!ammo&&!health,"Hostile supply");t.team=d.team;}
                            tick();
                            if(d.healthRate>0&&d.healthStock!=0)demand(health>0,"No healing within radius");
                            for(const auto& a:d.ammunition)if(a.rate*interval>=1&&a.stock!=0)demand(ammo,"No ammo within radius");
                            std::cout<<"SUPPLY "<<name<<" health="<<health<<" ammo="<<ammo<<" team="<<d.team<<" radius="<<d.radius<<std::endl;
                        });
                        demand(visits&&projectiles.resetProjectile(key),"Supply did not deploy/reset");
                        projectiles.visitSupplies([](auto&,auto&,bool){throw std::runtime_error("Reset supply still active");});
                    }
                    ++good;continue;
                }
                unsigned created=0;std::set<std::string> targets;
                for(auto& sub:p.model.spawnChildren)for(auto& [side,name]:sub->definition.templates)targets.insert(name);
                if(targets.empty()){
                    std::cout<<"DORMANT_FACTORY "<<id<<std::endl;
                    continue;
                }
                for(unsigned repeat=0;repeat<3;repeat++){
                    auto count=w.modelCount();
                    shot.world.columns[3].xyz=origin+V3{-10.f+10.f*repeat,2.f,13.f};
                    w.weaponProjectiles().spawn(p,shot,&actor.state().object,time,time,111,w.localPlayerOwner().player.id);
                    for(int frame=0;frame<95;frame++){
                        time+=1./30;
                        w.update(1./30,actor,[](bool){return JeepLiveInput{};});
                        w.finishCameraFrame(1.f/30);
                    }
                    bool found=false;
                    for(size_t k=count;k<w.modelCount();++k)found|=bool(targets.count(w.modelDefinition(k).name));
                    created+=found;
                }
                std::cout<<"FACTORY "<<id<<" "<<*targets.begin()<<" created="<<created<<std::endl;
                if(created==3)++good;else ++bad;
            }catch(const std::exception& e){
                std::cout<<"FACTORY_ERROR "<<id<<" "<<e.what()<<std::endl;++bad;
            }
            std::cout<<"FACTORIES good="<<good<<" bad="<<bad<<std::endl;
            return bad||(mounted&&argc>4&&!good)?1:0;
        }
        std::optional<SkeletalPose> kitPose;
        if(const char* skeleton=std::getenv("OB42_KIT_SKELETON")){
            kitPose=decodeSkeleton(data.read(skeleton));kitPose->transform();
        }
        for(auto& [id,k]:catalog.kits){
            if(argc>4&&canonical(argv[4])!=id)continue;
            // Isolate this template at the player's feet. The physics world
            // creates a real, unclaimed map Kit in its vehicle grid. Its
            // first pickup and its subsequent drop use different owners.
            auto& geo=*k.worldGeometry;
            if(!geo.mesh.empty()){
                // Retain real VFS path normalization, including declarations
                // beginning with a backslash, not a raw filesystem lookup.
                demand(data.contains(originalArchivePath(geo.mesh)),"Mounted Kit root is missing");
                fixture.meshes.try_emplace(geo.mesh,geo.geometry);
                if(geo.mesh.find("//")!=std::string::npos)
                    std::cout<<"KIT_MESH_PATH "<<id<<" "<<originalArchivePath(geo.mesh)<<"\n";
            }
            fixture.vehicles.clear();
            auto& placed=fixture.vehicles.emplace_back();
            placed.name=id;placed.team=k.team;placed.world.columns[3].xyz=origin;
            auto& root=placed.nodes.emplace_back();
            root.name=id;root.authoredName=k.name;root.type="kit";root.source=k.source;
            root.mesh=geo.mesh;root.meshScale=geo.scale;
            root.properties["hascollisionphysics"]=geo.collisionPhysics?"1":"0";
            unsigned variants=1;
            for(auto& [slot,variant]:k.weaponVariants)variants=std::max(variants,variant.count);
            for(auto& part:k.kitParts)variants=std::max(variants,part.variants);
            for(const auto& [name,part]:k.kitPartDefinitions)
                for(const auto& child:part.children)variants=std::max(variants,child.variants);
            for(const auto& [slot,name]:k.items){
                auto variant=k.weaponVariants.find(slot);
                for(unsigned i=1;i<=(variant==k.weaponVariants.end()?1:variant->second.count);++i){
                    auto id=variant==k.weaponVariants.end()?name:variant->second.base+std::to_string(i);
                    for(const auto& child:catalog.items.at(id).childVariants)variants=std::max(variants,child.count);
                }
            }
            bool complete=true;
            for(unsigned seed=0;seed<variants;seed++)try{
                if(seed==0&&(kitPose||std::getenv("OB42_WORN_KITS"))){
                    SoldierKitVisualModel visible(data,k);
                    if(kitPose){
                        for(auto& part:visible.parts)part.visible=true;
                        visible.update(*kitPose);
                    }
                    for(const auto& part:visible.parts)
                        std::cout<<"KIT_PART "<<id<<" "<<part.name<<" "<<part.mesh<<" bone="<<part.bone<<"\n";
                }
                unsigned ordinal=seed;
                ParticleRandom rng;
                SoldierPreview actor(terrain,emptyScene,contacts.materials,settings,origin,&animations.definitions,&cameras,0,&limits,true,&sceneCache);
                JeepLiveWorld* active=nullptr;
                AiHandWeaponWorld hand(objects,ai,[&](const VehicleWeaponDefinition& item){
                    return active->initializeAiWeaponProjectile(item,0);
                },[]{return 0.;});
                JeepLiveWorld w(fixture,terrain,emptyScene,contacts.materials,nullptr,&ordinal);
                active=&w;
                double clock=0.;
                w.configureWeapons(weapons,[]{return 1u;},[&]{return clock;},&rng);
                w.configureSoldierInventory(catalog,common);
                w.bindLocalSoldierObject(actor);
                w.configureSoldierView(1.0f);
                w.soldierItemCreated=[&](HandWeaponState& item){return bool(hand.initialize(item));};
                w.soldierItemRemoving=[&](HandWeaponState& item){hand.remove(item);};
                auto& owner=w.localPlayerOwner();
                for(const auto& [slot,name]:k.items)
                    demand(weapons.weapons.count(name),("Missing weapon "+name).c_str());
                w.pickupIndependentItem(owner);
                if(k.worldGeometry&&k.worldGeometry->mesh.empty()){
                    demand(!k.worldGeometry->collisionPhysics&&k.worldGeometry->geometry.parts.empty(),
                           "Meshless kit received synthetic collision or visual geometry");
                    std::cout<<"KIT_NO_MESH "<<id<<"\n";
                }
                auto serial=owner.hand.kitOwner;
                auto* retained=w.soldierInventory();
                demand(serial&&retained&&retained->kit()&&canonical(retained->kit()->name)==id,"Could not pick up the unclaimed Kit");
                demand(retained->items().size()==k.items.size(),"Missing carried items");
                auto contents=[&]{
                    std::vector<std::pair<int,const HandWeaponState*>> result;
                    for(auto& [slot,item]:retained->items()){
                        demand(slot==item->definition().itemIndex,"Inconsistent item slot");
                        result.emplace_back(slot,item.get());
                    }
                    return result;
                };
                const auto before=contents();
                auto worn=retained->wornPartNames();
                auto checkSpawns=[&]{
                    const auto& ids=owner.hand.wornSpawnPoints;
                    demand(ids.size()==retained->wornSpawns().size(),"Worn SpawnPoint count changed");
                    std::vector<std::string> choices;
                    for(auto i:ids){
                        const auto& catalog=w.spawnCatalog();
                        const auto& p=catalog.points.at(i);
                        const auto& group=catalog.groups.at(p.group);
                        demand(p.active&&p.carrier==owner.player.id&&p.kitOwner==serial,"Wrong worn SpawnPoint owner");
                        demand(std::count(group.points.begin(),group.points.end(),i)==1,"Duplicate worn SpawnPoint");
                        auto world=w.spawnWorld(p);
                        const auto expected=originalMatrixMultiply(p.authoredWorld,actor.state().object.worldTransform());
                        demand(simd_distance_squared(world.columns[3].xyz,expected.columns[3].xyz)<.0001f,"Stale worn SpawnPoint");
                        choices.push_back(p.name);
                    }
                    return choices;
                };
                const auto points=checkSpawns();
                const auto poolSize=w.spawnCatalog().points.size();
                auto selected=retained->itemName();
                w.dropSoldierKit(false);
                demand(owner.hand.wornSpawnPoints.empty(),"Dropped Kit kept its SpawnPoints");
                for(const auto& p:w.spawnCatalog().points)demand(p.kitOwner!=serial,"Dropped Kit still owns a SpawnPoint");
                auto drops=w.droppedSoldierKits();
                demand(drops.size()==1&&drops.front().identity==serial,"No dropped Kit");
                actor.state().object.setPhysicsPosition(drops.front().world.columns[3].xyz);
                // Drain the real grid and wait for the two-second cooldown.
                for(int n=0;n<64;++n){
                    clock+=1./30;
                    w.update(1./30,actor,[](bool){return JeepLiveInput{};});
                    if(n==28){
                        w.pickupIndependentItem(owner);
                        demand(!owner.hand.kitOwner,"Second pickup ignored the cooldown");
                    }
                }
                actor.state().object.setPhysicsPosition(drops.front().world.columns[3].xyz);
                const bool swimming=actor.lowerAnimation()&&(actor.lowerAnimation()->flags()&2);
                w.pickupIndependentItem(owner);
                demand(owner.hand.kitOwner==serial&&w.soldierInventory()==retained,"Pickup did not return the dropped instance");
                demand(retained->wornPartNames()==worn,"Pickup changed wearable variant");
                demand(checkSpawns()==points&&w.spawnCatalog().points.size()==poolSize,"Pickup rerolled or leaked SpawnPoints");
                demand(contents()==before,"Lost or recreated item after pickup");
                demand(w.droppedSoldierKits().empty(),"Duplicate Kit after pickup");
                if(waterTest&&swimming&&!retained->selectedItem()){
                    // After restoring the normal animation state, the player
                    // must be able to select their original carried item.
                    const auto flags=actor.lowerAnimation()?actor.lowerAnimation()->flags():0;
                    for(auto slot:k.priority)if(owner.hand.inventory->select(slot,flags,1.))break;
                }
                if(!k.items.empty()&&!retained->selectedItem())
                    throw std::runtime_error("No selected hand item, lower flags="+std::to_string(actor.lowerAnimation()?actor.lowerAnimation()->flags():0));
                const auto recovered=retained->itemName();
                w.dropSoldierKit(false);
                if(std::getenv("OB42_KIT_EXPIRY")){
                    // Advance only the message clock. The first drop's timer
                    // was canceled on pickup, the second must still expire.
                    const auto due=std::ceil(30.*k.timeToLiveAfterDeath);
                    for(unsigned n=0;n<due+3&&w.retainedSoldierKits();++n){
                        clock+=1./30;
                        w.weaponProjectiles().updateNormal(1.f/30,clock,clock);
                        if(n+2<due)demand(w.retainedSoldierKits()==1,"Kit expired before its new deadline");
                    }
                    demand(!w.retainedSoldierKits()&&w.droppedSoldierKits().empty(),"Expired Kit remained in the world");
                    w.pickupIndependentItem(owner);
                    demand(!owner.hand.kitOwner,"Expired Kit was still available for pickup");
                }
                std::cout<<"KIT_OK "<<id<<" source="<<k.source<<" seed="<<seed<<" slots="<<k.items.size()
                    <<" ground=1 retained=1 swimming="<<swimming<<" worn="<<worn.size()<<" selected="<<selected<<" recovered="<<recovered<<"\n";
                ++runs;
            }catch(const std::exception& e){
                std::cout<<"KIT_ERROR "<<id<<" source="<<k.source<<" seed="<<seed<<" "<<e.what()<<std::endl;
                complete=false;break;
            }
            if(complete)++good;else ++bad;
            if((good+bad)%64==0)std::cout<<std::flush;
        }
        std::cout<<"TOTAL "<<argv[2]<<" "<<argv[3]<<" good="<<good<<" bad="<<bad<<" cycles="<<runs<<std::endl;
        return bad||unresolved||!catalog.issues.empty()||!weapons.issues.empty()?1:0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<std::endl;return 1;}
}
