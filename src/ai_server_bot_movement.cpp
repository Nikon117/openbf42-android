// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_server_bot_movement.hpp"
#include "ai_tracked_drive.hpp"
#include "bfnav/routing/ai_team_navigation.hpp"
#include "bfnav/traffic/road_conflict.hpp"
#include "ai/decision/ai_plan_combiners.hpp"
#include "ai_steering.hpp"
#include "animation_state.hpp"
#include "ai_car_drive.hpp"
#include "ai_infantry_ground.hpp"
#include "ai/perception/ai_infantry_encounter_sight.hpp"
#include "ai_infantry_avoid.hpp"
#include "ai_infantry_scout.hpp"
#include "ai_server_spawned_bot.hpp"
#include "ai_server_vehicle_positions.hpp"
#include "ai_main_construction.hpp"
#include "ai/strategy/ai_strategic_area_registry.hpp"
#include "player_ownership.hpp"

namespace bf {
std::function<void()> AiServerBotMovement::waypointWork(){
    // Only the active movement child of an independent point order can
    // run early. Fire, seat changes, arbitrary script conditions, boarding
    // and path resource transfers stay on the simulation owner.
    if(!bot_.interpreter||!bot_.plan.plan||bot_.plan.invalid||bot_.wasDead||
       bot_.plan.locked||bot_.invalidatePending||bot_.activeCache!=0||
       bot_.pathResource!=-1||bot_.smoothing.bypassState||
       (progress_.active().flags&4u)||progress_.active().phase==AiBotPathPhase::Failed)return {};
    const auto* order=dynamic_cast<AiWaypointInfoPlan*>(bot_.plan.plan.get());
    if(!order)return {};
    auto* child=order->child.get();
    const auto lod=unsigned(bot_.lod);
    const auto& interpreter=*bot_.interpreter;
    uint32_t required=(1u<<14)|(1u<<7);
    if(auto* serial=dynamic_cast<AiSerialPlan*>(child)){
        if(serial->cursor()>=serial->children().size())return {};
        child=serial->children()[serial->cursor()].get();
        required|=1u<<1;
    }else if(auto* both=dynamic_cast<AiParallelPlan*>(child)){
        // The first child always executes before LookAhead claims controls.
        child=both->firstChild();
        required|=1u;
    }
    auto* step=dynamic_cast<AiMoveToFindingPlan*>(child);
    if(!step||(interpreter.enabledMask(lod)&required)!=required)return {};
    const auto* player=bot_.player().getPlayer();
    const auto* info=world_.information().lookup(bot_.currentEquipment);
    if(!player||!player->player.alive||player->aiLifecycle.inTransition||!player->soldier()||
       !info||(info->flags&5u)!=5u||!info->object||info->object->parent||
       player->controlledObject()!=info->object||!step->canAdvanceWaypoint())return {};
    const bool foot=(info->types&0x400000u)!=0;
    if(player->soldier()->seated()==foot||physicalCorrection())return {};
    const auto uses=[&](auto handler){return interpreter.uses(7,lod,handler);};
    const bool ground=foot?uses(originalAiMediumSoldierPointEntry):uses(originalAiMediumGroundVehiclePointEntry);
    const bool medium=ground||(!foot&&uses(originalAiMediumBoatPointEntry));
    if(!medium){
        if(foot&&!uses(originalAiInfantryDirectOrFindingEntry))return {};
        if(!foot&&(!(info->flags&0x20u)||!(uses(originalAiFullCarPointEntry)||
            uses(originalAiFullTrackedPointEntry)||uses(originalAiFullBoatPointEntry))))return {};
    }
    if(pose_.movement.physicsEnabled(*info)==medium)return {};
    if(!foot){
        auto* vehicleOwner=vehicle(*info);
        if(!vehicleOwner||!vehicleOwner->mobile().hasInformation(*info))return {};
        auto& physical=vehicleOwner->physical(*info->object);
        if(&physical.owner()!=info->object)return {};
        // A vehicle's bounds can traverse child geometry using shared LOD
        // state. Resolve that once, before submitting this root's work.
        routeBounds_=RouteBounds{physical.sphereLocalOffset(info->handle),physical.smallestRadius(info->handle),
                                 physical.radius(info->handle)};
    }
    return [this,step,ground]{
        // Each job owns four path caches, its smoothing state and its own
        // candidate vector. The map and information grids remain read-only
        // until the batch joins. Mesh queries and transforms run afterwards.
        const auto& current=equipment();
        if(!routeBounds_){
            const auto& physical=world_.primary().physical(*current.object);
            routeBounds_=RouteBounds{physical.sphereLocalOffset(current.handle),physical.smallestRadius(current.handle),
                                     physical.radius(current.handle)};
        }
        step->update();
        advancedRoute_=step;
        if(ground&&step->valid()){
            prepareAiPlanGround(bot_,world_,current,routeBounds_->radius);
            groundCandidatesReady_=true;
        }
    };
}
void AiServerBotMovement::suggestFootstep(AiMapPoint target,bool crossing,bool hop){
    recovery_={bot_.currentEquipment,world_.time()+.22,target,55,55,crossing,false,hop};
}
bool AiServerBotMovement::followsRoad(const AiLiveInformation& i)const{
    const auto* interpreter=bot_.interpreter;
    if(!interpreter||!i.object||(i.types&0x10u)||!(i.flags&4u))return false;
    if(!interpreter->uses(7,0,originalAiFullTrackedPointEntry)&&
       !interpreter->uses(7,0,originalAiFullCarPointEntry))return false;
    // A single root may declare ITGround and ITNaval. Its authored road
    // controller remains valid on dry land and on a bridge above the water.
    if(!(i.types&0x40u))return true;
    if(!(i.types&0x20u))return false;
    const auto p=i.object->worldPosition();
    if(p.x<0||p.z<0||p.x>=terrain_.worldSize||p.z>=terrain_.worldSize)return false;
    if(terrain_.waterLevel==-1)return true;
    const float water=terrain_.waterLevelAt(p);
    return p.y>water+1.5f||terrain_.facetedCollisionSurfaceAt(p.x,p.z).height>=water-.45f;
}
bool AiServerBotMovement::onRunway(const AiLiveInformation& i)const{
    if(bot_.field225||!i.object||!(i.types&0x10u)||i.object->parent)return false;
    auto* v=vehicle(i);
    if(!v||!v->mobile().hasInformation(i)||v->mobile().speedMagnitude(i.handle)>8.f)return false;
    const auto& graph=v->graph();
    if(&graph.nodes.front()->object!=i.object)return false;
    for(size_t j=0;j<graph.nodes.size();++j){
        const auto& part=*graph.nodes[j];
        if(part.hasResponse&&part.terrainIntersection&&graph.modelIndex.controlOwner(j)==0)return true;
    }
    return false;
}
std::optional<AiServerBotMovement::DriveShape> AiServerBotMovement::driving(const AiLiveInformation& i,bool aircraft)const{
    if(!i.object||bot_.currentEquipment!=i.handle||(i.flags&12u)!=12u||
       (i.types&0x400000u)||(aircraft?!onRunway(i):bool(i.types&0x10u)))return {};
    auto* v=vehicle(i);
    if(!v||!v->mobile().hasInformation(i)||!v->control(*i.object).hasInformation(i))return {};
    auto& physical=v->physical(*i.object);
    if(!physical.hasInformation(i)||i.object->parent||&physical.owner()!=i.object)return {};
    const bool awake=physical.hasPhysicsEnabled(i.handle);
    if(aircraft&&!awake)return {};
    const auto& controls=v->control(*i.object).property(i.handle).controls;
    const unsigned throttle=controls[0],steer=controls[1];
    if(throttle>=6||steer>=6||throttle==steer||!bot_.input.admits(throttle)||!bot_.input.admits(steer))return {};
    const auto box=physical.localBounds(i.handle);
    return DriveShape{throttle,steer,std::max(std::fabs(box.minimum.x),std::fabs(box.maximum.x)),
                      std::max(.5f,float(box.maximum.z)),std::max(.5f,float(-box.minimum.z)),
                      std::clamp(.5f*(box.minimum.y+box.maximum.y),.1f,1.6f),v->mobile().speedMagnitude(i.handle),
                      awake,v->botDriven(bot_.side),std::max(1.f,v->mobile().objectProperty().turnRadius)};
}
void AiServerBotMovement::suggestAdvance(AiMapPoint target){
    recovery_={bot_.currentEquipment,world_.time()+.215,target,55,55,false,true};
}
void AiServerBotMovement::suggestDrive(const DriveShape& seat,float throttle,float steer,bool taxi,uint32_t contact,bfnav::ObjectKey contactKey){
    recovery_={bot_.currentEquipment,world_.time()+.215,{throttle,steer},seat.throttle,seat.steer,false,false,false,taxi,contact,contactKey};
}
void AiServerBotMovement::suggestBrake(const DriveShape& seat){
    suggestDrive(seat,0,0);
    recovery_.brakeOnly=true;
}
const AiPlayerInput& AiServerBotMovement::sentInput()const{return corrected_?*corrected_:bot_.input;}
bool AiServerBotMovement::currentMeshCorrection()const{
    if(!recovery_.meshRevision)return true;
    if(bot_.waypoints.revision()!=recovery_.meshRevision||bot_.invalidatePending||
       bot_.input.test(10)||bot_.input.test(8)||bot_.input.test(23)||
       bot_.activeCache!=0||!bot_.plan.plan||bot_.plan.invalid||bot_.obstaclesChanged||
       !bot_.paths[0].matchesGate(recovery_.meshGate))return false;
    const auto* order=bot_.waypoints.get();
    V3 goal;
    return order&&order->id()==1&&!order->error()&&!order->completed()&&
           order->goalPoint(goal)&&simd_length_squared(goal-recovery_.meshGoal)<.01f;
}
bool AiServerBotMovement::physicalCorrection()const{
    if(navPhysicalUntil_>world_.time()&&navEligible())return true;
    const bool driver=recovery_.throttle<6;
    if(!currentMeshCorrection()||recovery_.grounded||recovery_.advance||recovery_.owner!=bot_.currentEquipment||
       world_.time()>recovery_.until||
       !bot_.plan.plan||bot_.plan.invalid||bot_.plan.locked||bot_.orders().hasDirectedOrder())return false;
    const auto* player=bot_.player().getPlayer();
    if(!player||!player->player.alive||player->aiLifecycle.inTransition||!player->soldier()||
       player->soldier()->seated()!=driver)return false;
    if(driver&&(!bot_.interpreter||
       !(bot_.interpreter->uses(7,0,originalAiFullCarPointEntry)||
         bot_.interpreter->uses(7,0,originalAiFullTrackedPointEntry))))return false;
    const auto id=bot_.plan.plan->behaviorId;
    const auto& rows=bot_.decisions().behaviors();
    return id>=0&&size_t(id)<rows.size()&&rows[id]&&*rows[id]&&
           (*rows[id])->definition.urgencyGenerator=="BBMoveTo";
}
const AiPlayerInput& AiServerBotMovement::applyRecoverySteering(){
    // Corrections last for one action packet. Leaving the original plan's
    // inputs intact prevents stale throttle or steering after a seat change.
    corrected_.reset();
    const bool driver=recovery_.throttle<6;
    if(!currentMeshCorrection()||recovery_.owner==UINT32_MAX||recovery_.owner!=bot_.currentEquipment||
       world_.time()>recovery_.until||bot_.plan.locked||
       bot_.orders().hasDirectedOrder())return bot_.input;
    const auto* actor=bot_.player().getPlayer();
    if(!actor||!actor->player.alive||actor->aiLifecycle.inTransition||!actor->soldier()||
       actor->soldier()->seated()!=driver)return bot_.input;
    const auto* animation=recovery_.crossing&&!driver?actor->soldier()->lowerAnimation():nullptr;
    const bool swimming=animation&&(animation->flags()&8u);
    if(!swimming&&(bot_.input.test(8)||bot_.input.test(23)))return bot_.input;
    if(bot_.plan.plan){
        const auto id=bot_.plan.plan->behaviorId;
        const auto& rows=bot_.decisions().behaviors();
        if(id<0||size_t(id)>=rows.size()||!rows[id]||!*rows[id])return bot_.input;
        const auto& op=(*rows[id])->definition.urgencyGenerator;
        if(recovery_.meshRevision&&op!="BBMoveTo")return bot_.input;
        if(recovery_.advance){
            if(op!="BBFireInfantery"||bot_.plan.invalid||actor->soldier()->pose()==2)return bot_.input;
        }else if(op!="BBMoveTo"&&op!="BBScout"&&op!="BBIdle"&&
                 !(recovery_.crossing&&(op=="BBFireInfantery"||op=="BBTakeCoverInfantry")))return bot_.input;
    }else if(recovery_.advance)return bot_.input;
    const auto& s=pose_.movement;
    const auto* info=s.information();
    if(!info||info->object!=actor->controlledObject()||!s.hasMobile(*info))return bot_.input;
    if(driver){
        if(recovery_.grounded&&!onRunway(*info))return bot_.input;
        if(!s.physicsEnabled(*info)&&!recovery_.grounded)s.enablePhysics(*info);
        if(!s.physicsEnabled(*info)||!bot_.input.admits(recovery_.throttle)||
           !bot_.input.admits(recovery_.steer))return bot_.input;
        auto& command=corrected_.emplace(bot_.input);
        if(recovery_.contact!=UINT32_MAX){
            // Revalidate both vehicle generations and occupants on every
            // packet. Let go as soon as either body starts rolling.
            const auto* peer=recovery_.contact?world_.information().lookup(recovery_.contact):nullptr;
            auto* self=vehicle(*info);auto* other=peer&&peer->object?vehicle(*peer):nullptr;
            const bool ready=self&&self->botDriven(bot_.side)&&self->mobile().speedMagnitude(info->handle)<1.7f&&
                (recovery_.contact==0?self->localContactReady(bot_.side):
                 other&&other!=self&&reinterpret_cast<bfnav::ObjectKey>(peer->object)==recovery_.contactKey&&
                 other->botDriven(bot_.side)&&other->mobile().hasInformation(*peer)&&
                 other->mobile().speedMagnitude(peer->handle)<1.7f);
            if(!ready){
                command.values[recovery_.throttle]=command.values[recovery_.steer]=0;
                return command;
            }
        }
        if(recovery_.brakeOnly){
            const auto along=simd_dot(mobile(*info).objectSpeed(false),info->transformation().columns[2].xyz);
            command.values[recovery_.throttle]=tactics::RoadHull::yieldBrake(along);
        }else command.values[recovery_.throttle]=recovery_.target[0];
        command.values[recovery_.steer]=recovery_.target[1];
        return command;
    }
    if(!(info->types&0x400000u))return bot_.input;
    if(recovery_.advance){
        // Keep the existing view and use the normal digital movement axes.
        // A burst always takes priority over the short approach.
        if(!s.physicsEnabled(*info)||!bot_.input.admits(3)||!bot_.input.admits(0)||
           bot_.input.test(28)||std::fabs(bot_.input.get(3))>.1f||std::fabs(bot_.input.get(0))>.1f)return bot_.input;
        const auto& matrix=info->transformation();
        const auto p=info->position();
        const float dx=recovery_.target[0]-p[0],dz=recovery_.target[1]-p[2];
        const float forward=dx*matrix.columns[2].x+dz*matrix.columns[2].z;
        const float across=dx*matrix.columns[0].x+dz*matrix.columns[0].z;
        if(std::hypot(dx,dz)<.9f||forward<-.25f)return bot_.input;
        auto& command=corrected_.emplace(bot_.input);
        if(std::fabs(across)>forward)command.values[0]=across>0.f?1.f:-1.f;
        else command.values[3]=1.f;
        return command;
    }
    if(!s.physicsEnabled(*info))s.enablePhysics(*info);
    const auto& camera=s.cameraWorld();
    AiCameraBasis basis;
    for(unsigned i=0;i<3;++i){
        basis.right[i]=camera.columns[0][i];basis.up[i]=camera.columns[1][i];basis.forward[i]=camera.columns[2][i];
    }
    const auto p=info->position();
    auto& command=corrected_.emplace(bot_.input);
    if(swimming){
        if(command.admits(8))command.values[8]=0;
        if(command.admits(23))command.values[23]=0;
    }
    originalAiInfantryMoveToPoint({p[0],p[2]},recovery_.target,.6f,s.mobileMaximumSpeed(*info),basis,
                                   s.cameraRelativeYaw(*info),s.controlTemplate(*info),command);
    if(recovery_.hop&&command.get(3)>.5f&&actor->soldier()->pose()==0&&
       actor->soldier()->state().support.hasContact()){
        // The original AI mask lacks Jump. Enable it only on this
        // grounded infantry packet. The stored plan remains unchanged.
        command.enabled|=uint64_t(1)<<9;
        command.values[9]=1;
        recovery_.hop=false;
    }
    return command;
}
const AiLiveInformation& AiServerBotMovement::equipment()const{
    auto* i=world_.information().lookup(bot_.currentEquipment);
    auto* player=bot_.player().getBFPlayer();auto* soldier=player?player->soldier():nullptr;
    demand(i&&soldier&&player->controlledObject()==i->object,"Navigation lost the bot's controlled equipment");
    demand(soldier->seated()?vehicle(*i)!=nullptr:i->object==&soldier->state().object,
        "Navigation requires the registered soldier or occupied vehicle position");
    return *i;
}
AiServerVehiclePositions* AiServerBotMovement::vehicle(const AiLiveInformation& i)const{
    return vehicles_?vehicles_(*i.object):nullptr;
}
AiObjectMobile& AiServerBotMovement::mobile(const AiLiveInformation& i)const{
    if(auto* v=vehicle(i))return v->mobile();
    return world_.primary().mobile(*i.object);
}
template<class F> decltype(auto) AiServerBotMovement::withPhysical(const AiLiveInformation& i,F f)const{
    if(auto* v=vehicle(i))return f(v->physical(*i.object),i.handle);
    return f(world_.primary().physical(*i.object),i.handle);
}
AiServerBotMovement::AiServerBotMovement(AiRegisteredBot& registered,AiServerSoldierWorld& world,
        AiMainConstruction& main,const Terrain& terrain,const AiStrategicAreaRegistry& areas,
        AiPlayerCameraServices cameras,std::function<float()> random,AiServerVehicleResolver vehicles)
    :bot_(registered.bot()),world_(world),terrain_(terrain),navigation_(main.pathfinding().setup()),vehicles_(std::move(vehicles)),progress_(main.pathfinding().resources(),bot_.pathStorage),
    planner_(progress_,main.pathfinding().setup(),main.pathfinding().resources(),{
        [this]{const auto& i=equipment();return size_t(mobile(i).searchType(i.handle));},
        [&main]{return main.clock().updateTime();},random,[this]{
            if(bot_.obstacleWorld){bot_.obstacleWorld->update();return;}
            demand(bot_.potentialObstacles.empty(),"Registered path requires populated potential-obstacle refresh");
            bot_.restrictions.clear();
        },originalAiPatchTerrain(terrain)},&bot_.restrictions,&bot_.obstaclesChanged),
    physical_{[this]{if(routeBounds_)return routeBounds_->offset;
             return withPhysical(equipment(),[](auto& p,uint32_t h){return p.sphereLocalOffset(h);});},
        [this]{auto p=equipment().position();return V3{p[0],p[1],p[2]};},
        [this]()->const M4&{return equipment().transformation();},
        [this]{if(routeBounds_)return routeBounds_->sphere;
             return withPhysical(equipment(),[](auto& p,uint32_t h){return p.smallestRadius(h);});}},
    avoidance_(main.pathfinding().setup(),bot_.potentialObstacles,{
        [this]{return &equipment();},physical_,[this]{auto& i=equipment();return mobile(i).searchType(i.handle);},
        [this](uint32_t h){demand(bool(bot_.obstacleWorld),"Movement lost its retained obstacle owner");return bot_.obstacleWorld->resolve(h);},
        &AiObstacleInformation::facing,[this,&main](int type,AiMapPosition p){
            return originalAiNearStrategicPosition(main.pathfinding().setup(),type,p,random_);
        }}),
    initialize_(progress_,main.pathfinding().setup(),main.pathfinding().resources(),planner_,bot_.smoothing.failureCounters[0],{
        [this]{return &equipment();},[this]()->std::optional<int>{auto& i=equipment();return mobile(i).searchType(i.handle);},
        [this](V3& p){auto& i=equipment();return mobile(i).validPosition(i.handle,p);},
        [this]{auto& i=equipment();if(auto* v=vehicle(i))return v->spawnerHolding(*i.object);
            demand(!i.object->parent,"Attached soldier requires its actual ObjectSpawner");return false;},
        [this]{return bot_.side;},[this](int side)->std::optional<uint32_t>{
            auto& i=equipment();auto* v=vehicle(i);auto* holder=v?v->spawnerPco(*i.object):nullptr;
            if(!holder)return {};
            auto* parent=vehicles_(*holder);return parent?std::optional<uint32_t>(parent->informationForSide(*holder,side)):std::nullopt;
        },[this](uint32_t h){demand(bool(bot_.obstacleWorld),"Held vehicle requires its obstacle owner");bot_.obstacleWorld->add(h);},
        [this]{return bot_.potentialObstacles.size();},[this](auto& points){return avoidance_.specialized(equipment(),points);},true}),
    smooth_(progress_,planner_,main.pathfinding().setup(),main.pathfinding().resources(),bot_.smoothing,{
        [this]{auto& i=equipment();return size_t(mobile(i).searchType(i.handle));},physical_,
        [this]{auto& i=equipment();return mobile(i).rotationalSpeed(i.handle);},
        [this]{auto& i=equipment();return mobile(i).speedMagnitude(i.handle);},
        [this]{return bot_.potentialObstacles.size();},[this]()->std::optional<std::vector<V3>>{
            std::vector<V3> points;if(!avoidance_.resolve(points))return {};return points;
        },[this]{
            if(!navSnapshot_||navOwner_!=bot_.currentEquipment)return 0.f;
            const auto* body=navSnapshot_->find(navKey_);
            return body&&body->generation==navOwner_&&body->mobileVehicle&&!body->air&&!body->naval?
                body->halfWidthFrom(navOrigin_):0.f;
        }}),random_(std::move(random)){
    auto& s=pose_.movement;
    s.information=[this]{return world_.information().lookup(bot_.currentEquipment);};
    s.hasMobile=[this](const auto& i){return (i.flags&4u)&&mobile(i).hasInformation(i);};
    s.physicsEnabled=[this](const auto& i){return withPhysical(i,[](auto& p,uint32_t h){return p.hasPhysicsEnabled(h);});};
    s.enablePhysics=[this](const auto& i){
        const int side=vehicle(i)?i.side:bot_.side;
        withPhysical(i,[side](auto& p,uint32_t h){p.enablePhysics(h,side);});
    };
    s.observeMobileTemplate=[this](const auto& i){(void)mobile(i).property(i.handle);};
    s.mobileMaximumSpeed=[this](const auto& i){return mobile(i).maximumSpeed(i.handle);};
    s.cameraWorld=[this,cameras=std::move(cameras)]()->const M4&{cameraMatrix_=bot_.player().getCameraTransformation(cameras);return cameraMatrix_;};
    s.controlTemplate=[this](const auto& i){return world_.primary().control(*i.object).property(i.handle).infantry();};
    s.cameraRelativeYaw=[this](const auto& i){return world_.primary().control(*i.object).cameraRelativeRotation(i.handle).x;};
    s.time=[this]{return world_.time();};
    s.controlLevel=[this,&main,&areas]{
        auto* roster=main.strategicRoster(bot_.side);demand(roster,"Infantry movement requires the bot's strategic side");
        auto* record=roster->info(bot_.id());auto* area=record?areas.areaById(record->presentObject):nullptr;
        return area?area->control(bot_.side):0.f;
    };
    s.attackerStrength=[this]{return bot_.incomingFire.attackerStrength();};
    s.waterLevel=[&terrain](float,float){return terrain.waterLevel;};s.terrainHeight=originalAiPatchTerrain(terrain).height;
    s.requestSoldierPose=[this](unsigned pose){bot_.requestedPose.requested=int(pose);};
    pose_.currentPose=[this](const auto& i){
        auto& e=equipment();demand(&i==&e,"Pose queried another soldier generation");
        return int(originalAiObjectSoldierPose(true,int(bot_.player().getBFPlayer()->soldier()->pose())));
    };
    auto& medium=s.medium;
    medium.disablePhysics=[this](const auto& i){
        auto* source=world_.information().attached(*i.object);
        demand(source,"Medium movement lost its AI object");
        withPhysical(i,[side=source->side](auto& p,uint32_t h){p.disablePhysics(h,side);});
    };
    medium.objectPosition=[](const auto& i){return i.object->worldPosition();};
    medium.objectTransform=[](const auto& i){return i.object->worldTransform();};
    medium.mobileProperty=[this](const auto& i)->const AiMobileProperty&{
        return mobile(i).objectProperty();
    };
    medium.timeIncrease=[&main]{return main.clock().timeIncrease();};
    medium.currentSoldierPose=pose_.currentPose;
    medium.ground=[this,&terrain](float x,float z){
        const auto& current=equipment();
        return withPhysical(current,[&](auto& physical,uint32_t h){
            auto ground=originalAiEquipmentPathGround(bot_,world_,terrain,current,routeBounds_?routeBounds_->sphere:physical.smallestRadius(h),
                [&]{return physical.radius(h);},x,z,groundCandidatesReady_?&bot_.objectsBelow:nullptr);
            if(scenery_&&(current.types&0x400000u)){
                const auto position=current.position();
                const float sole=position[1]-mobile(current).objectProperty().lodHeight;
                if(sole>ground.height+.05f)
                    scenery_->supportAt({position[0],sole,position[2]},x,z,ground);
            }else if(navSurface_&&navSnapshot_&&navOwner_==h&&!(current.types&0x400000u)){
                const auto* hull=navSnapshot_->find(navKey_);
                if(hull&&hull->generation==h&&hull->mobileVehicle&&!hull->air&&
                   (!hull->naval||followsRoad(current))){
                    auto contact=current.object->worldPosition();
                    contact.y-=mobile(current).objectProperty().lodHeight;
                    if(auto deck=navSurface_->roadSupport(contact,{x,ground.height,z},hull->collisionGroups,hull->detailedContact)){
                        ground.height=deck->height;
                        ground.normal=deck->normal;
                    }
                }
            }
            return ground;
        });
    };
    medium.setTransform=[this](const auto& i,const M4& matrix){
        if(auto* v=vehicle(i))v->setTransformation(i,matrix,bot_.side);
        else{
            M4 pose=matrix;
            if((i.types&0x400000u)&&navEligible()&&bot_.classifiedVision.enemies.empty()&&
               !bot_.input.test(8)&&!bot_.input.test(23))walkFacing_.follow(pose,world_.time());
            else walkFacing_={};
            world_.primary().setTransformation(i,pose,bot_.side);
            if(scenery_)scenery_->navigationMoved(*i.object);
        }
    };
    AiBoatObstacles obstacles={[this](std::vector<uint32_t>& out){
                if(bot_.obstacleWorld)bot_.obstacleWorld->appendHandles(out);
                else demand(bot_.potentialObstacles.empty(),"Movement lost its retained obstacle owner");
            },[this](uint32_t h)->std::optional<AiBoatObstacle>{
                const auto* obstacle=bot_.obstacleWorld->resolve(h);
                if(!obstacle||!obstacle->physical)return {};
                const auto p=obstacle->position();
                return AiBoatObstacle{{p[0],p[2]},obstacle->physical->radius()};
            }};
    s.fullBoatDrive=[this,&main,obstacles](const AiLiveInformation& i,std::array<float,2> direction,unsigned& status,
            AiBoatSpeedHistory& history,AiPlayerInput& input){
        auto* v=vehicle(i);demand(v,"Full boat control requires its live vehicle");
        return originalAiFullBoatCommand(i,mobile(i),v->physical(*i.object),v->control(*i.object),
            main.pathfinding().setup(),[&]{v->releaseFromSpawner(i);},obstacles,direction,status,history,input);
    };
    s.fullCarDrive=[this,&main,&terrain,obstacles](const AiLiveInformation& i,std::array<float,2> direction,
            unsigned& status,AiPlayerInput& input){
        auto* v=vehicle(i);demand(v,"Car AI control requires its live vehicle");
        return originalAiFullCarCommand(i,mobile(i),v->physical(*i.object),v->control(*i.object),
            main.pathfinding().setup(),obstacles,direction,status,input,
            [&terrain](float x,float z){return terrain.collisionNormalAt(x,z);},
            [&terrain]{return terrain.collisionNormalAt(.5f*float(uint32_t(terrain.worldSize)/terrain.side),0);});
    };
    s.fullTrackedDrive=[this,&main,&terrain,obstacles](const AiLiveInformation& i,std::array<float,2> direction,
            unsigned& status,AiBoatSpeedHistory& history,AiPlayerInput& input,bool emergency){
        auto* v=vehicle(i);demand(v,"Tracked AI control requires its live vehicle");
        return originalAiFullTrackedCommand(i,mobile(i),v->physical(*i.object),v->control(*i.object),
            main.pathfinding().setup(),obstacles,direction,status,history,input,emergency,
            [&terrain](float x,float z){return terrain.collisionNormalAt(x,z);},
            [&terrain]{
                // PPC fctiwz on both NaNs yields INT_MIN. HeightMap masks both
                // coordinates to zero. The unordered compare at 0x2e7a0c takes
                // the second triangle (u > v) of cell (0,0).
                return terrain.collisionNormalAt(.5f*float(uint32_t(terrain.worldSize)/terrain.side),0);
            });
    };
    s.mediumBoat.roadConfined=[this]{
        return navOwner_==bot_.currentEquipment&&navSnapshot_&&world_.time()<navConfinedUntil_;
    };
    s.mediumBoat.releaseFromSpawner=[this](const auto& i){
        auto* v=vehicle(i);demand(v,"Boat movement lost the controlled vehicle");v->releaseFromSpawner(i);
    };
    s.mediumBoat.physicalHeight=[this](const auto& i){
        return withPhysical(i,[](auto& p,uint32_t h){auto bounds=p.localBounds(h);return bounds.maximum.y-bounds.minimum.y;});
    };
    s.mediumBoat.groundHeightAndNormal=[&terrain](float x,float z,V3& out){
        const auto sample=terrain.facetedCollisionSurfaceAt(x,z);out=sample.normal;return sample.height;
    };
    s.mediumBoat.validPosition=[&main](int vehicle,std::array<float,2> point){
        return main.pathfinding().setup().isValidPosition(vehicle,point);
    };
}
std::shared_ptr<AiMoveToFindingPlan> AiServerBotMovement::moveToPoint(AiMoveToFindingArguments args){
    if(args.cacheZero&&bot_.pathResource==-1&&navOwner_==bot_.currentEquipment&&navSnapshot_){
        auto& previous=bot_.paths[0];
        const auto* hull=navSnapshot_->find(navKey_);
        if(hull&&hull->mobileVehicle&&!hull->naval&&!hull->air&&previous.local.size()>1&&
           std::hypot(previous.targetXZ[0]-args.target.x,previous.targetXZ[1]-args.target.z)<.5f){
            const auto& current=equipment();
            const auto pos=current.object->worldPosition();
            const auto first=previous.local.front();
            const int type=mobile(current).searchType(current.handle);
            if(type>=0&&navigation_.hasVehicle(size_t(type))&&navigation_.isVehicleUsed(type)&&
               std::hypot(pos.x-float(first.x),pos.z-float(first.z))>8.f){
                const auto map=navigation_.localVehicle(type);
                tactics::rejoinLane(previous,pos,current.transformation().columns[2].xyz,hull->halfWidthFrom(navOrigin_),
                    map.map->level(map.minimumLevel),map.map->level(navigation_.vehicleSettings(type).smoothingLevel),
                    bot_.restrictions);
            }
        }
    }
    return std::make_shared<AiMoveToFindingPlan>(std::move(args),initialize_,progress_,smooth_,physical_,pose_.movement,random_);
}
std::shared_ptr<AiMoveToObjectFindingPlan> AiServerBotMovement::moveToObject(AiMoveToObjectFindingArguments args,
        const AiPathfindingSetup& navigation,decltype(AiMoveToObjectServices::target) target){
    AiMoveToObjectServices services;
    services.movement=pose_.movement;services.target=std::move(target);
    services.searchType=[this]{const auto& i=equipment();return mobile(i).searchType(i.handle);};
    services.ownValidPosition=[this](V3& p){const auto& i=equipment();return mobile(i).validPosition(i.handle,p);};
    return std::make_shared<AiMoveToObjectFindingPlan>(std::move(args),initialize_,progress_,smooth_,
        navigation,physical_,std::move(services),random_);
}
void AiServerBotMovement::bindAvoid(AiInfantryAvoidPlanServices& plan,const AiPathfindingSetup& navigation){
    plan.currentHandle=[this]{return bot_.currentEquipment;};
    plan.searchType=[this](const AiAvoidInformation& own){
        const auto& current=equipment();
        demand(own.information==&current,"Avoid navigation queried a different controlled generation");
        return mobile(current).searchType(current.handle);
    };
    plan.navigationBox=[&navigation](int type,AiMapPoint p){return originalAiAvoidNavigationBox(navigation,type,p);};
    plan.minimumLevel=[&navigation](int type){return navigation.localVehicle(size_t(type)).minimumLevel;};
    plan.waypointGoal=[this](V3& point){return bot_.waypoints.require().goalPoint(point);};
    plan.controlProperty=[this](const AiAvoidInformation& own)->const AiControlProperty&{
        const auto& current=equipment();auto* v=vehicle(current);
        demand(own.information==&current,"Avoid requires its controlled generation");
        if(v)return v->control(*current.object).property(current.handle);
        return world_.primary().control(*current.object).property(current.handle);
    };
    plan.roadEvasion=[this](AiMapPoint original,AiMapPoint other,AiMapPoint velocity,float when)
        ->std::optional<AiMapPoint>{
        const auto& i=equipment();
        if(!followsRoad(i))return original;
        const auto shape=driving(i);
        if(!shape)return original;
        const int type=mobile(i).searchType(i.handle);
        if(type<0||!navigation_.hasVehicle(size_t(type))||!navigation_.isVehicleUsed(type))return {};
        const auto map=navigation_.localVehicle(type);
        const auto& fine=map.map->level(map.minimumLevel);
        const auto& smooth=map.map->level(navigation_.vehicleSettings(type).smoothingLevel);
        const auto& pose=i.transformation();
        const auto origin=pose.columns[3].xyz;
        V3 forward=pose.columns[2].xyz;forward.y=0;
        const float len=std::hypot(forward.x,forward.z);
        if(len<.1f)return {};
        forward/=len;
        const auto* hull=navSnapshot_&&navOwner_==i.handle?navSnapshot_->find(navKey_):nullptr;
        const auto motion=hull?hull->velocity:mobile(i).objectSpeed(false);
        const float along=simd_dot(motion,forward);
        const bool backing=along<-.65f;
        if(backing)forward=-forward;
        const V3 right={forward.z,0,-forward.x};
        const V3 offset={other[0]-origin.x,0,other[1]-origin.z};
        const V3 rate=V3{velocity[0],0,velocity[1]}-motion;
        const int sign=tactics::passingSide(simd_dot(offset,right),simd_dot(rate,right),when);
        const float reach=std::clamp(shape->front+shape->rear+std::fabs(along)*1.1f,6.f,19.f);
        const float width=hull?std::max(shape->width,hull->halfWidthFrom(navOrigin_)):shape->width;
        tactics::RoadHull road;
        road.position=origin;road.forward=backing?-forward:forward;road.velocity=motion;
        road.front=shape->front;road.rear=shape->rear;
        road.halfWidth=width;road.turnRadius=shape->radius;
        const float reserve=road.stoppingMargin();
        const float scan=reach+reserve+std::max(road.front,road.rear)+width;
        if(hull&&navSurface_)road.walls=navSurface_->roadWalls(origin,std::min(64.f,scan),
            hull->centre.y-hull->halfHeight+.32f,hull->centre.y+hull->halfHeight,hull->collisionGroups,hull->detailedContact);
        // A navigation box is padded by a full map cell. Its boundary
        // may be inside cover. Choose a short verified segment and let
        // the same MoveTo controller hand back to the strategic route.
        for(float scale:{1.f,.62f,.36f}){
            const float distance=scale*reach;
            for(float side:{.5f*sign,.26f*sign,.73f*sign,0.f}){
                const auto direction=forward*std::sqrt(1.f-side*side)+right*side;
                const auto travel=direction*distance;
                const AiMapPoint end{origin.x+travel.x,origin.z+travel.z};
                const AiMapPoint stop{end[0]+direction.x*reserve,end[1]+direction.z*reserve};
                if(!tactics::vehicleLaneOpen(fine,smooth,{origin.x,origin.z},stop,width))continue;
                if(!road.clearEvasion(backing?-1.f:1.f,side,distance,direction))continue;
                if(hull){
                    auto car=*hull;car.advancing=!backing;car.team=bot_.side;
                    const float seconds=std::clamp(distance/std::max(2.f,std::fabs(along)),.25f,1.8f);
                    if(navSnapshot_->sweep(car,travel,seconds,.08f))continue;
                }
                return end;
            }
        }
        return {};
    };
    plan.pose=pose_;
    plan.sharedUniform=random_;
    plan.reachedEndOfPath=[this]{return originalAiReachedEndOfPath(progress_.active());};
}
void AiServerBotMovement::bind(AiGotoWaypointPlanServices& plan,AiServerVehiclePositions* currentVehicle){
    plan.pose=pose_;plan.sharedUniform=random_;
    if(currentVehicle)plan.followGroundOrderChanges=[this](const auto& info){return followsRoad(info);};
    if(currentVehicle){
        plan.createBoatLookAhead=[this,currentVehicle](uint64_t mask,int behavior){
            AiLookDirectionServices look;
            look.information=&world_.information();look.currentHandle=[this]{return bot_.currentEquipment;};
            look.vehicleControl=&currentVehicle->control(*equipment().object);
            look.playerCamera=[this]()->std::optional<M4>{return pose_.movement.cameraWorld();};
            return originalAiBoatLookAhead(std::move(look),mask,behavior);
        };
        plan.createBoatDirect=[this](AiMoveToDirectArguments a){
            return std::make_shared<AiMoveToDirectPlan>(std::move(a),pose_.movement,
                [this]{return originalAiReachedEndOfPath(progress_.active());},random_);
        };
    }
    plan.createMovement=[this](AiMoveToFindingArguments args){
        auto route=moveToPoint(std::move(args));
        walkRoute_=route;
        return route;
    };
}
}
