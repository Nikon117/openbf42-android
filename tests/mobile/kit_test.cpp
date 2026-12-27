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
        const bool solo=data.contains(data.levelPrefix()+"/singleplayerallied.con");
        patch.mount(activation,data,solo?"SinglePlayerAllied.con":"Conquest.con");
        data.levelScriptMode={solo?LevelScriptMode::Role::Single:LevelScriptMode::Role::ClientServer,2};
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
        auto models=VehicleModels::load(view?*view:data,data.levelPrefix(),solo?"SinglePlayer":"Conquest",
            ConquestCatalog{},false,bindings);
        projection.weaponTargets=std::move(models.weaponTargets);
        bool deployAudit=std::getenv("OB42_DEPLOY_AUDIT");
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
            for(auto& [id,p]:weapons.projectiles)if(!p.model.spawnChildren.empty())try{
                auto owner=std::find_if(weapons.weapons.begin(),weapons.weapons.end(),[&projectile=id](auto& entry){
                    return entry.second.handheld&&canonical(entry.second.projectile)==projectile;});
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
                unsigned created=0;std::set<std::string> targets;
                for(auto& sub:p.model.spawnChildren)for(auto& [side,name]:sub->definition.templates)targets.insert(name);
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
            return bad?1:0;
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
            fixture.meshes.try_emplace(geo.mesh,geo.geometry);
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
                auto selected=retained->itemName();
                w.dropSoldierKit(false);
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
