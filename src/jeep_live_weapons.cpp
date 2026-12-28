// SPDX-License-Identifier: GPL-3.0-or-later
#include "jeep_live.hpp"
#include "attachment_visual.hpp"
#include "ce_blast_sprites.hpp"
#include "mod_weapon_lock.hpp"
#include "land_sea_controls.hpp"
#include "emitted_object_world.hpp"
#include "particle_effects.hpp"
#include "ai_server_spawn_selection.hpp"
#include "soldier_inventory_hud.hpp"
#include "vehicle_registered_weapons.hpp"
#include "conquest_object.hpp"
#include "vehicle_projectile_world.hpp"
#include "vehicle_weapon_audio.hpp"
#include "projectile_damage.hpp"
#include "crosshair.hpp"
#include "hand_repair.hpp"
#include "soldier_model.hpp"
#include "soldier_kit_world.hpp"
#include <set>
namespace bf {
struct JeepLiveWorld::Weapons {
    struct Mount {
        size_t model,node;uint64_t owner;
        VehicleWeaponState state;
        VehicleWeaponSoundState sound;
        std::vector<ObjectNode*> collisionDummies;
        void syncDummies(){
            for(size_t i=0;i<collisionDummies.size();++i){
                auto& object=*collisionDummies[i];
                const uint32_t flags=(state.dummyDisabled()[i]?1u:0u)|(state.dummyVisibility()[i]?2u:0u);
                if((object.flags&3u)!=flags)object.updateFlags(flags,3u^flags);
            }
        }
        struct EagleFireState {
            std::optional<std::array<size_t,4>> rig;
            float yaw=0,pitch=0;
            uint64_t nextGun=0,lastBomb=0;
            std::array<uint64_t,2> pending{};
            std::array<unsigned,2> recoil{};
            int player=-1;unsigned shells=0;
            bool otherBarrel=false;
            struct Flash {size_t node;V3 offset;uint64_t end;};
            std::vector<Flash> flashes;
        } eagle;
        bool independentInput=false;
        // Fire0xe8080/84 retains the triggering BFPlayer until the common
        // normal-update delay expires. Current input refreshes its context.
        SoldierPlayerOwner* delayedShooter=nullptr;
        std::optional<M4> delayedCamera;
        std::optional<uint32_t> delayedInputIndex;
        size_t delayedStation=0;
        bool removed=false,retired=false;V3 restTranslation={0,0,0};
        Mount(size_t m,size_t n,const VehicleWeaponDefinition& definition,const AnimationRandom& random,ParticleRandom& intervals):
            model(m),node(n),owner((uint64_t(1)<<62)|(uint64_t(m)<<32)|(uint64_t(n)<<16)),
            state(definition,ParticleRandom::initialSeed,&intervals),sound(definition.soundScripts,random){}
    };
    JeepLiveWorld& world;
    const VehicleWeaponCatalog& catalog;
    AnimationRandom random;
    std::function<double()> exactTime;
    ParticleRandom ownedEffectRandom;
    ParticleRandom& effectRandom;
    VehicleProjectileWorld projectiles;
    struct EngineNode {size_t model,node;bool usesAirSetting;};
    std::vector<EngineNode> engineNodes;
    std::map<size_t,ModProjectileProfile> launchedFollowers;
    std::vector<std::unique_ptr<Mount>> mounts;
    std::map<std::pair<size_t,size_t>,Mount*> mountNodes;
    // Root getPcos map order, then collectWeapons registration order.
    std::vector<std::vector<Mount*>> supplyMounts;
    const SoldierInventoryCatalog* inventoryCatalog=nullptr;
    Weapons* hostedKitWorld=nullptr;
    PlayerHandOwnership& hand;
    std::unique_ptr<SoldierInventory>& inventory;
    struct DroppedKit {
        std::unique_ptr<SoldierInventory> inventory;
        std::map<int,uint64_t> weaponOwners;
        ObjectNode* root=nullptr;
        std::map<int,std::unique_ptr<VehicleWeaponSoundState>> sounds;
    };
    // Item identity survives transfers between players and dropped Kits.
    std::set<const HandWeaponState*> aiFireItems;
    std::map<uint64_t,DroppedKit> droppedKits;
    // A placed Kit still occupies its ObjectSpawner slot while held or dropped.
    std::map<size_t,ObjectNode*> claimedMapKits;
    std::map<int,uint64_t>& handWeaponOwners;
    uint64_t nextHandIdentity=uint64_t(1)<<59;
    struct HandMount {
        int slot;
        M4 relative;
        uint64_t owner;
        VehicleWeaponState state;
        VehicleWeaponSoundState sound;
        bool visible=false,armed=false;
        HandMount(int itemSlot,M4 pose,uint64_t id,const VehicleWeaponDefinition& def,ParticleRandom& seed,const AnimationRandom& choose):
            slot(itemSlot),relative(pose),owner(id),state(def,ParticleRandom::initialSeed,&seed),sound(def.soundScripts,choose){}
    };
    // Keyed by the retained kit's identity. A kit on the ground
    // keeps its ammunition and cooldowns, even when the next owner is a bot.
    std::map<uint64_t,std::vector<std::unique_ptr<HandMount>>> handMounts;
    uint64_t& kitOwner;
    ObjectNode*& kitRoot;
    int soldierItemContainerType=-1;
    WeaponSelection& selection;
    std::vector<std::string>& weaponIcons;
    SoldierHealingParameters healing;
    SoldierRepairParameters repair;
    WeaponZoomView& zoomView;
    HandWeaponRecoil& recoil;
    std::map<int,std::unique_ptr<VehicleWeaponSoundState>>& handSounds;
    std::optional<M4>& handWorld;
    std::string& presentedItem;
    int& presentedSlot;
    bool& handWasActive;
    const uint64_t handOwner;
    size_t shots=0,impacts=0;
    std::vector<ce::BlastSprites> eagleBlasts;
    std::vector<ce::RocketSmoke> eagleSmoke;
#include "jeep_live_mod_lock.inc"
    std::optional<float> modHullHit(const std::optional<VehicleProjectileWorld::ProjectileObject>& shot,VehicleDynamics* target){
        if(!shot||shot->modImpactProfile.empty()||!target||!projectiles.modDirectHitFraction)return {};
        const auto* hull=target->armorFor(0);
        if(!hull||!hull->parameters.enabled||hull->destroyed)return {};
        const auto fraction=projectiles.modDirectHitFraction(shot->modImpactProfile,target->graph.model.nodes.front());
        if(!fraction)return {};
        return hull->maxHitpoints * *fraction;
    }
    void presentEagleBlast(uint64_t owner,const VehicleProjectileWorld::ProjectileObject& shot,const PointProjectileHit& hit){
        auto* listener=world.localPlayerOwner().soldier();
        if(!listener||!shot.firingWeapon||(!hit.target&&hit.targetMaterial==1))return;
        const auto delta=world.playerCamera(*listener).columns[3].xyz-hit.point;
        const float distance=simd_length(delta);
        if(distance>250.f)return;
        const uint64_t now=world.ticks*91ull/75;
        eagleBlasts.erase(std::remove_if(eagleBlasts.begin(),eagleBlasts.end(),[&](const auto& blast){
            return now-blast.start>=ce::BlastSprites::lifetime;
        }),eagleBlasts.end());
        eagleBlasts.push_back({now,hit.point,hit.point+(distance>0?delta*(4.f/distance):V3{0,0,0})});
        if(world.weaponSound&&!shot.firingWeapon->soundScripts.empty()){
            GameplaySoundEvent sound;
            sound.owner=owner;sound.performance=shot.firingWeapon->soundScripts.front();sound.patches={1};
            sound.position=hit.point;sound.pose=matrix_identity_float4x4;sound.pose->columns[3].xyz=hit.point;
            world.weaponSound(sound);
        }
    }
    Weapons(JeepLiveWorld& w,const VehicleWeaponCatalog& c,const AnimationRandom& r,const std::function<double()>& time,ParticleRandom* effectsRandom,ObjectIdentityRegistry* identities):
        world(w),catalog(c),random(r),exactTime(time),effectRandom(effectsRandom?*effectsRandom:ownedEffectRandom),
        projectiles(c,w.terrain,w.contactMaterials,&effectRandom,identities),
        hand(w.playerOwners_.find(w.player.id)->hand),inventory(hand.inventory),handWeaponOwners(hand.weaponOwners),
        kitOwner(hand.kitOwner),kitRoot(hand.kitRoot),
        selection(hand.selection),weaponIcons(hand.weaponIcons),zoomView(hand.zoom),recoil(hand.recoil),handSounds(hand.sounds),
        handWorld(hand.world),presentedItem(hand.presentedItem),presentedSlot(hand.presentedSlot),handWasActive(hand.wasActive),handOwner(hand.presentationOwner) {
        demand(bool(random)&&bool(exactTime),"Missing shared weapon random/exact-time provider");
        projectiles.configureWorld(&w.scenery,&w.collisions);
        projectiles.childSpawnersCreated=[this](uint64_t owner,const VehicleModel& model,VehicleDynamics& body){
            world.registerProjectileSpawners(owner,model,body);
        };
        projectiles.childSpawnersRemoved=[this](uint64_t owner){world.removeProjectileSpawners(owner);};
        projectiles.scoutPlaced=[this](const ScoutCamera& camera){
            if(camera.player==world.player.id&&world.scoutCameraPlaced)world.scoutCameraPlaced();
        };
        projectiles.scoutRemoved=[this](uint64_t id){world.removeScoutCamera(id);};
        if(c.eagleRocketSmoke)projectiles.importedRocketSmoke=[this](unsigned tick,V3 pos,V3 speed){
            auto* listener=world.localPlayerOwner().soldier();
            if(!listener||simd_distance_squared(world.playerCamera(*listener).columns[3].xyz,pos)>250.f*250.f)return;
            const auto now=world.ticks*91ull/75+tick;
            eagleSmoke.push_back({now,now,pos,speed*.5f});
        };
        projectiles.importedWeaponVehicle=[this](uint64_t owner)->const VehicleDynamics*{
            const size_t m=(owner&~(uint64_t(1)<<62))>>32,n=(owner>>16)&0xffff;
            auto found=mountNodes.find({m,n});
            if(found==mountNodes.end()||found->second->owner!=owner||found->second->retired)return nullptr;
            return world.bodies[m];
        };
        projectiles.controlledObjectForPlayer=[this](int id){return world.playerControlledObject(id);};
        projectiles.modRunningEngines=[this]{
            std::vector<ModRunningEngine> result;
            for(const auto& engine:engineNodes){
                auto& body=*world.bodies[engine.model];
                if(body.removed()||body.destroyed(0)||!body.engineState(engine.node).running)continue;
                auto& part=body.graph.nodes[engine.node]->object;
                if(part.destroyed||(part.flags&1u))continue;
                auto* root=&body.graph.nodes.front()->object;
                auto id=world.vehicleIdentities.find(root);
                if(id!=world.vehicleIdentities.end())
                    result.push_back({&part,engine.usesAirSetting,id->second.id,world.vehicleRootTeam(body)});
            }
            return result;
        };
        projectiles.bindModLaunch=[this](auto& profile,int player,const auto& shot){bindModShot(profile,player,shot);};
        projectiles.event=[this](const VehicleWeaponEvent& e){emit(e);};
        projectiles.soundEvent=[this](const GameplaySoundEvent& e){if(world.weaponSound)world.weaponSound(e);};
        projectiles.detonation=[this](uint64_t owner,const VehicleProjectileDefinition& definition,ObjectNode& source){
            // Unattached Projectile::startEndEffect: authored playEffect uses
            // an upward Y axis, then secondary-material blast at exact position.
            VehicleWeaponEvent e;e.kind=VehicleWeaponEvent::Kind::EndEffect;e.owner=owner;
            e.effect=definition.endEffect;e.world.columns[3].xyz=source.worldPosition();
            if(definition.useMMOnEndEffect)if(auto material=projectiles.endEffectMaterial(owner)){
                e.attackerMaterial=uint32_t(definition.secondaryMaterial);e.targetMaterial=uint32_t(*material);e.effectSelectionAngle=1;
            }
            emit(e);
            if(world.damageMaterials){auto plan=originalUnattachedProjectileEndEffect(definition,*world.damageMaterials,source.worldPosition());
                if(plan.blast){
                    ++world.explosions;
                    auto shot=projectiles.projectileForRoot(source);
                    auto attribution=shot?shot->damageSource(simulationTime()):DamageAttribution{};
                    auto* target=shot?shot->proximityTarget:nullptr;
                    ArmorState* excluded=nullptr;
                    if(auto damage=modHullHit(shot,target)){
                        excluded=target->armorFor(0);
                        world.damageVehicle(*target,0,*damage,source.worldPosition(),attribution);
                    }
                    world.blast(*plan.blast,plan.blastMaterial,excluded,source,attribution,&e);
                }}
        };
        projectiles.impact=[this](uint64_t owner,const VehicleProjectileDefinition& definition,V3 launch,ObjectNode& source,
            const PointProjectileHit& hit,VehicleDynamics* target,size_t targetNode,bool objectHit){
            ++impacts;if(!world.damageMaterials)return;
            ArmorState* armor=target?target->armorFor(targetNode):nullptr;
            auto* soldier=world.findSoldier(hit.target);
            bool soldierHit=soldier&&!soldier->removed();
            if(definition.eagleWeapon){
                auto shot=projectiles.projectileForRoot(source);
                const auto kind=definition.eagleWeapon->kind;
                const bool explosive=kind==EagleMountKind::ScoutBomb||kind==EagleMountKind::BomberBomb||kind==EagleMountKind::HeliRocket;
                if(explosive){
                    if(catalog.eagleBlastPresentation&&shot)presentEagleBlast(owner,*shot,hit);
                    VehicleWeaponEvent event;event.kind=VehicleWeaponEvent::Kind::Blast;
                    event.owner=owner;event.world.columns[3].xyz=hit.point;emit(event);
                }
                eagleImpact(*definition.eagleWeapon,source,hit,soldier,target,shot?shot->damageSource(simulationTime()):DamageAttribution{});
                return;
            }
            ProjectileImpactInputs input;
            input.projectileRootPosition=source.worldPosition();input.relativePoint=hit.relativePoint();
            input.launchPosition=launch;input.velocity=hit.relativeVelocity;input.normal=hit.normal;
            input.attackerMaterial=hit.sourceMaterial;input.targetMaterial=hit.targetMaterial;
            input.objectHit=objectHit;input.targetArmor=soldierHit&&soldier->healthEnabled()?soldier->obstacleArmor():armor;
            input.sameRoot=target?&source.root()==&target->graph.nodes[targetNode]->object.root():
                soldierHit&&&source.root()==&soldier->state().object.root();
            auto plan=originalProjectileImpact(definition,*world.damageMaterials,input);
            VehicleWeaponEvent e;
            if(plan.collisionEffect){e.kind=VehicleWeaponEvent::Kind::Impact;e.owner=owner;
                e.world=collisionEffectTransform(plan.point,plan.normal);e.velocity=hit.relativeVelocity;
                e.attackerMaterial=input.attackerMaterial;e.targetMaterial=input.targetMaterial;
                e.angle=plan.absoluteCosine;e.speed=plan.speed;e.effectSelectionAngle=plan.effectSelectionAngle;emit(e);}
            const auto shot=projectiles.projectileForRoot(source);
            const auto attribution=shot?shot->damageSource(simulationTime()):DamageAttribution{};
            // A local mod can route a direct part contact to the parent hull's
            // health pool. Keep the normal effects, attribution and nearby blast.
            if(objectHit&&!input.sameRoot&&!soldierHit)if(auto damage=modHullHit(shot,target)){
                targetNode=0;armor=target->armorFor(0);
                plan.directDamage=*damage;plan.giveDirectDamage=true;plan.blastExcludedArmor=armor;
            }
            if(plan.giveDirectDamage){
                if(soldierHit)world.damageSoldier(*soldier,plan.directDamage,plan.damageOrigin,attribution);
                else if(armor)world.damageVehicle(*target,targetNode,plan.directDamage,plan.damageOrigin,attribution);
            }
            if(plan.blast){
                ++world.explosions;
                world.blast(*plan.blast,plan.blastMaterial,plan.blastExcludedArmor,source,attribution,plan.collisionEffect?&e:nullptr);
            }
            if(shot&&world.aiProjectileImpact&&plan.collisionEffect){
                auto* object=soldierHit?&soldier->state().object:target?&target->graph.nodes.at(targetNode)->object:nullptr;
                world.aiProjectileImpact(*shot,object,plan,objectHit);
            }
        };
        for(size_t model=0;model<w.bodies.size();++model)registerVehicle(model);
    }
    void attachWornSpawns(SoldierPlayerOwner& owner){
        auto& h=owner.hand;
        for(const auto& [child,relative]:h.inventory->wornSpawns())
            h.wornSpawnPoints.push_back(world.spawns.registerWorn(owner.player.id,h.kitOwner,
                child->name,child->spawnProperties,relative));
    }
    void detachWornSpawns(PlayerHandOwnership& h){
        for(auto i:h.wornSpawnPoints)if(i<world.spawns.points.size()&&world.spawns.points[i].kitOwner==h.kitOwner)
            world.spawns.removePoint(i);
        h.wornSpawnPoints.clear();
    }
    void createPlayerKit(SoldierPlayerOwner& owner,const std::string& name,const std::function<uint32_t()>& resetAnimationDefaults={},std::optional<double> pickupTime={}) {
        demand(inventoryCatalog,"Soldier inventory catalog is not configured");
        demand(bool(world.soldierItemCreated)==bool(world.soldierItemRemoving),"Incomplete actual soldier item lifecycle hooks");
        const bool observed=bool(world.soldierItemCreated)||bool(world.soldierKitChanged);
        auto& state=owner.hand;
        demand(!state.kitRoot&&(!state.inventory||!state.inventory->kit()),"New player kit would overwrite an owned Kit");
        state.inventory=std::make_unique<SoldierInventory>(*inventoryCatalog,catalog,world.bundleVariantOrdinal,&effectRandom);
        state.inventory->observeSelection([stable=&state](int index){stable->selection.selectItem(index);});
        state.kitOwner=nextHandIdentity++;
        if(world.soldierItemCreated){
            // FireArms constructs its projectile pool before SimpleObject's
            // IWeapon init. The consumer may initialize a separate projectile.
            state.inventory->observeItems([this,stable=&state](HandWeaponState& item){
                const auto identity=nextHandIdentity++;stable->weaponOwners[item.definition().itemIndex]=identity;
                if(!item.firearms().definition().guidedControlTarget&&!item.firearms().definition().projectile.empty())projectiles.prepareWeaponPool(identity,item.firearms().definition());
                if(world.soldierItemCreated&&world.soldierItemCreated(item))aiFireItems.insert(&item);
            },[this](HandWeaponState& item){
                // Public-hook removal is the lifetime boundary for external
                // owners, including observers inside retained dropped Kits.
                if(world.soldierItemRemoving)world.soldierItemRemoving(item);
                aiFireItems.erase(&item);
            });
        }
        state.inventory->constructKitItems(name);
        const auto& kit=*state.inventory->kit();demand(bool(kit.worldGeometry),"Kit lacks authored world geometry");
        const auto& geometry=*kit.worldGeometry;
        state.kitRoot=&world.scenery.addMeshRoot(state.kitOwner,geometry.mesh,geometry.geometry,geometry.scale,
            0x02090c43u|(geometry.collisionPhysics?0x200u:0u),kitTemplateClass);
        if(auto* soldier=owner.soldier()){
            state.inventory->constructItemObjectPoses(*state.kitRoot);
            state.inventory->bindItemObjectOwner(soldier->state().object);
        }
        state.weaponIcons=kit.weaponIcons;state.selection.setCount(int(state.weaponIcons.size()));
        for(const auto& [slot,item]:state.inventory->items()){
            item->bindZoom(&state.zoom);
            state.sounds[slot]=std::make_unique<VehicleWeaponSoundState>(item->firearms().definition().soundScripts,random);
        }
        for(const auto& [slot,item]:state.inventory->items()){
            const auto& def=item->firearms().definition();
            if(!state.weaponOwners.count(slot)){
                const uint64_t weaponOwner=nextHandIdentity++;state.weaponOwners[slot]=weaponOwner;
                if(!def.guidedControlTarget&&!def.projectile.empty())projectiles.prepareWeaponPool(weaponOwner,def);
            }
            for(const auto& child:def.childFirearms){
                auto it=catalog.weapons.find(child.name);
                if(it==catalog.weapons.end())continue;
                const auto& mounted=it->second;
                const auto id=nextHandIdentity++;
                if(!mounted.guidedControlTarget&&!mounted.projectile.empty())projectiles.prepareWeaponPool(id,mounted);
                handMounts[state.kitOwner].push_back(
                    std::make_unique<HandMount>(slot,child.relative,id,mounted,effectRandom,random));
            }
        }
        // pickupKit0xdc47c..534: actual Kit identity and children precede root
        // AI update and one-time KitTemplate initialization, then selection.
        owner.rememberPickedUpKit(kit.name,world.spawns.kits);
        attachWornSpawns(owner);
        state.inventory->pickupRetained(pickupTime.value_or(double(world.ticks)/30),0,resetAnimationDefaults,[&]{
            if(observed&&world.soldierKitChanged)world.soldierKitChanged(owner,true);
        });
    }
    std::map<const VehicleCollisionGraph*,size_t> modelIndices;
    void registerVehicle(size_t model) {
        demand(model==supplyMounts.size()&&model<world.bodies.size(),"Vehicle weapons require a new appended object identity");
        auto& graph=world.bodies[model]->graph;
        demand(model<(uint64_t(1)<<30)&&graph.model.nodes.size()<(uint64_t(1)<<16),"Vehicle weapon owner identity exhausted");
        modelIndices.emplace(&graph,model);
        for(size_t node=0;node<graph.model.nodes.size();++node){
            const auto& part=graph.model.nodes[node];if(part.type!="engine")continue;
            const auto kind=part.properties.find("setenginetype");
            if(kind==part.properties.end())continue; // attachment frame with no propulsion channel
            const auto type=canonical(kind->second);
            // BFV EngineTemplate registration 0x612eb3..613050 and the
            // Projectile update's enum mask. Rocket engines share the air
            // setting and torpedo engines share the ground/water setting.
            engineNodes.push_back({model,node,type=="c_etplane"||type=="c_etrocket"||type=="c_ethelicopter"});
        }
        supplyMounts.emplace_back();
        for(size_t node=0;node<graph.model.nodes.size();++node)
            if(auto definition=catalog.weapons.find(graph.model.nodes[node].name);definition!=catalog.weapons.end()){
                auto mount=std::make_unique<Mount>(model,node,definition->second,random,effectRandom);
                mount->restTranslation=graph.nodes[node]->object.relativeTransform().columns[3].xyz;
                if(!definition->second.eagleMount&&!definition->second.visibleDummyModel.nodes.empty()){
                    for(size_t child=node+1;child<graph.model.nodes.size()&&graph.modelIndex.contains(node,child);++child){
                        const auto& source=graph.model.nodes[child];
                        if(source.parent==int(node)&&source.authoredChildIndex<0&&source.name==definition->second.visibleDummy)
                            mount->collisionDummies.push_back(&graph.nodes[child]->object);
                    }
                    const auto& dummy=definition->second.visibleDummyModel.nodes.front();
                    if(dummy.properties.count("hascollisionphysics")&&dummy.scalar("hascollisionphysics")==1)
                        demand(mount->collisionDummies.size()==mount->state.dummyVisibility().size(),"Mounted firearm missing its collision dummy children");
                    mount->syncDummies();
                }
                // FireArms::initProjectilePool0xe589c is per newly constructed
                // weapon. Non-networked projectiles allocate no pool.
                if(!definition->second.guidedControlTarget)projectiles.prepareWeaponPool(mount->owner,definition->second);
                demand(mountNodes.emplace(std::make_pair(model,node),mount.get()).second,"Duplicate live vehicle weapon node");
                world.registerNodeUpdate(model,node).mounted=true;
                if(auto owner=graph.modelIndex.controlOwner(node))
                    stationGuns[&graph.nodes[*owner]->object].push_back(mount.get());
                mounts.push_back(std::move(mount));
            }
        auto positions=vehicleControlObjectIds(graph);std::sort(positions.begin(),positions.end());
        for(const auto& position:positions){
            forEachMountedWeapon(graph,position.second,[&](size_t node,const std::string& type){
                if(type=="firearmsbundle")return;
                const auto found=mountNodes.find({model,node});
                if(found!=mountNodes.end())supplyMounts[model].push_back(found->second);
            });
        }
    }
    void removeVehicle(size_t model) {
        demand(model<supplyMounts.size(),"Removing an unregistered vehicle weapon owner");
        for(const auto& node:world.bodies[model]->graph.nodes)stationGuns.erase(&node->object);
        for(auto& item:mounts)if(item->model==model&&!item->retired){
            auto& mount=*item;const auto pose=world.modelWorld(model,mount.node);
            sounds(mount.sound.stop(mount.owner,pose));
            // FireArms destruction0xe5bdc..e5cc8 releases this owner's slots;
            // the projectile manager defers their actual deletion safely.
            projectiles.releaseWeaponPool(mount.owner);
            const auto& definition=mount.state.definition();
            auto stop=[&](uint64_t owner){VehicleWeaponEvent event;event.kind=VehicleWeaponEvent::Kind::MuzzleStop;event.owner=owner;emit(event);};
            for(size_t n=0;n<definition.childEffects.size();++n)stop(mount.owner|uint64_t(0x8000+n));
            if(!definition.barrelEffect.empty())for(size_t n=0;n<definition.muzzles.size();++n)stop(mount.owner|uint64_t(n+1));
            mount.removed=true;mount.retired=true;
        }
    }
    ~Weapons(){
        projectiles.clear();
        for(const auto& owner:world.playerOwners_.records())if(owner->hand.kitRoot)
            world.scenery.removeMeshRoot(*owner->hand.kitRoot);
        for(auto& [owner,kit]:droppedKits){(void)owner;if(kit.root)world.scenery.removeMeshRoot(*kit.root);}
        for(const auto& owner:world.playerOwners_.records())
            for(auto& [slot,sound]:owner->hand.sounds){(void)slot;sounds(sound->stop(owner->hand.presentationOwner,owner->hand.world));}
        for(const auto& m:mounts)if(!m->removed)sounds(m->sound.stop(m->owner,world.modelWorld(m->model,m->node)));
        for(const auto& owner:world.playerOwners_.records()){detachWornSpawns(owner->hand);owner->hand.resetHeldState();}
        droppedKits.clear(); // Item hooks run while this world/marker map exist.
    }
    void emit(const VehicleWeaponEvent& e){if(world.weaponEvent)world.weaponEvent(e);}
    bool listensTo(const Mount& m) const {
        if(!m.state.definition().attachToListener||world.drivenModel()!=m.model||
           !world.currentSoldier||world.currentSoldier->dead()||!world.firstPersonVehicleCamera())return false;
        const auto seat=world.bodies[m.model]->graph.modelIndex.controlOwner(m.node);
        return seat&&seat==world.occupiedControlNode();
    }
    bool listensToHand(uint64_t owner) const {
        if(owner!=handOwner||!inventory||!world.currentSoldier||world.currentSoldier->seated()||
           world.currentSoldier->dead())return false;
        auto* item=inventory->selectedItem();
        return item&&item->firearms().definition().attachToListener;
    }
    void sounds(std::vector<GameplaySoundEvent> events,const Mount* mount=nullptr){
        if(!world.weaponSound||events.empty())return;
        const bool attach=mount?listensTo(*mount):listensToHand(events.front().owner);
        for(auto& e:events){e.attachToListener=attach;world.weaponSound(e);}
    }
    double timer() const{return exactTime();}
    double simulationTime() const{
        // WorldPref increments its uint32 tick BEFORE object/input work and
        // multiplies by a double reciprocal of float FPS (0x4072d0..0x40731c).
        return double(uint32_t(world.ticks+1))*(1.0/double(30.f));
    }
    void reloadSound(Mount& m,uint32_t before,M4 pose){
        if(before==m.state.reloadSerial()||m.state.definition().soundScripts.empty()||!world.weaponSound)return;
        GameplaySoundEvent e;e.owner=m.owner;e.performance=m.state.definition().soundScripts.front();e.patches={1};e.pose=pose;e.position=pose.columns[3].xyz;
        e.attachToListener=listensTo(m);world.weaponSound(e);
    }
    unsigned refill(Mount& mount,unsigned amount,SoldierPreview* occupant){
        return mount.state.reloadAmmo(amount,[&]{
            const auto before=mount.state.reloadSerial();
            mount.state.reload();
            reloadSound(mount,before,world.modelWorld(mount.model,mount.node));
        },[&]{if(occupant)occupant->triggerRefillAmmoSound();});
    }
    void children(Mount& m,VehicleWeaponEvent::Kind kind){
        auto& body=*world.bodies[m.model];auto pose=world.modelWorld(m.model,m.node);
        const auto& effects=m.state.definition().childEffects;
        for(size_t n=0;n<effects.size();++n){VehicleWeaponEvent e;e.kind=kind;e.owner=m.owner|uint64_t(0x8000+n);e.effect=effects[n].effect;
            e.emitterParent={WeaponEffectParent::Kind::Vehicle,m.model};
            e.world=originalMatrixMultiply(effects[n].relative,pose);e.velocity=rootTangentSpeed(e.world.columns[3].xyz,body.graph.nodes.front()->object.worldPosition(),body.body.linear.velocity,body.body.angular.velocity);emit(e);}
    }
    // End the previous presentation by identity. A hand pose can disappear
    // before its sound (seat entry, kit drop or a change of camera).
    void releaseKitWeapons(uint64_t kit,const std::map<int,uint64_t>& owners){
        auto attached=handMounts.find(kit);
        if(attached!=handMounts.end()){
            for(auto& mount:attached->second){
                world.releaseStowedItemVehicle(mount->owner);
                projectiles.releaseWeaponPool(mount->owner);
            }
            handMounts.erase(attached);
        }
        for(const auto& [slot,id]:owners){
            (void)slot;
            world.releaseStowedItemVehicle(id);
            projectiles.releaseWeaponPool(id);
        }
    }
    void stopHeld(const PlayerHandOwnership& held,bool all=false){
        auto& storage=hostedKitWorld?*hostedKitWorld:*this;
        auto foundMounts=storage.handMounts.find(held.kitOwner);
        if(foundMounts!=storage.handMounts.end())for(auto& m:foundMounts->second){
            if(!all&&m->slot!=held.presentedSlot)continue;
            m->armed=false;
            sounds(m->sound.stop(m->owner,held.world));
            if(m->visible)handMountEffects(*m,VehicleWeaponEvent::Kind::MuzzleStop,matrix_identity_float4x4);
        }
        if(held.inventory&&world.weaponEvent){
            const auto found=held.inventory->items().find(held.presentedSlot);
            if(found!=held.inventory->items().end()){
                const auto& effects=found->second->firearms().definition().childEffects;
                for(size_t n=0;n<effects.size();++n){
                    VehicleWeaponEvent e;e.kind=VehicleWeaponEvent::Kind::MuzzleStop;
                    e.owner=held.presentationOwner|uint64_t(n+1);emit(e);
                }
            }
        }
        for(auto& [slot,sound]:held.sounds)if(all||slot==held.presentedSlot)
            sounds(sound->stop(held.presentationOwner,held.world));
    }
    void stopHandPresentation(bool releaseSounds=true) {
        stopHeld(hand,true);
        if(releaseSounds)handSounds.clear();handWorld.reset();presentedItem.clear();presentedSlot=-1;handWasActive=false;recoil={};
    }
    void removeKitRoot(ObjectNode& root){
        for(auto i=claimedMapKits.begin();i!=claimedMapKits.end();++i)if(i->second==&root){
            world.retireSpawnerVehicle(i->first);claimedMapKits.erase(i);break;
        }
        world.scenery.removeMeshRoot(root);
    }
    void destroyDroppedKit(uint64_t owner) {
        if(!droppedKits.count(owner))return;
        // Kit::handleMessage queues object destruction; its weapon destructors
        // run in ObjectManager's later destroyObjects phase, not this callback.
        projectiles.deferObjectDestruction(owner,[this,owner]{
            auto i=droppedKits.find(owner);if(i==droppedKits.end())return;
            releaseKitWeapons(owner,i->second.weaponOwners);
            removeKitRoot(*i->second.root);
            droppedKits.erase(i);
        });
    }
    M4 kitDropWorld(SoldierPreview& soldier,GridSegmentSortState& sort) {
        KitDropQueries queries;
        queries.terrain=[&](float x,float z){auto sample=world.terrain.facetedCollisionSurfaceAt(x,z);return std::make_pair(sample.height,sample.normal);};
        queries.objects=[&](V3 start,V3 direction){
            GridSegmentResults roots;world.scenery.pointSegmentQuad(start,direction,roots);
            world.collisions.pointSegmentQuad(start,direction,roots);world.scenery.pointSegmentBinary(start,direction,roots);
            world.collisions.pointSegmentBinary(start,direction,roots);
            sortGridSegmentResults(roots,sort);CollisionTraversalContext context;
            return originalKitDropObjectIntersection(start,direction,roots,context,[&](ObjectNode& object){
                // BFSoldier::queryInterface0x81a60c..81a628 also exposes PCO.
                if(world.findSoldier(reinterpret_cast<uintptr_t>(&object)))return true;
                // The live graph's PCO provider is an actual interface owner;
                // a vehicle name or an enclosing hull does not establish it.
                auto resolved=world.collisions.resolve(reinterpret_cast<uintptr_t>(&object));
                return resolved&&resolved->first&&resolved->first->graph.model.nodes[resolved->second].type=="playercontrolobject";
            });
        };
        return originalKitDropPlacement(soldier.state().object.worldTransform(),queries);
    }
    // The local world stores dropped kits, but the original producer must
    // also dispatch their stop events through the same presentation bridge.
    void dropKit(SoldierPlayerOwner& player,bool destroy,Weapons& producer) {
        auto& held=player.hand;
        if(!held.inventory||!held.inventory->kit()){
            if(world.soldierKitChanged&&player.soldier())world.soldierKitChanged(player,false);
            return;
        }
        demand(player.soldier()&&held.kitRoot,"Kit drop requires its soldier and persistent root");
        held.inventory->disable(simulationTime());
        if(player.bot){
            producer.stopHeld(held,true);
            held.world.reset();held.presentedItem.clear();held.presentedSlot=-1;held.wasActive=false;held.recoil={};
        }else stopHandPresentation(false);
        retainKit(player,destroy);
    }
    void retainKit(SoldierPlayerOwner& player,bool destroy){
        auto& h=player.hand;
        detachWornSpawns(h);
        const auto placement=kitDropWorld(*player.soldier(),h.dropSort);
        const auto owner=h.kitOwner;
        const auto lifetime=h.inventory->kit()->timeToLiveAfterDeath;
        if(h.inventory->hasItemObjectPoses())
            h.inventory->putItemObjectsInKit(*h.kitRoot);
        h.kitRoot->updateFlags(0,1);h.kitRoot->world=placement;h.kitRoot->updateCollisionFlags(ObjectNode::boundsDirty|ObjectNode::gridDirty);
        droppedKits.emplace(owner,DroppedKit{std::move(h.inventory),std::move(h.weaponOwners),h.kitRoot,std::move(h.sounds)});
        h.kitOwner=0;h.kitRoot=nullptr;h.weaponOwners.clear();
        if(world.soldierKitChanged)world.soldierKitChanged(player,false);
        if(destroy)destroyDroppedKit(owner);
        else projectiles.scheduleObjectMessage(owner,lifetime,[this,owner]{destroyDroppedKit(owner);});
    }
    bool pickupKit(SoldierPlayerOwner& player,Weapons& producer) {
        auto* soldier=player.soldier();
        if(!soldier||soldier->seated()||soldier->dead())return false;
        auto& held=player.hand;
        const auto* active=held.inventory?held.inventory->selectedItem():nullptr;
        if(held.recoil.remaining||(active&&!active->canChange(held.recoil.remaining))||!held.pickupClock.ready(simulationTime()))return false;
        CollisionTraversalContext context;
        auto& actor=*soldier;
        const auto origin=actor.state().object.worldPosition();
        const auto radius=held.inventory?world.itemPickupRadius(*held.inventory):1.100000023841858f;
        auto* found=originalFindKitObject(origin,world.scenery.collisionBinaryRoot(),world.scenery.collisionQuadGrid(),context,radius);
        // Map ObjectSpawners own their unclaimed Kits in the vehicle-object grid.
        // Dropped Kits live in the scenery grid; compare their original root distances.
        float nearest=found?simd_distance_squared(found->worldPosition(),origin):100000.f;
        // ObjectGridRouting uses collision (0x200), independently of pickup
        // (0x400). A dropped inventory-only Kit stays in the other grid.
        if(auto* kit=originalFindKitObject(origin,world.scenery.nonCollisionBinaryRoot(),
                world.scenery.nonCollisionQuadGrid(),context,radius)){
            const float distance=simd_distance_squared(kit->worldPosition(),origin);
            if(distance<nearest){nearest=distance;found=kit;}
        }
        std::optional<size_t> placed;
        world.collisions.anyRootCandidate({CollisionCandidateRequest::Kind::Sphere,origin,{},radius,ObjectNode::rootFlag|0x400u},[&](VehicleDynamics& candidate){
            auto& node=candidate.graph.nodes.front()->object;
            if(node.templateClass!=kitTemplateClass||candidate.removed()||candidate.inItemInventory)return false;
            const float distance=simd_distance_squared(node.worldPosition(),origin);
            if(distance<nearest){nearest=distance;placed=modelIndices.at(&candidate.graph);}
            return false;
        });
        const auto lower=[&]{return actor.lowerAnimation()?actor.lowerAnimation()->flags():0u;};
        const auto resetAnimations=[&]{actor.resetDefaultAnimations();return lower();};
        if(placed){
            const auto& definition=world.modelDefinition(*placed);
            const auto kit=inventoryCatalog->kits.find(canonical(definition.name));
            if(kit==inventoryCatalog->kits.end()||kit->second.itemType!=soldierItemContainerType)return false;
            dropKit(player,false,producer);
            createPlayerKit(player,definition.name,resetAnimations,simulationTime());
            auto& unclaimed=*world.bodies[*placed];
            unclaimed.inItemInventory=true;
            unclaimed.graph.nodes.front()->object.updateFlags(1);
            world.collisions.remove(unclaimed.graph);
            claimedMapKits.emplace(*placed,held.kitRoot);
        }else{
            if(!found)return world.pickUpItemVehicle(player);
            auto selected=std::find_if(droppedKits.begin(),droppedKits.end(),[&](const auto& entry){return entry.second.root==found;});
            if(selected==droppedKits.end()||selected->second.inventory->kit()->itemType!=soldierItemContainerType)return false;
            const uint64_t owner=selected->first;
            // Kit::handlePickup cancels expiry before dropKit publishes the former kit.
            projectiles.cancelObjectMessages(owner);dropKit(player,false,producer);
            auto& retained=selected->second;
            held.inventory=std::move(retained.inventory);held.weaponOwners=std::move(retained.weaponOwners);
            held.kitRoot=retained.root;held.kitOwner=owner;held.sounds=std::move(retained.sounds);droppedKits.erase(selected);
            if(held.inventory->hasItemObjectPoses())held.inventory->bindItemObjectOwner(actor.state().object);
            held.inventory->observeSelection([state=&held](int slot){state->selection.selectItem(slot);});
            held.weaponIcons=held.inventory->kit()->weaponIcons;held.selection.setCount(int(held.weaponIcons.size()));
            for(const auto& [slot,item]:held.inventory->items()){
                item->bindZoom(&held.zoom);
                if(!held.sounds.count(slot))held.sounds[slot]=std::make_unique<VehicleWeaponSoundState>(item->firearms().definition().soundScripts,random);
            }
            player.rememberPickedUpKit(held.inventory->kit()->name,world.spawns.kits);
            attachWornSpawns(player);
            held.inventory->pickupRetained(simulationTime(),lower(),resetAnimations,[&]{
                if(world.soldierKitChanged)world.soldierKitChanged(player,true);
            });
        }
        held.pickupClock.pickedUp(simulationTime());
        if(player.bot)producer.presentIndependentHandItem(player);else presentHandItem(lower());
        return true;
    }
    void presentHandItem(uint32_t lower) {
        if(!inventory||!world.currentSoldier)return;
        if(presentedSlot==inventory->selectedIndex()&&presentedItem==inventory->itemName())return;
        stopHeld(hand);
        handWorld.reset(); // An old item's skeletal root cannot position the new item.
        presentedItem=inventory->itemName();presentedSlot=inventory->selectedIndex();
        if(auto* item=inventory->selectedItem())zoomView.handOffsetTarget=item->definition().cameraPosition;
        world.currentSoldier->setActiveItemAnimation(presentedItem,std::string("Ub_")+((lower&0x40)?"Lie":(lower&0x20)?"Crouch":"Stand")+"RaiseWeapon"+presentedItem);
    }
    void selectBestHandItem() {
        if(!inventory||!world.currentSoldier||world.currentSoldier->dead())return;
        const uint32_t lower=world.currentSoldier->lowerAnimation()?world.currentSoldier->lowerAnimation()->flags():0;
        inventory->selectBestLoaded(lower,simulationTime(),recoil.remaining);presentHandItem(lower);
    }
    VehicleWeaponFireContext handContext() {
        VehicleWeaponFireContext context;context.inputIndex=world.ticks;context.localHumanPlayer=true;
        context.forwardReloadMessage=[this]{reloadHandMessage(true);};
        // Fire 0xe8278..0xe8300 reads the player camera IObject's absolute
        // transform. Camera::getTransformation applies view shake for drawing.
        context.cameraObjectWorld=world.currentSoldier->cameraObjectWorld();
        context.beforeProjectiles=[this](const std::string& name) {
            auto* definition=world.cameraShakes?world.cameraShakes->find(name):nullptr;
            demand(definition,"Missing hand weapon camera shake");world.currentSoldier->triggerCameraShake(*definition);
        };
        context.placeScoutCamera=[this]{
            if(!inventory||!world.currentSoldier)return;
            auto* item=inventory->selectedItem();if(!item)return;
            projectiles.placeScoutCamera(handWeaponOwners.at(inventory->selectedIndex()),
                item->firearms().definition(),[&]{
                    return item->firearms().definition().fireInCameraDof?
                        world.currentSoldier->cameraObjectWorld():
                        handWorld.value_or(world.currentSoldier->state().object.worldTransform());
                },&world.currentSoldier->state().object,
                world.player.id,world.player.team,timer(),simulationTime());
        };
        if(inventory&&inventory->selectedItem()){
            auto* item=inventory->selectedItem();
            context.realizeProjectiles=[this,item](const std::vector<VehicleWeaponShot>& fired){
                launchHandShots(world.localPlayerOwner(),item->firearms().definition(),handWeaponOwners.at(item->definition().itemIndex),
                    handWorld.value_or(world.currentSoldier->state().object.worldTransform()),fired);
            };
            context.fireChildren=[this,item]{handChildren(hand,*item,*world.currentSoldier,VehicleWeaponEvent::Kind::Muzzle);};
            // This context belongs to the actual local human, satisfying the
            // original Fire+0xe8994..e89c8 player/camera owner gate.
            context.calculateSoldierRecoil=[this,item]{recoil.begin(item->definition(),world.ticks);};
        }
        return context;
    }
    VehicleWeaponFireContext independentHandContext(SoldierPlayerOwner& owner) {
        auto& actor=*owner.soldier();auto& hand=owner.hand;
        auto* item=hand.inventory->selectedItem();demand(item,"Independent Fire context has no selected item");
        const auto& state=item->firearms();
        VehicleWeaponFireContext context;
        demand(hand.actionIndex||state.fakeFire()||state.deviation()<=.009999999776482582f,"Missing bot dispersion input");
        context.inputIndex=hand.actionIndex.value_or(0);
        context.cameraObjectWorld=actor.cameraObjectWorld();
        context.beforeProjectiles=[](const std::string&){}; // Camera shake belongs to the local human.
        context.forwardReloadMessage=[this,&owner]{world.reloadIndependentHand(owner);};
        context.realizeProjectiles=[this,&owner,item](const std::vector<VehicleWeaponShot>& fired){
            launchHandShots(owner,item->firearms().definition(),owner.hand.weaponOwners.at(item->definition().itemIndex),
                owner.hand.world.value_or(owner.soldier()->state().object.worldTransform()),fired);
        };
        context.fireChildren=[this,&owner,item]{handChildren(owner.hand,*item,*owner.soldier(),VehicleWeaponEvent::Kind::Muzzle);};
        return context;
    }
    void updateIndependentHandFire(SoldierPlayerOwner& owner,bool released) {
        auto& h=owner.hand;if(!h.inventory||!owner.soldier())return;
        auto* item=h.inventory->selectedItem();if(!item||!item->enabled())return;
        if(!modShotAllowed(owner,item,item->firearms().definition(),ModWeaponStation::Hand))return;
        auto& soldier=*owner.soldier();auto context=independentHandContext(owner);
        const float beforeFire=item->firearms().fireRemaining(),beforeHeat=item->firearms().overheatRemaining();
        const auto beforeSerial=item->firearms().fireSerial();
        // The update reads the CURRENT camera, hand pose and parent velocity,
        // rather than retaining a launch transform from the original press.
        const auto held=item->objectPose().worldTransform();h.world=held;
        item->firearms().fireFromUpdate(held,soldier.state().physics.velocity,-14.729999542236328f,30,&context);
        if(h.sounds.count(h.inventory->selectedIndex()))sounds(h.sounds.at(h.inventory->selectedIndex())->observeInput(
            false,beforeFire,beforeHeat,item->firearms().fireSerial()!=beforeSerial,h.presentationOwner,held));
        if(released){const uint32_t lower=soldier.lowerAnimation()?soldier.lowerAnimation()->flags():0;
            soldier.setActiveItemAnimation(h.inventory->itemName(),(lower&0x40)?"Ub_LieFire":"Ub_Fire");}
    }
    void launchHandShots(SoldierPlayerOwner& owner,const VehicleWeaponDefinition& def,uint64_t id,
                         const M4& pose,const std::vector<VehicleWeaponShot>& fired) {
        if(fired.empty())return;
        if(fired.front().realized){
            demand(std::all_of(fired.begin(),fired.end(),[](const auto& shot){return shot.realized;}),"Mixed realized hand shot batch");return;
        }
        auto& soldier=*owner.soldier();
        auto& scene=hostedKitWorld?hostedKitWorld->world:world;
        for(const auto& shot:fired){
            if(shot.guidedControl){
                if(!scene.launchGuidedVehicle(soldier.state().object,owner,catalog.guidedTargets.at(shot.projectile),shot,simulationTime()))continue;
            }else if(!scene.placeItemVehicle(shot,soldier,id)){
                const auto& projectile=catalog.projectiles.at(shot.projectile);
                // A retained Kit always uses its original pool, even after an
                // exchange with a bot. Spawners and depots share the live world.
                const bool needsHost=hostedKitWorld&&(!projectile.networkableInfo.empty()||!projectile.model.spawnChildren.empty()||
                    std::any_of(projectile.model.nodes.begin(),projectile.model.nodes.end(),[](const auto& n){return n.supply.has_value();}));
                auto& source=needsHost?*hostedKitWorld:*this;
                const auto visual=source.projectiles.spawn(source.catalog.projectiles.at(shot.projectile),shot,
                    &soldier.state().object,source.timer(),source.simulationTime(),id,owner.player.id);
                if(source.world.handShot)source.world.handShot(visual,def,shot,pose,owner.player.id);
            }
            if(owner.bot)owner.recordWeaponShot(def);
            ++shots;
        }
    }
    void handMountEffects(HandMount& mount,VehicleWeaponEvent::Kind kind,const M4& pose){
        const auto& effects=mount.state.definition().childEffects;
        if(effects.empty())return;
        mount.visible=kind!=VehicleWeaponEvent::Kind::MuzzleStop;
        for(size_t i=0;i<effects.size();++i){
            VehicleWeaponEvent e;e.kind=kind;e.effect=effects[i].effect;
            e.owner=(uint64_t(1)<<60)|((mount.owner-(uint64_t(1)<<59))<<12)|uint64_t(i+1);
            e.world=originalMatrixMultiply(effects[i].relative,pose);emit(e);
        }
    }
    void operateHandMount(HandMount& m,SoldierPlayerOwner& owner,const M4& pose,bool held,bool delayed){
        auto& gun=m.state;
        const auto& def=gun.definition();
        auto& actor=*owner.soldier();
        auto& host=hostedKitWorld?*hostedKitWorld:*this;
        const auto serial=gun.fireSerial();
        const auto before=gun.fireRemaining(),heat=gun.overheatRemaining();
        if((held||delayed)&&host.modShotAllowed(owner,owner.hand.inventory->selectedItem(),def,ModWeaponStation::Hand)){
            VehicleWeaponFireContext context;
            context.inputIndex=owner.bot?owner.hand.actionIndex.value_or(0):world.ticks;
            context.localHumanPlayer=!owner.bot;
            context.cameraObjectWorld=actor.cameraObjectWorld();
            context.beforeProjectiles=[&](const std::string& name){
                if(!owner.bot&&world.cameraShakes)if(auto* shake=world.cameraShakes->find(name))actor.triggerCameraShake(*shake);
            };
            context.realizeProjectiles=[&](const std::vector<VehicleWeaponShot>& shots){launchHandShots(owner,def,m.owner,pose,shots);};
            context.placeScoutCamera=[&]{
                host.projectiles.placeScoutCamera(m.owner,def,[&]{return def.fireInCameraDof?actor.cameraObjectWorld():pose;},
                    &actor.state().object,owner.player.id,owner.player.team,host.timer(),host.simulationTime());
            };
            context.fireChildren=[&]{handMountEffects(m,VehicleWeaponEvent::Kind::Muzzle,pose);};
            const auto v=actor.state().physics.velocity;
            if(delayed)gun.fireFromUpdate(pose,v,-14.73f,30,&context);
            else gun.triggerMessage(def.fireInput==23,pose,v,-14.73f,30,&context);
            m.armed=gun.delayedFirePending()&&!delayed;
        }
        const bool fired=gun.fireSerial()!=serial;
        if(fired&&!owner.bot&&world.localFireFeedback&&!def.projectile.empty())world.localFireFeedback();
        sounds(m.sound.observeInput(held&&gun.reloadRemaining()<=0,before,heat,fired,m.owner,pose));
    }
    static bool triggerPressed(unsigned channel,bool fire,bool alt,const AiPlayerInput& buttons){
        return channel==8?fire:channel==23?alt:(channel<55&&buttons.test(channel));
    }
    void triggerHandMounts(SoldierPlayerOwner& owner,bool fire,bool alt,const AiPlayerInput& buttons){
        auto& h=owner.hand;
        auto& storage=hostedKitWorld?*hostedKitWorld:*this;
        const auto it=storage.handMounts.find(h.kitOwner);
        if(it==storage.handMounts.end())return;
        auto& item=*h.inventory->selectedItem();
        const auto pose=h.world?*h.world:item.objectPose().worldTransform();
        for(auto& mount:it->second){
            if(mount->slot!=h.inventory->selectedIndex())continue;
            const auto channel=mount->state.definition().fireInput;
            const bool pressed=triggerPressed(channel,fire,alt,buttons);
            operateHandMount(*mount,owner,originalMatrixMultiply(mount->relative,pose),pressed,false);
        }
    }
    void updateHandMounts(SoldierPlayerOwner& owner){
        auto& storage=hostedKitWorld?*hostedKitWorld:*this;
        if(storage.handMounts.empty())return;
        auto& h=owner.hand;
        auto found=storage.handMounts.find(h.kitOwner);
        if(found==storage.handMounts.end())return;
        auto* item=h.inventory?h.inventory->selectedItem():nullptr;
        const bool ready=item&&item->enabled()&&owner.soldier()&&!owner.soldier()->dead()&&!owner.soldier()->seated();
        for(auto& pointer:found->second){
            auto& m=*pointer;
            const bool equipped=ready&&h.inventory->selectedIndex()==m.slot;
            M4 pose=matrix_identity_float4x4;
            if(equipped)pose=originalMatrixMultiply(m.relative,h.world?*h.world:item->objectPose().worldTransform());
            VehicleWeaponUpdateCallbacks callbacks;
            callbacks.fire=[&](bool){
                if(equipped&&(m.armed||m.state.definition().autoFire))operateHandMount(m,owner,pose,false,true);
                m.armed=false;
            };
            if(!equipped)m.armed=false;
            m.state.update(1.f/30,30,[&]{m.state.ejectClip();},&callbacks);
            if(!equipped)continue;
            sounds(m.sound.update(1.f/30,30,m.state.ammo(),m.owner,pose));
            if(!m.state.definition().soundScripts.empty()){
                VehicleWeaponEvent e;e.kind=VehicleWeaponEvent::Kind::WeaponSoundMove;e.owner=m.owner;e.world=pose;emit(e);
            }
            if(m.visible)handMountEffects(m,VehicleWeaponEvent::Kind::MuzzleMove,pose);
        }
    }
    void handChildren(const PlayerHandOwnership& owner,const HandWeaponState& item,const SoldierPreview& actor,
            VehicleWeaponEvent::Kind kind) {
        if(!owner.world||!world.weaponEvent)return;
        const auto& children=item.firearms().definition().childEffects;
        const auto held=kind==VehicleWeaponEvent::Kind::MuzzlePose?item.objectPose().worldTransform():*owner.world;
        for(size_t n=0;n<children.size();++n){
            VehicleWeaponEvent event;
            event.kind=kind;event.owner=owner.presentationOwner|uint64_t(n+1);event.effect=children[n].effect;
            event.world=originalMatrixMultiply(children[n].relative,held);
            // Remote emitters carry their own velocity and use the world camera.
            if(&actor==world.currentSoldier)event.emitterParent={WeaponEffectParent::Kind::Soldier};
            event.velocity=actor.state().physics.velocity;emit(event);
        }
    }
    void presentIndependentHandItem(SoldierPlayerOwner& owner){
        auto& h=owner.hand;auto& soldier=*owner.soldier();
        auto* item=h.inventory?h.inventory->selectedItem():nullptr;
        if(!item||(h.presentedSlot==h.inventory->selectedIndex()&&h.presentedItem==h.inventory->itemName()))return;
        stopHeld(h);h.world.reset();
        h.presentedItem=h.inventory->itemName();h.presentedSlot=h.inventory->selectedIndex();
        h.zoom.handOffsetTarget=item->definition().cameraPosition;
        const auto lower=soldier.lowerAnimation()?soldier.lowerAnimation()->flags():0;
        soldier.setActiveItemAnimation(h.presentedItem,std::string("Ub_")+((lower&0x40)?"Lie":(lower&0x20)?"Crouch":"Stand")+"RaiseWeapon"+h.presentedItem);
    }
    void alternateHand(SoldierPlayerOwner& owner,Weapons& producer){
        auto& actor=*owner.soldier();auto& held=owner.hand;
        const auto lower=actor.lowerAnimation()?actor.lowerAnimation()->flags():0u;
        if(actor.dead()||(lower&2))return;
        actor.recoveryState().beginMessage();
        auto* item=held.inventory?held.inventory->selectedItem():nullptr;
        if(!item)return;
        const auto name=canonical(held.inventory->itemName());
        if(item->ready()&&(name=="exppack"||name=="detonator")){
            if(item->canChange(held.recoil.remaining)){
                const int target=name=="exppack"?11:4;
                held.inventory->select(target,lower,simulationTime(),held.recoil.remaining);
                if(target==4&&held.inventory->selectedItem()&&canonical(held.inventory->itemName())!="exppack")
                    held.inventory->select(11,lower,simulationTime(),held.recoil.remaining);
            }
        }else{
            VehicleWeaponFireContext context;context.localHumanPlayer=!owner.bot;
            item->alternateFire(true,true,&context);
            if(const auto rule=lockRules(item->firearms().definition().projectile,ModWeaponStation::Hand);
                rule&&rule->requireScope&&item->zoom().savedFieldOfView()<=0)modLocks.erase(owner.player.id);
        }
        if(owner.bot)producer.presentIndependentHandItem(owner);else presentHandItem(lower);
    }
    void updateHandFire(bool released) {
        if(!inventory||!world.currentSoldier)return;
        auto* item=inventory->selectedItem();if(!item||!item->enabled())return;
        if(!modShotAllowed(world.localPlayerOwner(),item,item->firearms().definition(),ModWeaponStation::Hand))return;
        auto& soldier=*world.currentSoldier;auto context=handContext();
        const float beforeFire=item->firearms().fireRemaining(),beforeHeat=item->firearms().overheatRemaining();
        const auto beforeSerial=item->firearms().fireSerial();
        item->firearms().fireFromUpdate(handWorld.value_or(soldier.cameraWorld()),
            soldier.state().physics.velocity,-14.729999542236328f,30,&context);
        if(world.localFireFeedback&&item->firearms().fireSerial()!=beforeSerial)world.localFireFeedback();
        if(handWorld&&handSounds.count(inventory->selectedIndex()))
            sounds(handSounds.at(inventory->selectedIndex())->observeInput(false,beforeFire,beforeHeat,item->firearms().fireSerial()!=beforeSerial,handOwner,*handWorld));
        // FireArms0xe7244..e7288 calls Fire before BFSoldier::triggerFireAnimation.
        if(released){const uint32_t lower=soldier.lowerAnimation()?soldier.lowerAnimation()->flags():0;
            soldier.setActiveItemAnimation(inventory->itemName(),(lower&0x40)?"Ub_LieFire":"Ub_Fire");}
    }
    bool forwardMedPack(SoldierPreview& user,const HandWeaponState& item){
        const auto& state=item.firearms();
        if(state.ammo()<=int(state.definition().reloadTime))return true;
        const auto* ownTemplate=user.soldierTemplate();
        auto target=[ownTemplate](SoldierPreview& actor){
            const auto* definition=actor.soldierTemplate();
            // Render actors retain per-life copies of the same named ObjectTemplate.
            if(ownTemplate&&definition&&ownTemplate->name==definition->name)definition=ownTemplate;
            return SoldierHealingTarget{reinterpret_cast<uintptr_t>(&actor.state().object),reinterpret_cast<uintptr_t>(definition),
                actor.state().object.worldPosition(),actor.obstacleArmor(),[&actor](float damage){actor.heal(-damage);}};
        };
        auto self=target(user);
        std::vector<SoldierHealingTarget> candidates;
        for(auto* actor:world.collisions.soldierRootsInSphere(self.position,healing.distance)){
            if(&actor->state().object==&user.state().object)continue;
            demand(ownTemplate&&actor->soldierTemplate(),"Medic target needs its authored soldier template");
            candidates.push_back(target(*actor));
        }
        float fraction=0;
        if(!originalUseMedPack(healing,self,candidates,&fraction))return false;
        user.recoveryState().healed(fraction);return true;
    }
    void reloadSoldierHand(SoldierPreview& soldier,const PlayerHandOwnership& owner,bool localHumanPlayer,const std::optional<M4>& pose) {
        if(!owner.inventory)return;
        const uint32_t lower=soldier.lowerAnimation()?soldier.lowerAnimation()->flags():0;
        if(soldier.dead()||(lower&2))return;
        soldier.recoveryState().beginMessage();auto* item=owner.inventory->selectedItem();
        if(item&&item->enabled()){
            const bool started=item->reload(localHumanPlayer);auto& state=item->firearms();
            if(started&&pose&&!state.definition().soundScripts.empty()){GameplaySoundEvent e;e.owner=owner.presentationOwner;e.performance=state.definition().soundScripts.front();e.patches={1};e.pose=*pose;e.position=pose->columns[3].xyz;e.attachToListener=listensToHand(e.owner);if(world.weaponSound)world.weaponSound(e);}
            // startedReloading0xee528 compares timer and authored duration,
            // after item forwarding; it is not a "reload succeeded" Boolean.
            if(state.reloadRemaining()==state.definition().reloadTime)soldier.triggerReloadAnimation();
        }
    }
    bool usePrimaryPack(SoldierPreview& soldier,HandWeaponState& item,const RespawnPlayer& owner,const SoldierInventory& inventory){
        const auto name=canonical(item.definition().name);
        const auto& state=item.firearms();
        if(name=="medpack"||state.definition().healingAction)return forwardMedPack(soldier,item);
        if(name!="repairpack"&&!state.definition().repairAction)return false;
        auto& targetWorld=hostedKitWorld?hostedKitWorld->world:world;
        return forwardRepairPackMessage(state.ammo(),state.definition().reloadTime,[&]{
            auto result=targetWorld.useOwnedRepairPack(soldier,repair,owner,&inventory);
            if(result.repairedFraction)soldier.recoveryState().repaired(*result.repairedFraction);
            return bool(result);
        });
    }
    void reloadHandMessage(bool localHumanPlayer=true){
        if(world.currentSoldier)reloadSoldierHand(*world.currentSoldier,hand,localHumanPlayer,handWorld);
    }
    void triggerDetonator(const PlayerHandOwnership& held,HandWeaponState& item){
        if(!item.primaryReady()||canonical(held.inventory->itemName())!="detonator")return;
        // BFSoldier's remote switch operates the retained slot-four pool.
        // Look it up on the actual kit, including after exchanges with bots.
        auto pack=held.inventory->items().find(4);
        if(pack==held.inventory->items().end()||canonical(pack->second->definition().name)!="exppack")return;
        auto& storage=hostedKitWorld?*hostedKitWorld:*this;
        storage.projectiles.detonateWeaponPool(held.weaponOwners.at(4));
    }
    void handInput(const JeepLiveInput& in) {
        if(!world.currentSoldier)return;
        if(!inventory){if(in.pickup)pickupKit(world.localPlayerOwner(),*this);return;}
        auto& soldier=*world.currentSoldier;auto* item=inventory->selectedItem();
        const bool active=!world.driving()&&!soldier.dead();
        if(!active) {
            if(handWasActive){
                if(item)item->disable(simulationTime());
                stopHeld(hand);handWorld.reset();
            }
            handWasActive=false;return;
        }
        if(item&&!item->enabled())item->enable(simulationTime());
        const uint32_t lower=soldier.lowerAnimation()?soldier.lowerAnimation()->flags():0;
        handWasActive=true;presentHandItem(lower);
        // Pickup is a GameServer trigger, not a BFSoldier message: it keeps
        // its own fire/recoil gate even when the stance rejects messages.
        if(lower&2){if(in.pickup)pickupKit(world.localPlayerOwner(),*this);return;}
        auto& recovery=soldier.recoveryState();
        // GameServer::checkPlayerTriggers0x3f63e0: primary6, alternate7,
        // pickup, reload9, then numbered item messages10..17. In particular,
        // primary targets the previously equipped item on a selection tick.
        // HandFireArms inherits setInputFire. An alternate trigger must reach
        // the same delayed-shot, recoil and sound path exactly once, without
        // also toggling zoom. Unmodified hand items keep their normal actions.
        const auto* def=item?&item->firearms().definition():nullptr;
        const bool alternateTrigger=def&&def->fireInput==23;
        bool pressed=alternateTrigger?in.altFire:in.fire;
        if(def&&item->enabled()&&(!def->childFirearms.empty()||(def->fireInput!=8&&def->fireInput!=23))){
            VehicleTurretInput buttons;in.sampleVehicleButtons(buttons);
            if(!def->childFirearms.empty())triggerHandMounts(world.localPlayerOwner(),in.fire,in.altFire,buttons.packet);
            pressed=triggerPressed(def->fireInput,in.fire,in.altFire,buttons.packet);
        }
        if(pressed&&(!item||modShotAllowed(world.localPlayerOwner(),item,item->firearms().definition(),ModWeaponStation::Hand))) {
            recovery.beginMessage();
            item=inventory->selectedItem();
            if(item&&item->enabled()) {
                auto& state=item->firearms();
                if(state.definition().magazineType==1) {
                    auto consume=[&]{
                        // Fire0xe80d8..e8148 starts performance0 patches0/5
                        // BEFORE the magType1 resource subtraction. This is a
                        // real fire sound cycle without a projectile.
                        if(state.ammo()>0&&handWorld&&handSounds.count(inventory->selectedIndex()))
                            sounds(handSounds.at(inventory->selectedIndex())->observeInput(true,state.fireRemaining(),state.overheatRemaining(),true,handOwner,*handWorld));
                        item->consumeResource();
                    };
                    if(usePrimaryPack(soldier,*item,world.player,*inventory))consume();
                }else{
                    triggerDetonator(hand,*item);
                    auto context=handContext();
                    const float beforeFire=state.fireRemaining(),beforeHeat=state.overheatRemaining();
                    const auto beforeSerial=state.fireSerial();
                    item->fire(state.definition().fireInCameraDof||handWorld.has_value(),!world.placementObstructed(state.definition(),soldier),
                        handWorld.value_or(soldier.cameraWorld()),soldier.state().physics.velocity,-14.729999542236328f,30,&context);
                    if(world.localFireFeedback&&state.fireSerial()!=beforeSerial)world.localFireFeedback();
                    if(handWorld&&handSounds.count(inventory->selectedIndex()))
                        sounds(handSounds.at(inventory->selectedIndex())->observeInput(state.reloadRemaining()<=0,beforeFire,beforeHeat,state.fireSerial()!=beforeSerial,handOwner,*handWorld));
                }
            }
        }else if(item&&item->firearms().definition().magazineType!=1&&handWorld&&handSounds.count(inventory->selectedIndex())){
            auto& state=item->firearms();
            sounds(handSounds.at(inventory->selectedIndex())->observeInput(false,state.fireRemaining(),state.overheatRemaining(),false,handOwner,*handWorld));
        }
        if(in.altFire&&!alternateTrigger)alternateHand(world.localPlayerOwner(),*this);
        if(in.pickup)pickupKit(world.localPlayerOwner(),*this);
        if(in.reload)reloadHandMessage();
        if(in.seat>0&&in.seat<=8){
            recovery.beginMessage();inventory->selectNumbered(in.seat,lower,simulationTime(),recoil.remaining);
            presentHandItem(lower);
        }
    }
    void inputMount(Mount& m,VehicleDynamics& body,const M4& pose,size_t station,SoldierPlayerOwner* shooter,
            const std::optional<M4>& camera,std::optional<uint32_t> index,bool primary,bool alternate,bool reload,bool fromUpdate=false){
        const auto& definition=m.state.definition();
        uint32_t priorReload=m.state.reloadSerial();if(reload)m.state.reload();
        bool held=shooter&&(definition.fireInput==23?alternate:primary);
        const bool allowed=!(held||fromUpdate)||!shooter||!projectiles.modWeaponLockRules||
            modShotAllowed(*shooter,&body.graph.nodes.at(station)->object,definition,mountedStation(body));
        if(!allowed){
            if(definition.fireInput==23)alternate=false;else primary=false;
            held=false;
        }
        float priorFire=m.state.fireRemaining(),priorOverheat=m.state.overheatRemaining();
        VehicleWeaponFireContext context;context.inputIndex=index.value_or(0);
        const auto& rootTemplate=body.graph.model.nodes.front();
        context.projectileSourceTemplate=rootTemplate.authoredName.empty()?rootTemplate.name:rootTemplate.authoredName;
        context.localHumanPlayer=shooter&&!shooter->bot;
        demand(!held||index||definition.projectile.empty()||m.state.fakeFire()||m.state.deviation()<=.009999999776482582f,
            "Dispersed mounted shot requires the player's actual input index");
        context.cameraObjectWorld=camera;
        if(shooter&&definition.magazineType==2)context.placeScoutCamera=[&,shooter]{
            demand(!definition.fireInCameraDof||camera.has_value(),"Mounted scout requires the player's actual camera object");
            projectiles.placeScoutCamera(m.owner,definition,[&]{return definition.fireInCameraDof?*camera:pose;},
                &shooter->soldier()->state().object,shooter->player.id,shooter->player.team,timer(),simulationTime());
        };
        context.beforeProjectiles=[this,shooter](const std::string& name){
            if(!shooter||shooter->bot)return; // Fire checks the local human player before applying camera shake.
            auto* definition=world.cameraShakes?world.cameraShakes->find(name):nullptr;
            demand(definition,"Live weapon requires its recovered camera shake definition");
            shooter->soldier()->triggerCameraShake(*definition);
        };
        context.applyFiringAcceleration=[&]{
            if(body.graph.nodes.front()->mobile){
                auto acceleration=originalWeaponFiringAcceleration(definition,pose);
                if(definition.firingAcceleration>0){body.body.sleepiness=body.parameters.framesBeforeSleep;
                    body.body.angular.addAcceleration(body.body.linear,pose.columns[3].xyz-body.graph.nodes.front()->object.worldPosition(),acceleration);}
            }
        };
        context.startBarrelEffect=[&](const VehicleWeaponShot& shot){
            VehicleWeaponEvent effect;effect.kind=VehicleWeaponEvent::Kind::Muzzle;
            effect.owner=m.owner|uint64_t(shot.barrel+1);
            effect.emitterParent={WeaponEffectParent::Kind::Vehicle,m.model};
            effect.effect=shot.barrelEffect;effect.world=shot.barrelWorld;
            effect.velocity=rootTangentSpeed(effect.world.columns[3].xyz,body.graph.nodes.front()->object.worldPosition(),body.body.linear.velocity,body.body.angular.velocity);
            emit(effect);
        };
        context.realizeProjectiles=[&](const std::vector<VehicleWeaponShot>& fired){m.syncDummies();for(const auto& shot:fired){
            if(shot.guidedControl){
                demand(shooter,"A guided control transfer requires a player");
                const size_t created=world.bodies.size();
                auto profile=projectiles.modProjectileProfile?projectiles.modProjectileProfile(shot.projectile):std::nullopt;
                if(profile)bindModShot(*profile,shooter->player.id,shot);
                if(world.launchGuidedVehicle(body.graph.nodes.at(m.node)->object,*shooter,catalog.guidedTargets.at(shot.projectile),shot,simulationTime())){
                    if(profile)launchedFollowers.emplace(created,*profile);
                    shooter->recordWeaponShot(definition);++shots;
                }
                continue;
            }
            // Automatic mounts fire independently of an occupied seat.
            // Do not borrow the local player for ownership or camera traces.
            auto* soldier=shooter?shooter->soldier():nullptr;
            auto id=projectiles.spawn(catalog.projectiles.at(shot.projectile),shot,
                soldier?&soldier->state().object:nullptr,timer(),simulationTime(),m.owner,
                shooter?std::optional<int>(shooter->player.id):std::nullopt);
            if(shooter)shooter->recordWeaponShot(definition);
            ++shots;
            if(world.mountedShot){
                const auto& nodes=body.graph.model.nodes;
                const int parent=nodes[m.node].parent;
                world.mountedShot(id,definition,shot,pose,nodes[parent>=0?size_t(parent):m.node].name);
            }
            if(shooter)world.setCameraTrace(m.model,station,id);
        }};
        context.fireChildren=[&]{children(m,VehicleWeaponEvent::Kind::Muzzle);};
        const auto beforeSerial=m.state.fireSerial();
        if(shooter&&m.delayedShooter==shooter){m.delayedCamera=camera;m.delayedInputIndex=index;}
        // PCO input forwards both message channels in order. The firearm
        // records each timestamp even when setInputFire selects the other.
        if(fromUpdate){if(allowed)m.state.fireFromUpdate(pose,body.body.linear.velocity,body.parameters.gravity,30,&context);}
        else {
            if(shooter&&primary)m.state.triggerMessage(false,pose,body.body.linear.velocity,body.parameters.gravity,30,&context);
            if(shooter&&alternate)m.state.triggerMessage(true,pose,body.body.linear.velocity,body.parameters.gravity,30,&context);
            if(shooter&&held&&!definition.autoFire&&m.state.delayedFirePending()){
                m.delayedShooter=shooter;m.delayedCamera=camera;m.delayedInputIndex=index;m.delayedStation=station;
            }
        }
        if(world.localFireFeedback&&m.state.fireSerial()!=beforeSerial&&shooter==&world.localPlayerOwner())
            world.localFireFeedback();
        sounds(m.sound.observeInput(held&&m.state.reloadRemaining()<=0,priorFire,priorOverheat,m.state.fireSerial()!=beforeSerial,m.owner,pose),&m);
        reloadSound(m,priorReload,pose);
    }
#include "jeep_live_eagle_weapons.inc"
    void input(const JeepLiveInput& in){
        updateModAiming();
        handInput(in);
        auto active=world.drivenModel();
        const auto activeOwner=world.occupiedControlNode();
        const size_t count=mounts.size();
        for(size_t mountIndex=0;mountIndex<count;++mountIndex){auto& m=*mounts[mountIndex];auto& body=*world.bodies[m.model];if(m.removed)continue;
            auto pose=body.graph.nodes[m.node]->object.worldTransform();
            if(body.inItemInventory){sounds(m.sound.stop(m.owner,pose));continue;}
            if(body.removed()||body.destroyed(m.node)){sounds(m.sound.stop(m.owner,pose));m.removed=true;continue;}
            auto pco=body.graph.modelIndex.controlOwner(m.node);
            bool selected=active==m.model&&pco&&world.occupiedControlNode()==pco&&world.currentSoldier&&!world.currentSoldier->dead();
            if(m.state.definition().eagleMount){eagleWeaponInput(m,in,selected);continue;}
            if(!selected&&m.independentInput&&pco&&world.hostedPlacements&&world.hostedPlacements->seatOccupied(body.graph,*pco))continue;
            m.independentInput=false;
            const auto& def=m.state.definition();
            bool primary=in.fire,alternate=in.altFire;
            if(def.fireInput!=8&&def.fireInput!=23){
                VehicleTurretInput controls;
                if(selected)in.sampleVehicleButtons(controls);
                primary=selected&&def.fireInput<55&&controls.packet.test(def.fireInput);
                alternate=false;
            }
            const int channel=def.reloadInput;
            const bool reload=channel==24?in.reload:channel==8?in.fire:channel==23?in.altFire:false;
            inputMount(m,body,pose,pco.value_or(0),selected?&world.localPlayerOwner():nullptr,
                selected?std::optional<M4>{world.cameraObjectWorld()}:std::nullopt,world.ticks,primary,alternate,selected&&reload);
        }
        // PCO input updates deviation after fire, before child controls. An
        // unoccupied gun retains its deviation until it receives player input.
        for(auto& item:mounts){auto& m=*item;if(m.removed||active!=m.model)continue;
            auto& body=*world.bodies[m.model];auto owner=body.graph.modelIndex.controlOwner(m.node);
            if(owner&&owner==activeOwner&&!body.destroyed(*owner)&&world.currentSoldier&&!world.currentSoldier->dead())m.state.updateInputDeviation();
        }
    }
    void moveMuzzles(VehicleWeaponEvent::Kind kind=VehicleWeaponEvent::Kind::MuzzleMove){
        for(auto& item:mounts){auto& m=*item;if(m.removed||world.bodies[m.model]->inItemInventory)continue;const auto& definition=m.state.definition();
            auto& body=*world.bodies[m.model];auto pose=body.graph.nodes[m.node]->object.worldTransform();
            if(kind==VehicleWeaponEvent::Kind::MuzzleMove){
                VehicleWeaponEvent soundMove;soundMove.kind=VehicleWeaponEvent::Kind::WeaponSoundMove;
                soundMove.owner=m.owner;soundMove.world=pose;soundMove.attachToListener=listensTo(m);emit(soundMove);
            }
            children(m,kind);
            if(definition.barrelEffect.empty())continue;
            for(size_t n=0;n<definition.muzzles.size();++n){VehicleWeaponEvent e;e.kind=kind;e.owner=m.owner|uint64_t(n+1);
                e.emitterParent={WeaponEffectParent::Kind::Vehicle,m.model};
                e.world=originalMatrixMultiply(placementTransform(definition.muzzles[n].position,V3{0,0,0}),pose);
                e.velocity=rootTangentSpeed(e.world.columns[3].xyz,body.graph.nodes.front()->object.worldPosition(),body.body.linear.velocity,body.body.angular.velocity);emit(e);}
        }
    }
    void ejectHandClip(SoldierPreview& soldier,PlayerHandOwnership& owner,const std::optional<M4>& pose){
        if(!owner.inventory)return;
        const uint32_t lower=soldier.lowerAnimation()?soldier.lowerAnimation()->flags():0;
        // BFSoldier::handleMessage(8) retains the shared dead/lower stance gate
        // before forwarding to the equipped item (0xda33c/0xda9bc).
        if(soldier.dead()||(lower&2))return;
        soldier.recoveryState().beginMessage();
        auto* item=owner.inventory->selectedItem();if(!item||!item->enabled())return;
        auto& state=item->firearms();
        if(state.ejectClip()&&pose&&!state.definition().soundScripts.empty()){
            GameplaySoundEvent e;e.owner=owner.presentationOwner;e.performance=state.definition().soundScripts.front();e.patches={6};e.playback=GameplaySoundEvent::Playback::Once;
            e.pose=*pose;e.position=pose->columns[3].xyz;e.attachToListener=listensToHand(e.owner);if(world.weaponSound)world.weaponSound(e);
        }
        // startedEjecting0xee4e8 tests exact equality, not positive duration.
        if(state.ejectRemaining()==state.definition().ejectClipTime)
            soldier.setActiveItemAnimation(owner.inventory->itemName(),(lower&0x40)?"Ub_LieEjectClip":"Ub_StandEjectClip");
    }
    void update(){
        retireRemovedVehicles();
        updateLocalHand();updateWorld();
    }
    void retireRemovedVehicles(){
        // A queued Object::destroy has already made its root ineligible;
        // its FireArms teardown belongs to the ObjectManager removal drain.
        for(size_t model=0;model<supplyMounts.size();++model)
            if(world.bodies[model]->removed()&&!world.bodies[model]->inItemInventory&&!world.bodies[model]->graph.nodes.front()->object.destroyed){removeVehicle(model);world.unregisterVehicleIdentities(model);}
    }
    void updateHeldPresentation(PlayerHandOwnership& held,SoldierPreview& actor){
        if(!held.wasActive)return;
        auto* item=held.inventory->selectedItem();
        if(!item){
            stopHeld(held);held.wasActive=false;
            return;
        }
        // A missing animation sample must not suspend the sound clock.
        // Only the sound follows the actor while the hand pose is unavailable.
        const auto pose=held.world?*held.world:actor.state().object.worldTransform();
        auto current=held.sounds.find(held.inventory->selectedIndex());
        if(current!=held.sounds.end())
            sounds(current->second->update(1.f/30,30,item->firearms().ammo(),held.presentationOwner,pose));
        VehicleWeaponEvent move;move.kind=VehicleWeaponEvent::Kind::WeaponSoundMove;
        move.owner=held.presentationOwner;move.world=pose;move.attachToListener=listensToHand(move.owner);emit(move);
        if(held.world)handChildren(held,*item,actor,VehicleWeaponEvent::Kind::MuzzleMove);
    }
    void updateLocalHand(){
        if(inventory){VehicleWeaponUpdateCallbacks callbacks;
            callbacks.fire=[this](bool released){updateHandFire(released);};
            callbacks.selectBestLoadedWeapon=[this]{selectBestHandItem();};
            callbacks.forwardReloadMessage=[this]{reloadHandMessage(false);};
            inventory->update(1.f/30,30,[this]{if(world.currentSoldier)ejectHandClip(*world.currentSoldier,hand,handWorld);},&callbacks);
            updateHandMounts(world.localPlayerOwner());
            if(world.currentSoldier)updateHeldPresentation(hand,*world.currentSoldier);
        }
    }
    void updateWorld(){
        world.updateStaticSupplies([&](size_t model,size_t index){
            auto found=mountNodes.find({model,index});if(found==mountNodes.end())return;
            auto& m=*found->second;if(m.removed||world.bodies[model]->inItemInventory)return;auto prior=m.state.reloadSerial();
            VehicleWeaponUpdateCallbacks callbacks;
            callbacks.fire=[&](bool){
                auto& body=*world.bodies.at(m.model);
                auto camera=m.delayedCamera;
                if(m.delayedShooter&&!m.delayedShooter->bot&&world.driving())camera=world.cameraObjectWorld();
                inputMount(m,body,body.graph.nodes.at(m.node)->object.worldTransform(),m.delayedStation,
                    m.delayedShooter,camera,m.delayedInputIndex,false,false,false,true);
                m.delayedShooter=nullptr;m.delayedCamera.reset();m.delayedInputIndex.reset();
            };
            // The original final-round selection branch requires BFSoldier
            // parent. Mounted FireArms have a vehicle parent, so no item switch.
            callbacks.selectBestLoadedWeapon=[]{};
            callbacks.destroyVehicleWhenNoAmmo=[&]{
                if(world.conquest&&!world.conquest->playing())return;
                auto& body=*world.bodies.at(m.model);
                if(body.graph.model.nodes.front().type=="playercontrolobject")
                    world.damageVehicle(body,0,10000000000.f,V3{0,0,0},{});
            };
            m.state.update(1.f/30,30,{},&callbacks);
            m.syncDummies();
            auto& node=world.bodies[m.model]->graph.nodes[m.node]->object;
            if(m.state.definition().recoilSpeed>0){node.relative=m.state.recoilTransform(node.relativeTransform(),m.restTranslation);node.updatePoseFlags(0x00500020);}
            reloadSound(m,prior,node.worldTransform());
            sounds(m.sound.update(1.f/30,30,m.state.ammo(),m.owner,world.modelWorld(m.model,m.node)),&m);
        });
        if(!launchedFollowers.empty()&&projectiles.modRunningEngines){
            const auto engines=projectiles.modRunningEngines();
            for(auto it=launchedFollowers.begin();it!=launchedFollowers.end();){
                auto& body=*world.bodies.at(it->first);
                if(body.removed()||body.destroyed(0)){it=launchedFollowers.erase(it);continue;}
                projectiles.updateModControlledPco(body,it->second,engines);
                ++it;
            }
        }
        moveMuzzles();projectiles.updateNormal(1.f/30,timer(),simulationTime());
    }
};
void JeepLiveWorld::WeaponsDeleter::operator()(Weapons* value) const {delete value;}
JeepLiveWorld::~JeepLiveWorld(){
    if(auto emitted=emittedObjects.lock())emitted->disconnectWorld();
    damageFeedbackLifetime_.reset();
    weaponEvent={};weaponSound={};weapons.reset();
    // Dispose attached corpses while every parent graph still exists.
    for(auto& corpse:retainedSoldiers_){unregisterOwnedObjectIdentity(corpse->state().object);collisions.removeSoldier(*corpse);if(soldierRemoved)soldierRemoved(*corpse);}
    retainedSoldiers_.clear();
    for(const auto& owner:playerOwners_.records())if(owner->bot&&owner->soldier()){unregisterOwnedObjectIdentity(owner->soldier()->state().object);collisions.removeSoldier(*owner->soldier());if(soldierRemoved)soldierRemoved(*owner->soldier());owner->releaseOwnedSoldier();}
    if(objectIdentities)for(const auto& [object,entry]:vehicleIdentities){(void)object;objectIdentities->unregisterObject(entry);}
}
VehicleWeaponState* JeepLiveWorld::mountedFirearm(const VehicleCollisionGraph& graph,size_t node) const {
    if(!weapons)return nullptr;
    const auto model=weapons->modelIndices.find(&graph);
    if(model==weapons->modelIndices.end())return nullptr;
    const auto mount=weapons->mountNodes.find({model->second,node});
    return mount!=weapons->mountNodes.end()&&!mount->second->removed?&mount->second->state:nullptr;
}
unsigned JeepLiveWorld::refillMountedWeapon(const VehicleCollisionGraph& graph,size_t node,unsigned amount,SoldierPreview* occupant){
    const size_t model=weapons->modelIndices.at(&graph);
    auto* mount=weapons->mountNodes.at({model,node});
    demand(!mount->removed,"Mounted refill requires its live firearm");
    return weapons->refill(*mount,amount,occupant);
}
bool JeepLiveWorld::supportsIndependentVehicleWeapons(const VehicleCollisionGraph& graph,size_t station) const {
    bool supported=true;
    forEachMountedWeapon(graph,station,[&](size_t node,const std::string& type){
        if(type!="firearms"||!mountedFirearm(graph,node))supported=false;
    });
    return supported;
}
bool JeepLiveWorld::mountedWeaponForwardsControlMessage(const VehicleCollisionGraph& graph,size_t node) const {
    const auto* gun=mountedFirearm(graph,node);
    demand(gun,"Mounted equipment message requires the registered FireArms");
    const float fire=gun->fireRemaining();
    // 0xe7b48..0xe7b5c includes equality; isReadyToUse at 0xee0a8 does not.
    return !(gun->ejectRemaining()>0||gun->reloadRemaining()>0||gun->overheatRemaining()>0||
        (fire>0&&fire<=1.f/gun->definition().roundsPerSecond)||gun->delayedFirePending());
}
void JeepLiveWorld::inputIndependentVehicleWeapons(SoldierPlayerOwner& owner,VehicleCollisionGraph& graph,size_t station,
        const M4& camera,std::optional<uint32_t> index){
    demand(owner.bot&&owner.player.alive&&owner.soldier()&&!owner.soldier()->dead()&&
        owner.controlledObject()==&graph.nodes.at(station)->object,"Mounted weapon input requires the occupying BFPlayer");
    forEachMountedWeapon(graph,station,[&](size_t node,const std::string& type){
        demand(weapons&&type=="firearms","Mounted input requires a configured FireArms component");
        const size_t model=weapons->modelIndices.at(&graph);
        auto& mount=*weapons->mountNodes.at({model,node});auto& body=*bodies.at(model);
        if(mount.removed||body.removed()||body.destroyed(node))return;
        mount.independentInput=true;
        const int channel=mount.state.definition().reloadInput;
        const unsigned trigger=mount.state.definition().fireInput;
        const bool standard=trigger==8||trigger==23;
        weapons->inputMount(mount,body,graph.nodes[node]->object.worldTransform(),station,&owner,camera,index,
            trigger<55&&owner.aiInput.test(standard?8:trigger),standard&&owner.aiInput.test(23),
            channel>=8&&channel<56&&owner.aiInput.test(channel));
    });
    forEachMountedWeapon(graph,station,[&](size_t node,const auto&){
        if(auto* firearm=mountedFirearm(graph,node))firearm->updateInputDeviation();
    });
}
void JeepLiveWorld::registerVehicleWeapons(size_t model){if(weapons)weapons->registerVehicle(model);}
void JeepLiveWorld::removeVehicleWeapons(size_t model){if(weapons)weapons->removeVehicle(model);unregisterVehicleIdentities(model);}
void JeepLiveWorld::configureWeapons(const VehicleWeaponCatalog& catalog,const AnimationRandom& random,const std::function<double()>& exactTime,ParticleRandom* effectsRandom,ObjectIdentityRegistry* identities){
    demand(!weapons,"Weapons already configured");bindVehicleIdentities(identities);
    if(auto emitter=emittedObjects.lock())emitter->bindIdentities(*objectIdentities);
    weapons.reset(new Weapons(*this,catalog,random,exactTime,effectsRandom,objectIdentities));
    if(!suppliesConfigured)configureSupplies(random);
}
const ModWeaponLock& JeepLiveWorld::modWeaponLock() const{
    static const ModWeaponLock idle;
    if(!weapons||!player.alive)return idle;
    const auto i=weapons->modLocks.find(player.id);
    return i==weapons->modLocks.end()?idle:i->second.state;
}
VehicleProjectileWorld& JeepLiveWorld::weaponProjectiles(){
    demand(bool(weapons),"Weapon projectile manager is not configured");
    return weapons->projectiles;
}
std::optional<VehicleProjectileWorld::AiInitialization> JeepLiveWorld::initializeAiWeaponProjectile(
    const VehicleWeaponDefinition& definition,double aiTime){
    demand(bool(weapons),"AI IWeapon initialization requires the actual world projectile manager");
    if(definition.guidedControlTarget)return {}; // createProjectile0xea0c8 rejects PCO, separately created by fireBarrel.
    return weapons->projectiles.initializeAiWeaponProjectile(definition,aiTime,weapons->simulationTime());
}
void JeepLiveWorld::visitProjectileSupplies(const std::function<void(SupplyDepotState&,ObjectNode&,bool)>& visit) const{
    if(weapons)weapons->projectiles.visitSupplies(visit);
}
std::vector<SupplyWeapon> JeepLiveWorld::soldierSupplyWeapons(const SoldierPlayerOwner& owner){
    const auto& inventory=owner.hand.inventory;
    std::vector<SupplyWeapon> out;if(!weapons||!inventory||!inventory->kit())return out;
    // pickupKit removes first Kit child repeatedly; addItem's +0x16c
    // dispatch is BFSoldier::addWeapon0xde774, which appends. kit.priority
    // retains that authored HandFireArms child order, unlike items' slot map.
    for(int slot:inventory->kit()->priority){
        auto found=inventory->items().find(slot);if(found==inventory->items().end())continue;
        auto* item=found->second.get();
        out.push_back({item->firearms().definition().ammoType,[this,item,&owner](unsigned amount){
            return item->firearms().reloadAmmo(amount,[this,&owner]{
                if(auto* soldier=owner.soldier())weapons->reloadSoldierHand(*soldier,owner.hand,!owner.bot,owner.hand.world);
            },[&owner]{if(auto* soldier=owner.soldier())soldier->triggerRefillAmmoSound();});
        }});
    }
    return out;
}
std::vector<SupplyTarget> JeepLiveWorld::vehicleSupplyTargets(ObjectNode& depot,float radius){
    std::vector<SupplyTarget> out;if(!weapons)return out;
    const auto active=drivenModel(),controlled=occupiedControlNode();
    // ObjectManager::addPco keys the registry by original object ID. Model
    // roots retain creation order; nested PCOs are rejected by workOnVehicles.
    for(size_t model=0;model<bodies.size();++model){
        auto& body=*bodies[model];auto& graph=body.graph;auto& root=graph.nodes.front()->object;
        if(body.removed()||root.parent||graph.model.nodes.front().type!="playercontrolobject")continue;
        // Reject only by the exact same inclusive radius test as the depot.
        // The remaining callbacks and stock accounting retain creation order.
        if(!withinSupplyRadius(depot,root,radius))continue;
        SupplyTarget target;target.object=&root;target.soldier=false;target.playerControlTemplate=true;
        target.team=vehicleRootTeam(body);
        target.templateName=graph.model.name;
        if(const auto lifetime=unusedVehicles.find(model);lifetime!=unusedVehicles.end())
            target.pcoRepairField19c=lifetime->second.remaining;
        if(auto* armor=body.armorFor(0)){
            target.hitpoints=armor->hitpoints;target.maxHitpoints=armor->maxHitpoints;
#ifdef __ANDROID__
            if(vehicleSupplyHandler)target.heal=[this,armor](float amount){vehicleSupplyHandler(*armor,amount);};
            else
#endif
            target.heal=[armor](float amount){armor->heal(amount);};
        }
        for(auto* mount:weapons->supplyMounts[model])if(!mount->removed){
            target.weapons.push_back({mount->state.definition().ammoType,[this,mount,active,controlled](unsigned amount){
                // FireArms::checkIfToTriggerRefillSound uses its nearest PCO player.
                const bool occupied=active==mount->model&&controlled==bodies[mount->model]->graph.modelIndex.controlOwner(mount->node);
                return weapons->refill(*mount,amount,occupied?currentSoldier:nullptr);
            }});
        }
        out.push_back(std::move(target));
    }
    return out;
}
std::vector<int> JeepLiveWorld::vehicleSupplyWeaponTypes(size_t model,size_t owner) const {
    std::vector<int> out;if(!weapons)return out;
    for(const auto* mount:weapons->supplyMounts.at(model))if(!mount->removed&&
        (owner==0||bodies[model]->graph.modelIndex.controlOwner(mount->node)==owner))out.push_back(mount->state.definition().ammoType);
    return out;
}
void JeepLiveWorld::configureSoldierInventory(const SoldierInventoryCatalog& catalog,const std::string& common){
    demand(bool(weapons),"Soldier inventory requires shared weapon catalog");
    weapons->inventoryCatalog=&catalog;
    weapons->inventory=std::make_unique<SoldierInventory>(catalog,weapons->catalog,nullptr,&weapons->effectRandom);weapons->healing=SoldierHealingParameters::load(common);
    weapons->repair=SoldierRepairParameters::load(common);
    const auto properties=terrainProperties(common);
    if(auto i=properties.find("objecttemplate.setitemcontainertype");i!=properties.end())weapons->soldierItemContainerType=std::stoi(i->second);
    weapons->inventory->observeSelection([this](int index){weapons->selection.selectItem(index);});
}
const SoldierInventory* JeepLiveWorld::soldierInventory() const{return weapons?weapons->inventory.get():nullptr;}
std::optional<ObjectSpawnerObject> JeepLiveWorld::lookupClaimedKit(size_t model) const{
    if(weapons)if(auto it=weapons->claimedMapKits.find(model);it!=weapons->claimedMapKits.end())
        return ObjectSpawnerObject{it->second->worldPosition(),{}};
    return {};
}
const WeaponSelection* JeepLiveWorld::soldierWeaponSelection() const{return weapons?&weapons->selection:nullptr;}
WeaponSelection* JeepLiveWorld::soldierWeaponSelection(){return weapons?&weapons->selection:nullptr;}
void JeepLiveWorld::filterSoldierSelectionInput(JeepLiveInput& input) {
    if(!weapons)return;
    auto& selection=weapons->selection;
    selection.enabled=weapons->inventory&&currentSoldier&&!currentSoldier->dead()&&!driving();
    // nextItem/previousItem have an infantry gate; Setup's existing-menu
    // confirmation branch is independent of that gate.
    auto routed=selection.process({input.seat,input.nextItem,input.previousItem,input.fire,input.altFire});
    input.seat=routed.number;input.fire=routed.fire;input.altFire=routed.alternate;
}
void JeepLiveWorld::chooseSoldierKit(const std::string& name){
    demand(weapons&&weapons->inventoryCatalog,"Soldier inventory is not configured");
    // addKitByName drops an existing kit; new life never deletes an earlier
    // dropped kit's weapon pool merely because another kit is constructed.
    weapons->dropKit(localPlayerOwner(),false,*weapons);
    weapons->stopHandPresentation();
    weapons->createPlayerKit(*playerOwners_.find(player.id),name);
}
void JeepLiveWorld::validateIndependentSpawnKit(const std::string& name) const {
    demand(weapons&&weapons->inventoryCatalog,"Independent spawn requires a configured Kit catalog");
    const auto found=weapons->inventoryCatalog->kits.find(canonical(name));
    demand(found!=weapons->inventoryCatalog->kits.end()&&found->second.worldGeometry,"Independent requested Kit lacks authored geometry");
    for(const auto& [slot,item]:found->second.items){(void)slot;
        demand(weapons->inventoryCatalog->items.count(item)&&weapons->catalog.weapons.count(item),"Independent requested Kit has an unsupported item");}
}
void JeepLiveWorld::createIndependentSpawnKit(SoldierPlayerOwner& owner,const std::string& name,std::optional<double> pickupTime) {
    // spawnPlayer publishes alive BEFORE creating/equipping this Kit.
    demand(weapons&&owner.bot&&owner.player.alive&&owner.soldier(),"Spawn Kit requires its assigned living player/soldier");
    auto& storage=weapons->hostedKitWorld?*weapons->hostedKitWorld:*weapons;
    storage.createPlayerKit(owner,name,[&]{
        owner.soldier()->resetDefaultAnimations();
        return owner.soldier()->lowerAnimation()?owner.soldier()->lowerAnimation()->flags():0;
    },pickupTime);
}
void JeepLiveWorld::bindHostedKitWorld(JeepLiveWorld& host){
    demand(weapons&&host.weapons&&!weapons->hostedKitWorld&&this!=&host,"Invalid hosted Kit world");
    weapons->hostedKitWorld=host.weapons.get();
    hostedCollisionWorld=&host;
}
void JeepLiveWorld::unbindHostedKitWorld(const SoldierPlayerOwners& owners){
    if(!weapons||!weapons->hostedKitWorld)return;
    auto& storage=*weapons->hostedKitWorld;
    for(auto& owner:owners.records())if(owner->hand.kitRoot){
        auto& h=owner->hand;
        weapons->stopHeld(h,true);
        storage.releaseKitWeapons(h.kitOwner,h.weaponOwners);
        storage.detachWornSpawns(h);
        storage.removeKitRoot(*h.kitRoot);
        h.resetHeldState();
    }
    weapons->hostedKitWorld=nullptr;
    hostedCollisionWorld=nullptr;
}
void JeepLiveWorld::prepareIndependentPlayerKit(int id,const std::string& name) {
    auto* owner=playerOwners_.find(id);
    demand(weapons&&owner&&owner->bot&&owner->soldier(),"Independent kit requires its own actual soldier owner");
    demand(!owner->player.alive,"Independent kit must be initialized before the original alive publication");
    weapons->createPlayerKit(*owner,name);
}
void JeepLiveWorld::clearRoundKits(){
    if(!weapons)return;
    for(auto& [owner,kit]:weapons->droppedKits){
        kit.root->updateFlags(1);kit.root->destroyed=true;
        weapons->destroyDroppedKit(owner);
    }
}
void JeepLiveWorld::dropSoldierKit(bool controlledObjectDiffers){if(weapons)weapons->dropKit(localPlayerOwner(),controlledObjectDiffers,*weapons);}
size_t JeepLiveWorld::retainedSoldierKits() const{return weapons?weapons->droppedKits.size():0;}
void JeepLiveWorld::visitDroppedSoldierKits(const std::function<void(const SoldierDroppedKitVisual&)>& visit) const {
    if(!weapons)return;
    for(const auto& [owner,kit]:weapons->droppedKits)if(kit.root&&!(kit.root->flags&1))
        visit({owner,kit.inventory->kit(),kit.root->worldTransform()});
}
std::vector<SoldierDroppedKitVisual> JeepLiveWorld::droppedSoldierKits() const {
    std::vector<SoldierDroppedKitVisual> out;
    out.reserve(retainedSoldierKits());
    visitDroppedSoldierKits([&](const SoldierDroppedKitVisual& kit){out.push_back(kit);});
    return out;
}
const std::vector<std::string>& JeepLiveWorld::soldierWeaponIcons() const {
    static const std::vector<std::string> empty;return weapons?weapons->weaponIcons:empty;
}
void JeepLiveWorld::setSoldierWeaponWorld(std::optional<M4> value){if(weapons)weapons->handWorld=value;}
void JeepLiveWorld::setSoldierWeaponRelative(const M4& value){
    demand(weapons&&currentSoldier&&weapons->inventory,"Soldier weapon pose lacks its actual owner");
    auto* item=weapons->inventory->selectedItem();demand(item,"Soldier weapon pose lacks its selected item");
    if(item->objectPose().initialized()){
        demand(item->objectPose().parent()==&currentSoldier->state().object,"Selected weapon belongs to another soldier generation");
        item->objectPose().setSoldierRelative(value);
    }
    weapons->handWorld=originalMatrixMultiply(value,currentSoldier->state().object.worldTransform());
}
void JeepLiveWorld::refreshSoldierWeaponVisualPose(const SoldierPlayerOwner& owner){
    if(!weapons||!owner.soldier()||owner.soldier()->dead()||owner.soldier()->removed()||!owner.hand.inventory)return;
    const auto* item=owner.hand.inventory->selectedItem();
    if(item&&item->enabled()&&item->objectPose().initialized())
        weapons->handChildren(owner.hand,*item,*owner.soldier(),VehicleWeaponEvent::Kind::MuzzlePose);
}
void JeepLiveWorld::refreshWeaponVisualPoses(){
    if(!weapons)return;
    weapons->moveMuzzles(VehicleWeaponEvent::Kind::MuzzlePose);
    for(const auto& owner:playerOwners_.records())refreshSoldierWeaponVisualPose(*owner);
}
void JeepLiveWorld::configureSoldierView(float fieldOfView){
    demand(weapons&&std::isfinite(fieldOfView)&&fieldOfView>0,"Invalid soldier render view FOV");
    weapons->zoomView.fieldOfView=fieldOfView;
}
const WeaponZoomView* JeepLiveWorld::soldierZoomView() const{return weapons?&weapons->zoomView:nullptr;}
RecoveryHudView JeepLiveWorld::soldierRecoveryHud() const {
    if(!weapons||!weapons->inventory||!currentSoldier||currentSoldier->dead()||driving())return {};
    const auto* item=weapons->inventory->selectedItem();if(!item)return {};
    // BfMenu::initHud0x420898 caches these exact template lookups. The third
    // name is deliberately LandmineProjectile, not Landmine. The bounded
    // catalog uses the same canonical template keys as its identity domain.
    const auto name=canonical(item->definition().name);
    bool special=item->firearms().definition().healingAction||item->firearms().definition().repairAction;
    for(const auto* wanted:{"medpack","exppack","landmineprojectile","repairpack","detonator"})
        if(name==wanted&&weapons->catalog.weapons.count(wanted)){special=true;break;}
    auto hud=currentSoldier->recoveryState().view(special);
    if(!hud.kind)if(auto heat=weapons->inventory->wornPartHeat())hud={3,*heat};
    return hud;
}
VehicleWeaponHudSample JeepLiveWorld::soldierWeaponHudSample() const {
    if(weapons)return soldierInventoryHudSample(weapons->inventory.get(),weapons->catalog);
    VehicleWeaponHudSample sample;sample.available=false;return sample;
}
void JeepLiveWorld::finishSoldierWeaponFrame(float seconds){
    if(weapons&&weapons->inventory)if(auto* item=weapons->inventory->selectedItem();item&&item->enabled())
        item->zoom().frame(seconds);
}
bool JeepLiveWorld::soldierWeaponAnimationReady() const {
    auto* inventory=soldierInventory();auto* item=inventory?inventory->selectedItem():nullptr;return item&&item->animationReady();
}
std::array<float,2> JeepLiveWorld::soldierRecoilInput(unsigned pose){
    if(!weapons||!weapons->inventory)return {0,0};auto* item=weapons->inventory->selectedItem();
    if(!item)return {0,0};return weapons->recoil.sample(item->definition().poseDeviation.at(pose));
}
void JeepLiveWorld::shutdownWeapons(){weapons.reset();}
std::vector<VehicleProjectileVisual> JeepLiveWorld::projectileVisuals(bool inFlightOnly) const{return weapons?weapons->projectiles.visuals(inFlightOnly):std::vector<VehicleProjectileVisual>{};}
std::vector<VehicleProjectileEngineSound> JeepLiveWorld::projectileEngineSounds() const{
    return weapons?weapons->projectiles.engineSounds():std::vector<VehicleProjectileEngineSound>{};
}
std::vector<VehicleWeaponDummyVisual> JeepLiveWorld::weaponDummyVisuals() const{
    std::vector<VehicleWeaponDummyVisual> out;if(!weapons)return out;
    for(const auto& mount:weapons->mounts){
        // The ordinary graph already draws collision dummies. Check whether
        // this pass has any work before walking the live armour hierarchy.
        if(mount->removed||!mount->collisionDummies.empty())continue;
        const auto& gun=mount->state;const auto& definition=gun.definition();
        if(definition.eagleMount){
            if(mount->eagle.flashes.empty()||definition.visibleDummyModel.nodes.empty())continue;
        }else if(gun.dummyVisibility().empty())continue;
        const auto& body=*bodies[mount->model];
        if(body.removed()||body.destroyed(mount->node))continue;
        if(definition.eagleMount){
            for(const auto& flash:mount->eagle.flashes){
                if(ticks*91ull/75ull>=flash.end)continue;
                auto basis=modelWorld(mount->model,flash.node);
                basis.columns[3]=simd_mul(basis,simd::float4{flash.offset.x,flash.offset.y,flash.offset.z,1});
                out.push_back({mount->owner,flash.node,&definition.visibleDummyModel,basis});
            }
            continue;
        }
        visitVisibleAttachments(gun,modelWorld(mount->model,mount->node),
            [&](size_t index,const VehicleModel& model,const M4& pose){
                const auto& nodes=modelDefinition(mount->model).nodes;
                const auto& node=nodes.at(mount->node);
                out.push_back({mount->owner,index,&model,pose,&node,node.parent<0?nullptr:&nodes.at(node.parent)});
            });
    }
    return out;
}
void JeepLiveWorld::appendImportedBlastSprites(std::vector<ParticleSprite>& sprites,const M4& camera) const {
    if(!weapons||(weapons->eagleBlasts.empty()&&weapons->eagleSmoke.empty()))return;
    const auto size=sprites.size();
    for(const auto& blast:weapons->eagleBlasts)blast.append(sprites,camera,ticks*91ull/75);
    for(const auto& puff:weapons->eagleSmoke)puff.append(sprites,camera,ticks*91ull/75);
    if(size!=sprites.size())std::stable_sort(sprites.begin(),sprites.end(),
        [](const auto& a,const auto& b){return a.viewDepth>b.viewDepth;});
}
std::vector<ScoutCamera> JeepLiveWorld::scoutCameras() const{return weapons?weapons->projectiles.scoutCameras(double(ticks)/30):std::vector<ScoutCamera>{};}
std::optional<V3> JeepLiveWorld::tracedProjectilePosition(uint64_t id)const{return weapons?weapons->projectiles.objectPosition(id):std::nullopt;}
std::optional<int> JeepLiveWorld::weaponAmmo(size_t model,const std::string& name) const{
    if(weapons)for(const auto& m:weapons->mounts)if(m->model==model&&m->state.definition().name==canonical(name))return m->state.ammo();return {};
}
std::optional<float> JeepLiveWorld::weaponHudDeviation() const {
    return originalMountedCrosshairDeviation(weaponHudSamples());
}
std::vector<VehicleWeaponHudSample> JeepLiveWorld::weaponHudSamples() const {
    const auto model=drivenModel(),control=occupiedControlNode();
    if(!weapons||!model||!control)return {};
    const auto& graph=bodies[*model]->graph;
    std::vector<VehicleWeaponHudSample> samples;
    forEachMountedWeapon(graph,*control,[&](size_t node,const std::string& type){
        if(type!="firearms")return;
        bool found=false;
        for(const auto& mount:weapons->mounts)if(mount->model==*model&&mount->node==node&&!mount->removed){
            const auto& state=mount->state;const auto& definition=state.definition();VehicleWeaponHudSample sample;
            sample.templateName=definition.name;
            sample.readMagazines(state.magazineAmmo(),definition.magazineSize,definition.magazines);
            sample.reloadRemaining=state.reloadRemaining();sample.fireRemaining=state.fireRemaining();
            sample.reloadTime=definition.reloadTime;sample.firePeriod=1.f/definition.roundsPerSecond;
            sample.heat=state.heat();sample.deviation=state.deviation();samples.push_back(std::move(sample));found=true;break;
        }
        if(!found){VehicleWeaponHudSample sample;sample.templateName=graph.model.nodes[node].name;sample.available=false;samples.push_back(std::move(sample));}
    });
    return samples;
}
size_t JeepLiveWorld::weaponShots() const{return weapons?weapons->shots:0;}
size_t JeepLiveWorld::projectileImpacts() const{return weapons?weapons->impacts:0;}
void JeepLiveWorld::configureRepairUser(RepairUser& user,const SoldierInventory* inventory) {
    if(!weapons)return;
    const auto identity=[this](const std::string& name)->std::optional<uint64_t> {
        auto found=weapons->catalog.projectiles.find(canonical(name));
        if(found==weapons->catalog.projectiles.end())return {};
        return reinterpret_cast<uintptr_t>(&found->second);
    };
    // BFSoldierTemplate::init caches these named template lookups. Definition
    // addresses stand for those immutable identities in the bounded catalog.
    user.explosiveTemplateIdentity=identity("ExpPackProjectile");
    user.mineTemplateIdentity=identity("LandmineProjectile");
    user.item=[inventory,identity](unsigned slot)->std::optional<RepairInventoryItem> {
        if(!inventory)return {};
        auto found=inventory->items().find(int(slot));
        if(found==inventory->items().end())return {};
        auto* item=found->second.get();RepairInventoryItem out;
        out.handFireArmsTemplate=true;
        out.projectileTemplateIdentity=identity(item->firearms().definition().projectile);
        out.reloadAmmo=[item](unsigned amount) {
            // The admitted mine/pack definitions have autoReload disabled.
            // Any replacement requiring parent message9 remains explicit
            // until that parent dispatch is supplied.
            item->firearms().reloadAmmo(amount);
        };
        return out;
    };
}
void JeepLiveWorld::describeRepairProjectile(RepairTarget& target,ObjectNode& root) {
    if(!weapons)return;
    auto projectile=weapons->projectiles.projectileForRoot(root);if(!projectile)return;
    target.templateIdentity=reinterpret_cast<uintptr_t>(projectile->definition);
    const uint64_t identity=projectile->identity;
    // Reset is synchronous, while pool slots and the descriptor vector remain
    // allocated; its deferred message cancellation cannot invalidate either.
    target.resetProjectile=[this,identity]{weapons->projectiles.resetProjectile(identity);};
}
void JeepLiveWorld::weaponInput(const JeepLiveInput& input){if(weapons)weapons->input(input);}
void JeepLiveWorld::deferObjectRemoval(uint64_t owner,std::function<void()> callback){
    demand(bool(callback),"Object removal requires its destructor callback");
    if(weapons)weapons->projectiles.deferObjectDestruction(owner,std::move(callback));
    else pendingObjectRemoval.push_back(std::move(callback));
}
void JeepLiveWorld::weaponUpdate(){
    if(weapons){weapons->update();return;}
    updateStaticSupplies();
    // ObjectManager0x1a4f34 drains a swapped batch, then destructors' newly
    // queued removals, even when this world has no FireArms instances.
    while(!pendingObjectRemoval.empty()){
        auto batch=std::move(pendingObjectRemoval);pendingObjectRemoval.clear();
        for(auto& callback:batch)callback();
    }
}
void JeepLiveWorld::weaponUpdateLocalPlayer(){if(weapons)weapons->updateLocalHand();}
void JeepLiveWorld::weaponUpdateWorld(){
    if(weapons){weapons->retireRemovedVehicles();weapons->updateWorld();return;}
    weaponUpdate();
}
void JeepLiveWorld::suspendIndependentHandAudio(SoldierPlayerOwner& owner){
    auto& held=owner.hand;
    if(!weapons||(!held.wasActive&&!held.world))return;
    weapons->stopHeld(held);
    held.world.reset();held.wasActive=false;
}
void JeepLiveWorld::dropIndependentPlayerKit(SoldierPlayerOwner& owner){
    if(!weapons)return;
    auto& storage=weapons->hostedKitWorld?*weapons->hostedKitWorld:*weapons;
    storage.dropKit(owner,owner.soldier()&&owner.controlledObject()!=&owner.soldier()->state().object,*weapons);
}
void JeepLiveWorld::prepareIndependentWeaponInput(SoldierPlayerOwner& owner,SoldierPreviewInput& input,double gameTime){
    auto& h=owner.hand;auto& soldier=*owner.soldier();
    demand(h.inventory&&h.inventory->selectedItem(),"Independent controlled soldier lacks actual equipment");
    prepareWornEquipment(*h.inventory,soldier,input);
    auto* item=h.inventory->selectedItem();
    weapons->presentIndependentHandItem(owner);
    if(!item->enabled())item->enable(gameTime);h.wasActive=true;
    if(item->firearms().definition().input=="c_pialtfire"){input.fire=input.alternateFire;input.alternateFire=false;}
    soldier.setItemReady(item->ready());input.fire=input.fire&&item->animationReady()&&weapons->modShotAllowed(owner,item,item->firearms().definition(),ModWeaponStation::Hand);
    input.alternateFire=input.alternateFire&&item->alternateAnimationReady();
    const auto recoil=h.recoil.sample(item->definition().poseDeviation.at(soldier.pose()));input.recoilX=recoil[0];input.recoilY=recoil[1];
    if(item->definition().changeWeaponWhenEmpty&&item->firearms().totalAmmo()==0){
        h.inventory->selectBestLoaded(soldier.lowerAnimation()->flags(),gameTime,h.recoil.remaining);
        weapons->presentIndependentHandItem(owner);
    }
    soldier.observeHandWeaponInput([stable=&owner,raw=input](unsigned pose,bool jump){
        if(stable->hand.inventory)if(auto* selected=stable->hand.inventory->selectedItem())
            selected->updateDeviation({raw.forward,raw.strafe,raw.mouseX,raw.mouseY,pose,jump});
    });
}
void JeepLiveWorld::fireIndependentHand(SoldierPlayerOwner& owner,bool pressed,std::optional<uint32_t> actionIndex){
    auto& actor=*owner.soldier();
    auto& hand=owner.hand;
    if(actionIndex)hand.actionIndex=actionIndex;
    auto* item=hand.inventory->selectedItem();
    if(actor.dead()||(actor.lowerAnimation()->flags()&2)||!item||!item->enabled())return;
    auto& state=item->firearms();
    const auto held=item->objectPose().worldTransform();
    hand.world=held;
    const bool alternateTrigger=state.definition().fireInput==23;
    if(!state.definition().childFirearms.empty())weapons->triggerHandMounts(owner,pressed,owner.aiInput.test(23),owner.aiInput);
    pressed=Weapons::triggerPressed(state.definition().fireInput,pressed,owner.aiInput.test(23),owner.aiInput);
    if(pressed)actor.recoveryState().beginMessage();
    if(pressed){
        auto& host=weapons->hostedKitWorld?*weapons->hostedKitWorld:*weapons;
        const auto rule=host.lockRules(state.definition().projectile,ModWeaponStation::Hand);
        if(rule&&rule->requireScope&&item->definition().zoom.useScope&&item->zoom().savedFieldOfView()<=0)
            item->alternateFire(true,true,nullptr);
        pressed=host.modShotAllowed(owner,item,state.definition(),ModWeaponStation::Hand);
    }
    auto& sound=*hand.sounds.at(hand.inventory->selectedIndex());
    const auto before=state.fireSerial();
    const float fire=state.fireRemaining(),heat=state.overheatRemaining();
    if(state.definition().magazineType==1){
        if(pressed&&weapons->usePrimaryPack(actor,*item,owner.player,*hand.inventory)){
            if(state.ammo()>0)weapons->sounds(sound.observeInput(true,fire,heat,true,hand.presentationOwner,held));
            item->consumeResource();
        }
    }else{
        if(pressed){
            weapons->triggerDetonator(hand,*item);
            auto context=weapons->independentHandContext(owner);
            auto& scene=hostedCollisionWorld?*hostedCollisionWorld:*this;
            item->fire(true,!scene.placementObstructed(state.definition(),actor),held,actor.state().physics.velocity,-14.729999542236328f,30,&context);
        }
        weapons->sounds(sound.observeInput(pressed&&state.reloadRemaining()<=0,fire,heat,state.fireSerial()!=before,hand.presentationOwner,held));
    }
    if(owner.aiInput.test(23)&&!alternateTrigger){
        auto& host=weapons->hostedKitWorld?*weapons->hostedKitWorld:*weapons;
        host.alternateHand(owner,*weapons);
    }
}
void JeepLiveWorld::pickupIndependentItem(SoldierPlayerOwner& owner){
    auto& storage=weapons->hostedKitWorld?*weapons->hostedKitWorld:*weapons;
    storage.pickupKit(owner,*weapons);
}
void JeepLiveWorld::reloadIndependentHand(SoldierPlayerOwner& owner){
    auto* item=owner.hand.inventory->selectedItem();
    std::optional<M4> pose;
    if(item&&item->objectPose().initialized())pose=item->objectPose().worldTransform();
    weapons->reloadSoldierHand(*owner.soldier(),owner.hand,false,pose);
}
void JeepLiveWorld::updateIndependentWeaponNormal(SoldierPlayerOwner& owner){
    if(!owner.hand.inventory)return;
    VehicleWeaponUpdateCallbacks callbacks;
    callbacks.fire=[this,&owner](bool released){weapons->updateIndependentHandFire(owner,released);};
    callbacks.forwardReloadMessage=[this,&owner]{reloadIndependentHand(owner);};
    callbacks.selectBestLoadedWeapon=[this,&owner]{
        auto& actor=*owner.soldier();if(actor.dead())return;
        const uint32_t lower=actor.lowerAnimation()?actor.lowerAnimation()->flags():0;
        owner.hand.inventory->selectBestLoaded(lower,weapons->simulationTime(),owner.hand.recoil.remaining);
        weapons->presentIndependentHandItem(owner);
    };
    auto pose=[&]()->std::optional<M4>{
        const auto* item=owner.hand.inventory->selectedItem();
        return item&&item->objectPose().initialized()?std::optional<M4>(item->objectPose().worldTransform()):std::nullopt;
    };
    owner.hand.inventory->update(1.f/30,30,[&]{weapons->ejectHandClip(*owner.soldier(),owner.hand,pose());},&callbacks);
    weapons->updateHandMounts(owner);
    weapons->updateHeldPresentation(owner.hand,*owner.soldier());
}
void JeepLiveWorld::prepareWornEquipment(SoldierInventory& equipment,SoldierPreview& soldier,SoldierPreviewInput& input){
    if(!equipment.hasActiveParts())return;
    auto& scene=hostedCollisionWorld?*hostedCollisionWorld:*this;
    auto actions=input.equipmentActions;
    if(input.jump)actions|=uint64_t{1}<<9;
    const uint32_t flags=soldier.lowerAnimation()?soldier.lowerAnimation()->flags():0;
    input.equipmentAcceleration=equipment.updateActiveParts(actions,flags,[&]{
        auto& root=soldier.state().object;
        const auto start=root.worldPosition();const V3 up{0,5,0};
        GridSegmentResults hits;
        scene.scenery.pointSegmentQuad(start,up,hits);scene.collisions.pointSegmentQuad(start,up,hits,VerticalSegmentCells::All);
        scene.scenery.pointSegmentBinary(start,up,hits);scene.collisions.pointSegmentBinary(start,up,hits);
        sortGridSegmentResults(hits,placementQuerySort);CollisionTraversalContext context;
        return !originalRootObjectIntersection(start,up,hits,context,[&](ObjectNode& node){return &node.root()!=&root;});
    },input.overrideAirMovement);
}
void JeepLiveWorld::prepareSoldierWeaponInput(SoldierPreviewInput& input,bool fire,bool alternateFire){
    if(!weapons||!weapons->inventory||!currentSoldier)return;
    prepareWornEquipment(*weapons->inventory,*currentSoldier,input);
    auto* item=weapons->inventory->selectedItem();
    currentSoldier->setItemReady(item&&item->ready());
    if(item&&item->firearms().definition().input=="c_pialtfire"){fire=alternateFire;alternateFire=false;}
    input.fire=fire&&item&&item->animationReady()&&weapons->modShotAllowed(localPlayerOwner(),item,item->firearms().definition(),ModWeaponStation::Hand);
    // BFSoldier0xd7b4c..d7b70 retains alternate channel23 only while the
    // original alternate-animation predicate is true. Raw message7 has
    // already reached the weapon before ordinary update, independently.
    input.alternateFire=alternateFire&&item&&item->alternateAnimationReady();
    auto recoil=soldierRecoilInput(currentSoldier->pose());input.recoilX=recoil[0];input.recoilY=recoil[1];
    // d7bd0..d7c00, after recoil: final-ammo selection is an input phase
    // operation, separate from the hide-expiry callback in FireArms update.
    if(item&&item->definition().changeWeaponWhenEmpty&&item->firearms().totalAmmo()==0)
        weapons->selectBestHandItem();
    const auto raw=input;
    currentSoldier->observeHandWeaponInput([this,raw](unsigned pose,bool jumpingWithoutLadder){
        if(!weapons||!weapons->inventory)return;
        auto* weapon=weapons->inventory->selectedItem();if(!weapon)return;
        // d90a8..d9150: cached original input axes, post-transition pose,
        // and filtered action with no ladder target, before physics.
        weapon->updateDeviation({raw.forward,raw.strafe,raw.mouseX,raw.mouseY,pose,jumpingWithoutLadder});
    });
}

void JeepLiveWorld::projectileIntegrate(){
    if(!weapons)return;
    weapons->projectiles.integrate();
    auto& smoke=weapons->eagleSmoke;
    if(smoke.empty())return;
    const uint64_t now=(ticks+1ull)*91/75;
    smoke.erase(std::remove_if(smoke.begin(),smoke.end(),[&](auto& p){
        if(now>=p.start&&now-p.start>=ce::RocketSmoke::lifetime)return true;
        p.advance(now);return false;
    }),smoke.end());
}
void JeepLiveWorld::projectileGatherPoints(){if(weapons)weapons->projectiles.gatherPoints();}
std::vector<VehicleDynamics*> JeepLiveWorld::dynamicResponseBodies()const{
    auto active=weapons?weapons->projectiles.activeResponseBodies():std::vector<VehicleDynamics*>{};
    if(auto emitted=emittedObjects.lock())for(auto* body:emitted->responseBodies())active.push_back(body);
    std::vector<VehicleDynamics*> ordered;ordered.reserve(active.size());
    for(auto* body:collisions.registeredBodies())if(std::find(active.begin(),active.end(),body)!=active.end())ordered.push_back(body);
    demand(ordered.size()==active.size(),"Dynamic response root lost its shared registration");return ordered;
}
void JeepLiveWorld::projectileGatherBodies(){for(auto* body:dynamicResponseBodies()){
    scenery.beginVehicle();collisions.beginVehicle(*body);body->gatherWorld();
}}
void JeepLiveWorld::projectileSolvePoints(){if(weapons)weapons->projectiles.solvePoints();}
void JeepLiveWorld::projectileSolveBodies(){for(auto* body:dynamicResponseBodies())body->solveWorld();}
void JeepLiveWorld::projectileFinish(){
    if(weapons){weapons->projectiles.finishFrame();weapons->moveMuzzles();}
    if(auto emitted=emittedObjects.lock())emitted->finishFrame();
}
}
