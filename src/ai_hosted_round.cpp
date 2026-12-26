// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_hosted_round.hpp"
#include "ai/tactics/ai_team_tactics.hpp"
#include "ai_hosted_round_setup.hpp"
#include "front_skirmish.hpp"
#include "ai_infantry_fire_internal.hpp"
#include <iostream>
#ifdef __ANDROID__
#include "soldier_pose_workers.hpp"
#endif

namespace bf {
struct AiHostedRound::Impl {
    static constexpr bool audited=false;
    JeepLiveWorld& local;
    const Scene* scenery;
#ifdef __ANDROID__
    SoldierPoseWorkers poses;
    AiServerSoldiers* hostedActors=nullptr;
#endif
    AiInfantryEncounterSight* inputSight=nullptr; // owned by the hosted lifetime
    const unsigned requestedBots;
    uint32_t& spawnRandomState;
    const uint32_t uniformSeed;
    std::array<uint32_t,2> display;
    const float* vehicleFieldOfView;
    const std::optional<FrontMatchSettings> matchSettings;
    std::vector<PlayerConstruction*> bots;
    std::function<VehicleDynamics*(size_t)> placement;
    ServerSoldierActors* actors=nullptr;
    AiHostedBotLives* lives=nullptr;
    AiRadioRuntime* radio=nullptr;
    std::optional<AiRadioRecipients> radioRecipients;
    JeepLiveWorld* serverWeapons=nullptr;
    unsigned frames=0;
    std::set<std::pair<std::string,std::string>> reportedPlans;
    std::unique_ptr<AiTeamTactics> tactics;
    std::function<Observation(size_t)> observation;
    std::function<SetupObservation()> setupObservation;
    std::function<bool(size_t,size_t,size_t)> auditEntry;
    std::function<bool(size_t,size_t)> auditMounted;
    std::function<AiBotMainOwner&(size_t)> controller;
    AiBotRuntime* runtime=nullptr;
    std::function<bool(size_t)> auditExit;
    std::function<void(size_t)> auditTransfer;
    std::function<void()> simulate;
    std::function<void(const ConquestControlEvent&)> changeControl;
    // Last member: the server services must be released while their host exists.
    AiHostedLifetime lifetime;

    Impl(Vfs& assets,const std::filesystem::path& path,const Terrain& terrain,const VehicleModels& placements,
            ConquestState& conquest,JeepLiveWorld& world,std::array<uint32_t,2> dimensions,unsigned count,uint32_t& spawnState,uint32_t seed,const float* vehicleFov,const FrontMatchSettings* match,const Scene* scene)
        :local(world),scenery(scene),requestedBots(count),spawnRandomState(spawnState),uniformSeed(seed),display(dimensions),vehicleFieldOfView(vehicleFov),
         matchSettings(match?std::optional<FrontMatchSettings>(*match):std::nullopt),
         lifetime(openAiHostedRound(*this,assets,path,terrain,placements,conquest)){
        demand(display[0]&&display[1],"Hosted RenderView requires the current display mode");
        try{lifetime.initialize();}
        catch(...){if(tactics)tactics->shutdownNavigation();unbindLocalWorld();throw;}
    }
    void unbindLocalWorld(){
        local.hostedDamagePlayers.clear();
        local.hostedCollisionTime={};
        local.hostedSpawnPoll={};
        local.hostedPregameCountdown={};
        local.hostedVehicleCreated={};
        local.hostedGuidedEnter={};local.hostedGuidedExit={};local.hostedGuidedKill={};
        local.hostedVehicleRemovalPhase={};
        local.hostedVehicleRequest={};
        local.hostedRoundPlayers={};
    }
    ~Impl(){
        // The level owns the immutable local maps used by the workers.
        // Stop borrowers before AiHostedLifetime begins releasing services.
        if(tactics)tactics->shutdownNavigation();
        unbindLocalWorld();
    }
    bool moving() const{return true;}
    bool admitVehicle(const VehicleModel&) const{return true;}
    auto displayDimensions() const{return display;}
    AiPerformanceCounter performance() const{return nativeAiPerformanceCounter();}
    auto makePlacements(Vfs&,const VehicleModels& v,const Terrain& terrain){
        return std::make_unique<AiServerPlacedSpawnWorld>(v,terrain,local);
    }
    void ready(auto& s){
        runtime=&s.runtime;
        s.actorWorld.enableHostedSpawns();
        s.paths.hostedScheduling(true);
        setupObservation=[&s]{return SetupObservation{s.actualSettings.turn.botSkill,
            s.main.actionState().systemQuotient,s.server.maximumPlayers(),s.teamRatios,s.levelScript,
            {s.hostLevel.conquestCatalog().settings.ticketLossPerMinute[1],s.hostLevel.conquestCatalog().settings.ticketLossPerMinute[2]}};};
        actors=&s.actorWorld.actors;
#ifdef __ANDROID__
        hostedActors=&s.actorWorld;
#endif
        lives=&s.lives;
        radio=s.capacity.radio();
        radioRecipients.emplace(s.runtime,s.aiWorld.informationWorld);
        for(auto* record:s.registered){
            auto& owner=record->lifecycle().player();
            radioRecipients->bindPlayer(record->bot().id(),owner);
            bots.push_back(s.manager.findId(owner.player.id));
        }
        tactics=std::make_unique<AiTeamTactics>(s.main,s.strategicWorld.orders,s.hostLevel.strategicAreas(),
                                                s.conquest,s.terrain,s.registered.size(),inputSight);
        s.spawnBehaviors.tactics=tactics.get();
        tactics->bindVehicles(s.placed,s.actorWorld,s.spawns);
        s.selection.driverCount=[this](int side,AiSpawnPosition centre,float radius){
            return tactics->availableDrivers(side,centre[0],centre[1],radius);
        };
        s.actorWorld.driverMarker=[this,&s](SoldierPlayerOwner& player)->std::optional<size_t>{
            const int index=s.pool.playerBotIds().at(player.player.id);
            if(index<0)return {};
            return tactics->driverSpawn(size_t(index),player.player.team,player.player.requestedGroup);
        };
        s.strategicWorld.orders.planLanding=[this](auto& bot,const auto& equipment,auto& route){
            return tactics->planLanding(bot,equipment,route);
        };
        s.strategicWorld.orders.areaRole=[this](int id,int side){
            return tactics->areaRole(id,side);
        };
        s.strategicWorld.orders.objectiveWeight=[this](int area,int side,bool attack){
            return tactics->objectiveWeight(area,side,attack);
        };
        s.strategicWorld.orders.releaseGuard=[this](auto& bot,int from,int to){
            return tactics->releaseGuard(bot,from,to);
        };
        s.strategicWorld.orders.refineGroundOrder=[this](auto& bot,const auto& equipment,auto& route){
            tactics->refineGroundOrder(bot,equipment,route);
        };
        for(auto* record:s.registered){
            auto& bot=record->bot();
            bot.decisions().landingExit=[this,&bot]{return tactics->exitLandingCraft(bot);};
            bot.decisions().driverUse=[this,&bot]{return tactics->driverUse(bot);};
            bot.decisions().tacticalWeight=[this,&bot](const auto& row){return tactics->preference(bot,row);};
            bot.decisions().reportDeferredPlan=[this](const std::string& name,const char* reason){
                if(reportedPlans.emplace(name,reason).second)
                    std::cerr<<"Wake co-op deferred "<<name<<" at update "<<frames<<". "<<reason<<std::endl;
            };
        }
        placement=[&s,this](size_t i){return s.placed.dynamics(local.dynamics(i).graph);};
        auditMounted=[&s,this](size_t i,size_t node){
            auto& graph=local.dynamics(i).graph;
            auto* owner=s.actorWorld.vehicle(graph.nodes.front()->object);
            return owner&&owner->hasMountedComponent(node);
        };
        auto humanTargets=[this]{
            auto targets=local.retainedSoldiers();
            if(auto* actor=local.localPlayerOwner().soldier();actor&&!actor->removed())targets.push_back(actor);
            return targets;
        };
        local.hostedVehicleRequest=[&s](SoldierPlayerOwner& requester,SoldierPlayerOwner& occupant){
            // BotManager 718c68..718d08: actual AI, equal teams, registered
            // player-to-bot mapping and BotMain::isDead before the request.
            if(requester.bot||!occupant.bot||requester.player.team!=occupant.player.team)return;
            const auto& indices=s.pool.playerBotIds();
            if(occupant.player.id<0||size_t(occupant.player.id)>=indices.size())return;
            const int slot=indices[size_t(occupant.player.id)];
            if(slot<0||originalAiLiveBotIsDead(occupant))return;
            auto& bot=s.registered.at(size_t(slot))->bot();
            auto* object=occupant.controlledObject();
            demand(object,"Bot vehicle request lost its controlled object");
            const auto* info=s.aiWorld.informationWorld.information(*object);
            demand(info,"Bot vehicle request lacks its actual current vehicle AI");
            bot.requestPlayerControlObject(requester.player.team,*info,s.clock.gameTime());
        };
        controller=[&s](size_t i)->AiBotMainOwner&{return s.registered.at(i)->bot();};
        auditTransfer=[&s](size_t index){s.spawnBehaviors.teleportBot(s.registered.at(index)->lifecycle().player());};
        auditExit=[this,&s](size_t i){return s.infantryFrame.exitVehicle(*bots.at(i));};
        auditEntry=[this,&s](size_t index,size_t model,size_t station){
            auto& record=*bots.at(index);auto& owner=*record.nativeOwner();
            auto& target=local.dynamics(model).graph.nodes.at(station)->object;
            if(auto missing=s.placed.missingBotStationProvider(target,owner.player.team))throw std::runtime_error(missing);
            return s.admitSpawnSeat(owner,target)&&s.enterRequestedStation(record,[&]{return &target;});
        };
        observation=[this,&s](size_t index){
            auto& bot=s.registered.at(index)->bot();
            Observation result{false,bot.incomingFire.incomingCount(),bot.plan.plan?bot.plan.plan->behaviorId:-1,bot.plan.plan&&bot.plan.plan->infoType()==7};
            const auto& player=local.localPlayerOwner();auto* actor=player.soldier();
            if(!player.player.alive||!actor)return result;
            const auto& memory=bot.vision;
            auto* controlled=local.playerControlledObject(player.player.id);
            if(const auto fire=std::dynamic_pointer_cast<AiInfantryFireInfoPlan>(bot.plan.plan)){
                if(const auto* real=s.aiWorld.informationWorld.lookup(fire->target)){
                    result.targetingLocalControlled=real->object==controlled;result.fireTargetTypes=real->types;
                }else if(const auto* known=s.actorWorld.soldiers.knowledge().world().lookup(fire->target)){
                    result.targetingLocalControlled=&known->object()==controlled;result.fireTargetTypes=known->types();
                }
            }
            for(auto h:memory.revisitOrder()){
                const auto* known=s.actorWorld.soldiers.knowledge().world().lookup(h);
                if(known){
                    result.seenLocalSoldier|=&known->object()==&actor->state().object;
                    result.seenLocalControlled|=&known->object()==controlled;
                }
            }
            return result;
        };
        s.infantryFrame.useClientActionSequences();
        s.infantryFrame.bindLocalProjectileTargets(humanTargets);
        serverWeapons=&s.actorWorld.inventoryWorld();
        local.hostedCollisionTime=[&s]{return s.clock.gameTime();};
        local.hostedDamagePlayers={&local.localPlayerOwner()};
        for(auto* p:bots)local.hostedDamagePlayers.push_back(p->nativeOwner());
        serverWeapons->hostedDamagePlayers=local.hostedDamagePlayers;
        serverWeapons->playerDamageFeedback=[this](int id,const DamageHudEvent& event){if(local.playerDamageFeedback)local.playerDamageFeedback(id,event);};
        serverWeapons->playerHitIndication=[this](int id){if(local.playerHitIndication)local.playerHitIndication(id);};
        serverWeapons->playerKilled=[this](int attacker,int victim,bool friendly,const std::string& weapon){
            if(local.playerKilled)local.playerKilled(attacker,victim,friendly,weapon);
        };
        serverWeapons->playerScored=[this](int id,int team,unsigned event){
            if(local.playerScored)local.playerScored(id,team,event);
        };
        // Each projectile manager allocates its own presentation handles. Bit 59
        // distinguishes the server's effects and sounds in the one local mixer.
        if(local.mountedShot)serverWeapons->mountedShot=[this](uint64_t owner,const auto& definition,const auto& shot,const M4& mount,const std::string& parent){
            local.mountedShot(AiHostedRound::presentationId(owner),definition,shot,mount,parent);
        };
        if(local.handShot)serverWeapons->handShot=[this](uint64_t owner,const auto& definition,const auto& shot,const M4& pose,int actor){
            local.handShot(AiHostedRound::presentationId(owner),definition,shot,pose,actor);
        };
        serverWeapons->weaponEvent=[this](VehicleWeaponEvent event){
            event.owner=AiHostedRound::presentationId(event.owner);
            if(local.weaponEvent)local.weaponEvent(event);
        };
        serverWeapons->weaponSound=[this](GameplaySoundEvent event){
            event.owner=AiHostedRound::presentationId(event.owner);
            if(local.weaponSound)local.weaponSound(event);
        };
        s.actorWorld.inventoryWorld().hostedSoldiers=[this,humanTargets]{
            auto targets=humanTargets();
            for(auto* actor:lives->retained())targets.push_back(actor);
            for(auto* p:bots)if(auto* actor=p->nativeOwner()->soldier();actor&&!actor->removed())targets.push_back(actor);
            return targets;
        };
        changeControl=[&s](const ConquestControlEvent& event){
            for(auto change:conquestGroupAssignments(s.conquest.catalog().points.at(event.point),event)){
                s.spawns.assignControlPointGroup(change.group,change.team);
                s.selection.markGroupPositionDirty(change.group);
            }
        };
        local.hostedRoundPlayers=[this,&s]{for(auto* record:bots)s.lives.clearRoundPlayer(*record->nativeOwner());};
        simulate=[this,&s]{
            const char* phase="AI decisions and plans";
            try{
                if(s.conquest.playing()){
                    tactics->update(frames);
                    s.frame.updateAI(1.f/30);
                }
                phase="player input and world simulation";
                s.infantryPhases();
                ++s.updates;
                frames=s.updates;
            }catch(const std::exception& e){
                throw std::runtime_error(std::string(phase)+": "+e.what());
            }
        };
        local.hostedSpawnPoll=s.poll;
        local.hostedPregameCountdown=[this](float remaining){
            for(auto* bot:bots)bot->nativeOwner()->player.remaining=remaining;
        };
    }
};
AiHostedRound::AiHostedRound(Vfs& assets,const std::filesystem::path& path,const Terrain& terrain,
        const VehicleModels& placements,ConquestState& conquest,JeepLiveWorld& local,std::array<uint32_t,2> dimensions,unsigned count,uint32_t& spawnState,uint32_t seed,const float* vehicleFov,const FrontMatchSettings* match,const Scene* scene)
    :impl_(std::make_unique<Impl>(assets,path,terrain,placements,conquest,local,dimensions,count,spawnState,seed,vehicleFov,match,scene)){}
AiHostedRound::~AiHostedRound()=default;
AiHostedRound::SetupObservation AiHostedRound::setupObservation()const{return impl_->setupObservation();}
void AiHostedRound::auditBotStrategicTransfer(size_t i){impl_->auditTransfer(i);}
bool AiHostedRound::auditBotVehicleExit(size_t i){return impl_->auditExit(i);}
AiBotMainOwner& AiHostedRound::auditBotController(size_t bot){return impl_->controller(bot);}
AiBotRuntime& AiHostedRound::auditBotRuntime(){return *impl_->runtime;}
const AiTeamTactics& AiHostedRound::teamTactics()const{return *impl_->tactics;}
bool AiHostedRound::auditBotVehicleEntry(size_t bot,size_t model,size_t station){return impl_->auditEntry(bot,model,station);}
bool AiHostedRound::auditMountedComponent(size_t model,size_t node)const{return impl_->auditMounted(model,node);}
AiHostedRound::Observation AiHostedRound::botObservation(size_t i)const{return impl_->observation(i);}
void AiHostedRound::step(){impl_->simulate();}
// Keep the original live-then-retained order, including occupants. Most
// world phases only need the actor. Resolve visual assets only for readers
// that actually consume them and never retain a pointer across a life change.
template<class T,class State,class Project>
static std::vector<T> collectSoldiers(const State& state,Project project){
    std::vector<T> result;
    const auto retained=state.lives->retained();
    result.reserve(state.bots.size()+retained.size());
    for(auto* p:state.bots){
        auto* owner=p->nativeOwner();
        if(auto* actor=owner->soldier();actor&&!actor->removed())result.push_back(project(actor,owner));
    }
    for(auto* actor:retained)result.push_back(project(actor,nullptr));
    return result;
}
std::vector<AiHostedRound::SoldierLife> AiHostedRound::soldierLives()const{
    return collectSoldiers<SoldierLife>(*impl_,[this](SoldierPreview* actor,const SoldierPlayerOwner* owner){
        return SoldierLife{actor,&impl_->actors->body(*actor),owner};
    });
}
std::vector<SoldierPreview*> AiHostedRound::soldierActors()const{
    return collectSoldiers<SoldierPreview*>(*impl_,[](SoldierPreview* actor,const SoldierPlayerOwner*){return actor;});
}
#ifdef __ANDROID__
void AiHostedRound::parallelPoses(bool enable){impl_->poses.enabled=enable;}
unsigned AiHostedRound::poseWorkers()const{return impl_->poses.lastWorkers;}
const SoldierPoseWorkers& AiHostedRound::lastPoseBatch()const{return impl_->poses;}
#endif
void AiHostedRound::updateDisplayFrame(float seconds){
    if(seconds<=0)return;
    auto lives=soldierActors();
#ifdef __ANDROID__
    auto& batch=impl_->poses;
    if(batch.begin(lives.size())){
        auto& queue=impl_->actors->poseJobs;
        queue=&batch.jobs;
        try{
            for(auto* actor:lives){
                // Mounted IK reads the vehicle graph. Keep the entire
                // mounted update on the host in normal player order.
                if(actor->seated()){
                    queue=nullptr;
                    actor->visualUpdate(seconds);
                    queue=&batch.jobs;
                }else if(actor->beginVisualUpdate(seconds))batch.waiting.push_back(actor);
            }
        }catch(...){queue=nullptr;throw;}
        queue=nullptr;
        batch.evaluate();
        for(auto* actor:batch.waiting)actor->completeVisualUpdate(seconds);
        return;
    }
#endif
    for(auto* actor:lives)actor->visualUpdate(seconds);
}
void AiHostedRound::finishDisplayFrame(float seconds){
    if(seconds<=0)return;
    for(auto* actor:soldierActors())actor->finishAnimationFrame();
    // JeepLiveWorld processes this same placement registry's ObjectSpawner display phase.
}
void AiHostedRound::sendPlayerRadio(unsigned message,bool broadcast){
    const auto& sender=impl_->local.playerState();
    if(!sender.alive)return;
    auto* source=impl_->local.playerControlledObject(sender.id);
    demand(source,"A living radio sender needs its controlled object");
    const auto p=source->worldPosition();
    impl_->radioRecipients->send(*impl_->radio,message,sender.team,sender.id,{p.x,p.y,p.z},70.f,broadcast);
}
float AiHostedRound::botRadioStrength(size_t i,unsigned message)const{
    return impl_->radio->strength(message,unsigned(i));
}
void AiHostedRound::applyControlEvent(const ConquestControlEvent& event){impl_->changeControl(event);}
size_t AiHostedRound::botCount()const{return impl_->bots.size();}
#ifdef __ANDROID__
AiHostedRound::CoverProbe AiHostedRound::auditPlacedCover()const{
    CoverProbe result;
    AiInfantryTakeCoverPlanServices services;
    impl_->inputSight->bindCoverSampling(services);
    auto& w=impl_->local;
    for(size_t i=0;i<w.modelCount();++i){
        if(w.modelRemoved(i))continue;
        auto& graph=w.dynamics(i).graph;
        for(auto& node:graph.nodes){
            auto& o=node->object;
            auto* station=impl_->hostedActors->vehicle(o);
            if(!station||!station->owns(o)||!station->coverInformation(o))continue;
            for(int side:{1,2}){
                const auto h=station->informationForSide(o,side);
                auto* view=station->coverSelection(h,o);
                if(!view||!view->cover||!view->physical)continue;
                auto before=graph.selections;
                unsigned draws=0;
                auto uniform=[&]{++draws;return .25f;};
                const auto sample=services.sampleCover(h,o,uniform);
                demand(sample&&simd::all(simd::isfinite(*sample)),"Invalid live cover sample");
                demand(before==graph.selections,"Cover sampling did not restore collision LOD");
                ++result.sampled;
                if(view->known)++result.known;
                if(!view->cover->portalCount())++result.withoutPortals;
                if(draws)++result.meshSamples;
                if(!services.sampleCover(UINT32_MAX,o,uniform))++result.staleRejected;
            }
        }
    }
    return result;
}
bool AiHostedRound::clearPlayerView(size_t index,V3 eye,V3 point)const{
    auto& human=impl_->local.localPlayerOwner();
    auto& other=bot(index);
    if(!impl_->inputSight||!human.soldier()||!other.soldier()||
       human.player.team==other.player.team||!human.player.alive||!other.player.alive)return false;
    auto& own=human.soldier()->state().object;
    auto& target=other.soldier()->state().object;
    if(impl_->local.playerControlledObject(human.player.id)!=&own||other.controlledObject()!=&target)return false;
    // Use the deterministic detailed test without sampling the AI random stream.
    return !impl_->inputSight->blocked(eye,point,{&own,&target,nullptr},false,1.f,false);
}
#endif
const std::string& AiHostedRound::botName(size_t i)const{return impl_->bots.at(i)->identity().name();}
double AiHostedRound::botConnectedTime(size_t i)const{return impl_->bots.at(i)->connectedTime();}
SoldierPlayerOwner& AiHostedRound::bot(size_t i)const{return *impl_->bots.at(i)->nativeOwner();}
const SoldierBodyVisualModel* AiHostedRound::body(size_t i)const{
    auto* actor=bot(i).soldier();
    return actor&&!actor->removed()?&impl_->actors->body(*actor):nullptr;
}
VehicleDynamics* AiHostedRound::vehicle(size_t i)const{return impl_->placement(i);}
std::vector<VehicleProjectileEngineSound> AiHostedRound::projectileEngineSounds()const{
    auto result=impl_->serverWeapons->projectileEngineSounds();
    for(auto& source:result)source.owner=presentationId(source.owner);
    return result;
}
std::vector<VehicleProjectileVisual> AiHostedRound::projectileVisuals(bool inFlightOnly)const{return impl_->serverWeapons->projectileVisuals(inFlightOnly);}
unsigned AiHostedRound::ticks()const{return impl_->frames;}
}
