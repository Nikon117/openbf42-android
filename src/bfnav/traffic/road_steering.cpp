// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include <algorithm>
#include <cmath>
#include "ai_server_bot_movement.hpp"

namespace bf {
using namespace tactics;
void AiTeamTactics::Impl::maneuver(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info){
    if(t.road<0||bot.plan.locked||bot.orders().hasDirectedOrder()||now-t.born<12)return;
    const auto& car=traffic.at(size_t(t.road));
    if(!car.advancing&&!car.reversing)return;
    if(bot.lod>0&&car.confined())bot.movement->markConfined(car.key);
    const auto* op=behavior(bot);
    if(!op||(op->urgencyGenerator!="BBMoveTo"&&op->urgencyGenerator!="BBIdle"&&
             op->urgencyGenerator!="BBScout"))return;
    const auto shape=bot.movement->driving(info);
    if(!shape)return;
    const int type=orders.ground.mobileSearchType(info);
    if(type<0||!navigation.hasVehicle(size_t(type))||!navigation.isVehicleUsed(type))return;
    const auto forward=car.forward,side=car.right(),pos=car.position;
    const auto& conflict=roadConflicts.at(size_t(t.road));
    if(car.advancing&&op->urgencyGenerator=="BBIdle"&&!t.contact&&now-t.moved>=75&&now>=t.driveNext){
        const auto* order=bot.waypoints.get();
        if(order&&!order->error()&&!bot.input.test(8)&&!bot.input.test(23)){
            bot.decisions().reviewGroundRoute();
            bot.invalidatePending=true;t.drivePhase=0;t.driveNext=now+90;
        }
    }
    if(bot.lod>0&&bot.activeCache==0&&op->urgencyGenerator=="BBMoveTo"&&!car.walls.edges.empty()){
        const auto& route=bot.paths.at(bot.activePath);
        if(route.phase!=AiBotPathPhase::Failed&&!route.local.empty()){
            const auto& target=route.local[std::min(route.local.size()-1,size_t(std::max(0,route.advanceOffset)))];
            if(car.nearRoadContact(V3{float(target.x)-pos.x,0,float(target.z)-pos.z}))
                bot.movement->holdRoadPhysics(car.key);
        }
    }
    auto clear=[&](float drive,float turn,float length,uint32_t contact=UINT32_MAX,bool laneReverse=false){
        if(probeBudget<3||(conflict.blocker&&!t.feedback.allows(now,drive,turn))||
           !roadLane(car,traffic,drive,turn,length,contact))return false;
        auto* obstacle=contactObject(contact);
        if(contact!=UINT32_MAX&&(!obstacle||!sight))return false;
        const bool smallReverse=drive<0&&length<=1.25f&&car.stalled&&car.speed()<1.6f&&
            !conflict.blocker&&contact==UINT32_MAX;
        return clearDrive(car,info,type,drive,turn,length,obstacle,laneReverse||smallReverse);
    };
    auto yield=[&]{
        const bool closing=conflict.blocker&&conflict.giveWay&&!car.reversing&&
            car.speed()>2.f&&conflict.gap<car.stoppingMargin()+1.f;
        if(car.coastingIntoWall()||conflict.spacing||closing)bot.movement->suggestBrake(*shape);
        else bot.movement->suggestDrive(*shape,0,0);
    };
    const auto decision=navTraffic.decision(car.key);
    if(decision.action!=bfnav::PassageAction::Free){
        // These probes and this decision share one immutable world sample.
        // Commit only the elected driver's cooldowns and steering.
        t.drivePhase=0;
        if(decision.action==bfnav::PassageAction::Maneuver){
            const auto& move=roadMoves.at(size_t(t.road));
            t.traffic=move.memory;
            const auto& cmd=move.command;
            if(cmd.action==TrafficCommand::Reverse)++stats.reverse;
            else if(cmd.action==TrafficCommand::Pass)++stats.passes;
            else if(cmd.action==TrafficCommand::Nudge)++stats.pushes;
            else throw std::logic_error("Traffic grant lacks an executable maneuver");
            t.feedback.start(now,pos,forward,cmd.throttle,cmd.steer);
            ++stats.queueMoves;
            if(decision.additional)++stats.parallelMoves;
            if(!conflict.blocker&&cmd.action==TrafficCommand::Nudge)++stats.slides;
            bot.movement->suggestDrive(*shape,cmd.throttle,cmd.steer,false,cmd.contact,
                reinterpret_cast<bfnav::ObjectKey>(contactObject(cmd.contact)));
        }else{
            if(t.traffic.waitingFor!=decision.blocker){
                t.traffic.waitingFor=decision.blocker;t.traffic.since=now;
                t.traffic.backUntil=t.traffic.pushUntil=t.traffic.turnUntil=0;
            }
            if(decision.action==bfnav::PassageAction::Retreat){
                t.traffic.backUntil=now+9;t.traffic.turnUntil=now+21;
                ++stats.reverse;
                t.feedback.start(now,pos,forward,-.6f,0.f);
                bot.movement->suggestDrive(*shape,-.6f,0.f);
            }else{++stats.yielding;yield();}
        }
        return;
    }
    if(car.yieldRear){
        // The driver ahead is trying to withdraw. If the rear sweep is
        // blocked there is no safe reverse; do not fill the gap by pushing.
        ++stats.yielding;yield();return;
    }
    if(conflict.spacing){
        if(t.traffic.waitingFor!=conflict.blocker->key){
            t.traffic.waitingFor=conflict.blocker->key;t.traffic.since=now;
        }
        ++stats.yielding;
        yield();
        return;
    }
    if(conflict.blocker){
        ++stats.encounters;
        if(bot.lod>0)++stats.remote;
        if(conflict.neighbours>1)++stats.multiple;
    }else if(t.traffic.waitingFor!=UINT32_MAX)++stats.cleared;
    if(car.advancing&&bot.activeCache==0&&op->urgencyGenerator=="BBMoveTo"&&
       !bot.input.test(8)&&!bot.input.test(23)&&!car.walls.edges.empty()){
        const auto& path=bot.paths.at(bot.activePath);
        if(path.phase!=AiBotPathPhase::Failed&&!path.local.empty()){
            const size_t n=std::min(path.local.size()-1,size_t(std::max(0,path.advanceOffset)));
            const auto& node=path.local[n];
            const V3 leg{float(node.x)-pos.x,0,float(node.z)-pos.z};
            // Enter the interior of an authored pixel instead of
            // targeting the boundary between passable and blocked cells.
            const auto local=navigation.localVehicle(type);
            const float step=float(1u<<local.minimumLevel);
            const V3 rearLeg{(std::floor(float(node.x)/step)+.5f)*step-pos.x,0,
                             (std::floor(float(node.z)/step)+.5f)*step-pos.z};
            // Enter a confined destination at manoeuvring speed, with
            // enough space to respond to the next order before the end.
            const float speed=RoadHull::dot(car.velocity,forward);
            if(speed>3.f&&!conflict.blocker&&RoadHull::dot(leg,forward)>0&&
               distanceXZ(pos,t.driveGoal)<car.stoppingMargin()+car.front+1.f&&car.confined()){
                const float turn=std::clamp(car.pursuit(pos+leg).value_or(0.f),-.3f,.3f);
                bot.movement->holdRoadPhysics(car.key);
                bot.movement->suggestDrive(*shape,speed>4.f?-.85f:0.f,turn);
                return;
            }
            if(auto wheel=car.reverseLane(rearLeg)){
                // Keep the ordered route, choosing the wheel command
                // again on every sample so a new rear obstacle can stop us.
                bot.movement->holdRoadPhysics(car.key);
                const float distance=std::clamp(-speed*.65f,1.8f,3.5f);
                float turn=speed>.35f?0.f:*wheel;
                bool open=clear(-1,turn,distance,UINT32_MAX,true);
                if(!open&&std::fabs(turn)>.04f){
                    turn=0.f;open=clear(-1,turn,distance,UINT32_MAX,true);
                }
                if(open||!conflict.blocker){
                    t.drivePhase=0;t.turn={};t.driveNext=now+15;
                    t.traffic.backUntil=t.traffic.turnUntil=0;
                    if(open)++stats.reverse;else ++stats.yielding;
                    if(!open&&probeBudget>=3&&bot.pathResource==-1&&now-t.moved>105&&now-t.driveProgress>105){
                        // A closed rear must not leave this driver permanently
                        // latched to the same leg. Replan for the same order.
                        bot.paths[0].reset();bot.invalidatePending=true;
                        t.driveProgress=now;t.driveOrigin=pos;
                        ++t.driveAttempts;++stats.replans;
                    }
                    if(open)bot.movement->suggestDrive(*shape,car.reversePower(),turn);
                    else bot.movement->suggestBrake(*shape);
                    return;
                }
            }
        }
    }
    // Normal moving traffic can steer, brake or reverse. Contact with
    // a friendly vehicle requires an explicit group grant above.
    const auto command=negotiateTraffic(car,conflict,t.traffic,now,clear,false);
    if(command.action!=TrafficCommand::Free){
        t.drivePhase=0;
        if(command.action==TrafficCommand::Reverse)++stats.reverse;
        if(command.action==TrafficCommand::Pass)++stats.passes;
        if(command.action==TrafficCommand::Brake){
            ++stats.yielding;
            yield();
            return;
        }
        if(command.action==TrafficCommand::Nudge)++stats.pushes;
        bot.movement->suggestDrive(*shape,command.throttle,command.steer,false,command.contact,
            reinterpret_cast<bfnav::ObjectKey>(contactObject(command.contact)));
        return;
    }
    if(conflict.blocker||!car.advancing)return;
    if(car.stalled&&car.speed()<1.f&&op->urgencyGenerator=="BBMoveTo"&&
       !bot.input.test(8)&&!bot.input.test(23)&&!t.contact&&navSnapshot){
        // A side or rear corner can stop a full-lock turn even when there
        // is no vehicle across the forward lane. First pull the hull
        // straight out of the interlock. Never ignore the other body.
        const auto* peer=bot.movement->lowSpeedObstacle();
        const auto* body=peer?navSnapshot->find(car.snapshotKey):nullptr;
        if(body&&peer&&!body->sameVehicle(*peer)){
            const auto delta=peer->centre-body->centre;
            const float along=RoadHull::dot(delta,forward);
            const float lateral=RoadHull::dot(delta,side);
            const float direction=along>.2f?-1.f:1.f;
            const float away=lateral>0?-1.f:1.f;
            auto moving=*body;
            moving.team=car.team;moving.advancing=direction>0&&!car.reversing;
            const bool parked=!peer->occupied;
            for(float steering:{parked?direction*away*.48f:0.f,parked?0.f:direction*away*.24f}){
                if(!t.feedback.allows(now,direction,steering))continue;
                const float distance=direction>0?1.8f:reverseRoom(car,traffic,steering);
                if(distance<=0||!clear(direction,steering,distance))continue;
                const auto plan=bfnav::forecast(direction,steering,
                    RoadHull::dot(car.velocity,forward),car.turnRadius);
                const auto hit=navSnapshot->vehicleRisk(moving,plan.speed,plan.yaw,plan.horizon,plan.margin);
                if(hit&&hit->time<=plan.brakeAt)continue;
                t.feedback.start(now,pos,forward,direction,steering);
                t.turn.release(now);t.drivePhase=0;
                if(direction<0)++stats.reverse;
                ++stats.disengaged;
                const float power=std::min(.64f,.22f+.34f*distance);
                bot.movement->suggestDrive(*shape,power*direction,steering);
                return;
            }
        }
    }
    if(op->urgencyGenerator=="BBMoveTo"&&bot.activeCache==0&&
       !bot.input.test(8)&&!bot.input.test(23)&&!t.drivePhase&&!t.contact){
        const auto& route=bot.paths.at(bot.activePath);
        if(route.phase!=AiBotPathPhase::Failed&&!route.local.empty()){
            const auto last=std::min(route.local.size()-1,size_t(std::max(0,route.advanceOffset)));
            const auto& wp=route.local[last];
            const V3 toward={float(wp.x)-pos.x,0,float(wp.z)-pos.z};
            if(std::hypot(toward.x,toward.z)>std::max(2.f,.8f*car.front)){
                // A newly projected starting point can be aft of a
                // perfectly good forward leg. Check the existing queue
                // before committing the driver to a multi-point turn.
                if(RoadHull::dot(toward,forward)<0&&car.speed()<3.5f&&bot.pathResource==-1&&
                   !bot.obstaclesChanged&&!bot.smoothing.bypassState&&now>=t.turn.next){
                    const auto map=navigation.localVehicle(type);
                    float steer=0;
                    const auto admit=[&](V3 target){
                        const auto turn=car.pursuit(target);
                        if(!turn)return false;
                        const V3 path=target-pos;
                        const float span=std::hypot(path.x,path.z);
                        if(car.walls.blocked(pos,path/span,car.halfWidth,0,span))return false;
                        steer=*turn;
                        return clear(1,steer,std::min(3.5f,span));
                    };
                    if(rejoinLane(bot.paths[0],pos,forward,car.halfWidth,map.map->level(map.minimumLevel),
                           map.map->level(navigation.vehicleSettings(type).smoothingLevel),bot.restrictions,.72f,admit)){
                        t.turn.release(now);t.rejoinPending=false;t.driveNext=now+15;
                        bot.movement->suggestDrive(*shape,.75f,steer);
                        return;
                    }
                }
                auto assist=t.turn.turn(car,toward,t.driveGoal,now,clear);
                if(assist.action==TrafficCommand::Free)
                    assist=avoidWall(car,bot.input.get(shape->steer),toward,clear);
                if(assist.action!=TrafficCommand::Free){
                    if(assist.action==TrafficCommand::Reverse)++stats.reverse;
                    if(assist.action==TrafficCommand::Brake)++stats.yielding;
                    bot.movement->suggestDrive(*shape,assist.throttle,assist.steer);
                    return;
                }
            }
        }
    }
    if(op->urgencyGenerator!="BBMoveTo"){
        // Traffic negotiations above are valid for a stationary driver,
        // too. Beyond them an idle or scouting bot has no path to follow.
        // Let the original planner pick up its outstanding waypoint.
        if(!t.contact&&now-t.moved>=75&&now>=t.driveNext){
            t.drivePhase=0;t.driveNext=now+90;
            bot.invalidatePending=true;
        }
        return;
    }
    if(t.rejoinPending&&bot.activeCache==0&&!t.contact&&bot.pathResource==-1){
        const auto local=navigation.localVehicle(type);
        const auto joined=rejoinLane(bot.paths[0],pos,forward,car.halfWidth,local.map->level(local.minimumLevel),
            local.map->level(navigation.vehicleSettings(type).smoothingLevel),bot.restrictions);
        if(!joined){
            bot.paths[0].reset();bot.invalidatePending=true;
            ++stats.replans;
        }
        t.rejoinPending=false;t.drivePhase=0;t.driveProgress=now;t.driveNext=now+18;
        t.turn={};t.traffic={};
        return;
    }
    // A pedestrian or hostile vehicle can slow the hull through real
    // contact. Do not turn that event into a generic reverse/replan.
    // Retain the road controller's direction and all collision responses.
    if(navSnapshot&&!car.reversing&&car.speed()<2.5f&&now-t.moved>=24&&
       op->urgencyGenerator=="BBMoveTo"&&bot.input.get(shape->throttle)>.1f&&
       !bot.input.test(8)&&!bot.input.test(23)){
        const auto* hull=navSnapshot->find(reinterpret_cast<bfnav::ObjectKey>(info.object));
        if(hull){
            const auto hit=navSnapshot->sweep(*hull,forward*2.5f,.45f,.08f);
            const auto* peer=hit?navSnapshot->find(hit->key):nullptr;
            if(peer&&bfnav::drivePast(car.team,peer->team,peer->foot,peer->mobileVehicle)&&
               RoadHull::dot(peer->centre-hull->centre,forward)>0){
                const float turn=bot.input.get(shape->steer);
                if(clear(1,turn,2.f)){
                    t.drivePhase=0;
                    bot.movement->suggestDrive(*shape,1.f,turn);
                    return;
                }
            }
        }
    }
    guide(bot,info,t);
    if(now<t.driveNext)return;
    V3 goal;
    auto* wp=bot.waypoints.get();
    if(!wp||!wp->goalPoint(goal))return;
    // Keep the original planner and advance offset. A tank can scrub
    // both tracks by repeatedly applying full lock at low speed. Pursue
    // a nearby point on the same leg before resorting to a three-point turn.
    const auto stalledFor=now-t.moved;
    // A mesh can suggest a different approach to the same active gate.
    // Keep the traffic grant, actual steering arc and all live collision
    // checks authoritative. Failed attempts must reach normal recovery.
    if(!conflict.blocker&&!car.reversing&&!t.drivePhase&&!car.awaitingRoute&&
       (stalledFor>=30||car.oscillating)&&car.speed()<2.2f&&op->urgencyGenerator=="BBMoveTo"&&
       meshRoutes&&probeBudget>=6){
        auto& record=meshOrders[bot.id()];
        const float look=std::clamp(car.front+car.rear+car.turnRadius*.45f,5.f,14.f);
        if((!record.used||now-record.requested<48)&&t.feedback.allows(now,1,0)){
            if(auto point=meshStep(t,bot,type,look)){
                auto steering=car.pursuit(*point);
                if(steering&&t.feedback.allows(now,1,*steering)&&clear(1,*steering,2.75f)){
                    bot.movement->suggestDrive(*shape,1.f,*steering);
                    bot.movement->bindMeshCorrection(bot.waypoints.revision(),goal,record.gate);
                    countMeshStep(bot.id(),true);
                    return;
                }
            }
        }
    }
    if(!t.drivePhase&&stalledFor>=30&&stalledFor<99&&car.speed()<2.2f&&
       bot.activeCache==0&&!car.reversing&&!t.contact&&op->urgencyGenerator=="BBMoveTo"){
        const auto& path=bot.paths.at(bot.activePath);
        if(path.phase!=AiBotPathPhase::Failed&&!path.local.empty()){
            const auto last=std::min(path.local.size()-1,size_t(std::max(path.advanceOffset,0)));
            const float look=std::clamp(car.front+car.rear+shape->radius*.6f,5.f,15.f);
            auto aim=pos;
            for(size_t n=0;n<=last;++n){
                const auto& point=path.local[n];
                aim=V3{float(point.x),pos.y,float(point.z)};
                if(distanceXZ(pos,aim)>=look)break;
            }
            if(auto turn=car.pursuit(aim)){
                for(float steering:{*turn,*turn*.35f}){
                    if(clear(1,steering,2.75f)){
                        bot.movement->suggestDrive(*shape,1.f,steering);
                        return;
                    }
                    if(std::fabs(*turn)<.12f)break;
                }
            }
        }
    }
    if(!t.drivePhase&&bot.activeCache==0&&bot.pathResource==-1&&t.driveProgress&&now-t.driveProgress>225&&
       now-t.moved>60&&op->urgencyGenerator=="BBMoveTo"){
        // Retry a stalled path from this hull's actual pose. Keep the
        // strategic destination and leave all other path owners untouched.
        bot.paths[0].reset();
        bot.invalidatePending=true;
        t.driveProgress=now;t.bestDistance=distanceXZ(pos,goal);
        ++stats.replans;
        return;
    }
    if(!t.drivePhase&&bot.pathResource!=-1&&bot.activeCache==0&&
       bot.paths[0].local.size()<=1&&now-t.moved<150)return;
    if(!t.drivePhase&&(now-t.moved<54||car.speed()>1.5f||
       (shape->awake&&std::fabs(bot.input.get(shape->throttle))<.4f&&now-t.moved<120)))return;
    auto finish=[&](){
        if(t.drivePhase)bot.movement->suggestDrive(*shape,0,0);
        t.drivePhase=0;t.driveNext=now+54+6*(bot.id()%4);bot.invalidatePending=true;
    };
    if(!t.drivePhase){
        if(shape->speed>1.f||probeBudget<15)return;
        V3 toward=goal-pos;
        const auto& route=bot.paths.at(bot.activePath);
        if(bot.activeCache==0&&route.phase!=AiBotPathPhase::Failed&&route.local.size()>1){
            const size_t step=std::min(route.local.size()-1,size_t(std::max(1,route.advanceOffset)));
            const auto& turn=route.local[step];
            toward=V3{float(turn.x)-pos.x,0,float(turn.z)-pos.z};
        }
        int sign=toward.x*side.x+toward.z*side.z<0?-1:1;
        if(t.driveAttempts&&distanceXZ(t.driveOrigin,pos)<10)sign=-t.driveTurn;
        if(!clear(1,.7f*sign,5)&&clear(1,-.7f*sign,5))sign=-sign;
        t.driveTurn=sign;t.driveOrigin=pos;++t.driveAttempts;
        // First steer out on an open flank. Back up only when the
        // normal forward arc is obstructed and the rear is clear.
        const bool reverse=(!clear(1,0,4)||t.driveAttempts>1)&&
            (clear(-1,0,4)||(car.stalled&&clear(-1,0,1.25f)));
        t.drivePhase=reverse?1:2;t.driveSince=now;
        if(t.drivePhase==1)++stats.reverse;
    }
    if(probeBudget<3){bot.movement->suggestDrive(*shape,0,0);return;}
    if(t.drivePhase==1){
        const float rolled=distanceXZ(pos,t.driveOrigin);
        if(now-t.driveSince<40&&rolled<3.8f){
            if(clear(-1,0,3.f)){
                bot.movement->suggestDrive(*shape,-.85f,0);return;
            }
            // A long chassis can have enough room to disengage a corner
            // without space for a full reverse leg. Recheck every packet.
            if(car.stalled&&car.speed()<1.6f&&rolled<1.2f&&clear(-1,0,1.25f)){
                bot.movement->suggestDrive(*shape,-.5f,0);return;
            }
        }
        t.drivePhase=2;t.driveSince=now;
    }
    if(now-t.driveSince>60||distanceXZ(t.driveOrigin,pos)>8||shape->speed>6){finish();return;}
    const float steer=now-t.driveSince<24?.9f:.32f;
    if(!clear(1,steer*t.driveTurn,4.f)){
        if(now-t.driveSince>10||!clear(1,-steer*t.driveTurn,4.f)){finish();return;}
        t.driveTurn=-t.driveTurn;
    }
    bot.movement->suggestDrive(*shape,1.f,t.driveTurn*steer);
}
}
