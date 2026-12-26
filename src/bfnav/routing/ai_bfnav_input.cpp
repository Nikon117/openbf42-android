// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_server_bot_movement.hpp"
#include "ai_bot_construction.hpp"
#include "ai_server_spawned_bot.hpp"
#include "ai_server_vehicle_positions.hpp"
#include "ai/perception/ai_infantry_encounter_sight.hpp"
#include "ai_path_geometry.hpp"
#include "player_ownership.hpp"
#include "animation_state.hpp"
#include "ai_waypoints.hpp"
#include "bfnav/aviation/flight.hpp"
#include "bfnav/recovery/ground_stability.hpp"
#include "bfnav/naval/marine.hpp"
#include "ai_plane_control.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace bf {
void AiServerBotMovement::bindNavigation(std::shared_ptr<const bfnav::Snapshot> snapshot,bfnav::ObjectKey key,V3 origin,std::shared_ptr<bfnav::SurfaceNav> surface){
    if(!snapshot||navOwner_!=bot_.currentEquipment||navKey_!=key){navPhysicalUntil_=navSideUntil_=navConfinedUntil_=0;navSide_=0;walkFacing_={};stoppedBy_={};navSurfaceRetry_=0;navSurfaceStep_.reset();}
    navSurface_=std::move(surface);navSnapshot_=std::move(snapshot);navKey_=key;navOrigin_=origin;navOwner_=bot_.currentEquipment;navTime_=world_.time();navNear_=false;
    advancingVehicle_=narrowVehicle_=false;
    if(navSnapshot_)if(const auto* b=navSnapshot_->find(key)){
        if(!b->foot&&!b->air&&b->mobileVehicle&&b->generation==navOwner_){
            const auto* own=world_.information().lookup(navOwner_);
            if(own)if(const auto shape=driving(*own)){
                narrowVehicle_=!b->naval&&shape->width<.72f*b->halfHeight;
                const bool backing=recovery_.owner==navOwner_&&recovery_.until>=navTime_&&
                    recovery_.throttle<6&&recovery_.target[0]<-.05f;
                advancingVehicle_=!backing&&bot_.input.get(shape->throttle)>=-.05f&&
                    simd_dot(b->velocity,b->forward)>-.65f;
            }
        }
        const float speed=std::hypot(b->velocity.x,b->velocity.z);
        const bool structure=b->foot&&navSurface_&&navSurface_->nearStructure(origin,2.5f);
        navNear_=b->naval||structure||navSnapshot_->carries(key)||navSnapshot_->nearby(*b,b->foot?std::clamp(5.f+speed*.7f,5.f,12.f):std::clamp(7.f+speed*1.8f,7.f,65.f));
        // Full physics owns an actual encounter. A distant platoon moving
        // in parallel should not repeatedly switch out of its path controller.
        if(navNear_){
            const float horizon=b->foot?.65f:std::clamp(.75f+speed*.08f,.85f,2.3f);
            const V3 travel=(speed>.45f?V3{b->velocity.x,0,b->velocity.z}:b->forward*(b->foot?2.f:2.5f))*horizon;
            if(structure||b->naval||navSnapshot_->carries(key)||navSnapshot_->sweep(*b,travel,horizon,b->foot?.16f:.55f))
                navPhysicalUntil_=navTime_+.45;
        }
    }
}
void AiServerBotMovement::markConfined(uint32_t equipment){
    if(navOwner_==equipment&&bot_.currentEquipment==equipment&&navSnapshot_)
        navConfinedUntil_=world_.time()+.215;
}
void AiServerBotMovement::holdRoadPhysics(uint32_t equipment){
    if(navOwner_==equipment&&bot_.currentEquipment==equipment&&navSnapshot_)
        navPhysicalUntil_=std::max(navPhysicalUntil_,world_.time()+.45);
}
bool AiServerBotMovement::drivePast(const ObjectNode& node)const{
    if(!advancingVehicle_||!navSnapshot_||navOwner_!=bot_.currentEquipment||
       world_.time()<navTime_||world_.time()-navTime_>.24)return false;
    const auto* peer=navSnapshot_->find(reinterpret_cast<bfnav::ObjectKey>(&node));
    return peer&&bfnav::drivePast(bot_.side,peer->team,peer->foot,peer->mobileVehicle);
}
bool AiServerBotMovement::rollingTraffic(const ObjectNode& node)const{
    if(!navSnapshot_||navOwner_!=bot_.currentEquipment||world_.time()<navTime_||
       world_.time()-navTime_>.24)return false;
    const auto* host=navSnapshot_->find(navKey_);
    if(!host||!host->mobileVehicle||host->air||host->naval)return false;
    const auto* peer=navSnapshot_->find(reinterpret_cast<bfnav::ObjectKey>(&node));
    return peer&&host->team==bot_.side&&host->sharedRoadTraffic(*peer);
}
bool AiServerBotMovement::navEligible()const{
    if(!navSnapshot_||navOwner_!=bot_.currentEquipment||world_.time()<navTime_||world_.time()-navTime_>.24||
       !bot_.plan.plan||bot_.plan.invalid||bot_.plan.locked||bot_.orders().hasDirectedOrder())return false;
    const auto* actor=bot_.player().getPlayer();
    if(!actor||!actor->player.alive||actor->aiLifecycle.inTransition||!actor->soldier()||!actor->controlledObject()||
       reinterpret_cast<bfnav::ObjectKey>(actor->controlledObject())!=navKey_)return false;
    const auto* body=navSnapshot_->find(navKey_);
    if(!body||body->generation!=navOwner_||body->foot==actor->soldier()->seated())return false;
    if(body->foot){
        const auto* anim=actor->soldier()->lowerAnimation();
        if(actor->soldier()->parachuteOpen()||(anim&&(anim->flags()&8u)))return false;
    }else{
        const auto* i=world_.information().lookup(navOwner_);
        if(!i||(!followsRoad(*i)&&!(body->naval&&!body->air)))return false;
    }
    const int id=bot_.plan.plan->behaviorId;const auto& rows=bot_.decisions().behaviors();
    if(id<0||size_t(id)>=rows.size()||!rows[id]||!*rows[id])return false;
    // Do not seize weapon, landing, boarding, or scripted control.
    return (*rows[id])->definition.urgencyGenerator=="BBMoveTo";
}
const AiPlayerInput& AiServerBotMovement::applySteering(){
    const auto& selected=applyRecoverySteering();
    // A yaw-only adjustment can also populate corrected_. Remember which
    // controller owns the axes before stabilizing the selected command.
    const bool maneuver=corrected_.has_value();
    return applyNavigationSafety(stabilizeWalk(selected),maneuver);
}
const AiPlayerInput& AiServerBotMovement::stabilizeWalk(const AiPlayerInput& input){
    if(!navSnapshot_||!input.admits(4)||!input.get(4)||input.test(8)||input.test(23)||
       input.test(10)||!bot_.classifiedVision.enemies.empty()||!navEligible())return input;
    const auto* body=navSnapshot_->find(navKey_);
    if(!body||!body->foot)return input;
    const auto* info=world_.information().lookup(navOwner_);
    if(!info||!info->object||!pose_.movement.physicsEnabled(*info))return input;
    const auto& control=pose_.movement.controlTemplate(*info);
    if(control.lookHorizontalControl!=4)return input;
    AiMapPoint goal;
    if(corrected_&&recovery_.owner==navOwner_&&recovery_.throttle==55&&
       !recovery_.advance&&world_.time()<=recovery_.until)goal=recovery_.target;
    else{
        auto route=walkRoute_.lock();
        if(!route||!route->valid())return input;
        goal=route->secondPoint();
    }
    const auto& matrix=info->transformation();
    const auto p=matrix.columns[3].xyz;
    // MoveTo holds throttle until its camera faces the leg. When the
    // head has yawed away from an already aligned body, limiting this
    // correction by body yaw can leave both controls at zero forever.
    const bool turningInPlace=std::fabs(input.get(3))<.01f&&std::fabs(input.get(0))<.01f;
    const V3 axis=turningInPlace?pose_.movement.cameraWorld().columns[2].xyz:matrix.columns[2].xyz;
    const auto yaw=bfnav::walkingYaw(input.get(4),axis,V3{goal[0]-p.x,0,goal[1]-p.z});
    if(yaw==input.get(4))return input;
    auto packet=input;
    packet.values[4]=yaw;
    corrected_=packet;
    return *corrected_;
}
const AiPlayerInput& AiServerBotMovement::applyNavigationSafety(const AiPlayerInput& input,bool maneuver){
    if((!navNear_&&!narrowVehicle_)||!navEligible()||input.test(8)||input.test(23)||input.test(10))return input;
    const auto* i=world_.information().lookup(navOwner_);
    if(!i||!i->object)return input;
    const auto* sample=navSnapshot_->find(navKey_);if(!sample)return input;
    bfnav::Body body=*sample;
    const V3 current=i->object->worldPosition();body.centre+=current-navOrigin_;
    const float snapshotAge=std::clamp(float(world_.time()-navTime_),0.f,.24f);
    const auto f=i->transformation().columns[2].xyz;const float len=std::hypot(f.x,f.z);
    if(len<.1f)return input;body.forward={f.x/len,0,f.z/len};
    if(body.foot){
        if(!input.admits(0)||!input.admits(3))return input;
        auto* soldier=bot_.player().getPlayer()->soldier();
        if(!soldier||!soldier->state().support.hasContact()||
           (terrain_.waterLevel!=-1&&current.y<terrain_.waterLevelAt(current)-.3f))return input;
        const float maximum=pose_.movement.mobileMaximumSpeed(*i);
        // Use authored max speed, reduced for stance; the live physics
        // remains authoritative and the final input is digital.
        const float speed=std::clamp(maximum*(soldier->pose()==2?.25f:soldier->pose()==1?.6f:1.f),.6f,8.f);
        const int type=mobile(*i).searchType(i->handle);
        unsigned checks=0;
        const V3 feet={current.x,body.centre.y-body.halfHeight,current.z};
        const bool structural=navSurface_&&navSurface_->nearStructure(feet,3.f);
        auto verify=[&](V3 a,V3 b){
            if(!scenery_)return false;const V3 move=b-a;
            const float distance=std::hypot(move.x,move.z);if(distance<.01f)return false;
            const V3 side={move.z/distance*.24f,0,-move.x/distance*.24f};
            for(float offset:{0.f,-1.f,1.f}){
                const V3 delta=side*offset+V3{0,soldier->pose()==2?.35f:.8f,0};
                if(scenery_->navigationBlocked(a+delta,b+delta,i->object->root()))return false;
            }return true;
        };
        auto clear=[&](V3 move){
            if(++checks>3||!scenery_)return false;
            const auto end=feet+move;
            if(!(feet.x>=0&&feet.z>=0&&end.x>=0&&end.z>=0&&feet.x<terrain_.worldSize&&feet.z<terrain_.worldSize&&end.x<terrain_.worldSize&&end.z<terrain_.worldSize))return false;
            if(structural){
                // Maintain the actual walkable elevation, not terrain under a bridge.
                if(auto supported=navSurface_->trace(feet,end))return verify(feet,*supported);
                return false;
            }
            if(type<0||!navigation_.hasVehicle(size_t(type))||!navigation_.isVehicleUsed(type))return false;
            const auto map=navigation_.localVehicle(type);
            if(!originalAiMapTrace(map.map->level(map.minimumLevel),{feet.x,feet.z},{end.x,end.z}))return false;
            const auto fromGround=terrain_.facetedCollisionSurfaceAt(feet.x,feet.z);
            const auto toGround=terrain_.facetedCollisionSurfaceAt(end.x,end.z);
            if(feet.y>fromGround.height+1.6f||std::fabs(toGround.height-fromGround.height)>1.5f||toGround.normal.y<.55f||
               (terrain_.waterLevel!=-1&&toGround.height<terrain_.waterLevelAt(end)-.2f))return false;
            return verify(feet,V3{end.x,feet.y+(toGround.height-fromGround.height),end.z});
        };
        // Local 3-D route only for an actual short MoveTo goal. A failed
        // layered query never overwrites the original strategic route.
        // A validated recovery step already has a destination. The
        // short-range surface search cannot replace it on the same packet.
        if(!maneuver&&structural&&soldier->pose()!=2){
            V3 goal;auto* waypoint=bot_.waypoints.get();
            if(waypoint&&waypoint->id()==1&&waypoint->goalPoint(goal)&&std::hypot(goal.x-feet.x,goal.z-feet.z)<12.f){
                if(navSurfaceStep_&&(simd_length_squared(goal-navSurfaceTarget_)>.5f||world_.time()>navSurfaceUntil_||std::hypot(navSurfaceStep_->x-feet.x,navSurfaceStep_->z-feet.z)<.45f))navSurfaceStep_.reset();
                if(!navSurfaceStep_&&world_.time()>=navSurfaceRetry_){
                    navSurfaceRetry_=world_.time()+.35;
                    const auto direct=navSurface_->trace(feet,goal);
                    if(!direct||std::fabs(direct->y-goal.y)>.55f){
                        auto dynamicClear=[&](V3 a,V3 b){auto trial=body;trial.centre+=a-feet;return !navSnapshot_->sweep(trial,b-a,.3f,.10f,snapshotAge,true);};
                        if(auto next=navSurface_->nextStep(feet,goal,dynamicClear);next&&verify(feet,*next)){
                            navSurfaceStep_=*next;navSurfaceTarget_=goal;navSurfaceUntil_=world_.time()+1.2;
                        }
                    }
                }
                if(navSurfaceStep_){
                    const auto delta=*navSurfaceStep_-feet;
                    const float forward=simd_dot(delta,body.forward),right=simd_dot(delta,body.right());
                    const float scale=std::max(std::fabs(forward),std::fabs(right));
                    if(scale>.1f){
                        AiPlayerInput packet=input;
                        packet.values[3]=std::fabs(forward)>.35f*scale?std::copysign(1.f,forward):0;
                        packet.values[0]=std::fabs(right)>.35f*scale?std::copysign(1.f,right):0;
                        const auto move=body.forward*packet.values[3]+body.right()*packet.values[0];
                        const float length=std::hypot(move.x,move.z);
                        const auto travel=move*(std::min(1.f,speed*.3f)/std::max(.01f,length));
                        if(length>.1f&&clear(travel)&&!navSnapshot_->sweep(body,travel,.3f,.12f,snapshotAge)){
                            corrected_=packet;
                            return *corrected_;
                        }
                    }
                    navSurfaceStep_.reset();
                }
            }else navSurfaceStep_.reset();
        }else navSurfaceStep_.reset();
        const int held=navSideUntil_>world_.time()?navSide_:0;
        auto result=bfnav::footCommand(*navSnapshot_,body,input.get(3),input.get(0),speed,1,clear,snapshotAge,held,maneuver);
        if(result.changed&&result.strafe){
            navSide_=result.strafe>0?1:-1;
            navSideUntil_=world_.time()+.35;
        }
        if(!result.changed)return input;
        // Copy first: input may already alias corrected_ from recovery.
        AiPlayerInput packet=input;packet.values[3]=result.forward;packet.values[0]=result.strafe;
        corrected_=packet;return *corrected_;
    }
    auto shape=driving(*i);if(!shape)return input;
    float throttle=input.get(shape->throttle),steer=input.get(shape->steer);
    if(shape->awake)body.velocity=mobile(*i).objectSpeed(false);
    const float along=simd_dot(body.velocity,body.forward);
    body.team=bot_.side;
    body.advancing=throttle>=-.05f&&along>-.65f;
    // The activation sweep in bindNavigation intentionally sees every
    // actor. A drive-through must still wake real physical collisions.
    if(std::fabs(throttle)<.05f&&std::fabs(along)<.35f)return input;
    // Use existing drive axes: negative throttle brakes a forward-moving
    // vehicle (and vice versa). Reevaluate at every action packet; don't
    // convert a stopped vehicle into a persistent reverse command.
    const auto& profile=mobile(*i).objectProperty();
    const float radius=std::max(1.f,profile.turnRadius);
    if(body.naval&&!followsRoad(*i)){
        if(terrain_.waterLevel==-1)return input;
        const float water=terrain_.waterLevelAt(body.centre);
        const float draft=std::max(.3f,water-(body.centre.y-body.halfHeight));
        auto depth=[&](float x,float z){if(x<0||z<0||x>=terrain_.worldSize||z>=terrain_.worldSize)return -1.f;
            return terrain_.waterLevelAt(x,z)-terrain_.facetedCollisionSurfaceAt(x,z).height;};
        // Shallow water and native landing points belong to the authored
        // landing controller. Do not turn a landing craft away from shore.
        if(depth(current.x,current.z)<draft+1.5f)return input;
        V3 goal;auto* wp=bot_.waypoints.get();
        if(wp&&wp->goalPoint(goal)&&depth(goal.x,goal.z)<draft+1.5f)return input;
        const auto cmd=bfnav::marineCommand(*navSnapshot_,body,throttle,steer,along,radius,draft,depth,snapshotAge);
        if(!cmd.changed)return input;AiPlayerInput packet=input;packet.values[shape->throttle]=cmd.throttle;packet.values[shape->steer]=cmd.steer;corrected_=packet;return *corrected_;
    }
    const AiPlayerInput* roadInput=&input;
    if(narrowVehicle_&&shape->awake&&!body.naval&&!body.air){
        const auto adjusted=bfnav::cornerInput(throttle,steer,along,radius,shape->width,body.halfHeight);
        if(adjusted.throttle!=throttle||adjusted.steer!=steer){
            auto packet=input;
            packet.values[shape->throttle]=throttle=adjusted.throttle;
            packet.values[shape->steer]=steer=adjusted.steer;
            corrected_=packet;
            roadInput=&*corrected_;
        }
    }
    if(!navNear_)return *roadInput;
    const auto motion=bfnav::forecast(throttle,steer,along,radius);
    // An authorized low-speed contact is for one revalidated body only.
    // The live physics collision still applies, and every third party is
    // checked both here and when the manoeuvre is chosen.
    const bool nudge=maneuver&&recovery_.owner==navOwner_&&recovery_.until>=world_.time()&&
        recovery_.contact!=UINT32_MAX&&throttle>0&&throttle<=.36f&&std::fabs(along)<1.7f;
    const auto except=nudge?recovery_.contactKey:0;
    const float magnitude=std::fabs(along);
    if(magnitude>1.7f)stoppedBy_={};
    const auto hit=navSnapshot_->vehicleRisk(body,motion.speed,motion.yaw,
        motion.horizon,motion.margin,snapshotAge,except);
    if(!hit)return *roadInput;
    // Time to stop depends on actual speed. At walking pace an actor
    // crossing a metre ahead need not cancel a safe first rolling step.
    const float brakeAt=motion.brakeAt;
    AiPlayerInput packet=*roadInput;
    if(hit->time>brakeAt){
        if(hit->time>brakeAt+.55f||throttle*along<0)return *roadInput;
        packet.values[shape->throttle]=std::clamp(throttle,-.42f,.42f);
    }else{
        if(magnitude<=.65f&&std::fabs(throttle)>.1f&&!nudge){
            if(const auto* peer=navSnapshot_->find(hit->key);peer&&
               (peer->team==body.team||(!peer->team&&bfnav::LowSpeedStop::parked(*peer))))
                stoppedBy_.observe(*peer,world_.time());
        }
        packet.values[shape->throttle]=magnitude>.65f?-std::copysign(1.f,along):0.f;
    }
    corrected_=packet;return *corrected_;
}
const bfnav::Body* AiServerBotMovement::lowSpeedObstacle()const{
    if(!navSnapshot_||navOwner_!=bot_.currentEquipment||world_.time()-navTime_>.24)return nullptr;
    return stoppedBy_.obstacle(*navSnapshot_,world_.time(),bot_.side);
}
std::optional<V3> AiServerBotMovement::flightAvoidance(const AiPlaneFlightFrame& frame,V3 goal)const{
    if(!navSnapshot_||navOwner_!=bot_.currentEquipment||world_.time()<navTime_||world_.time()-navTime_>.24||bot_.plan.locked||bot_.orders().hasDirectedOrder())return {};
    const auto* sample=navSnapshot_->find(navKey_);if(!sample||!sample->air||sample->generation!=navOwner_)return {};
    const auto* actor=bot_.player().getPlayer();if(!actor||!actor->player.alive||actor->aiLifecycle.inTransition||reinterpret_cast<bfnav::ObjectKey>(actor->controlledObject())!=navKey_)return {};
    auto body=*sample;body.centre+=frame.pose.columns[3].xyz-navOrigin_;body.velocity=frame.velocity;
    body.team=bot_.side;
    if(bot_.plan.plan&&!bot_.plan.invalid){
        const auto id=bot_.plan.plan->behaviorId;
        const auto& rows=bot_.decisions().behaviors();
        if(id>=0&&size_t(id)<rows.size()&&rows[id]&&*rows[id]){
            const auto& intent=(*rows[id])->definition.urgencyGenerator;
            body.advancing=intent=="BBMoveTo"||intent=="BBRoam";
        }
    }
    auto height=[&](float x,float z){if(x<0||z<0||x>=terrain_.worldSize||z>=terrain_.worldSize)return std::numeric_limits<float>::infinity();
        const auto g=terrain_.facetedCollisionSurfaceAt(x,z).height;return terrain_.waterLevel==-1?g:std::max(g,terrain_.waterLevelAt(x,z));};
    const float clearance=body.centre.y-height(body.centre.x,body.centre.z);
    if(clearance<40||!std::isfinite(clearance))return {}; // preserve native takeoff / landing
    return bfnav::airAvoidance(*navSnapshot_,body,goal,{frame.speed,frame.turnRadius,frame.flight.maxClimbAngle,12.f},height,float(world_.time()-navTime_));
}

}
