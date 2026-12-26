// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/infantry/walking.hpp"
#include "bfnav/routing/local_repair.hpp"
#include "bfnav/routing/bfnav_surface.hpp"
#include "bfnav/traffic/bfnav_traffic.hpp"
#include "bfnav/traffic/drive_forecast.hpp"
#include "bfnav/aviation/flight.hpp"
#include "bfnav/naval/marine.hpp"
#include "ai_path_geometry.hpp"
#include "bfnav/traffic/ai_road_traffic.hpp"
#include "ai_full_boat.hpp"
#include "binary.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <random>
#include <set>

namespace {
using namespace bf;using namespace bf::bfnav;
Body body(uintptr_t key,float x,float z,float y=0){Body b;b.key=key;b.generation=uint32_t(key);b.centre={x,y,z};b.foot=true;return b;}
Body hull(uintptr_t key,float x,float z,float y=0){auto b=body(key,x,z,y);b.foot=false;b.halfWidth=1.5f;b.halfLength=2.2f;b.halfHeight=1.2f;return b;}
void supportAndCover(){
    auto own=body(1,32,40);own.team=1;
    auto friendA=body(2,33,38);friendA.team=1;
    friendA.velocity={0,0,3};friendA.cooperative=friendA.wounded=true;
    auto friendB=body(3,36,40);friendB.team=1;
    auto enemy=body(4,34,40);enemy.team=2;enemy.wounded=true;
    auto above=body(5,32,40,7);above.team=1;
    auto driver=hull(6,36,57);driver.team=1;
    driver.cooperative=driver.mobileVehicle=driver.settled=driver.occupied=true;
    auto cargo=driver;cargo.key=7;cargo.assembly=driver.key;
    const auto summary=Snapshot({own,friendA,friendB,enemy,above,driver,cargo}).support(
        own.key,own.centre,1,{0,0,12});
    demand(summary.soldiers==2&&summary.advancing==1&&summary.injured==1&&
           summary.drivers==1&&summary.queued==1,
           "Friendly count included another floor, an opponent, self or carried cargo");
    Scene scene;Collider low;
    low.low={4,0,7};low.high={12,1.0f,7};
    low.triangles={{{4,0,7},{12,0,7},{12,1,7}},{{4,0,7},{12,1,7},{4,1,7}}};
    scene.colliders.push_back(low);
    SurfaceNav nav(scene,32,[](float,float){return SurfaceNav::Ground{0,1,-1};});
    auto front=nav.screening({8,0,5},{8,1.5f,25});
    auto back=nav.screening({8,0,5},{8,1.5f,1});
    auto upper=nav.screening({8,4,5},{8,5.5f,25});
    demand(front.low&&!front.standing&&!back.low&&!upper.low,"Local cover crossed a floor or direction");
    SurfaceNav crest(scene,32,[](float,float z){return SurfaceNav::Ground{z>6?2.f:0.f,1,-1};});
    demand(crest.screening({8,0,5},{8,1.5f,25}).standing,"Terrain crest was ignored");
}
void dynamicSweep(){
    {
        auto parked=hull(44,3,-1);
        parked.mobileVehicle=parked.occupied=true;parked.team=1;
        LowSpeedStop stopped;
        const Snapshot batch({parked});
        stopped.observe(parked,0);
        demand(!stopped.obstacle(batch,0,1),"Transient brake turned into a maneuver");
        stopped.observe(parked,.2);stopped.observe(parked,.4);
        demand(stopped.obstacle(batch,.41,1)&&!stopped.obstacle(batch,.41,2)&&
               !stopped.obstacle(batch,.9,1),"Contact lifetime or team changed");
        auto fresh=parked;fresh.generation++;
        demand(!stopped.obstacle(Snapshot({fresh}),.41,1)&&!stopped.obstacle(Snapshot({}),.41,1),
               "Recycled or destroyed vehicle retained a contact");
        auto empty=parked;empty.team=0;empty.occupied=false;empty.settled=true;
        empty.generation=UINT32_MAX;
        stopped.observe(empty,1.0);stopped.observe(empty,1.2);stopped.observe(empty,1.4);
        demand(stopped.obstacle(Snapshot({empty}),1.41,1),"Missed a parked hull without an AI handle");
        auto moved=empty;moved.centre.z+=1;
        auto boarded=empty;boarded.occupied=true;boarded.team=1;
        auto hostile=empty;hostile.team=2;
        auto moving=empty;moving.velocity.x=1;
        auto attached=empty;attached.assembly=555;
        for(auto blocked:{moved,boarded,hostile,moving,attached})
            demand(!stopped.obstacle(Snapshot({blocked}),1.41,1),"An invalid parking observation was reused");
        const auto forward=forecast(1,.6f,0,5),back=forecast(-1,.6f,0,5);
        demand(forward.speed==1.5f&&back.speed==-1.5f&&forward.yaw==-back.yaw&&
               forward.brakeAt==back.brakeAt,"Planner and first packet disagree on reverse arc");
    }
    {
        std::vector<Body> army;
        for(unsigned i=0;i<512;++i){
            auto b=hull(i+1,5.f*(float(i%32)-16),4.f*(float(i/32)-8));
            b.team=i%3?1:2;b.occupied=i%5;b.mobileVehicle=i%7;b.air=i%11==0;
            b.naval=i%13==0;b.assembly=i%17?b.key:42;army.push_back(b);
        }
        const Snapshot fleet(army);
        for(int side:{1,2})for(unsigned limit:{9u,512u}){
            unsigned expected=0;
            for(const auto& b:army)
                if(b.team==side&&b.occupied&&b.mobileVehicle&&!b.air&&!b.naval&&b.assembly==b.key&&
                   simd_length_squared(b.centre)<42.f*42.f)++expected;
            demand(fleet.friendlyDrivers(V3{},side,42.f,limit)==std::min(limit,expected),
                   "Snapshot driver query counted cargo, hostile or unoccupied vehicles");
        }
    }
    auto a=body(1,0,0);auto b=body(2,0,4);b.velocity={0,0,-2};
    Snapshot world({a,b});auto hit=world.sweep(a,V3{0,0,4},1.f);
    demand(hit&&hit->key==2&&hit->time>0&&hit->time<1,"Head-on closing motion missed");
    b=body(2,-5,4);b.velocity={10,0,0};
    demand(Snapshot({a,b}).sweep(a,V3{0,0,8},1.f).has_value(),"Crossing motion tunneled");
    b=body(2,0,4);b.velocity={0,0,-4};
    const Snapshot aged({a,b});
    const auto early=aged.sweep(a,V3{},.8f,.12f,0);
    const auto late=aged.sweep(a,V3{},.8f,.12f,.2f);
    demand(late&&(!early||late->time<early->time),"Snapshot age not applied to crossing prediction");
    b=body(2,0,4,7);b.velocity={0,0,-2};
    demand(!Snapshot({a,b}).sweep(a,V3{0,0,5},1.f),"Different floors blocked one another");
    b=body(2,0,.65f);Snapshot overlap({a,b});
    demand(!overlap.sweep(a,V3{0,0,-2},1.f),"Initially touching body cannot separate");
    demand(overlap.sweep(a,V3{0,0,2},1.f).has_value(),"Initial overlap allowed crossing through peer");
    b=hull(2,0,6);b.settled=true;
    Snapshot parked({a,b});
    demand(parked.sweep(a,V3{0,0,8},1.f,.12f,0,true).has_value(),"Stable hull not in local overlay");
    demand(!Snapshot({a}).sweep(a,V3{0,0,8},1.f),"Vanished body still blocks route");
    auto huge=hull(3,0,70);huge.halfLength=70;huge.halfWidth=30;
    demand(Snapshot({a,huge}).sweep(a,V3{0,0,8},1.f).has_value(),"Oversized broadphase body dropped");
}
void digitalFoot(){
    auto a=body(1,0,0);auto b=body(2,0,2);auto clear=[](V3){return true;};
    unsigned probes=0;auto unchanged=footCommand(Snapshot({a}),a,1,0,4,1,[&](V3){++probes;return true;});
    demand(!unchanged.changed&&!probes,"Clear preferred command changed or probed geometry");
    const Snapshot world({a,b});auto pass=footCommand(world,a,1,0,4,1,clear);
    demand(pass.changed&&pass.strafe>0,"Did not try a clear right-hand sidestep");
    auto stop=footCommand(world,a,1,0,4,1,[](V3){return false;});
    demand(stop.changed&&stop.forward==0&&stop.strafe==0,"Chose an unverified lane");
    const auto mirror=footCommand(world,a,1,0,4,-1,clear);
    demand(mirror.changed&&mirror.strafe<0,"Side preference not deterministic");
    auto queue=body(3,0,0),front=body(4,0,1.55f);
    queue.team=front.team=1;
    queue.cooperative=front.cooperative=true;
    auto straight=[](V3 d){return std::fabs(d.x)<.01f&&d.z>0&&d.z<.7f;};
    auto step=footCommand(Snapshot({queue,front}),queue,1,0,4,1,straight);
    demand(step.forward==1&&step.strafe==0,"Stationary teammates lost a clear one-update step");
    front.cooperative=false;
    demand(footCommand(Snapshot({queue,front}),queue,1,0,4,1,straight).forward==0,
           "A player was treated as a cooperating bot");
    front.cooperative=true;front.team=2;
    demand(footCommand(Snapshot({queue,front}),queue,1,0,4,1,straight).forward==0,
           "Opposing traffic was allowed a cooperative short step");
    front.team=1;front.centre.z=1.05f;
    demand(footCommand(Snapshot({queue,front}),queue,1,0,4,1,straight).forward==0,
           "An imminent contact was allowed through the queue");
}
void arcs(){
    auto a=hull(1,0,0);auto b=hull(2,0,11);Snapshot w({a,b});
    demand(w.vehicleRisk(a,10,0,1.5f).has_value(),"Straight moving vehicle did not see stopped hull");
    demand(!w.vehicleRisk(a,10,1.4f,1.5f),"Clear turning arc rejected");
    b=hull(2,0,-7);Snapshot behind({a,b});
    demand(behind.vehicleRisk(a,-5,0,1.5f).has_value(),"Reverse swept path ignored rear obstacle");
    b=hull(2,0,10,6);demand(!Snapshot({a,b}).vehicleRisk(a,10,0,1.5f),"Vehicle on bridge stopped vehicle below");
}
void roadWalls(){
    using namespace bf::tactics;
    auto wall=[](float x,float stop,float y0,float y1){
        Collider c;
        c.low={std::min(x,stop),y0,30};c.high={std::max(x,stop),y1,30};
        c.triangles={{{x,y0,30},{stop,y0,30},{stop,y1,30}},
                     {{stop,y1,30},{x,y1,30},{x,y0,30}}};
        return c;
    };
    auto ground=[](float,float){return SurfaceNav::Ground{0,1,-2};};
    // Compare the grouped query with an unindexed scan, including a
    // parked hull appended after collecting static collision geometry.
    Scene blocks;
    for(int i=0;i<16;++i)blocks.colliders.push_back(wall(5.f+4*i,7.f+4*i,0,2));
    SurfaceNav grouped(blocks,80,ground);
    auto edges=grouped.roadWalls({36,1,30},36,.32f,1.9f);
    edges.edges.push_back({{20,0,20},{36,0,21}});
    RoadWalls flat;flat.edges=edges.edges;
    demand(flat.edges.size()>24,"Broadphase test has no indexed geometry");
    std::mt19937 rng(39);
    std::uniform_real_distribution<float> coordinate(6.f,66.f),angle(-3.15f,3.15f);
    unsigned hits=0;
    for(int i=0;i<1000;++i){
        const float yaw=angle(rng),r=i%3==0?.9f:1.f;
        const V3 origin{coordinate(rng),1,coordinate(rng)},dir{r*std::sin(yaw),0,r*std::cos(yaw)};
        const auto a=edges.first(origin,dir,1.3f,-2.f,18.f);
        const auto b=flat.first(origin,dir,1.3f,-2.f,18.f);
        demand(bool(a)==bool(b)&&edges.blocked(origin,dir,1.3f,-2.f,18.f)==bool(b)&&
               (!a||(a->side==b->side&&a->distance==b->distance)),"Grouped sweep changed a contact or side");
        hits+=bool(a);
    }
    demand(hits>50&&hits<950,"Unrepresentative collision query sample");
    for(float mirror:{-1.f,1.f}){
        Scene scene;
        scene.colliders.push_back(wall(20+mirror*6,20+mirror*.8f,0,1.25f));
        scene.colliders.push_back(wall(16,24,4,9));
        scene.colliders.push_back(wall(16,24,-6,-1));
        scene.colliders.push_back(wall(16,24,0,.18f));
        SurfaceNav nav(scene,80,ground);
        RoadHull car;
        car.forward={0,0,1};car.position={20,1,22};car.front=car.rear=2;
        car.halfWidth=1.3f;car.velocity={0,0,6};car.turnRadius=6;
        car.walls=nav.roadWalls(car.position,15,.34f,2);
        const auto contact=car.walls.first(car.position,car.forward,1.4f,0,15);
        demand(contact&&contact->side*mirror>0&&std::fabs(contact->distance-8.f)<.02f,
               "Chassis-height barrier appeared on the wrong side");
        demand(car.wallRoom(1,0,10)<7&&car.wallRoom(1,-mirror,10)>=10&&car.wallRoom(-1,0,4)>=4,
               "A protruding shoulder, overhead deck or reverse lane was misclassified");
        const auto clear=[](float,float,float,uint32_t){return true;};
        auto cmd=avoidWall(car,0,V3{0,0,28},clear);
        demand(cmd.action==TrafficCommand::Pass&&cmd.steer*mirror<0,
               "Driver turned into the occupied shoulder");
        Body driver;
        driver.key=1;driver.centre=car.position;driver.forward=car.forward;
        driver.halfWidth=car.halfWidth;driver.halfLength=car.front;
        driver.advancing=driver.mobileVehicle=true;driver.team=1;
        const auto pivot=driver.centre+driver.right()*(mirror*.35f)+driver.forward*1.2f;
        demand(std::fabs(driver.halfWidthFrom(pivot)-1.65f)<.001f,"Route clearance lost an offset shoulder");
        Body parked=driver;parked.key=2;parked.settled=true;
        parked.centre+=V3{mirror*2.f,0,10.f};
        RoadWalls obstacles;
        Snapshot({driver,parked}).parkedEdges(driver,15,obstacles);
        demand(obstacles.edges.size()==4,"Parked obstacle absent from steering");
        std::swap(obstacles,car.walls);
        cmd=avoidWall(car,0,V3{0,0,28},clear);
        demand(cmd.action==TrafficCommand::Pass&&cmd.steer*mirror<0,"Turned towards a parked hull");
        std::swap(obstacles,car.walls);
        Body queue=parked;queue.occupied=queue.cooperative=true;
        demand(driver.sharedRoadTraffic(queue)&&!driver.sharedRoadTraffic(parked)&&
               Snapshot({driver,queue}).sweep(driver,{0,0,14},1.f).has_value(),
               "Stopped convoy either disappeared or became a permanent route blocker");
        queue.forward=-queue.forward;
        demand(!driver.sharedRoadTraffic(queue),"Oncoming stopped vehicle treated as a convoy member");
        Body moving=parked;moving.settled=false;
        Body crew=parked;crew.key=3;crew.occupied=true;
        Body opponent=parked;opponent.key=4;opponent.team=2;
        Body foot=parked;foot.key=5;foot.foot=true;
        Body deck=parked;deck.key=6;deck.centre.y+=8;
        Body same=parked;same.key=7;same.assembly=driver.assembly=driver.key;
        Body touching=parked;touching.key=8;touching.centre=driver.centre;
        obstacles.edges.clear();
        Snapshot({driver,moving,crew,opponent,foot,deck,same,touching}).parkedEdges(driver,15,obstacles);
        demand(obstacles.edges.empty(),"Transient traffic, other layer or escape classified as a wall");
        car.velocity=V3{};
        demand(car.clearEvasion(1,0,5.f,car.forward),"A slow approach lost a clear stopping point");
        car.velocity=car.forward*1.6f;
        demand(!car.coastingIntoWall(),"Creeping queue received a hard brake");
        car.velocity=car.forward*-10.f;
        demand(!car.coastingIntoWall(),"Wall ahead incorrectly braked a departure in reverse");
        car.velocity=car.forward*10.f;
        demand(car.coastingIntoWall(),"Coasting into a gate did not request active braking");
        demand(!car.clearEvasion(1,0,5.f,car.forward)&&car.clearEvasion(-1,0,5.f,-car.forward),
               "Fast avoidance ended immediately before a wall or blocked the opposite lane");
        car.halfWidth=.45f;
        demand(car.wallRoom(1,0,10)>=10,"Small vehicle lost a passable gap");
        car.velocity={};car.halfWidth=1.3f;
        RoadManeuver shift;
        const auto ahead=car.position+car.forward*90.f;
        cmd=shift.turn(car,V3{mirror*.3f,0,-5.f},ahead,60,clear);
        demand(cmd.action==TrafficCommand::Reverse&&cmd.steer*mirror>0&&std::fabs(cmd.steer)<=.42f,
               "Short rear leg started a full U-turn or reversed into the wrong lane");
        cmd=shift.turn(car,V3{0,0,10.f},ahead,66,clear);
        demand(cmd.action==TrafficCommand::Free&&!shift.gear,"Rear leg outlived its projected start");
        RoadManeuver limited;
        auto shallow=[](float drive,float,float length,uint32_t contact){
            return drive<0&&length<=1.25f&&contact==UINT32_MAX;
        };
        car.stalled=true;
        auto shortLeg=limited.turn(car,V3{mirror*6,0,2},ahead,60,shallow);
        demand(shortLeg.action==TrafficCommand::Reverse&&shortLeg.steer*mirror<0&&
               shortLeg.throttle>=-.5f,"Stalled chassis missed a short verified reverse arc");
        car.stalled=false;
        RoadManeuver blocked;
        cmd=blocked.turn(car,V3{0,0,-5.f},ahead,66,[](float,float,float,uint32_t){return false;});
        demand(cmd.action!=TrafficCommand::Reverse,"Blocked rear arc accepted");
        RoadManeuver turn;
        const auto point=V3{mirror*2,0,-7};
        auto rear=[](float gear,float,float,uint32_t){return gear<0;};
        cmd=turn.turn(car,point,point,60,rear);
        demand(cmd.action==TrafficCommand::Reverse&&cmd.steer*mirror<0,"Reverse leg inverted a U-turn");
        const auto forward=[](float drive,float,float,uint32_t){return drive>0;};
        cmd=turn.turn(car,V3{-mirror*.05f,0,-7},point,78,forward);
        demand(cmd.action==TrafficCommand::Pass&&cmd.steer*mirror>0,"Crossing the rear axis flipped a U-turn");
        cmd=turn.turn(car,V3{0,0,10},point,84,forward);
        demand(cmd.action==TrafficCommand::Free&&!turn.gear,"Turn retained the wheel after alignment");
    }
}
void roadDirection(){
    {
        bf::tactics::RoadHull truck;
        truck.forward={0,0,1};truck.position={10,1,30};
        truck.halfWidth=1.25f;truck.front=3.3f;truck.rear=3.9f;truck.turnRadius=11;
        truck.walls.edges.push_back({{6.5f,0,8},{6.5f,0,44}});
        demand(!truck.confined()&&!truck.reverseLane({0,0,-6}),"One wall prevented a free turn");
        truck.walls.edges.push_back({{13.5f,0,8},{13.5f,0,44}});
        const auto a=truck.reverseLane({.35f,0,-6}),b=truck.reverseLane({-.35f,0,-6});
        demand(truck.confined()&&a&&b&&*a>0&&*a== -*b&&!truck.reverseLane({0,0,6}),
               "Narrow return route lost the reverse gear or its steering");
        demand(truck.yieldBrake(11.8f)<-.9f&&truck.yieldBrake(-3.f)>0.f&&
               truck.yieldBrake(.65f)==0&&truck.yieldBrake(0)==0&&truck.yieldBrake(-.3f)==0,
               "Yielding coasted into the turn or selected reverse at rest");
        truck.velocity=truck.forward*10.f;
        demand(truck.yieldBrake(bf::tactics::RoadHull::dot(truck.velocity,truck.forward))<0,"Coasted towards dead end while waiting for reverse");
        truck.velocity={};
        demand(truck.yieldBrake(0)==0&&truck.reversePower()<0,"Reversed into a blocked lane");
        truck.velocity=truck.forward*-3.f;
        demand(truck.yieldBrake(bf::tactics::RoadHull::dot(truck.velocity,truck.forward))>0,"Failed to stop for a new obstacle behind");
        truck.position.z=50;
        demand(!truck.reverseLane({0,0,-6}),"Reversing continued after leaving the confined lane");
    }
    for(bool win:{false,true}){
        bf::tactics::RoadBatchTiming cost;
        unsigned poolRuns=0;
        for(unsigned i=1;i<=10;++i){
            const bool parallel=cost.choose(i*6);poolRuns+=parallel;
            cost.observe(i*6,i==2?5000.f:(parallel==win?100.f:200.f));
        }
        demand(poolRuns==5&&!cost.sampling()&&cost.choose(120)==win,
               "Road scheduling ignored measured cost or a single outlier dominated");
        demand(!cost.choose(2100)&&cost.sampling(),"Road scheduling never retested device load");
    }
    demand(groundVehicleYaw(0,-1)>3.14f&&groundVehicleYaw(-0.f,-1)==groundVehicleYaw(0,-1)&&
           groundVehicleYaw(1,0)>1.56f&&groundVehicleYaw(-1,0)<-1.56f&&
           groundVehicleYaw(0,1)==0,"Distant driver snapped through a rear or mirrored turn");
    bf::tactics::RoadHull van;van.position={20,1,20};van.front=3;van.rear=4;van.halfWidth=1;
    van.forward={0,0,1};van.walls.edges.push_back({{22,0,16},{22,0,17}});
    demand(van.nearRoadContact({10,0,0})&&!van.nearRoadContact({0,0,10})&&
           !van.nearRoadContact({0,0,0}),"Distant turn failed to include the rear overhang");
    using tactics::passingSide;
    tactics::RoadProgress loop,bend,order;
    int retried=0;
    for(int i=0;i<=64;++i){
        const float a=i*.16f;
        const V3 p={6.f*std::sin(a),0,6.f*std::cos(a)},f={std::cos(a),0,-std::sin(a)};
        const unsigned now=6*(i+1);
        if(loop.observe(now,p,f,V3{120,0,0},5.f))++retried;
        demand(!bend.observe(now,V3{p.x+i*1.5f,0,p.z},f,V3{130,0,0},5.f),
               "Ordinary winding progress lost its route");
        demand(!order.observe(now,p,f,V3{i<16?110.f:i<32?150.f:i<48?200.f:250.f,0,0},5.f),
               "A new destination inherited a previous order's turn history");
    }
    demand(retried==1,"A sustained loop did not prompt exactly one path refresh");
    {
        tactics::RoadProgress rocking,waiting,search,turning,exit,backing;
        int reversals=0,circles=0;
        const V3 f{0,0,1},target{0,0,100};
        for(int i=0;i<36;++i){
            const auto tick=unsigned(6*(i+1));
            const float shift=float(5-std::abs((i%10)-5));
            const V3 oscillating={0,0,shift};
            reversals+=rocking.observe(tick,oscillating,f,target,5.f);
            const auto angle=.31f*i;
            circles+=turning.observe(tick,V3{0,0,0},V3{std::sin(angle),0,std::cos(angle)},target,5.f);
            demand(!waiting.observe(tick,oscillating,f,target,5.f,target,true)&&
                   !search.observe(tick,oscillating,f,target,5.f,target,false,true),
                   "A car waiting for a lane or a route was blamed for rocking");
            demand(!exit.observe(tick,{float(i),0,0},{1,0,0},target,5.f,{60,0,0})&&
                   !backing.observe(tick,{0,0,float(-i)},f,target,5.f,{0,0,-60}),
                   "Detour or reversing to a real waypoint was treated as a loop");
        }
        demand(reversals==1&&circles==1&&rocking.struggling(216)&&!rocking.advanced&&
               !waiting.struggling(216)&&!search.struggling(216)&&exit.advanced&&backing.advanced,
               "Failed to separate repeated motion, legitimate waiting and an exit");
        for(unsigned i=1;i<=12;++i)rocking.observe(216+i*6,{0,0,float(5+i)},f,target,5.f);
        demand(!rocking.struggling(288)&&rocking.advanced>216,"Fresh forward leg did not clear congestion");
        tactics::RoadHull hull;hull.forward=f;hull.rear=3;
        auto l=tactics::RoadDirection::to(hull,{-2,0,-8});
        auto r=tactics::RoadDirection::to(hull,{2,0,-8});
        demand(l.backTurn(hull)&&*l.backTurn(hull)<0&&r.backTurn(hull)&&*r.backTurn(hull)>0&&
               !tactics::RoadDirection::to(hull,{0,0,10}).backTurn(hull)&&
               !tactics::RoadDirection::to(hull,{0,0,-2}).backTurn(hull),
               "Road proposal reversed past its waypoint or inverted steering");
    }
    for(int sign:{-1,1}){
        demand(passingSide(1.2f*sign,0,.5f)==-sign&&
               passingSide(1.2f*sign,-.3f*sign,.8f)==-sign,
               "Changed lanes toward a slow offset blocker");
        demand(passingSide(1.2f*sign,-3.f*sign,1.f)==sign,
               "Tried to overtake a crossing vehicle through its nose");
        for(float drive:{-1.f,1.f}){
            const float angle=.62f*sign;
            demand(AiBoatActionDecision{drive,angle,0}.groundSteering(0)==angle,
                "Standing start inverted the wheel angle");
            demand(AiBoatActionDecision{drive,angle,-drive}.groundSteering(-.12f*drive)==angle,
                "Suspension drift inverted the commanded turn");
            demand(AiBoatActionDecision{drive,angle,-drive}.groundSteering(-3.f*drive)==-angle&&
                AiBoatActionDecision{drive,angle,drive}.groundSteering(3.f*drive)==angle,
                "Actual forward and reverse motion lost their distinct turn signs");
        }
    }
}
void roadAndWalk(){
    tactics::RoadHull turn;
    turn.forward={0,0,1};turn.turnRadius=5.f;
    const auto out=turn.motion(1,1,3),backward=turn.motion(-1,1,3);
    const auto left=turn.pursuit(V3{-1,0,8}),right=turn.pursuit(V3{1,0,8});
    demand(right&&left&&*right>0&&*right<.3f&&*left==-*right&&!turn.pursuit(V3{0,0,-4}),
           "Local road following saturated or pointed back through the hull");
    demand(out.travel.x>0&&out.travel.x<1.f&&out.travel.z>2.7f&&backward.travel.z<0&&
           std::fabs(backward.travel.x-out.travel.x)<.001f&&backward.facing.x<0,
           "Road probe assumed lateral sliding or reversed steering");
    auto a=hull(1,0,0),load=hull(2,0,-3.5f),rear=hull(3,0,-8.3f);
    auto flank=body(7,1.86f,-1.5f);
    const Snapshot beside({a,flank});
    demand(!beside.sweep(a,V3{0,0,1},.4f)&&beside.sweep(a,V3{0,0,-1},.4f),
           "A tangent exit was blocked or allowed to close on a pedestrian");
    a.assembly=load.assembly=a.key;
    const Snapshot coupled({a,load});
    demand(coupled.carries(1)&&!coupled.vehicleRisk(a,-2,0,1),"Tow vehicle braked for its own held load");
    demand(!coupled.nearby(a,2)&&coupled.neighbors(a,12).empty(),"Same assembly appeared as a separate vehicle");
    const Snapshot convoy({a,load,rear});
    const auto back=convoy.vehicleRisk(a,-2,0,1);
    demand(back&&back->key==rear.key,"A trailer reversed through a separate vehicle");
    const auto ahead=convoy.sweep(rear,V3{0,0,2},1);
    demand(ahead&&ahead->key==load.key,"Approaching driver lost the trailer");
    load.assembly=load.key;
    demand(Snapshot({a,load}).vehicleRisk(a,-2,0,1).has_value(),"Detached trailer remained exempt");
    auto nose=hull(4,0,4.5f),third=body(5,0,3);
    auto attacking=a;attacking.advancing=true;attacking.team=1;
    auto enemy=nose;enemy.mobileVehicle=true;enemy.team=2;
    auto player=third;player.generation=0;
    for(auto pedestrian:{third,player}){
        Snapshot bridge({attacking,pedestrian,enemy});
        demand(!bridge.vehicleRisk(attacking,4,0,1.5f),"Infantry or enemy vehicle braked an advancing driver");
        auto retreating=attacking;retreating.advancing=false;
        demand(bridge.vehicleRisk(retreating,4,0,1.5f).has_value(),"Retreat clearance ignored a pedestrian");
        demand(bridge.sweep(pedestrian,V3{0,0,-3},1).has_value(),"Infantry lost its own obstacle checks");
    }
    for(int team:{0,1}){
        auto parked=enemy;parked.team=team;
        demand(Snapshot({attacking,third,parked}).vehicleRisk(attacking,4,0,1.5f).has_value(),
               "Infantry hid a friendly or neutral vehicle");
    }
    auto leader=hull(80,0,0),follower=hull(81,0,0);
    leader.mobileVehicle=follower.mobileVehicle=true;leader.team=follower.team=1;
    follower.forward=V3{-.6f,0,.8f};
    follower.centre=V3{3.45f,0,-2.45f};
    const Snapshot pair({leader,follower});
    demand(!pair.sweep(leader,V3{.10f,0,1},.5f,.2f),"A rear corner held a departing friendly vehicle");
    demand(pair.sweep(leader,V3{0,0,-1},.5f,.2f).has_value(),"Interlocked vehicles could reverse into one another");
    auto wreck=enemy;wreck.mobileVehicle=false;
    demand(Snapshot({attacking,wreck}).vehicleRisk(attacking,4,0,1.5f).has_value(),"Advancing vehicle ignored a wreck");
    demand(!Snapshot({a,nose}).vehicleRisk(a,1,0,1,.2f,0,nose.key),"Authorized bumper contact was cancelled");
    const auto hazard=Snapshot({a,nose,third}).vehicleRisk(a,1,0,1,.2f,0,nose.key);
    demand(hazard&&hazard->key==third.key,"Bumper contact hid a bystander");
    WalkFacing facing;
    M4 pose{};
    pose.columns[1].xyz=V3{0,1,0};pose.columns[3].xyz=V3{7,2,9};
    for(int j=0;j<20;++j){
        pose.columns[2].xyz=V3{j%2?.16f:-.16f,0,.987f};
        facing.follow(pose,j/15.);
        demand(!j||std::fabs(pose.columns[2].x)<.001f,"Alternating path cells shook the soldier heading");
        demand(simd_length_squared(pose.columns[3].xyz-V3{7,2,9})<1e-8f,"Heading filter displaced a soldier");
    }
    pose.columns[2].xyz=V3{1,0,0};facing.follow(pose,20./15.);
    demand(pose.columns[2].x>.99f,"A real turn retained stale facing");
    demand(walkingYaw(4,V3{0,0,1},V3{.05f,0,1})<.2f&&walkingYaw(4,V3{0,0,1},V3{1,0,0})==4,
           "Walking turn was not bounded by remaining yaw");
    const V3 leg{-.06f,0,1};
    demand(walkingYaw(4,V3{.109f,0,.994f},leg)==0&&walkingYaw(4,V3{-.601f,0,.799f},leg)>1.f,
           "Stationary gaze correction must use the camera heading");
    auto foot=body(6,0,0),peer=body(7,0,2);
    auto clear=[](V3){return true;};
    auto keep=footCommand(Snapshot({foot,peer}),foot,1,0,4,1,clear,0,-1);
    demand(keep.strafe<0,"A fresh sidestep changed shoulder without need");
    auto obstacle=body(8,-1,0);
    auto change=footCommand(Snapshot({foot,peer,obstacle}),foot,1,0,4,1,clear,0,-1);
    demand(change.strafe>0,"Held direction walked into a new obstacle");
}
void lifecycle(){
    ObstacleTracker t;auto a=hull(1,0,0);std::vector<Body> samples;
    for(unsigned i=0;i<=23;++i)samples=t.update({a},float(i)/10.f);
    demand(samples.front().settled,"Stopped object did not settle");
    a.centre.x=.5f;a.velocity={5,0,0};samples=t.update({a},2.4f);
    demand(!samples.front().settled,"Wake or relocation left stable blocker");
    a.velocity=V3{};for(unsigned i=25;i<=49;++i)samples=t.update({a},float(i)/10.f);
    demand(samples.front().settled,"Relocated body never settled");
    a.generation++;samples=t.update({a},5.f);demand(!samples.front().settled,"Reused handle inherited old stable state");
    t.update({},5.1f);samples=t.update({a},5.2f);demand(!samples.front().settled,"Removed object state survived");
}
void repair(){
    auto a=body(1,0,0);auto b=hull(2,0,5);b.halfLength=1.6f;b.settled=true;
    Snapshot w({a,b});auto pass=[](V3,V3){return true;};
    auto q=repairStep(w,a,V3{0,0,10},192,pass);
    demand(q&&std::fabs(q->x)>.5f&&!w.sweep(a,*q-a.centre,.7f,.12f,0,true),"No valid local route around stable hull");
    demand(!repairStep(w,a,V3{0,0,10},192,[](V3,V3){return false;}),"Repair crossed an authored wall");
    demand(!repairStep(w,a,V3{0,0,10},0,pass),"Repair ignored expansion budget");
}
void spatial(){
    std::mt19937 rng(42039);auto r=[&](int range){return float(int(rng()%unsigned(2*range+1))-range);};
    std::vector<Body> b;
    for(unsigned i=1;i<=320;++i){auto a=hull(i,r(160),r(160),r(2));a.velocity={r(8),0,r(8)};a.halfWidth=std::max(.2f,std::fabs(r(3)));b.push_back(a);}
    Snapshot world(b);
    for(unsigned i=0;i<200;++i){auto a=body(999,r(160),r(160),r(2));auto move=V3{r(15),0,r(15)};
        const auto indexed=world.sweep(a,move,1.8f);
        std::optional<Hit> brute;
        for(const auto& peer:b){const auto hit=Snapshot({peer}).sweep(a,move,1.8f);
            if(hit&&(!brute||hit->time<brute->time||(hit->time==brute->time&&hit->key<brute->key)))brute=hit;}
        demand(bool(indexed)==bool(brute)&&(!indexed||(indexed->key==brute->key&&std::fabs(indexed->time-brute->time)<1e-5f)),"Spatial hash dropped or reordered a collision");
    }
    for(unsigned n=0;n<12;++n){
        const auto probe=body(1300,r(80),r(80));
        const auto all=world.neighbors(probe,62,.15f);
        const auto nearest=world.neighbors(probe,62,.15f,16);
        std::set<ObjectKey> unique;
        for(auto* p:all)demand(unique.insert(p->key).second,"Spatial grid returned a body twice");
        demand(nearest.size()==std::min<size_t>(all.size(),16)&&std::equal(nearest.begin(),nearest.end(),all.begin()),
               "Bounded ORCA selection lost the nearest neighbours");
    }
    auto a=body(1000,0,0);auto b2=body(1001,15,0);b2.velocity={-12,0,0};
    demand(Snapshot({a,b2}).nearby(a,3),"Broadphase activation missed fast approaching actor");
}
void roadCompatibility(){
    using namespace bf::tactics;
    RoadHull a{1,1,V3{0,0,0},V3{0,0,1},V3{0,0,5},1.4f,2.2f,2.1f,true,false,true};
    RoadHull b{2,2,V3{0,0,8},V3{0,0,-1},V3{0,0,-5},1.4f,2.2f,2.1f,true,false,true};
    std::vector<RoadHull> all{a,b};
    demand(!roadConflict(a,all).blocker,"Hostile vehicle entered the friendly queue");
    auto c=roadConflict(a,all,true);
    demand(!c.blocker,"Hostile driver took right of way over advancing armour");
    a.reversing=true;
    demand(roadConflict(a,all,true).blocker,"A retreat stopped checking an opposing hull");
    a.reversing=false;
    TrafficMemory m;auto noRoom=[](float,float,float,uint32_t except){return except!=UINT32_MAX;};
    a.velocity=V3{};b.team=1;b.velocity=V3{};b.position.z=4.7f;all={a,b};c=roadConflict(a,all,true);
    negotiateTraffic(a,c,m,30,noRoom,false);auto cmd=negotiateTraffic(a,c,m,180,noRoom,false);
    demand(cmd.action!=TrafficCommand::Nudge,"Contact policy violated an explicit no-contact request");
}
void orca(){
    auto a=body(1,0,0),b=body(2,0,4);a.cooperative=b.cooperative=true;a.velocity={0,0,2};b.velocity={0,0,-2};
    auto result=orcaVelocity(Snapshot({a,b}),a,a.velocity,3);
    demand(result.feasible&&result.planes.size()==1&&simd_length_squared(result.velocity-a.velocity)>.001f,"ORCA did not solve head-on velocity plane");
    for(const auto& p:result.planes)demand(simd_dot(result.velocity-p.point,p.normal)>-.001f,"ORCA violated half plane");
    b.cooperative=false;auto unilateral=orcaVelocity(Snapshot({a,b}),a,a.velocity,3);
    demand(unilateral.feasible&&simd_length_squared(unilateral.velocity-a.velocity)>simd_length_squared(result.velocity-a.velocity),"Uncontrolled obstacle did not get full correction");
    b.centre.y=8;auto upper=orcaVelocity(Snapshot({a,b}),a,a.velocity,3);
    demand(upper.feasible&&upper.planes.empty(),"ORCA mixed floors");
    // Closed-loop reciprocal velocity simulation, real SAT checks separately.
    a=body(1,4,4);b=body(2,4,12);a.cooperative=b.cooperative=true;
    for(int n=0;n<55;++n){Snapshot snap({a,b});auto va=orcaVelocity(snap,a,V3{0,0,2},2);auto vb=orcaVelocity(snap,b,V3{0,0,-2},2);
        demand(va.feasible&&vb.feasible,"Reciprocal meeting infeasible");
        a.velocity=va.velocity;b.velocity=vb.velocity;a.centre+=a.velocity*.1f;b.centre+=b.velocity*.1f;
        demand(std::hypot(a.centre.x-b.centre.x,a.centre.z-b.centre.z)>.70f,"Reciprocal agents overlapped");}
    // Actual digital axes adapter: opposing Bot commands use local right,
    // not a world-axis side bias. Simulate over 100 ms action intervals.
    a=body(1,4,4);b=body(2,4,12);a.cooperative=b.cooperative=true;b.forward={0,0,-1};
    for(unsigned n=0;n<70;++n){Snapshot snap({a,b});
        auto ca=footCommand(snap,a,1,0,2,1,[](V3){return true;});auto cb=footCommand(snap,b,1,0,2,1,[](V3){return true;});
        auto velocity=[](const Body& x,FootCommand cmd){auto v=x.forward*cmd.forward+x.right()*cmd.strafe;const float l=std::hypot(v.x,v.z);return l>.01f?v*(2/l):V3{};};
        a.velocity=velocity(a,ca);b.velocity=velocity(b,cb);a.centre+=a.velocity*.1f;b.centre+=b.velocity*.1f;
        demand(std::hypot(a.centre.x-b.centre.x,a.centre.z-b.centre.z)>.70f,"Digital reciprocal commands collided");
    }
    demand(a.centre.z>b.centre.z+1,"Digital reciprocal commands failed to pass");
}
void surface(){
    Scene s;Collider c;c.low={2,3,2};c.high={14,3,14};c.triangles={{{2,3,2},{14,3,2},{14,3,14}},{{2,3,2},{14,3,14},{2,3,14}}};s.colliders.push_back(c);
    SurfaceNav nav(s,32,[](float,float){return SurfaceNav::Ground{0,1,-10};});
    auto ys=nav.layers(8,8);demand(ys.size()==2&&ys[0]==0&&ys[1]==3,"Bridge lost one navigation layer");
    auto under=nav.trace({4,0,4},{12,0,12}),over=nav.trace({4,3,4},{12,3,12});
    demand(under&&over&&under->y==0&&over->y==3,"Bridge mixed elevations");
    {
        auto deck=nav.roadSupport({7.9f,3,8},{8.2f,0,8},0);
        demand(deck&&deck->height==3&&deck->normal.y>.999f,"A remote vehicle fell through the deck");
        demand(!nav.roadSupport({7.9f,0,8},{8.2f,0,8},0)&&
               !nav.roadSupport({7.9f,2,8},{8.2f,0,8},0)&&
               !nav.roadSupport({7.9f,3,8},{8.2f,3.1f,8},0)&&
               !nav.roadSupport({13.9f,3,8},{14.3f,0,8},0),
               "Road support jumped layers, overrode ground or followed a missing span");
        Scene filtered=s;
        filtered.instances.emplace_back();
        filtered.instances[0].collisionGroups=8;
        filtered.colliders[0].sceneInstance=0;
        SurfaceNav roads(filtered,32,[](float,float){return SurfaceNav::Ground{0,1,-10};});
        demand(!roads.roadSupport({8,3,8},{8.1f,0,8},8)&&
               roads.roadSupport({8,3,8},{8.1f,0,8},4).has_value(),"Ignored the bridge collision groups");
        for(auto& t:filtered.colliders[0].triangles)t.material=110;
        demand(!roads.roadSupport({8,3,8},{8.1f,0,8},4),"Excluded material supported a ground vehicle");
    }
    demand(!nav.trace({10,3,10},{16,3,10}),"Upper route stepped off platform");
    demand(!nav.nextStep({8,0,8},{8,3,8}),"Disconnected floors acquired vertical teleport");
    Scene corridor;Collider wall;wall.low={8,0,3};wall.high={8,2.5f,11};wall.triangles={{{8,0,3},{8,2.5f,3},{8,2.5f,11}},{{8,0,3},{8,2.5f,11},{8,0,11}}};corridor.colliders.push_back(wall);
    SurfaceNav detour(corridor,32,[](float,float){return SurfaceNav::Ground{0,1,-10};});
    demand(!detour.trace({6,0,4},{10,0,4}),"Surface trace crossed wall");
    detour.beginFrame(4096,4096);auto q=detour.nextStep({6,0,4},{10,0,4},{},1200);
    demand(q&&detour.trace({6,0,4},*q),"Layered search did not find wall detour");
    Scene low;auto ceiling=c;ceiling.low.y=ceiling.high.y=1;for(auto& t:ceiling.triangles)t.a.y=t.b.y=t.c.y=1;low.colliders.push_back(ceiling);
    SurfaceNav clearance(low,32,[](float,float){return SurfaceNav::Ground{0,1,-10};});
    auto layer=clearance.layers(8,8);demand(layer.size()==1&&layer[0]==1,"Low ceiling did not remove lower standing layer");
    // A gentle ramp joins two elevations without allowing a vertical jump.
    Scene rampScene;Collider ramp;ramp.low={2,0,4};ramp.high={12,3,8};ramp.triangles={{{2,0,4},{12,3,4},{12,3,8}},{{2,0,4},{12,3,8},{2,0,8}}};rampScene.colliders.push_back(ramp);
    SurfaceNav inclined(rampScene,32,[](float,float){return SurfaceNav::Ground{0,1,-10};});
    const auto upward=inclined.roadSupport({3.f,.3f,6},{11.f,0,6},0);
    const auto downward=inclined.roadSupport({11.f,2.7f,6},{3.f,0,6},0);
    demand(upward&&downward&&std::fabs(upward->height-2.7f)<.001f&&
           std::fabs(downward->height-.3f)<.001f&&upward->normal.y>.95f&&upward->normal.x<-.28f,
           "Ground vehicle lost its support at a ramp seam");
    auto ascend=inclined.trace(V3{2.5f,.15f,6},V3{11.5f,2.85f,6});
    demand(ascend&&ascend->y>2.6f,"Layer graph did not traverse a ramp");
}
void reservation(){
    TrafficCoordinator manager;
    PortalRequest a{1,{0,0,5},{0,0,15},{0,0,0},{0,0,1},false,true,false};
    PortalRequest b{2,{0,0,15},{0,0,5},{0,0,20},{0,0,-1},false,true,false};
    {
        PortalRequest longSpan{7,{0,0,0},{0,0,30},{0,0,-1},{0,0,1},false,true,false,1};
        PortalRequest bend{8,{1,0,30},{-1,0,24},{2,0,32},{-.3162278f,0,-.9486833f},false,true,false,1};
        TrafficCoordinator left,right;
        left.update(0,{longSpan,bend},{});
        right.update(0,{bend,longSpan},{});
        demand(left.decision(8).action==PassageAction::Wait&&right.decision(8).action==PassageAction::Wait,
               "Rotating the scan split one curved passage");
        bend.begin.x+=8.f;bend.end.x+=8.f;
        left.update(6,{longSpan,bend},{});
        demand(left.decision(8).action==PassageAction::Free,"Independent lanes were merged");
    }
    manager.update(0,{a,b},{});demand(manager.decision(1).action==PassageAction::Free&&manager.decision(2).action==PassageAction::Wait,"Opposing single lane granted twice");
    a.team=1;b.team=2;
    manager.update(3,{a,b},{});
    demand(manager.decision(1).action==PassageAction::Free&&manager.decision(2).action==PassageAction::Free,
           "Enemy platoons negotiated a single-lane bridge");
    a.team=b.team=0;
    a.inside=true;manager.update(6,{a,b},{});demand(manager.decision(2).action==PassageAction::Wait,"Inside owner lost portal");
    auto follower=a;follower.key=3;follower.inside=false;follower.position.z=1;
    manager.update(9,{a,b,follower},{});demand(manager.decision(3).action==PassageAction::Wait,"New follower starved opposing queue");
    manager.update(12,{b},{});demand(manager.decision(2).action==PassageAction::Free,"Exited owner did not release portal");
    b.position.y=8;manager.update(18,{a,b},{});demand(manager.decision(1).action==PassageAction::Free&&manager.decision(2).action==PassageAction::Free,"Bridge and lower road shared portal");
    manager.clear();std::vector<WaitEdge> cycle{{1,2,true,true},{2,3,true,true},{3,1,true,true}};
    manager.update(0,{},cycle);demand(manager.decision(3).action==PassageAction::Free,"Transient delay treated as deadlock");
    manager.update(30,{},cycle);demand(manager.decision(3).action==PassageAction::Retreat&&manager.decision(1).action==PassageAction::Wait,"Persistent cycle did not elect one recovery victim");
    manager.update(84,{},cycle);
    demand(manager.decision(2).action==PassageAction::Retreat,"Stalled recovery never rotated");
    cycle[1].canReverse=false;cycle[2].canReverse=false;
    manager.update(90,{},cycle);
    demand(manager.decision(1).action==PassageAction::Retreat,"Rear obstruction left the wrong driver in charge");
    cycle[0].canReverse=false;manager.update(96,{},cycle);
    for(auto e:cycle)demand(manager.decision(e.key).action==PassageAction::Free,"Unavailable exits froze the whole queue");
    {
        // 64 independent queues, eight blocked vehicles per queue.
        // Membership, priority and cooldowns must be order-independent.
        std::vector<WaitEdge> waits;
        for(unsigned i=0;i<512;++i){
            const uint32_t key=i+1,blocker=i%8==0?600+i:key-1;
            waits.push_back({key,blocker,true,true,i%8==0?Escape::Advance:Escape::Reverse,false,true});
        }
        TrafficCoordinator forward,shuffled;
        std::mt19937 random(7);
        auto permutation=waits;
        for(unsigned t=0;t<192;t+=6){
            std::shuffle(permutation.begin(),permutation.end(),random);
            forward.update(t,{},waits);shuffled.update(t,{},permutation);
            std::array<unsigned,64> owners{};
            for(auto edge:waits){
                auto x=forward.decision(edge.key),y=shuffled.decision(edge.key);
                demand(x.action==y.action&&x.blocker==y.blocker,"Queue decision depended on scan order");
                if(x.action==PassageAction::Maneuver)++owners[(edge.key-1)/8];
            }
            for(auto n:owners)demand(n==1,"Unrelated queues blocked or duplicated an exit");
        }
    }
    manager.update(102,{},{});demand(manager.decision(3).action==PassageAction::Free,"Deadlock state not released");
    {
        std::vector<WaitEdge> line;
        for(unsigned i=1;i<=8;++i){
            const auto action=i==1?Escape::Advance:Escape::Reverse;
            line.push_back({i,i-1,true,true,action,false,true,V3{6.f*i,0,0},8.f});
        }
        TrafficCoordinator local;
        local.update(30,{},line);
        demand(local.decision(1).action==PassageAction::Maneuver&&
               local.decision(2).action==PassageAction::Wait,"Follower overlapped the selected exit");
        std::vector<WaitEdge> released;
        for(const auto& e:line)if(local.decision(e.key).action==PassageAction::Maneuver){
            for(auto& peer:released)demand(std::fabs(peer.origin.x-e.origin.x)>peer.reach+e.reach,
                  "Simultaneous releases intersected within one queue");
            released.push_back(e);
        }
        demand(released.size()>1,"Independent ends of a long convoy were serialized");
        line.front().reach=0;
        local.clear();local.update(30,{},line);
        for(auto& e:line)if(e.key!=1)
            demand(local.decision(e.key).action==PassageAction::Wait,"Convoy entered a reserved portal");
    }
    {
        TrafficCoordinator lanes;
        WaitEdge out{10,20,true,false,Escape::Reverse,false,true};
        WaitEdge against{12,20,true,false,Escape::Advance,false,true};
        out.alongRoute=against.alongRoute=-1;
        lanes.update(30,{}, {out,against});
        demand(lanes.decision(10).action==PassageAction::Maneuver&&
               lanes.decision(12).action==PassageAction::Wait,"Drove into the wrong branch at a merge");
        out.proposal=Escape::None;
        lanes.update(36,{}, {against,out});
        demand(lanes.decision(12).action==PassageAction::Maneuver,
               "Route preference overrode a newly blocked reverse");
    }
    // Five vehicles, two branches behind a stopped leader. No wait cycle.
    std::vector<WaitEdge> convoy{{1,2,true,false,Escape::Push},{3,2,true,false,Escape::Advance},
                                 {4,3,true,true,Escape::Reverse},{5,4,true,true,Escape::Reverse}};
    manager.update(120,{},convoy);
    manager.update(150,{},convoy);
    demand(manager.decision(3).action==PassageAction::Maneuver&&
           manager.decision(4).action==PassageAction::Wait&&manager.decision(5).action==PassageAction::Wait&&
           manager.decision(1).action==PassageAction::Wait&&manager.decision(2).action==PassageAction::Free,
           "Branching convoy did not release the verified exit first");
    // New blockage invalidates a grant even before the normal hold expires.
    convoy[1].proposal=Escape::None;
    manager.update(156,{},convoy);
    demand(manager.decision(4).action==PassageAction::Maneuver&&
           manager.decision(3).action==PassageAction::Wait,"Failed exit retained the grant");
    convoy[2].proposal=convoy[3].proposal=Escape::None;
    manager.update(162,{},convoy);
    demand(manager.decision(1).action==PassageAction::Maneuver,"Verified gentle contact lost to an unusable exit");
    manager.clear();
    auto occupied=a;occupied.inside=false;occupied.exitBlocker=22;
    manager.update(200,{occupied},{});
    demand(manager.decision(1).action==PassageAction::Wait&&manager.decision(1).blocker==22,
           "Closed exit admitted another vehicle");
    occupied.exitBlocker=UINT32_MAX;
    manager.update(206,{occupied},{});
    demand(manager.decision(1).action==PassageAction::Free,"Reopened road retained its queue");
    manager.update(207,{},{{8,2,true,false,Escape::Advance,false,true}});
    demand(manager.decision(8).action==PassageAction::Maneuver,
           "An already stalled driver missed the only clear opening");
    manager.update(210,{},{{7,0,true,false,Escape::Push}});
    manager.update(240,{},{{7,0,true,false,Escape::Push}});
    demand(manager.decision(7).action==PassageAction::Maneuver&&
           manager.decision(0).action==PassageAction::Free,"Coordinator took control of a player");
    manager.update(246,{},{{8,0,true,false,Escape::Push}});
    demand(manager.decision(8).action==PassageAction::Free&&manager.decision(7).action==PassageAction::Free,
           "Respawned vehicle inherited a stale traffic grant");
}
void domains(){
    auto boat=hull(1,10,10);boat.naval=true;boat.velocity={0,0,6};auto peer=hull(2,10,25);peer.naval=true;
    auto deep=[](float,float){return 20.f;};
    demand(!marineCommand(Snapshot({boat}),boat,1,0,6,8,2,deep).changed,"Clear sea course changed");
    const auto avoid=marineCommand(Snapshot({boat,peer}),boat,1,0,6,8,2,deep);demand(avoid.changed&&(std::fabs(avoid.steer)>.1f||avoid.throttle==0),"Naval collision ignored");
    const auto shallow=marineCommand(Snapshot({boat}),boat,1,0,6,8,2,[](float,float z){return z<20?15.f:0.f;});
    demand(shallow.changed,"Vessel ignored shallow bank");
    auto plane=hull(1,0,0,100);plane.air=true;plane.velocity={0,0,50};plane.halfWidth=4;plane.halfLength=5;
    auto ground=[](float,float){return 0.f;};AirProfile f{50,100,.4f,12};
    demand(!airAvoidance(Snapshot({plane}),plane,V3{0,100,400},f,ground),"Clear aircraft course modified");
    auto ridge=[](float x,float z){return z>95&&std::fabs(x)<24?95.f:0.f;};
    auto next=airAvoidance(Snapshot({plane}),plane,V3{0,100,400},f,ridge);demand(next&&(std::fabs(next->x)>1||next->y>105),"Aircraft did not find climb or turn around ridge");
    auto plane2=plane;plane2.key=2;plane2.centre.z=125;plane2.velocity={0,0,-30};
    demand(airAvoidance(Snapshot({plane,plane2}),plane,V3{0,100,400},f,ground).has_value(),"Aircraft collision ignored");
    plane2.centre.y+=100;demand(!airAvoidance(Snapshot({plane,plane2}),plane,V3{0,100,400},f,ground),"Aircraft in separated altitude blocked course");
}
void maps(const std::filesystem::path& directory){
    unsigned decoded=0,repairMaps=0,archives=0;
    for(const auto& file:std::filesystem::directory_iterator(directory)){
        if(file.path().extension()!=".rfa"||file.path().stem().string().find("_000")!=std::string::npos||file.path().stem().string().find("_003")!=std::string::npos)continue;
        Archive archive(file.path());++archives;bool repaired=false;unsigned count=0;
        for(const auto& e:archive.entries()){
            const auto name=canonical(e.name);
            if(name.find("pathfinding/")==std::string::npos||name.find("level0map.raw")==std::string::npos)continue;
            const auto bytes=archive.read(e);Reader reader{bytes};const auto x=reader.u32(),z=reader.u32(),cell=reader.u32(),level=reader.u32(),bits=reader.u32();
            auto map=AiCellMap::decode(bytes,{level,bits,cell,x+cell,z+cell});++decoded;++count;
            if(name.find("infantry1level0map.raw")==std::string::npos)continue;
            const int w=1<<map.layout().worldXBits,h=1<<map.layout().worldZBits;
            auto segment=[&](V3 a,V3 b){return originalAiMapTrace(map,{a.x,a.z},{b.x,b.z});};
            // Find a real open strip in the authored map, then insert a
            // synthetic stable collision body; no modification of the RFA.
            for(int row=16;row<h-16&&!repaired;row+=13)for(int col=16;col<w-16&&!repaired;col+=13){
                const V3 p={float(col),0,float(row)};bool open=true;
                for(int dx=-4;dx<=4&&open;++dx)for(int dz=-3;dz<=11;++dz)if(map.pixel(col+dx,row+dz)){open=false;break;}
                if(!open)continue;
                auto a=body(1,p.x,p.z);auto b=hull(2,p.x,p.z+5);b.halfLength=1.6f;b.settled=true;
                Snapshot world({a,b});const auto goal=p+V3{0,0,10};
                const auto q=repairStep(world,a,goal,192,segment);
                demand(q&&segment(p,*q)&&!world.sweep(a,*q-p,.7f,.12f,0,true),"Real mask repair failed");repaired=true;
            }
        }
        demand(count>0,"No level-0 pathmaps in base archive");demand(repaired,"No real infantry mask repair fixture");
        ++repairMaps;std::cout<<"MAP "<<file.path().stem().string()<<": "<<count<<" decoded masks; dynamic repair PASS\n";
    }
    demand(archives>0&&repairMaps==archives,"No complete map fixtures");
    std::cout<<"MAPS "<<archives<<" archives, "<<decoded<<" level-0 masks, "<<repairMaps<<" repair fixtures PASS\n";
}
// Test actual authored collision meshes, in an isolated placement above
// a flat synthetic ground plane. This is not a complete scene/round load.
void realGeometry(const std::filesystem::path& archivePath){
    Archive archive(archivePath);unsigned meshes=0,multi=0;size_t triangles=0;
    for(const auto& entry:archive.entries()){
        auto name=canonical(entry.name);
        if(name!="standardmesh/stonebridge_big_m1.sm"&&name!="standardmesh/stonebridge_sml_m1.sm"&&name!="standardmesh/berlinbridge_m1.sm")continue;
        const auto bytes=archive.read(entry);Reader r{bytes};const auto version=r.u32();demand(version==9||version==10,"Original bridge format changed");
        r.skip(4+24);if(version==10)r.skip(1);const auto lods=r.count(16);demand(lods>0,"Missing bridge collision geometry");
        const auto size=r.u32();r.need(size);auto mesh=readCollisionMesh(r,r.p+size);demand(!mesh.faces.empty(),"Original bridge has no collision faces");
        const V3 shift=V3{128,0,128}-(mesh.minimum+mesh.maximum)*.5f+V3{0,8+(mesh.maximum.y-mesh.minimum.y)*.5f,0};
        Scene scene;Collider c;c.low=mesh.minimum+shift;c.high=mesh.maximum+shift;
        for(const auto& f:mesh.faces)c.triangles.push_back({mesh.vertices[f.vertices[0]].position+shift,mesh.vertices[f.vertices[1]].position+shift,mesh.vertices[f.vertices[2]].position+shift,f.material});
        triangles+=c.triangles.size();scene.colliders.push_back(std::move(c));
        SurfaceNav nav(scene,256,[](float,float){return SurfaceNav::Ground{0,1,-10};});
        const auto& bounds=scene.colliders.front();bool separated=false;
        for(float z=bounds.low.z+.5f;z<bounds.high.z-.5f&&!separated;z+=.75f)for(float x=bounds.low.x+.5f;x<bounds.high.x-.5f&&!separated;x+=.75f){
            auto ys=nav.layers(x,z);if(ys.size()<2||ys.back()-ys.front()<2.f)continue;
            auto a=nav.trace(V3{x,ys.front(),z},V3{x+.25f,ys.front(),z});
            auto b=nav.trace(V3{x,ys.back(),z},V3{x+.25f,ys.back(),z});
            if(a&&b&&b->y-a->y>1.8f)separated=true;
        }
        ++meshes;if(separated)++multi;
        std::cout<<"GEOMETRY "<<name<<": "<<mesh.faces.size()<<" collision triangles; "<<(separated?"separated surfaces PASS":"no two-layer fixture found")<<"\n";
    }
    demand(meshes==3&&multi==3,"Original bridge geometry fixtures incomplete");
    std::cout<<"GEOMETRY "<<multi<<"/"<<meshes<<" original bridge mesh fixtures, "<<triangles<<" collision triangles PASS\n";
}
void stress(){
    std::vector<Body> bodies;for(unsigned i=0;i<384;++i){auto b=body(i+1,float(i%24)*3.f,float(i/24)*3.f);b.velocity={0,0,float(i%5)};bodies.push_back(b);}
    const auto start=std::chrono::steady_clock::now();size_t hazards=0;
    for(unsigned tick=0;tick<60;++tick){Snapshot w(bodies);for(unsigned i=0;i<256;++i)hazards+=bool(w.sweep(bodies[i],V3{0,0,4},.9f));}
    const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
    demand(hazards>0,"Stress query did not test hazards");std::cout<<"STRESS 60 snapshots, 384 bodies, 15360 sweeps, "<<hazards<<" hits, "<<us/1000.0<<" ms (host only)\n";
}
}
#ifdef OPENBF42_TEST_MESH
void runMeshTests();
#endif
int main(int argc,char** argv){try{
#ifdef OPENBF42_TEST_MESH
    runMeshTests();
#endif
    supportAndCover();dynamicSweep();digitalFoot();arcs();roadWalls();roadDirection();roadAndWalk();lifecycle();repair();spatial();roadCompatibility();
    orca();surface();reservation();domains();
    std::cout<<"PASS BFNav vehicle steering, swept clearance, ORCA, layered geometry, portal reservation, persistent wait cycles, maritime and aircraft trajectories\n";
    std::cout<<"PASS dynamic sweep, vertical separation, overlap escape, digital infantry, arcs, lifecycle, repair, spatial index, convoy, driver priority and retreat\n";
    if(argc>1)maps(argv[1]);if(argc>2)realGeometry(argv[2]);stress();return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
