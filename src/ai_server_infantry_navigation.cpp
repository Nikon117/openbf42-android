// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_server_infantry_navigation.hpp"
#include "ai_plane_control.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>
#include "ai_bot_capacity.hpp"
#include "ai/strategy/ai_strategic_area_registry.hpp"
#include "ai_infantry_avoid.hpp"
#include "ai_server_vehicle_positions.hpp"
#include "ai_server_spawn_behaviors.hpp"
#include "ai_server_bot_movement.hpp"
#include "ai_main_construction.hpp"
namespace bf {
namespace {
class AvoidWorld {
    AiServerSoldierWorld& soldiers_;
    AiServerVehicleResolver vehicle_;
    std::map<uint32_t,AiAvoidInformation> views_;
    std::map<uint32_t,AiObstacleInformation> obstacles_;
    template<class Physical>static AiAvoidPhysical physical(Physical& p,uint32_t h){
        return {[&p,h]{return p.sphereLocalOffset(h);},[&p,h]{return p.smallestRadius(h);},[&p,h]{return p.mass(h);},
            [&p,h]{return originalAiAvoidBoundingRadius(p.localBounds(h));},[&p,h]{return p.radius(h);}};
    }
    template<class Mobile>static AiAvoidMobile mobile(Mobile& m,uint32_t h){
        return {[&m,h]{return m.speed(h);},[&m,h]{return m.property(h).avoidCollisionLookAhead;},
            [&m,h]{return m.maximumSpeed(h);},[&m,h]{return m.speedMagnitude(h);}};
    }
public:
    AvoidWorld(AiServerSoldierWorld& s,AiServerVehicleResolver v):soldiers_(s),vehicle_(std::move(v)){}
    const AiAvoidInformation* resolve(uint32_t h){
        const auto* r=soldiers_.information().lookup(h);
        const auto* k=r?nullptr:soldiers_.knowledge().world().lookup(h);
        if(!r&&!k){views_.erase(h);return nullptr;}
        auto& view=views_[h];
        if(view.information==r&&view.known==k)return &view;
        view={};view.information=r;view.known=k;view.knownHandle=h;
        auto& object=r?*r->object:k->object();
        view.object=[&object]{return &object;};
        view.isPrimary=[this,&object]{return soldiers_.information().isPrimary(object);};
        view.observeObjectType=[&object]{(void)object.templateClass;};
        // Soldier candidates are rejected by type before any component query.
        // Only the current soldier and a qualified non-soldier candidate need
        // actual Physical/Mobile data. Known soldiers stay observed carriers.
        if(r&&soldiers_.primary().identity(object)){
            view.spawnerHolding=[] {return false;}; // Independent BFSoldier created by the player factory.
            if(r->flags&1u)view.physical=physical(soldiers_.primary().physical(object),h);
            if(r->flags&4u)view.mobile=mobile(soldiers_.primary().mobile(object),h);
        }else if(vehicle_){
            if(auto* v=vehicle_(object)){
                demand(v->owns(object),"Avoid vehicle resolver returned another object");
                const auto flags=r?r->flags:k->flags();
                if(flags&1u){
                    if(r)view.physical=physical(v->physical(object),h);
                    else{
                        auto radius=[v,h]{return originalAiAvoidBoundingRadius(v->knownLocalBounds(h));};
                        view.physical=AiAvoidPhysical{[v,h]{const auto b=v->knownLocalBounds(h);return (b.minimum+b.maximum)*.5f;},
                            radius,[v,h]{return v->knownMass(h);},radius,[v,h]{return v->knownRadius(h);}};
                    }
                }
                if(flags&4u){
                    if(r)view.mobile=mobile(v->mobile(),h);
                    else view.mobile=AiAvoidMobile{[v,h]{return v->knownVelocity(h);},
                        [v]{return v->mobile().objectProperty().avoidCollisionLookAhead;},
                        [v]{return v->mobile().objectProperty().maxSpeed;},
                        [v,h]{const auto s=v->knownVelocity(h);return float(std::sqrt(double(std::fma(float(s.z),float(s.z),
                            std::fma(float(s.x),float(s.x),float(s.y*s.y))))));}};
                }
                view.primaryObject=[this,v,&object,observer=k?k->observerSide():r->side]()->const AiAvoidInformation*{
                    auto* primary=v->position(object).primary;
                    return primary?resolve(v->informationForSide(primary->object,observer)):nullptr;
                };
                view.sideInformation=[v,&object](int side){return v->informationForSide(object,side);};
                view.spawnerHolding=[v,&object]{return v->spawnerHolding(object);};
                view.spawnerInformation=[this,v,&object](int side){
                    auto* node=v->spawnerPco(object);
                    if(!node)return UINT32_MAX;
                    auto* parent=vehicle_(*node);
                    return parent?parent->informationForSide(*node,side):UINT32_MAX;
                };
            }
        }
        return &view;
    }
    const AiObstacleInformation* obstacle(uint32_t h){
        const auto* view=resolve(h);
        if(!view){obstacles_.erase(h);return nullptr;}
        auto& out=obstacles_[h];
        if(out.information==view->information&&out.known==view->known)return &out;
        out={};out.information=view->information;out.known=view->known;out.knownHandle=view->knownHandle;
        out.object=view->object;out.isPrimary=view->isPrimary;out.spawnerHolding=view->spawnerHolding;
        out.spawnerInformation=view->spawnerInformation;out.sideInformation=view->sideInformation;
        out.primaryObject=[this,view]()->const AiObstacleInformation*{
            demand(bool(view->primaryObject),"Obstacle secondary lost its primary object");
            const auto* primary=view->primaryObject();
            if(!primary)return nullptr;
            return obstacle(primary->information?primary->information->handle:primary->knownHandle);
        };
        if(view->physical){
            const auto physical=*view->physical;
            out.physical=AiObstaclePhysical{physical.sphereLocalOffset,physical.smallestRadius,[this,view,h,physical]{
                auto bounds=[&]{
                    auto& node=*view->object();
                    if(auto* vehicle=vehicle_?vehicle_(node):nullptr)return view->known?
                        vehicle->knownLocalBounds(h):vehicle->physical(node).localBounds(h);
                    return view->known?soldiers_.knowledge().physical(h).localBounds():soldiers_.primary().physical(node).localBounds(h);
                };
                AiObstacleCircles circles;
                circles.radius=originalAiSubSpheres2d(bounds,physical.sphereLocalOffset,physical.smallestRadius,circles.points);
                return circles;
            },physical.radius};
        }
        if(view->mobile)out.mobile=AiObstacleMobile{view->mobile->speed,view->mobile->maximumSpeed};
        return &out;
    }
    const AiAvoidInformation& gridView(void* token){
        uint32_t h;
        if(const auto* r=soldiers_.information().identify(token))h=r->handle;
        else{
            auto* k=soldiers_.knowledge().world().identify(token);demand(k,"Avoid grid returned an unknown generation");
            h=soldiers_.knowledge().world().getInformation(k->object(),k->observerSide());
        }
        const auto* v=resolve(h);demand(v,"Avoid grid lost its generation");return *v;
    }
};
AiGotoWaypointUrgencyServices moveServices(AiBotMainOwner& bot,AiServerSoldierWorld& soldiers,
        AiServerVehiclePositions* vehicle,const std::optional<AiServerInfantryNavigationWorld>& environment){
    AiGotoWaypointUrgencyServices u;
    u.information=[&bot,&soldiers]{return soldiers.information().lookup(bot.currentEquipment);};
    u.isOrderedBehavior=[&bot](uint8_t id){return bot.orders().isOrderedBehavior(id);};
    u.isTakingOrders=[&bot]{return bot.morale().takingOrders();};
    u.orderedMemoryFactor=[&bot]{return bot.memory().orderedFactor;};
    u.addToMoveInclination=[&bot](float value){bot.inclinations.pendingMovement+=value;};
    u.waypoints.side=[&bot]{return bot.side;};
    u.waypoints.maximumPathPositionRemovalDistance=[&bot,&soldiers,vehicle]{
        auto current=[&]()->const AiLiveInformation&{
            auto* i=soldiers.information().lookup(bot.currentEquipment);demand(i,"Path removal lost the controlled equipment");return *i;
        };
        AiPathPhysicalProviders physical;
        physical.sphereLocalOffset=[&]{auto& i=current();return vehicle?vehicle->physical(*i.object).sphereLocalOffset(i.handle):
            soldiers.primary().physical(*i.object).sphereLocalOffset(i.handle);};
        physical.transformation=[&]()->const M4&{return current().transformation();};
        physical.smallestRadius=[&]{auto& i=current();return vehicle?vehicle->physical(*i.object).smallestRadius(i.handle):
            soldiers.primary().physical(*i.object).smallestRadius(i.handle);};
        return originalAiPathRemovalDistance(bot.field1ac,physical);
    };
    if(environment){
        u.radioStrength=[&capacity=environment->capacity,&bot](unsigned message){
            auto* radio=capacity.radio();demand(radio,"MoveTo requires the published AIRadio");
            return radio->strength(message,bot.id());
        };
        u.waypoints.area=[&areas=environment->areas](int id)->std::optional<AiWaypointArea>{
            auto* a=areas.areaById(id);if(!a)return std::nullopt;
            return AiWaypointArea{&a->spatial,[a](int side){return a->tacticalStatus(side);}};
        };
        u.waypoints.sharedUniform=environment->sharedUniform;
    }
    return u;
}
class FixedSeatMovement final:public AiDecisionBehavior {
    AiBotMainOwner& bot_;
    float& retained_;
    AiGotoWaypointUrgencyServices services_;
    std::function<bool()> outsideOrderedArea_;
    bool initiated()const override{throw std::runtime_error("Fixed movement has no plan generator");}
    std::shared_ptr<AiPlanStatement> createPlan(AiBotPlanState&)override{throw std::runtime_error("Fixed movement has no plan");}
public:
    FixedSeatMovement(const AiBehaviorDeclaration& d,AiBotMainOwner& bot,float& retained,
            AiGotoWaypointUrgencyServices services,std::function<bool()> outsideOrderedArea):
        AiDecisionBehavior(d),bot_(bot),retained_(retained),services_(std::move(services)),outsideOrderedArea_(std::move(outsideOrderedArea)){}
    bool hasPlanGenerator()const override{return false;}
    void resetGenerator()override{throw std::runtime_error("Fixed movement has no generator to reset");}
    void forceInitiated()override{throw std::runtime_error("Fixed movement has no default plan generator");}
    void reset()override{urgency=0;activeUrgency=1e-4f;changed=true;}
    void calculate(bool reevaluate,float weight)override{
        originalAiFixedSeatMoveInclination(retained_,changed,bot_.waypoints,definition.id,reevaluate,weight,services_,outsideOrderedArea_);
        urgency=0;
    }
};
}
std::shared_ptr<AiDecisionBehavior> AiServerSpawnBehaviorCatalog::fixedSeatMovement(
        const AiBehaviorDeclaration& d,AiBotMainOwner& bot,AiServerSoldierWorld& soldiers,AiServerVehiclePositions& vehicle,int equipment){
    auto& retained=fixedMovement_.at({equipment,d.id}).at(bot.id());
    return std::make_shared<FixedSeatMovement>(d,bot,retained,moveServices(bot,soldiers,&vehicle,navigation_),[this,&bot]{
        demand(actorMain_,"Fixed movement requires the registered SAI world");
        const auto* roster=actorMain_->strategicRoster(bot.side);
        demand(roster,"Fixed movement requires the bot's strategic side");
        const int current=roster->currentObject(bot.id());
        return current!=roster->orderedObject(bot.id());
    });
}
AiPlaneMotionServices originalAiServerPlaneMotion(AiBotMainOwner& bot,AiServerSoldierWorld& soldiers,
        AiServerVehiclePositions& station,const Terrain& surface,std::function<double()> timeIncrease){
    auto* currentVehicle=&station;const auto* terrain=&surface;
    AiPlaneMotionServices flight;
        flight.terrain={[terrain](float x,float z){return terrain->facetedCollisionSurfaceAt(x,z).height;},
            [terrain](float,float){return terrain->waterLevel;}};
        flight.airborne=&bot.field225;
        flight.current=[currentVehicle,&soldiers,&bot]()->std::optional<AiPlaneFlightFrame>{
            const auto* i=soldiers.information().lookup(bot.currentEquipment);if(!i||!currentVehicle->owns(*i->object))return {};
            const auto h=i->handle;
            const auto& declaration=currentVehicle->position(*i->object).definition.plugins[5];
            demand(declaration&&declaration->control3d,"Aircraft needs its authored ControlInfo3d");
            auto& mobile=currentVehicle->mobile();
            return AiPlaneFlightFrame{i->transformation(),mobile.speed(h),mobile.rotationalSpeed(h),mobile.speedMagnitude(h),
                mobile.maximumSpeed(h),currentVehicle->control(*i->object).property(h),*declaration->control3d,bool(i->types&0x10u),mobile.property(h).turnRadius};
        };
    auto modRoute=station.botPilotRoute();
    flight.route=[modRoute=std::move(modRoute),&bot](const AiPilotRoute& route)->std::optional<AiPilotRouteInput>{
        if(modRoute){if(auto custom=modRoute(route))return custom;}
        if(!bot.movement||route.aiming||!route.airborne||!route.frame.airEquipment||route.heightAboveSurface<40.f)return {};
        if(auto waypoint=bot.movement->flightAvoidance(route.frame,route.destination))return AiPilotRouteInput{0,0,0,0,true,*waypoint};
        return {};
    };
    flight.timeIncrease=std::move(timeIncrease);return flight;
}
namespace {
// Optional patrol and aircraft avoidance rows are installed only when
// declared by the equipment. They use the same MoveTo interpreter as a
// strategic order, retaining all motion limits, input axes and mod handlers.
class MobilePatrol final:public AiDecisionBehavior {
    AiBotMainOwner& bot_;
    AiServerSoldierWorld& world_;
    AiServerVehiclePositions& vehicle_;
    const AiPathfindingSetup& navigation_;
    const Terrain& terrain_;
    AiGotoWaypointPlanServices drive_;
    std::optional<AiPlaneMotionServices> flight_;
    bool avoidance_,active_=false;
    unsigned leg_=0;
    double expires_=0;
    V3 goal_{};
    float clearance_=0;
    bool initiated()const override{return active_;}
    bool inside(V3 p)const{
        return p.x>=1&&p.z>=1&&p.x<terrain_.worldSize-1&&p.z<terrain_.worldSize-1;
    }
    float ground(V3 p)const{
        return std::max(terrain_.facetedCollisionSurfaceAt(p.x,p.z).height,terrain_.waterLevelAt(p));
    }
    bool airHazard(const AiLiveInformation& own,const AiPlaneFlightFrame& f){
        if(!*flight_->airborne||!f.airEquipment||f.speed<1)return false;
        const auto origin=f.pose.columns[3].xyz;
        const auto& settings=vehicle_.mobile().property(own.handle);
        const float look=std::clamp(settings.avoidCollisionLookAhead,.8f,3.5f);
        const float radius=std::clamp(drive_.physicalRadius(own),2.f,20.f);
        const float clearance=radius+5.f;
        const V3 ahead=f.velocity*look;
        bool danger=false;
        float height=origin.y;
        for(float scale:{.25f,.5f,.75f,1.f}){
            const auto p=origin+ahead*scale;
            if(!inside(p))continue;
            const float h=ground(p);
            if(p.y<h+clearance){danger=true;height=std::max(height,h+clearance);}
        }
        // Friendly aircraft publish their own positions. Do not acquire
        // unseen opponents or use a weapon's random stream for avoidance.
        if(auto* grids=world_.sources().grids()){
            std::vector<uint32_t> neighbours;
            grids->grid(bot_.side,true).withinCircle({origin.x,origin.z},std::min(320.f,f.speed*look+radius*2),
                neighbours,[&](void* token){
                    auto* info=world_.information().identify(token);
                    return info&&info->object&&info->side==bot_.side&&(info->types&0x10u)&&
                           (info->flags&4u)&&(&info->object->root()!=&own.object->root());
                });
            for(auto h:neighbours){
                const auto* other=world_.information().lookup(h);
                if(!other)continue;
                auto coordinates=other->position();
                const V3 relative=V3{coordinates[0],coordinates[1],coordinates[2]}-origin;
                float seconds=(relative.x*f.velocity.x+relative.y*f.velocity.y+relative.z*f.velocity.z)/(f.speed*f.speed);
                if(seconds<=0||seconds>look)continue;
                const float span=radius+8.f;
                if(simd_length_squared(relative-f.velocity*seconds)<span*span){
                    danger=true;break;
                }
            }
        }
        if(!danger)return false;
        const float distance=std::clamp(std::max(f.turnRadius,f.speed*look),45.f,260.f);
        const auto forward=f.pose.columns[2].xyz;
        const V3 right={forward.z,0,-forward.x};
        for(float side:{1.f,-1.f,0.f}){
            auto q=origin+forward*distance+right*(.65f*distance*side);
            if(!inside(q))continue;
            clearance_=std::max(45.f,clearance*2);
            q.y=std::max(height+clearance,ground(q)+clearance_);
            goal_=q;return true;
        }
        return false;
    }
    bool patrol(const AiLiveInformation& own){
        auto* order=bot_.waypoints.get();
        if(bot_.orders().hasDirectedOrder()||!bot_.classifiedVision.enemies.empty()||
           (order&&order->id()!=8&&!order->completed()))return false;
        if(auto* group=dynamic_cast<AiMoveToWaypoints*>(order);group&&group->hasFlag())return false;
        const auto& pose=own.transformation();
        const auto origin=pose.columns[3].xyz;
        if(!inside(origin))return false;
        const auto& settings=vehicle_.mobile().property(own.handle);
        if(!flight_){
            const int type=settings.vehicleNumber;
            if(type<0||!navigation_.hasVehicle(size_t(type))||!navigation_.isVehicleUsed(type))return false;
        }
        const float yaw=std::atan2(float(pose.columns[2].x),float(pose.columns[2].z));
        const float stride=flight_?std::clamp(3.f*settings.turnRadius,120.f,450.f):
                                    std::clamp(2.5f*settings.turnRadius,24.f,75.f);
        for(unsigned i=0;i<10;++i){
            const float angle=yaw+((leg_+bot_.id()+i)%2?-1.f:1.f)*(.55f+.56f*float(i/2));
            auto p=origin+V3{std::sin(angle)*stride,0,std::cos(angle)*stride};
            if(!inside(p))continue;
            if(!flight_){
                if(!navigation_.isValidPosition(settings.vehicleNumber,{p.x,p.z}))continue;
                const auto v=navigation_.localVehicle(settings.vehicleNumber);
                if(!originalAiMapTrace(v.map->level(v.minimumLevel),{origin.x,origin.z},{p.x,p.z}))continue;
            }
            clearance_=flight_?65.f:25.f;
            p.y=ground(p)+clearance_;goal_=p;return true;
        }
        return false;
    }
    std::shared_ptr<AiPlanStatement> createPlan(AiBotPlanState& state)override{
        if(!state.invalid&&state.plan&&state.plan->behaviorId==definition.id&&!changed)return state.plan;
        ++leg_;state.plan.reset();state.invalid=true;bot_.clearScriptContext();
        if(flight_)return originalAiPlanePoint(*flight_,goal_,clearance_,avoidance_?12.f:32.f,definition.id);
        AiMoveToWaypoints wp(6.f,2,std::vector<V3>{goal_},-1);
        AiGotoWaypointState move{true,true,urgency};
        return originalAiGotoWaypoint2dPlan(move,wp,definition.id,state,drive_);
    }
public:
    MobilePatrol(const AiBehaviorDeclaration& d,AiBotMainOwner& bot,AiServerSoldierWorld& world,
            AiServerVehiclePositions& v,const AiPathfindingSetup& navigation,const Terrain& terrain,
            AiGotoWaypointPlanServices drive,std::optional<AiPlaneMotionServices> flight)
        :AiDecisionBehavior(d),bot_(bot),world_(world),vehicle_(v),navigation_(navigation),terrain_(terrain),
         drive_(std::move(drive)),flight_(std::move(flight)),avoidance_(d.urgencyGenerator=="BBAvoid"){}
    void calculate(bool full,float weight)override{
        changed=false;
        if(!full)return;
        auto* info=world_.information().lookup(bot_.currentEquipment);
        bool ready=false;
        const auto now=world_.time();
        const auto previous=goal_;
        if(info&&info->object&&vehicle_.owns(*info->object)&&vehicle_.mobile().hasInformation(*info)){
            if(avoidance_){
                if(auto frame=flight_->current())ready=airHazard(*info,*frame);
            }else{
                const auto* wp=bot_.waypoints.get();
                const bool waiting=!wp||wp->id()==8||wp->completed();
                if(waiting&&active_&&now<expires_&&bot_.classifiedVision.enemies.empty()&&
                   !bot_.orders().hasDirectedOrder()&&simd_length_squared(info->object->worldPosition()-goal_)>100.f)ready=true;
                else ready=patrol(*info);
            }
        }
        changed=active_!=ready||(ready&&simd_length_squared(previous-goal_)>1600.f);
        if(ready&&changed)expires_=now+(flight_?14.:8.);
        active_=ready;urgency=ready?weight*(avoidance_?4.f:1.f):0;
    }
    void forceInitiated()override{calculate(true,1);}
    void resetGenerator()override{active_=false;expires_=0;}
    void reset()override{resetGenerator();urgency=0;activeUrgency=1e-4f;changed=true;}
};
}

std::shared_ptr<AiDecisionBehavior> originalAiServerInfantryNavigationRow(
        const AiBehaviorDeclaration& d,AiRegisteredBot& registration,AiServerSoldierWorld& soldiers,
        const AiServerVehicleResolver& vehicles,const std::optional<AiServerInfantryNavigationWorld>& environment,AiServerVehiclePositions* currentVehicle,const Terrain* terrain){
    auto& bot=registration.bot();
    auto ordered=[&bot](uint8_t id){return bot.orders().isOrderedBehavior(id);};
    auto taking=[&bot]{return bot.morale().takingOrders();};
    auto memory=[&bot]{return bot.memory().orderedFactor;};
    if(d.urgencyGenerator=="BBAvoid"&&d.planGenerator!="BBPAvoidCollision3d"){
        auto objects=std::make_shared<AvoidWorld>(soldiers,vehicles);
        AiAvoidUrgencyServices u;
        u.current=[objects,&bot]{return objects->resolve(bot.currentEquipment);};
        u.resolve=[objects,&bot](uint32_t h)->const AiAvoidInformation*{
            const auto* peer=objects->resolve(h);
            if(peer&&h!=bot.currentEquipment&&bot.movement&&peer->object){
                auto* obj=peer->object();
                if(obj&&bot.movement->drivePast(obj->root()))return nullptr;
            }
            return peer;
        };
        u.gridInformation=[objects](void* p)->const AiAvoidInformation&{return objects->gridView(p);};
        u.grid=[&soldiers](int side,bool unit)->AiInformationGrid&{
            auto* grids=soldiers.sources().grids();demand(grids,"Avoid requires the active BFEnvironment grids");
            return grids->grid(side,unit);
        };
        u.side=[&bot]{return bot.side;};u.changeTarget=[&bot]{return bot.plan.changedTarget;};
        u.isOrderedBehavior=ordered;u.isTakingOrders=taking;u.orderedMemoryFactor=memory;
        if(environment){
            auto& path=environment->pathfinding;
            u.maximumObstacleSpeed=[&path]{return path.potentialObstacleMaxSpeed();};
            if(!bot.obstacleWorld){
                AiPotentialObstacleProviders providers;
                providers.resolve=[objects,&bot](uint32_t h)->const AiObstacleInformation*{
                    const auto* obstacle=objects->obstacle(h);
                    if(obstacle&&h!=bot.currentEquipment&&bot.movement&&obstacle->object){
                        auto* obj=obstacle->object();
                        if(obj&&(bot.movement->drivePast(obj->root())||
                                 bot.movement->rollingTraffic(obj->root())))return nullptr;
                    }
                    return obstacle;
                };
                providers.roadDriver=[&bot](const AiLiveInformation& current){
                    return bot.movement&&bot.movement->followsRoad(current);
                };
                providers.side=u.side;providers.time=[&soldiers]{return soldiers.time();};
                providers.maximumAge=[&path]{return path.potentialObstacleMaxAge();};
                providers.maximumSpeed=u.maximumObstacleSpeed;providers.goal=bot.waypoints.obstacleGoal();
                bot.obstacleWorld=std::make_shared<AiPotentialObstacles>(bot,std::move(providers));
            }
            u.addPotentialObstacle=[&bot](uint32_t h){bot.obstacleWorld->add(h);};
        }
        AiInfantryAvoidPlanServices p;
        p.current=u.current;p.resolve=u.resolve;p.clearContext=[&bot]{bot.clearScriptContext();};
        if(bot.movement&&environment)bot.movement->bindAvoid(p,environment->pathfinding);
        if(currentVehicle)return originalAiVehicleAvoidBehavior(d,std::move(u),std::move(p));
        return originalAiInfantryAvoidBehavior(d,std::move(u),std::move(p));
    }
    auto planeMotion=[&]{
        demand(currentVehicle&&terrain,"Aircraft requires its occupied station and level terrain");
        return originalAiServerPlaneMotion(bot,soldiers,*currentVehicle,*terrain);
    };
    if(d.planGenerator=="BBPIdle3d")return originalAiPlaneIdleBehavior(d,planeMotion(),[&bot]{bot.clearScriptContext();});
    const bool patrol=d.urgencyGenerator=="BBRoam"||d.planGenerator=="BBPAvoidCollision3d";
    demand(d.urgencyGenerator=="BBMoveTo"||patrol,"Unknown infantry navigation row");
    auto u=moveServices(bot,soldiers,currentVehicle,environment);
    AiGotoWaypointPlanServices p;p.information=u.information;p.clearContext=[&bot]{bot.clearScriptContext();};
    if(bot.movement)bot.movement->bind(p,currentVehicle);
    if(currentVehicle){
        p.controlProperty=[currentVehicle](const AiLiveInformation& i)->const AiControlProperty&{
            return currentVehicle->control(*i.object).property(i.handle);};
        p.physicalRadius=[currentVehicle](const AiLiveInformation& i){return currentVehicle->physical(*i.object).radius(i.handle);};
        p.mobileMaximumSpeed=[currentVehicle](const AiLiveInformation& i){return currentVehicle->mobile().maximumSpeed(i.handle);};
        if(patrol){
            demand(environment&&terrain,"Patrol needs a live navigation map");
            std::optional<AiPlaneMotionServices> flight;
            if(d.planGenerator!="BBPRoam2d")flight=planeMotion();
            return std::make_shared<MobilePatrol>(d,bot,soldiers,*currentVehicle,
                environment->pathfinding,*terrain,std::move(p),std::move(flight));
        }
        if(d.planGenerator=="BBPGotoWaypoint3d"){
            auto flight=planeMotion();
            p.createPlanePoint=[flight](V3 target,float height,float radius,int behavior){
                return originalAiPlanePoint(flight,target,height,radius,behavior);
            };
        }
        return originalAiVehicleGotoBehavior(d,bot.waypoints,std::move(u),std::move(p));
    }
    p.controlProperty=[&soldiers](const AiLiveInformation& i)->const AiControlProperty&{
        return soldiers.primary().control(*i.object).property(i.handle);};
    p.physicalRadius=[&soldiers](const AiLiveInformation& i){return soldiers.primary().physical(*i.object).radius(i.handle);};
    p.mobileMaximumSpeed=[&soldiers](const AiLiveInformation& i){return soldiers.primary().mobile(*i.object).maximumSpeed(i.handle);};
    return originalAiInfantryGotoBehavior(d,bot.waypoints,std::move(u),std::move(p));
}
std::shared_ptr<AiDecisionBehavior> AiServerSpawnBehaviorCatalog::onFootScout(
        const AiBehaviorDeclaration& d,AiRegisteredBot& registered,AiServerSoldierWorld& world,AiScoutDummyWorld& dummy,AiFireTargetServices perception){
    demand(infantryFire&&navigation_&&camera_.selectedCamera,"Scout requires the original infantry perception, navigation and camera owners");
    auto& bot=registered.bot();auto& player=registered.lifecycle().player();
    auto& root=player.soldier()->state().object;
    perception.time=[&world]{return world.time();};
    AiInfantryScoutPlanServices plan;
    plan.look.information=&world.information();plan.look.control=&world.primary().control(root);
    plan.look.currentHandle=[&bot]{return bot.currentEquipment;};
    plan.look.playerCamera=[this,&bot]()->std::optional<M4>{return bot.player().getCameraTransformation(camera_);};
    plan.clearContext=[&bot]{bot.clearScriptContext();};plan.sharedUniform=navigation_->sharedUniform;
    auto& movement=plan.pose.movement;
    movement.information=[&world,&bot]{return world.information().lookup(bot.currentEquipment);};
    movement.time=perception.time;movement.waterLevel=perception.waterHeight;movement.terrainHeight=perception.terrainHeight;
    movement.controlLevel=[this,&bot]{
        const auto* roster=actorMain_->strategicRoster(bot.side);demand(roster,"Scout pose requires the bot's strategic side");
        const auto* info=roster->info(bot.id());
        auto* area=info?navigation_->areas.areaById(info->presentObject):nullptr;
        return area?area->control(bot.side):0.f;
    };
    movement.attackerStrength=[&bot]{return bot.incomingFire.attackerStrength();};
    movement.requestSoldierPose=[&bot](unsigned pose){bot.requestedPose.requested=int(pose);};
    plan.pose.currentPose=[&player](const AiLiveInformation& info){
        auto* actor=player.soldier();demand(actor&&info.object==&actor->state().object,"Scout pose lost its current soldier");
        return int(originalAiObjectSoldierPose(true,int(actor->pose())));
    };
    return originalAiInfantryScoutDecision(d,dummy,bot.id(),{bot.plan,bot.field38,bot.sense.directions,bot.hearing,bot.incomingFire},
        perception,world.primary().mobile(root),std::move(plan));
}

}
