// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/routing/ai_team_navigation.hpp"
#include "ai_goto_waypoint.hpp"
#include "ai_start_avoidance.hpp"
#include "ai_potential_obstacles.hpp"
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_known_information.hpp"
#include "soldier_lifecycle.hpp"
#include "bfnav/naval/ai_landing_progress.hpp"
#include "bfnav/recovery/ai_obstacle_detour.hpp"
#include "ai_navigation_layer.hpp"
#include "ai_waypoints.hpp"
#include "ai/tactics/order_intent.hpp"
#include "ai/strategy/ai_strategic_area_registry.hpp"
#include "ai_waypoint_orders.hpp"
#include "binary.hpp"
#include "ai_bot_runtime.hpp"
#include "ai/decision/ai_bot_decisions.hpp"
#include "ai/perception/ai_information_grid.hpp"
#include "frame_workers.hpp"
#include "ai_local_search.hpp"
#include <random>
#include <thread>
#include <iostream>

namespace {
using namespace bf;
using namespace bf::tactics;
constexpr unsigned bits=8,side=1u<<bits;
AiCellMap ground(unsigned x,unsigned lo,unsigned hi){
    Bytes pixels(side*side,0);
    for(unsigned row=lo;row<hi;++row)pixels[row*side+x]=1;
    return AiCellMap::raster(AiCellMapLayout::local(0,bits,bits),pixels);
}
void driverQueue(){
    const RideContext march{true,false,false,255.f,0},near{true,false,false,37.f,0};
    const RideContext congested{true,false,false,255.f,12},defend{false,true,false,5.f,0};
    demand(march.searchRadius()>near.searchRadius()&&march.canDivert(30.f)&&
           !near.canDivert(30.f)&&near.canDivert(9.f)&&!defend.canDivert(9.f),
           "Vehicle eligibility ignored the ordered destination");
    demand(march.stationWeight(true,20,235)>1.f&&
           march.stationWeight(true,20,235)>march.stationWeight(true,20,270)&&
           congested.stationWeight(true,20,235)<march.stationWeight(true,20,235)&&
           !defend.stationWeight(true,4,2),"Ride policy ignored congestion, duty or detour");
    demand(bookedSeat(12,12)&&!bookedSeat(12,13)&&!bookedSeat(UINT32_MAX,UINT32_MAX)&&
           bookedChange(.01f)>1.f&&bookedChange(.75f)==bookedChange(.3f),
           "Pickup ticket changed stations or scored an unassigned generation");
    struct Row final:AiDecisionBehavior {
        explicit Row(AiBehaviorDeclaration d):AiDecisionBehavior(std::move(d)){}
        bool initiated()const override{return false;}
        void calculate(bool,float)override{throw std::runtime_error("Reordering executed a behavior");}
        void forceInitiated()override{}
        void reset()override{}
        void resetGenerator()override{}
        std::shared_ptr<AiPlanStatement> createPlan(AiBotPlanState&)override{return {};}
    };
    AiBotDecisions decisions(std::vector<float>{.1f,0.f,1.f,1.5f});
    for(unsigned i=0;i<4;++i){
        AiBehaviorDeclaration row;
        row.id=uint8_t(i);row.priority=i==0?0:3;
        row.curve=std::make_shared<AiUrgencyCurve>();
        row.inhibitors=std::make_shared<std::vector<float>>(4,1.f);
        row.urgencyGenerator=i==0?"BBIdle":"BBMoveTo";
        row.planGenerator=i==0?"BBPIdle2d":i==2?"BBPGotoWaypoint3d":"BBPGotoWaypoint2d";
        decisions.add(i,std::make_shared<Row>(row));
    }
    for(int i=0;i<3;++i)decisions.reviewGroundRoute();
    const auto& bins=decisions.bins();
    demand(bins[0]==std::list<uint16_t>{3,0}&&bins[3]==std::list<uint16_t>{1,2}&&
           decisions.weightStorage().get(1)==0&&decisions.weightStorage().get(3)==1.5f,
           "Driver review duplicated a row, modified weights or promoted a disabled/air route");
}
void consecutiveSearchSlices(){
    auto map=AiStrategicMap::fromLocal(ground(0,0,0));
    AiStrategicSearch query(map,{15,0,15},{222,0,222},.01f);
    AiAStarPool pool({[]{return 1u;},[]{return .5f;}});
    pool.hostedScheduling(true);pool.resize(1);
    int id=-1;
    demand(pool.require(id),"Missing A* resource");
    auto& job=pool.resource(id);
    double timer=0;
    auto slow=[&]{return timer+=1.;};
    auto status=job.perform(query,false,0.,slow);
    demand(status==AiSearchResult::Pending&&!job.statistics().expanded,"Zero-budget admission did work");
    for(int n=0;status==AiSearchResult::Pending&&n<64;++n){
        const auto prior=job.statistics().expanded;
        status=job.resume(.0001,slow);
        demand(job.statistics().expanded>prior&&job.statistics().expanded<=prior+8,
               "Search overran its slice or starved");
    }
    demand(status==AiSearchResult::Found,"A* did not reach a connected exit");
    auto result=job.consumePath();
    demand(result.size()>=2&&query.isGoal(result.back()),"Resumed search lost its goal");
    pool.release(id);
}
void reusableSearch(){
    // Use the same shared tie generator, alternating straight, obstructed
    // and resumed searches through the same pool entry.
    uint32_t state=1;
    auto draw=[&]{state=state*1664525u+1013904223u;return state;};
    AiAStarPool pool({draw,[&]{return float(draw()>>8)/16777216.f;}});
    pool.hostedScheduling(true);pool.resize(1);
    AiLocalMap local{{"Road",0,0},{ground(70,14,75)}};
    auto map=AiLocalSearchVehicle::original(local,0);
    auto height=[](float x,float z){return .125f*float((int(x)+3*int(z))%8);};
    AiLocalTerrain terrain{height,[&](float x,float z){return AiLocalTerrainSample{height(x,z),1.f};}};
    uint64_t checksum=0;size_t expanded=0,ties=0,points=0;
    auto add=[&](uint64_t value){checksum=checksum*65599+value;};
    for(unsigned pass=0;pass!=24;++pass){
        const AiMapPosition a{33+pass,0,33+pass},b{90+pass,0,pass%3?45u:82u};
        AiLocalSearch localPath(map,terrain,a,b,.01f);
        int id=-1;demand(pool.require(id),"Search entry not released");
        auto& job=pool.resource(id);
        double timer=0;
        auto tick=[&]{return timer+=.00005;};
        auto status=job.perform(localPath,false,0.,tick);
        const double slice=pass%2?.00021:.00065;
        for(int i=0;status==AiSearchResult::Pending&&i<2048;++i)status=job.resume(slice,tick);
        demand(status==AiSearchResult::Found,"A new request retained nodes from a previous search");
        const auto stats=job.statistics();
        auto result=job.consumePath();
        demand(!result.empty()&&result.front().x==a.x&&result.front().z==a.z&&
               result.back().x==b.x&&result.back().z==b.z,"Reused search lost one endpoint");
        for(const auto& p:result){
            demand(!local.level(0).pixel(p.x,p.z),"Search passed through an authored wall");
            add(p.x);add(p.z);add(p.layer);
        }
        add(stats.edgeCostSum);add(stats.edgeCount);add(state);
        expanded+=stats.expanded;ties+=stats.tieComparisons;points+=result.size();
        demand(job.statistics().allocated==0,"Released search retained live nodes");
        pool.release(id);
    }
    std::cout<<"ROUTES checks=24 points="<<points<<" expanded="<<expanded<<" ties="<<ties
             <<" state="<<state<<" checksum="<<checksum<<std::endl;
}
void drivingRoutes(){
    AiPotentialObstacle obstacle;
    M4 observed=matrix_identity_float4x4;
    observed.columns[3]={10,0,20,1};
    obstacle.time=5.f;
    obstacle.rememberRoadShape({1.f,{{2,2}}},V3{2,1,-3},observed);
    demand(obstacle.points.size()==1&&obstacle.points.front()==AiMapPoint{12,17},
           "Road obstacle reused its lateral offset as a longitudinal offset");
    obstacle.rememberRoadShape({1.5f,{{0,-3},{0,3}}},V3{0,1,0},observed);
    observed.columns[0]={0,0,-1,0};observed.columns[2]={1,0,0,0};
    observed.columns[3]={32,0,50,1};obstacle.projectRoadShape(observed);
    demand(obstacle.points[0]==AiMapPoint{29,50}&&obstacle.points[1]==AiMapPoint{35,50}&&
           obstacle.position.x==32&&obstacle.position.z==50&&obstacle.time==5.f,
           "Obstacle kept a previous parked pose or refreshed its observation time");
    demand(roadTurnProgress(1.f,.1f)&&roadTurnProgress(1.f,-.1f)&&
           !roadTurnProgress(.2f,-.7f)&&!roadTurnProgress(2.f,.03f),
           "Vehicle turn progress depended on sign or counted a stationary pivot");
    demand(aiNavigationCellCoordinate(0,1024)==0&&aiNavigationCellCoordinate(UINT32_MAX,1024)==0,
           "Negative map edge wrapped to the far side");
    demand(aiNavigationCellCoordinate(1023,1024)==1023&&aiNavigationCellCoordinate(1024,1024)==1023&&
           aiNavigationCellCoordinate(2049,2048)==2047&&aiNavigationCellCoordinate(2048,2048)==2047,
           "Exact or crossed map extent was not projected safely");
    const V3 start{25,0,25};
    demand(sameDrivingGoal(start,V3{26,20,25},8,14),"Tiny order jitter discarded progress");
    demand(!sameDrivingGoal(start,V3{25,0,105},8,14),"Ignored a northward target change");
    demand(!sameDrivingGoal(start,V3{105,0,25},8,14),"Ignored an eastward target change");
    auto open=ground(0,0,0);
    auto wall=ground(31,10,180);
    demand(reverseGridTrace(wall,{31.004f,25},{30.7f,23})&&
           reverseGridTrace(wall,{31.94f,25},{32.1f,23})&&
           !reverseGridTrace(wall,{30.7f,25},{32.1f,23})&&
           !reverseGridTrace(wall,{31.43f,25},{30.7f,23})&&
           !reverseGridTrace(wall,{31.01f,25},{31.7f,23})&&
           !reverseGridTrace(wall,{-.01f,25},{.1f,23}),
           "Reverse recovery left the adjacent lane or crossed a blocked cell");
    const auto pixel=ground(30,11,12);
    const AiMapPoint lo{29.99f,10.99f},hi{33.99f,11.99f};
    demand(originalAiMapTrace(pixel,lo,hi)&&!roadGridTrace(pixel,lo,hi)&&!roadGridTrace(pixel,hi,lo),
           "Fractional road segment skipped the inside corner");
    demand(roadGridTrace(pixel,{29,9},{31,9})&&roadGridTrace(pixel,{29,9},{29,9})&&
           !roadGridTrace(pixel,{30,11},{30,11})&&!roadGridTrace(pixel,{29,9},{-0.01f,9}),
           "Stationary, axis-aligned or out-of-map grid trace failed");
    demand(!roadGridTrace(pixel,{29.5f,11.5f},{30.5f,10.5f})&&
           !roadGridTrace(pixel,{30.5f,10.5f},{29.5f,11.5f}),"Missed a corner tie");
    const AiMapPoint a{29,15},b{29,136};
    demand(vehicleLaneOpen(wall,wall,a,b,.6f),"Clear narrow vehicle path rejected");
    demand(!vehicleLaneOpen(wall,wall,a,b,2.f),"Hull clipped the right edge of a road");
    demand(!vehicleLaneOpen(open,wall,b,a,2.f),"Ignored the coarse mask or left edge");
    demand(!vehicleLaneOpen(open,open,{1,2},{1,24},2.f),"Vehicle drove outside the map");
    AiBotPath path;path.phase=AiBotPathPhase::Local;
    path.local={{29,0,5},{29,0,28},{29,0,44}};
    path.strategic={{120,1,180}};path.targetXZ={120,180};
    demand(!rejoinLane(path,V3{29,0,16},V3{0,0,1},2.f,wall,wall,{})&&path.local.front().z==5,
           "Rejoining a route clipped a solid corner or changed a rejected route");
    demand(!rejoinLane(path,V3{29,0,16},V3{0,0,1},.6f,open,open,{{29,21,2}}),
           "Rejoining ignored a parked hull");
    demand(!rejoinLane(path,V3{29,0,16},V3{0,0,1},.6f,wall,wall,{},.72f,[](V3){return false;})&&
           path.local.front().z==5,"Lane changed despite a blocked forward arc");
    demand(rejoinLane(path,V3{29,0,16},V3{0,0,1},.6f,wall,wall,{})&&
           path.local.front().z==16&&path.local[1].z>16&&path.strategic.front().layer==1&&
           path.targetXZ[0]==120&&path.targetXZ[1]==180,
           "A driver failed to rejoin its existing clear route");
}
void deployment(){
    RespawnClock clock;
    HostedSpawnQueue queue;
    queue.localCount=1;
    std::array<RespawnPlayer,257> players{};
    std::vector<RespawnPlayer*> order;
    for(size_t i=0;i<players.size();++i){
        auto& p=players[i];p.team=i<148?1:2;p.id=int(i);p.requestedGroup=p.team;
        p.remaining=clock.joinDelay();order.push_back(&p);
    }
    unsigned succeeded=0,attempts=0;
    std::array<unsigned,3> count{};
    std::array<bool,6> used{};
    auto admit=[&](RespawnPlayer& p){
        ++attempts;
        demand(p.remaining==0&&p.requestedGroup==p.team&&!p.alive,"Premature or duplicate spawn");
        if(p.id==1&&attempts<5)return false;
        if(p.id!=0){
            const std::vector<size_t> markers=p.team==1?std::vector<size_t>{0,1,2}:std::vector<size_t>{3,4,5};
            const auto selected=queue.point(markers,0);
            if(!selected)return false;
            demand(!used[*selected],"Concurrent duplicate spawn marker");
            used[*selected]=true;queue.occupied(*selected);
        }else demand(succeeded==0,"Bot preempted local player");
        p.alive=true;++count[p.team];++succeeded;return true;
    };
    for(int frame=0;frame<900;++frame){
        used.fill(false);
        clock.update(1.f/30,order,admit,&queue);
        if(frame<748)demand(!succeeded,"Initial wave timer ignored");
        if(succeeded>20&&succeeded<170)demand(std::abs(int(count[1])-int(count[2]))<=3,"One side drained the queue");
    }
    demand(succeeded==players.size()&&count[2]==109,"First deployment missed a bot");
    players[36].punishedTeamKills=1;
    for(auto& p:players)if(p.id>0)clock.killed(p);
    const auto penalty=players[36].remaining;
    demand(penalty>players[37].remaining,"Lost team-kill delay");
    for(int frame=0;frame<850;++frame){
        used.fill(false);
        clock.update(1.f/30,order,admit,&queue);
    }
    demand(!players[36].alive&&players[37].alive&&players[256].alive,"Wave fairness or penalty changed");
    // Retries can share a wave without sharing a physical spawn.
    RespawnClock fixed;fixed.waves=false;fixed.spawnPlayers=false;
    RespawnPlayer local,bot;
    bot.team=2;bot.id=12;bot.requestedGroup=3;bot.remaining=.15f;
    int retries=0;
    auto spawn=[&](RespawnPlayer& p){++retries;p.alive=true;return true;};
    for(int i=0;i<10;++i)fixed.update(1.f/30,{&local,&bot},spawn,&queue);
    demand(!retries&&!bot.alive,"Disabled spawn switch ignored");
    fixed.spawnPlayers=true;bot.requestedGroup=0;
    fixed.update(1.f/30,{&local,&bot},spawn,&queue);
    demand(!bot.alive,"Missing group admitted");
    bot.requestedGroup=1;
    for(int i=0;i<3;++i)fixed.update(1.f/30,{&local,&bot},spawn,&queue);
    demand(bot.alive&&retries==1,"Fixed respawn delay lost");
    RespawnClock original;original.waves=false;
    RespawnPlayer x,y;x.requestedGroup=y.requestedGroup=1;
    original.update(1.f/30,{&x,&y},spawn);
    demand(x.alive&&!y.alive,"Unhosted poll cadence changed");
}
void secureFlags(){
    demand(advancePriority(300,true,false,false)>advancePriority(300,false,false,false)&&
           advancePriority(300,true,false,true)==1&&advancePriority(300,true,true,false)==1&&
           advancePriority(20,true,false,false)==1,"Landing advance bypassed threat, fire or progress limits");
    for(unsigned tick=0;tick<108;++tick){
        const unsigned active=advanceWindow(tick,0)+advanceWindow(tick,1)+advanceWindow(tick,2);
        demand(active>=1&&active<3,"Landing group lost staggered cover");
    }
    {
        using Area=AiStrategicAreaRegistry::Area;
        AiStrategicAreaRuntime east(AiStrategicAreaSpatial{}),west(AiStrategicAreaSpatial{});
        std::list<Area::UnitDistance> merged;
        Area::mergeDistances(merged,{{12.f,&east},{40.f,&west}},1);
        Area::mergeDistances(merged,{{12.f,&west},{22.f,&east}},2);
        Area::mergeDistances(merged,{{12.f,&west},{12.f,&east}},4);
        auto q=merged.begin();
        demand(merged.size()==4&&q->object==&east&&q->groups==5,"Equidistant origins shared a vehicle group");
        ++q;demand(q->object==&west&&q->groups==6,"A map connection disappeared at an equal distance");
        ++q;demand(q->object==&east&&q->distance==22.f&&q->groups==2&&merged.back().groups==1,
                   "Group merge changed cost ordering");
    }
    const V3 pass{12,0,36},end{55,0,90};
    AiMoveToWaypoints march(3,2,std::vector<AiMoveToWaypoint>{{pass,2},{end,8}});
    V3 goal{};
    demand(march.goalPoint(goal)&&goal.x==pass.x&&orderedArea(&march,3)==8,
           "Intermediate pass or stale assignment took over the actual objective");
    march.approachFlag(end,end,6);
    demand(orderedArea(&march,2)==8,"Flag refinement lost the authored destination");
    march.setError(true);
    demand(orderedArea(&march,7)==7&&orderedArea(&march,-1)==8,"Failed route did not yield to the current assignment");
    AiMoveToWaypoints boarding(4,2,std::vector<V3>{end},-1);
    demand(orderedArea(&boarding,3)==-1&&orderedArea(nullptr,3)==3,
           "Boarding inherited a stale flag or an idle assignment disappeared");
    {
        ConquestCatalog points;
        points.points.resize(2);
        points.points[0].position=V3{45,0,30};points.points[0].radius=6;
        points.points[1].position=V3{79,0,64};points.points[1].radius=8;
        const AiSpawnPosition centre={56,35};
        demand(originalAiFindStrategicControlPoint(points,{51,31},centre)<0&&
               uniqueOrderControlPoint(points,centre,{{44,31},{45,29},centre})==0,
               "Declared order outside the region did not recover its flag");
        demand(uniqueOrderControlPoint(points,centre,{{44,31},{80,63}})<0&&
               uniqueOrderControlPoint(points,centre,{centre})<0,
               "Ambiguous or missing order position invented a flag");
        demand(uniqueOrderControlPoint(points,{45,29},{})==0,
               "Point-shaped objective lost its original association");
    }
    ConquestControlPointDefinition f;ConquestControlPointState s;
    s.team=1;s.state=4;s.enabled=true;s.loseRemaining=f.loseTime;
    demand(canRelieve(f,s,1,4)&&!canRelieve(f,s,1,2)&&!canRelieve(f,s,2,10),"Garrison or team gate");
    demand(capturePermitted(f,1,true)&&!capturePermitted(f,1,false),
           "Area takeability was ignored");
    f.onlyTakeableByTeam=2;
    demand(!capturePermitted(f,1,true)&&capturePermitted(f,2,true),"Capture privilege lost its side");
    f.onlyTakeableByTeam=0;f.unableToChangeTeam=true;
    demand(!capturePermitted(f,2,true),"Permanent base became a capture target");
    f.unableToChangeTeam=false;
    FlagForces garrisonState{15,9,2};
    demand(!canRelieve(f,s,1,garrisonState.guards,128),"Passing column was counted as a garrison");
    demand(flagPriority(f,s,garrisonState,1,128,2,true)==1.f,"Allied point became an offensive target");
    garrisonState.guards=9;
    demand(canRelieve(f,s,1,garrisonState.guards,128)&&
           flagPriority(f,s,garrisonState,1,128,2,false)<1,"Surplus garrison absorbed more defenders");
    garrisonState.dispatchAfter=40;garrisonState.beginSample();
    demand(!garrisonState.guards&&!garrisonState.inbound&&!garrisonState.present&&garrisonState.dispatchAfter==40,
           "Guard sample lost a pending departure");
    f.minimumPlayers=4;
    garrisonState.present=2;
    demand(flagPriority(f,s,garrisonState,2,128,2,true)>1,"Unfinished capture did not request help");
    garrisonState.inbound=100;
    demand(flagPriority(f,s,garrisonState,2,128,2,true)<1,"Converging squads did not share their intent");
    demand(!canRelieve(f,s,1,4),"Removed a required defender");
    s.state=2;
    demand(!canRelieve(f,s,1,9),"Left a contested objective");
    s.state=4;s.enabled=false;
    demand(!canRelieve(f,s,1,9),"Disabled point treated as secure");
}
void observation(){
    ObjectNode root;AiTemplateDefinition d;d.allowedTimeDiff=7.f;d.degeneration=30;
    AiKnownInformation known(root,d,2,0,[]{return 1;});
    AiKnownInformationServices services;int samples=0;
    services.objectSide=[]{return 1;};services.primaryObject=[]{return true;};
    services.objectInformation=[](int){return 3u;};services.addAndUpdateGrid=[](int,bool,uint32_t){};
    known.publishPlugin(2);services.pluginUpdates[2]=[&](double){++samples;};
    demand(!known.hasTransformation(),"Creation inferred an observation");
    known.setTime(0.,services);
    demand(known.hasTransformation()&&samples==1,"First mobile observation suppressed");
    known.setTime(7.,services);
    demand(samples==1,"Repeated sample at strict refresh boundary");
    known.setTime(7.1,services);
    demand(samples==2,"Mobile refresh disabled");
}
void traffic(){
    using C=TrafficCommand;
    {
        const auto leftTurn=bfnav::cornerInput(1,-1,10,5,.32f,.9f);
        const auto rightTurn=bfnav::cornerInput(1,1,10,5,.32f,.9f);
        demand(leftTurn.throttle<0&&rightTurn.throttle==leftTurn.throttle&&
               leftTurn.steer<0&&rightTurn.steer==-leftTurn.steer&&rightTurn.steer<.5f,
               "Narrow controller missed overload or inverted road steering");
        demand(bfnav::cornerInput(1,1,10,5,1.5f,1).steer==1&&
               bfnav::cornerInput(-1,-1,-8,5,.4f,1).steer==-1&&
               bfnav::cornerInput(1,.08f,14,5,.3f,1).throttle==1&&
               bfnav::cornerInput(.6f,1,2,5,.3f,1).throttle==.6f,
               "Stability controller affected normal, slow, reverse or straight travel");
        const V3 edge={8,1,4};
        const auto open=[&](V3 start,V3 end){return start.z==4.f&&end.z>=5.5f;};
        demand(bfnav::walkableExit(edge,open)&&
               !bfnav::walkableExit(edge,[](V3,V3 end){return end.z>7.01f;})&&
               !bfnav::walkableExit(edge,[](V3,V3){return false;}),
               "Dismount lost a reachable exit or crossed an obstructed gap");
        bfnav::GroundStability roll;
        const V3 level={0,1,0},tipped={.95f,.31225f,0};
        for(unsigned f=6;f<=96;f+=6)roll.observe(f,V3{},tipped,level,V3{},true);
        demand(!roll.settled,"A transient roll forced a dismount");
        roll.observe(102,V3{},tipped,level,V3{},true);
        demand(roll.settled,"A resting overturned body remained in service");
        roll.observe(108,V3{},level,level,V3{},true);
        demand(!roll.settled,"Returned vehicle kept an exit request");
        for(unsigned f=114;f<=234;f+=6)roll.observe(f,V3{},tipped,tipped,V3{},true);
        demand(!roll.settled,"Steep terrain was treated as a rollover");
        for(unsigned f=240;f<=360;f+=6)roll.observe(f,V3{},tipped,level,V3{},false);
        demand(!roll.settled,"Airborne or submerged vehicle requested a road exit");
        for(unsigned f=366;f<=486;f+=6)roll.observe(f,V3{},tipped,level,V3{0,0,2},true);
        demand(!roll.settled,"Moving vehicle requested an unsafe exit");
        Task old;
        old.drivePhase=1;old.driveProgress=120;
        old.traffic.waitingFor=12;old.traffic.backUntil=160;old.feedback.blockedUntil[0]=200;
        old.rejoinPending=true;
        old.finishRoadOrder();
        demand(!old.drivePhase&&!old.driveProgress&&old.traffic.waitingFor==UINT32_MAX&&
               old.traffic.backUntil==0&&old.feedback.allows(121,1,-1)&&!old.rejoinPending,
               "Parked driver retained a stale wait, maneuver or path retry");
        ManeuverFeedback outcome;
        const V3 ahead={0,0,1};
        for(unsigned tick=6;tick<=36;tick+=6){
            demand(!outcome.sample(tick,V3{},ahead),"Short delay rejected a usable steering arc");
            outcome.start(tick,V3{},ahead,.6f,.5f);
        }
        demand(outcome.sample(42,V3{},ahead)&&!outcome.allows(42,1,.5f)&&
               outcome.allows(42,-1,.5f)&&outcome.allows(42,1,-.5f)&&outcome.allows(120,1,.5f),
               "Repeated ineffective maneuver displaced all alternative exits");
        for(unsigned tick=48;tick<=120;tick+=6){
            const auto p=ahead*(-float(tick)*.05f);
            demand(!outcome.sample(tick,p,ahead),"Moving hull incorrectly marked as stuck");
            outcome.start(tick,p,ahead,-1,0);
        }
    }
    auto car=[](unsigned id,float x,float z,V3 f,V3 velocity){
        return RoadHull{id,1,{x,0,z},f,velocity,1.4f,2.2f,2.1f,true,false,true};
    };
    const V3 f={0,0,1},right={1,0,0};
    auto a=car(1,0,0,f,{}),b=car(2,0,6,f,{}),c=car(3,0,12,f,{}),d=car(4,0,-6,f,{});
    {
        std::vector<RoadHull> traffic{a,b,c,d,car(5,6,0,f,{}),car(6,-1,5,f,{})};
        for(auto& row:traffic)row.onRoute=row.controllable=row.canMakeRoom=true;
        traffic[2].noseBlocked=true;
        traffic[5].team=2;
        std::vector<RoadConflict> collisions(traffic.size());
        openRearLane(traffic,collisions);
        demand(traffic[1].yieldRear&&traffic[0].yieldRear&&traffic[3].yieldRear&&
               collisions[3].blocker==&traffic[0]&&!traffic[4].yieldRear&&!traffic[5].yieldRear,
               "Reverse request failed to propagate along an aligned queue");
        auto leader=traffic[2];leader.stalled=true;
        auto tail=traffic[1];tail.position.z=leader.position.z-(leader.rear+tail.front+.48f+1.22f);
        const float room=reverseRoom(leader,{leader,tail},0);
        demand(room>1.f&&room<1.22f&&roadLane(leader,{leader,tail},-1,0,room)&&
               !roadLane(leader,{leader,tail},-1,0,1.25f),"A short safe reverse was rounded up or discarded");
        tail.position.z+=1.f;
        demand(reverseRoom(leader,{leader,tail},0)==0,"Insufficient stopping margin for reverse");
        leader.velocity=V3{0,0,-2};
        demand(reverseRoom(leader,{leader,tail},0)==0,"Carried speed into a short reverse");
        traffic[1].human=true;
        for(auto& row:traffic)row.yieldRear=false;
        collisions.assign(traffic.size(),{});
        openRearLane(traffic,collisions);
        demand(!traffic[0].yieldRear&&!traffic[1].yieldRear&&!traffic[3].yieldRear,
               "Reverse request crossed a human driver");
    }
    {
        auto hull=a;hull.rear=3.4f;hull.front=1.8f;
        const auto check=[&](RoadEnvelope volume,float gear,float turn,float span){
            for(unsigned i=0;i<=32;++i){
                const float t=float(i)/32.f;
                const auto pose=hull.motion(gear,turn,span*t,.8f*t);
                const V3 across={pose.facing.z,0,-pose.facing.x};
                for(float along:{hull.front,-hull.rear})for(float x:{hull.halfWidth,-hull.halfWidth}){
                    const auto p=hull.position+pose.travel+pose.facing*along+across*x;
                    demand(std::hypot(p.x-volume.centre.x,p.z-volume.centre.z)<=volume.radius-.48f,
                           "A coordinated turn swept a corner outside its reservation");
                }
            }
        };
        for(float radius:{1.f,3.f,8.f})for(float span:{1.25f,2.2f,3.f,4.8f})
            for(float gear:{-1.f,1.f})for(float turn:{-1.f,-.4f,0.f,.4f,1.f}){
                hull.turnRadius=radius;
                auto volume=RoadEnvelope::swept(hull,gear,turn,span);
                check(volume,gear,turn,span);
                volume.include(RoadEnvelope::swept(hull,-1,0,3.f));
                check(volume,gear,turn,span);
                check(volume,-1,0,3.f);
            }
        demand(RoadEnvelope::swept(hull,1,0,1.25f).radius<RoadEnvelope::swept(hull,1,0,4.8f).radius,
               "Short movement reserved the entire exit lane");
    }
    std::vector<RoadHull> queue{d,a,b,c};
    auto allClear=[](float,float,float,uint32_t){return true;};
    auto blocked=[](float,float,float,uint32_t){return false;};
    auto roomForContact=[](float,float,float,uint32_t except){return except!=UINT32_MAX;};
    {
        auto lead=b,follow=a;
        lead.position.z=11.f;lead.queued=true;
        follow.velocity=f*6.f;
        std::vector<RoadHull> lane{follow,lead};
        demand(roadConflict(follow,lane,true).spacing,"Following vehicle consumed the blocked leader's escape space");
        lane[1].position.x=6;
        demand(!roadConflict(follow,lane,true).spacing,"Adjacent free lane was closed by a queue");
        lane[1].position.x=0;lane[1].team=2;
        demand(!roadConflict(follow,lane,true).blocker,"Attacking driver paced a hostile convoy");
        lane[1].team=1;lane[1].foot=true;
        demand(!roadConflict(follow,lane,true).blocker,"Pedestrian invoked queue pacing");
    }
    {
        auto pulling=a;pulling.stalled=true;
        auto beside=car(8,3.2f,-.6f,right,{});
        demand(maySlidePast(pulling,beside),"Interlocked friendly flank prevented a longitudinal exit");
        beside.position.x=-3.2f;
        demand(maySlidePast(pulling,beside),"Left and right flank checks diverged");
        beside.position.z=2.f;
        demand(!maySlidePast(pulling,beside),"Driving into a leading corner was approved");
        beside.position.z=-.6f;beside.team=2;
        demand(!maySlidePast(pulling,beside),"A hostile vehicle received a contact grant");
        beside.team=1;beside.velocity=f*2.f;
        demand(!maySlidePast(pulling,beside),"Contact grant outlived a moving neighbor");
        beside.velocity={};pulling.assembly=beside.assembly=19;
        demand(!maySlidePast(pulling,beside),"A vehicle tried to separate from its own load");
    }
    b.reversing=true;queue[2]=b;
    const auto risk=roadConflict(a,queue);
    demand(risk.blocker&&risk.blocker->key==2,"Failed to see a reversing leader");
    demand(!roadLane(a,queue,-1,0,4),"Reversed into the third vehicle");
    demand(!roadConflict(c,queue).blocker,"Lead vehicle stopped for a follower");
    {
        auto merging=a;merging.stalled=true;
        auto crossing=b;crossing.reversing=false;
        RoadConflict entry;entry.blocker=&crossing;entry.gap=1.7f;
        auto slot=[](float drive,float steer,float extent,uint32_t contact){
            return drive>0&&steer==0.f&&extent<1.5f&&contact==UINT32_MAX;
        };
        TrafficMemory memory;
        auto roll=negotiateTraffic(merging,entry,memory,120,slot,true,.3f,true);
        demand(roll.action==C::Pass&&roll.steer==0.f&&roll.throttle>0&&roll.throttle<.7f&&
               roll.contact==UINT32_MAX,"Priority driver did not follow the verified narrow lane");
        bfnav::TrafficCoordinator allocator;
        std::vector<bfnav::WaitEdge> gap{{1,2,true,false,bfnav::Escape::Advance},
                                         {3,1,true,false,bfnav::Escape::Advance}};
        allocator.update(96,{},gap);
        allocator.update(126,{},gap);
        demand(allocator.decision(3).action==bfnav::PassageAction::Wait&&
               allocator.decision(1).action==bfnav::PassageAction::Maneuver,
               "Queue follower entered a reserved gap");
    }
    {
        auto retreat=a;retreat.reversing=retreat.stalled=retreat.requestedReverse=true;
        auto leader=b;leader.reversing=false;leader.position.z=4.f;
        std::vector<RoadHull> lane{retreat,leader};
        TrafficMemory reversing;
        auto clear=[&](float drive,float steer,float length,uint32_t contact){
            return roadLane(retreat,lane,drive,steer,length,contact);
        };
        demand(negotiateTraffic(retreat,roadConflict(retreat,lane,true),reversing,50,clear).action==C::Reverse,
               "A forward blocker cancelled a safe reverse command");
        auto foot=d;foot.foot=true;foot.team=2;foot.position.z=-3.1f;foot.front=foot.rear=.4f;
        lane.push_back(foot);
        demand(negotiateTraffic(retreat,roadConflict(retreat,lane,true),reversing,56,clear).action!=C::Reverse,
               "A reverse request ignored an actor behind the driver");
    }
    TrafficMemory state;
    demand(negotiateTraffic(a,risk,state,30,blocked).action==C::Brake,"Did not wait for leader");
    demand(negotiateTraffic(a,risk,state,180,blocked).action==C::Brake,"Pushed through scenery");
    b.reversing=false;b.position.z=5;
    std::vector<RoadHull> jam{a,b,c,d};
    auto close=roadConflict(a,jam);
    demand(close.blocker,"No queue hazard");
    const auto push=negotiateTraffic(a,close,state,180,roomForContact);
    demand(push.action==C::Nudge&&push.throttle>0&&push.throttle<.4f&&push.contact==2,"Bounded nudge missing");
    demand(negotiateTraffic(a,close,state,199,roomForContact).action==C::Brake,"Nudge repeated before cooldown");
    b.human=b.foot=true;b.key=0;jam[1]=b;close=roadConflict(a,jam);
    negotiateTraffic(a,close,state,220,blocked);
    const auto tap=negotiateTraffic(a,close,state,330,roomForContact);
    demand(!close.blocker&&tap.action==C::Free,"Advancing vehicle yielded to a player on foot");
    b.foot=false;jam[1]=b;close=roadConflict(a,jam);
    negotiateTraffic(a,close,state,331,blocked);
    const auto slowPush=negotiateTraffic(a,close,state,440,roomForContact);
    demand(slowPush.action==C::Nudge&&slowPush.contact==0&&slowPush.throttle<.4f,
           "Stationary friendly player vehicle lost bounded contact");
    b.velocity=f*1.3f;jam[1]=b;
    demand(negotiateTraffic(a,roadConflict(a,jam),state,446,roomForContact).action!=C::Nudge,"Kept pushing moving player");
    b=car(2,0,10,-f,-f*3.f);
    std::vector<RoadHull> meet{a,b};
    TrafficMemory m1,m2;
    const auto left=negotiateTraffic(a,roadConflict(a,meet),m1,60,allClear);
    const auto opposite=negotiateTraffic(b,roadConflict(b,meet),m2,60,allClear);
    demand(left.action==C::Pass&&opposite.action==C::Pass&&left.steer*opposite.steer>0,"Oncoming traffic chose the same world lane");
    a.velocity=f*4.f;
    b=car(2,-6,6,right,right*4.f);
    std::vector<RoadHull> cross{a,b};
    const auto first=roadConflict(a,cross),second=roadConflict(b,cross);
    demand(first.crossing&&second.crossing&&first.giveWay!=second.giveWay,"Ambiguous crossing priority");
    // Rebuild a connected queue in a different scan order. Each waiting
    // driver receives one turn before the first driver is selected again.
    std::vector<RoadHull> convoy{a,b,c,d};
    for(auto& h:convoy){h.velocity=V3{};h.stalled=true;h.advancing=true;}
    std::set<uint32_t> turns;
    bfnav::TrafficCoordinator road;
    std::vector<bfnav::WaitEdge> standing;
    for(size_t i=0;i<convoy.size();++i)
        standing.push_back({convoy[i].key,convoy[(i+1)%convoy.size()].key,true,false,bfnav::Escape::Reverse});
    road.update(108,{},standing);
    for(unsigned frame:{144u,216u,288u,360u}){
        std::rotate(convoy.begin(),convoy.begin()+1,convoy.end());
        std::vector<RoadConflict> hazards(convoy.size());
        for(size_t i=0;i<convoy.size();++i)hazards[i].blocker=&convoy[(i+1)%convoy.size()];
        std::rotate(standing.begin(),standing.begin()+1,standing.end());
        road.update(frame,{},standing);
        size_t permitted=0;
        for(size_t i=0;i<convoy.size();++i){
            auto& h=convoy[i];
            TrafficMemory memory;
            auto clearRear=[](float drive,float,float,uint32_t){return drive<0;};
            const auto action=negotiateTraffic(h,hazards[i],memory,frame,clearRear,true,{},true);
            const auto assigned=road.decision(h.key).action;
            if(assigned==bfnav::PassageAction::Maneuver){
                ++permitted;turns.insert(h.key);
                demand(action.action==C::Reverse,"Priority driver did not use its free rear");
            }else demand(assigned==bfnav::PassageAction::Wait,"Several blocked vehicles moved on one turn");
        }
        demand(permitted==1,"No unique driver for blocked queue");
    }
    demand(turns.size()==4,"Nearest-neighbour changes starved a waiting driver");
    auto ahead=car(42,0,18,f,V3{});
    auto exit=V3{0,0,15};
    demand(blockedRoadExit(a,exit,{a,ahead})==42,"Follower entered a blocked single-lane exit");
    ahead.team=2;
    demand(blockedRoadExit(a,exit,{a,ahead})==UINT32_MAX,"Hostile convoy claimed the exit");
    ahead.team=a.team;ahead.foot=true;
    demand(blockedRoadExit(a,exit,{a,ahead})==UINT32_MAX,"Pedestrian reserved the bridge");
    b.position.y=7;cross[1]=b;
    demand(!roadConflict(a,cross).blocker,"Bridge traffic stopped a vehicle below it");
}
void groundCandidates(){
    struct Sample {AiSpawnWorldPosition at{}; float radius=0;uint32_t key=0;};
    AiInformationHandles ids;
    AiInformationGrid grid(19,11,{-12,-18},{1024,640},{
        ids,[](void* raw)->const AiSpawnWorldPosition&{return static_cast<Sample*>(raw)->at;},
        [](void* raw){return static_cast<Sample*>(raw)->radius;},[](void*){}});
    std::mt19937 rng(675);
    auto next=[&]{return AiSpawnWorldPosition{float(rng()%1100)-50,0,float(rng()%760)-80};};
    std::array<Sample,320> records;
    for(auto& sample:records){
        sample.at=next();sample.radius=float(rng()%136);
        sample.key=ids.add(&sample);grid.addInfo(sample.key);
    }
    for(int i=0;i<768;++i){
        auto& record=records[i%records.size()];
        if(i%11==0)ids.clearValue(record.key);
        else {record.at=next();grid.addAndUpdatePosition(record.key);}
        const auto at=next();
        const AiSpawnPosition p{at[0],at[2]};const float r=float(rng()%148);
        std::vector<uint32_t> expected{11},actual{11},calls,expectedCalls;
        const auto filter=[&](void* raw){
            auto key=static_cast<Sample*>(raw)->key;
            calls.push_back(key);return key%3!=0;
        };
        grid.withinCircle(p,r,expected,filter);
        calls.swap(expectedCalls);
        grid.withinPlanCircle(p,r,actual,filter);
        demand(expected==actual&&calls==expectedCalls,"Plan grid changed overlap, filter order or stale handles");
    }
}
void planRotation(){
    constexpr size_t count=256;
    const auto owner=std::this_thread::get_id();
    FrameWorkers pool;pool.measure=true;
    FrameWorkers::Scope scope(pool);
    if(!pool.capacity())return;
    AiBotRuntime runtime;
    runtime.measurePlans=true;
    std::array<AiBotRuntimeEntry,count> slots;
    std::array<unsigned,count> prepared{},applied{},sent{};
    std::array<AiLiveInformation,count> physical;
    std::array<bool,count> alive;
    std::array<bool,count> waiting{},noEquipment{};
    std::array<unsigned,count> queued{};
    alive.fill(true);
    double timer=0;
    AiBotRuntimeProviders providers;
    providers.budgetTime=[&]{return timer;};
    providers.deltaTime=[]{return 1./30;};
    providers.botSkill=[]{return .9f;};
    for(size_t i=0;i<count;++i){
        auto& e=slots[i];
        e.currentEquipment=[&,i]{return noEquipment[i]?nullptr:&physical[i];};
        e.isDead=[&,i]{return !alive[i];};
        e.lod=[i]{return int(i%3);};
        e.reset=[&,i]{
            demand(queued[i]==0&&slots[i].missedPlans==0,"Dead slot retained work or debt");
            waiting[i]=false;
        };e.setCurrentEquipment=[](uint32_t){};e.setPlayerAlive=[](bool){};
        e.planWork=[&,i]()->AiBotRuntimeEntry::PlanWork{
            demand(std::this_thread::get_id()==owner,"Admission raced the owner");
            if(i%5==0||noEquipment[i])return {};
            return [&,i]{++prepared[i];++queued[i];};
        };
        e.executePlan=[&,i](double){
            demand(std::this_thread::get_id()==owner,"Ordered plan moved off owner");
            ++applied[i];
            demand(queued[i]<=1,"A route advanced twice");
            queued[i]=0;
            timer+=1.;
        };
        e.hasPlan=[]{return true;};
        e.hasDefaultPlan=[]{return false;};
        e.updatePlayerAction=[&,i](bool late){
            demand(!late||!waiting[i],"Live slot starved during a roster change");
            waiting[i]=late;
            demand(!queued[i],"Unconsumed work escaped its tick");
            demand(std::this_thread::get_id()==owner,"Input escaped the ordered phase");
            ++sent[i];
        };
        runtime.add(e,false);
    }
    // Even an exhausted budget must rotate the entire queue, including
    // entries with no parallel leaf. A dead slot cannot retain work.
    for(int i=0;i<60;++i)runtime.executePlans(1.,providers);
    for(size_t i=0;i<count;++i)
        demand(applied[i]==30&&sent[i]==60&&prepared[i]==(i%5?30u:0u),"Unbalanced plan updates");
    demand(runtime.planStats.longestWait==1,"Active plan lost two consecutive ticks");
    alive[15]=false;alive[43]=false;
    runtime.executePlans(1.,providers);
    demand(runtime.dead().size()==2&&applied[15]==30&&prepared[43]==30,"Dead slot ran queued work");
    alive[43]=true;runtime.promoteLiving();
    runtime.executePlans(1.,providers);runtime.executePlans(1.,providers);
    demand(runtime.active().size()==255&&applied[43]==31&&prepared[43]==31,"New life did not rejoin rotation");
    for(int frame=0;frame<60;++frame){
        std::mt19937 rand(193u+unsigned(frame));
        for(size_t i=0;i<slots.size();++i){
            alive[i]=rand()%9!=0;
            noEquipment[i]=rand()%13==0;
            if(noEquipment[i])waiting[i]=false;
        }
        runtime.promoteLiving();
        runtime.executePlans(1.,providers);
    }
    demand(runtime.planStats.longestWait==1,"Lost fairness across deaths and new equipment");
    demand(pool.stats[size_t(FrameWorkers::Stage::Plans)].items>0,"Plan batch was never submitted");
}
void layers(){
    auto open=ground(0,0,0);
    auto leftOnly=ground(32,0,side);
    const auto split=AiStrategicMap::fromLocal(leftOnly);
    demand(aiConnectedStrategicLayer(split,leftOnly,{9,0,25})==0,"West layer changed");
    demand(aiConnectedStrategicLayer(split,leftOnly,{51,0,25})==1,"East layer changed");
    demand(aiConnectedStrategicLayer(split,leftOnly,{32,0,25})==-1,"Blocked pixel admitted");
    demand(aiConnectedStrategicLayer(split,open,{21,0,25})==-1,"Ambiguous layers merged");
    auto single=AiStrategicMap::fromLocal(open);
    auto isolated=ground(20,0,side);
    demand(aiConnectedStrategicLayer(single,isolated,{9,0,25})==-1,"Disconnected layer admitted");
    demand(aiConnectedStrategicLayer(single,isolated,{45,0,25})==0,"Connected anchor rejected");
    demand(aiConnectedStrategicLayer(single,open,{side,0,25})==-1,"Out-of-map pixel admitted");
    auto empty=AiStrategicMap::constructed(0,bits,bits);
    demand(aiConnectedStrategicLayer(empty,open,{10,0,20})==-1,"Inactive layer invented");
}
void sharing(){
    const auto local=ground(0,0,0);
    auto map=AiStrategicMap::fromLocal(local);
    AiBotPath first;
    first.encodedStart=AiMapPosition{12,0,90};first.encodedGoal=AiMapPosition{212,0,90};
    first.phase=AiBotPathPhase::Strategic;first.targetXZ={212.5f,90.75f};
    auto second=first;second.encodedStart=AiMapPosition{38,0,67};
    second.encodedGoal=AiMapPosition{221,0,98};second.targetXZ={221.1f,98.3f};
    RouteField field(map,*first.encodedGoal);
    unsigned budget=0;
    demand(!field.find(first,budget)&&first.strategic.empty(),"Budget changed the original route");
    budget=80;
    demand(field.find(first,budget)&&first.phase==AiBotPathPhase::Local,"No connected strategic path");
    demand(first.strategic.size()==3,"Strategic route omitted a leg");
    demand(field.matches(map,*second.encodedGoal)&&!field.matches(map,{214,1,93}),"Layer cache alias");
    budget=0;
    demand(field.find(second,budget)&&second.strategic.size()==3,"Trusted suffix not reused");
    first.strategic.pop_front();
    demand(second.strategic.size()==3&&first.targetXZ[0]==212.5f&&second.targetXZ[0]==221.1f,"Shared mutable path or destination");
    const auto walled=ground(128,0,side);
    auto disconnected=AiStrategicMap::fromLocal(walled);
    RouteField isolated(disconnected,*second.encodedGoal);
    second.strategic.clear();second.phase=AiBotPathPhase::Strategic;budget=64;
    demand(!isolated.find(second,budget)&&second.strategic.empty(),"Route crossed an unlinked shore");
}
void passages(){
    auto open=ground(0,0,0),wall=ground(115,68,152),split=ground(115,0,side);
    const AiMapPoint start{76,100},end{152,100};
    demand(!originalAiMapTrace(wall,start,end),"Fixture needs a detour");
    for(bool smooth:{false,true}){
        Passage field(end,smooth?open:wall,smooth?wall:open);
        std::deque<AiMapPosition> path;
        for(unsigned i=0;i<96&&path.empty();++i){unsigned work=768;field.route(start,work,path);}
        demand(!path.empty(),"Corridor not found");
        auto p=start;
        for(auto q:path){
            const AiMapPoint to{float(q.x),float(q.z)};
            demand(originalAiMapTrace(wall,p,to),"Path cut a blocked corner");
            p=to;
        }
        demand(p==end,"Local exit changed");
    }
    Bytes corridor(side*side,0);
    for(unsigned row=0;row<side;++row)if(row!=113)corridor[row*side+115]=1;
    auto thin=AiCellMap::raster(AiCellMapLayout::local(0,bits,bits),corridor);
    Passage gate(end,thin,thin);
    std::deque<AiMapPosition> gap;
    for(unsigned i=0;i<96&&gap.empty();++i){unsigned work=768;gate.route(start,work,gap);}
    demand(!gap.empty(),"One-cell crossing was missed");
    auto last=start;
    for(auto q:gap){
        const AiMapPoint to{float(q.x),float(q.z)};
        demand(originalAiMapTrace(thin,last,to),"Crossed outside the real doorway");
        last=to;
    }
    demand(last==end,"One-cell crossing lost its goal");
    Passage field(end,split,open);
    std::deque<AiMapPosition> path;
    for(unsigned i=0;i<96;++i){unsigned work=768;demand(!field.route(start,work,path)&&path.empty(),"Local wall crossed");}
}
void avoidance(){
    const AiMapPoint start{0,0},goal{0,40};
    Detour held;
    demand(!held.choose(start,goal,60,2,[](auto){return false;})&&!held.heading,
        "Agent crossed a closed corridor");
    Detour dynamic;
    demand(dynamic.choose(start,goal,60,2,[](auto){return true;}),"Clear path rejected");
    demand(dynamic.moving(start,65)&&!dynamic.moving(start,102),"Failed progress did not expire");
    demand(dynamic.choose(start,goal,102,2,[](auto){return true;})&&std::fabs(dynamic.step[0])>1,
        "Agent repeatedly drove into the same obstacle");
    for(unsigned shoulder:{0u,1u}){
        Detour turn;
        auto p=start;
        for(unsigned frame=60;frame<=390;frame+=28){
            auto open=[&](AiMapPoint q){
                // A long wall spans the direct approach. Check the whole
                // segment, including diagonals across the two near corners.
                for(int n=0;n<=30;++n){
                    float x=p[0]+(q[0]-p[0])*n/30.f,z=p[1]+(q[1]-p[1])*n/30.f;
                    if(std::fabs(x)<3.f&&z>=2.f&&z<=9.f)return false;
                }
                return true;
            };
            if(!turn.choose(p,goal,frame,shoulder,open))break;
            demand(open(turn.step),"Detour intersected the wall");
            p=turn.step;turn.moving(p,frame+20);
        }
        demand(!turn.active&&p[1]>8.f&&Detour::distance(p,goal)<35.f,"Wall following made no progress");
    }
}
void shallows(){
    LandingProgress boat;
    boat.observe({10,10},1);
    boat.observe({10,10},160);
    demand(!boat.ready(160,0,.2f,true,false),"Crew left a shallow departure dock");
    boat.observe({41,12},180);
    demand(!boat.ready(181,0,1.5f,false,false),"Crew left during a brief pause");
    boat.observe({46,12},210);
    demand(!boat.ready(232,0,1.5f,false,false),"Crew left a slow moving hull");
    boat.observe({46,12},300);
    demand(!boat.ready(300,0,4.f,false,false),"Crew left a deep-water queue");
    demand(!boat.ready(300,3.f,.35f,true,true),"Crew left during an approach");
    demand(boat.ready(300,0,1.2f,false,false),"Stuck shallow-water approach not recognized");
    demand(boat.ready(300,0,-.1f,true,false),"Grounded hull did not release crew");
    auto coast=[](float depth,bool passable,float slope){
        return findShore({50,50},{1,0},5.f,4.f,[=](AiSpawnPosition p)->std::optional<ShoreCell>{
            if(p[0]<60)return ShoreCell{depth,5.f-depth,1.f,false};
            return ShoreCell{-.7f,5.7f,slope,passable};
        });
    };
    const auto dry=coast(1.2f,true,.87f);
    demand(dry&&(*dry)[0]>=60,"No route from a shallow hull to dry land");
    demand(!coast(4.f,true,1),"Crew sent across a deep channel");
    demand(!coast(.4f,false,1),"Crew sent into a non-walkable bank");
    demand(!coast(.4f,true,.2f),"Crew sent up a cliff");
    const AiSpawnPosition stern{50,33},hull{50,43},beach{50,65};
    auto right=aroundHull(stern,hull,beach,4.f,1);
    auto left=aroundHull(stern,hull,beach,4.f,0);
    demand(right[0]>54&&left[0]<46&&right[1]==stern[1],"Stern crew turned through the hull");
    const auto past=aroundHull(right,hull,beach,4.f,1);
    demand(past[1]>hull[1]&&aroundHull(past,hull,beach,4.f,1)==beach,"No onward beach approach");
    auto distant=findShore(stern,{0,1},1,1.f,[](AiSpawnPosition p)->std::optional<ShoreCell>{
        return p[1]<65?ShoreCell{.5f,.5f,1.f,false}:ShoreCell{-.6f,1.6f,1.f,true};
    },44.f);
    demand(distant&&(*distant)[1]>=65,"Stern outside initial shore search radius");
    boat.committed=300;boat.shore={48,12};
    demand(boat.ready(305,0,1.8f,false,true),"Crew could not finish disembarking");
    boat.observe({41,122},1000);
    demand(!boat.ready(1000,0,1.f,true,false),"Stale landing followed a new generation");
}
void landing(){
    AiLandingZone zone;
    zone.minimum={100,200};zone.maximum={180,270};zone.direction=3;
    const AiLandingZone* published=nullptr;
    AiGroundOrderResult trip;
    trip.kind=AiStrategicOrderKind::RequiresLandingZone;
    trip.landingRadius=100;trip.searchType=0;
    trip.precedingPoints.push_back({V3{130,0,60},0});
    trip.checkedApproach=AiSpawnPosition{130,214};trip.useLandingTolerance=true;
    auto path=originalAiBeachLandingOrder(trip,true,{&zone},V3{130,0,32},published,
            []{return .5f;},[](int,AiSpawnPosition){return true;});
    demand(published==&zone&&path->radius()==100,"Wrong transit area or radius");
    AiWaypointServices s;s.maximumPathPositionRemovalDistance=[]{return 1.f;};
    path->clearChanged();path->urgency({130,0,60},s);
    V3 goal{};
    demand(path->changed()&&path->radius()<10&&path->goalPoint(goal)&&goal.z==214,
        "Sea-sector radius or position persisted into the landing");
    path->clearChanged();path->urgency({130,0,125},s);
    demand(!path->changed()&&!dynamic_cast<AiBeachWaypoints&>(*path).insideLandingZone(),"Stopped in open water");
    path->urgency({130,0,210},s);
    demand(path->changed()&&dynamic_cast<AiBeachWaypoints&>(*path).insideLandingZone(),"Beach arrival lost");
}
void fieldPreferences(){
    TacticalContext quiet;quiet.sampled=60;
    const auto neutral=tacticalWeights(quiet);
    demand(neutral.move==1&&neutral.fire==1&&neutral.cover==1&&neutral.idle==1&&
           neutral.forGenerator("customModBehavior")==1,"Neutral context changed a mod behavior");
    auto sound=quiet;sound.heard=true;
    const auto listen=tacticalWeights(sound);
    demand(listen.scout>1&&listen.fire==1&&listen.cover==1,"A noise invented a target");
    auto rifle=quiet;rifle.seen=1;rifle.range=60;rifle.assault=rifle.transit=true;
    rifle.gun(4,190,8,true);
    const auto aimed=tacticalWeights(rifle);
    demand(aimed.fire>1&&aimed.cover==1,"Clear shot failed to gain preference");
    auto dry=quiet;dry.range=60;dry.seen=1;dry.gun(4,190,0,true);
    demand(tacticalWeights(dry).fire<1,"An empty weapon retained combat confidence");
    dry.gun(5,90,-1,false);
    demand(tacticalWeights(dry).fire>1,"Unlimited ammunition or secondary weapon was lost");
    auto distant=quiet;distant.seen=1;distant.range=230;distant.assault=true;
    distant.gun(6,135,10,true);
    demand(tacticalWeights(distant).move>1&&tacticalWeights(distant).fire==1,
           "Out-of-range enemy was treated as a clear shot");
    auto hurt=rifle;hurt.health=.23f;hurt.direct=hurt.flanked=true;
    hurt.escapeAlignment=-.8f;hurt.seen=4;
    const auto exposed=tacticalWeights(hurt);
    hurt.escapeAlignment=.8f;
    demand(exposed.move<1&&exposed.cover>aimed.cover&&tacticalWeights(hurt).move>1,
           "An actual withdrawal order was penalized under fire");
    hurt.vehicle=true;hurt.critical=true;
    demand(tacticalWeights(hurt).change>1&&tacticalWeights(hurt).cover>1,
           "Damaged vehicle ignored danger");
    auto squad=quiet;squad.wounded=2;squad.nearFriends=3;squad.advancing=2;
    squad.transit=squad.assault=true;
    demand(tacticalWeights(squad).move>1&&tacticalWeights(squad).assist>1,
           "Infantry ignored friendly support or casualties");
    squad.current=12;squad.stableUntil=78;
    auto w=tacticalWeights(squad);
    demand(preferenceFor(squad,w,"BBMoveTo",12,66)>w.move&&
           preferenceFor(squad,w,"BBMoveTo",12,79)==1&&
           preferenceFor(squad,w,"customModBehavior",12,66)==1,
           "Tactical memory survived expiry or changed an unsupported action");
    for(unsigned i=0;i<512;++i){
        auto v=rifle;v.health=float(i%11)/10;v.seen=uint8_t(i%32);
        v.nearFriends=uint8_t(i/2);v.wounded=uint8_t(i%19);
        v.vehicle=i&1;v.flanked=i&2;v.direct=i&4;v.critical=i&8;v.congested=i&16;
        const auto r=tacticalWeights(v);
        for(auto n:{"BBFire","BBFireInfantery","BBFireLargeBore","BBMoveTo","BBChange",
                    "BBTakeCoverInfantry","BBMedicAssist","BBScout","BBIdle","BBAvoid","BBChangeLandingCraft"}){
            const float score=preferenceFor(v,r,n,7,61);
            demand(std::isfinite(score)&&score>=.65f&&score<=1.5f,
                   "Context factor overwhelmed original eligibility");
        }
    }
}
void blockedOrders(){
    // A scripted destination fully surrounded by invalid vehicle pixels.
    Bytes cells(side*side,0);
    for(unsigned z=104;z<128;++z)
        for(unsigned x=108;x<132;++x)cells[z*side+x]=1;
    const auto map=AiCellMap::raster(AiCellMapLayout::local(0,bits,bits),cells);
    AreaApproaches points(map,{120,116},36);
    const auto west=points.select({22,116},[](AiMapPoint p){return p[0]<108;});
    const auto east=points.select({194,116},[](AiMapPoint p){return p[0]>132;});
    demand(west&&east&&!map.pixel(uint32_t((*west)[0]),uint32_t((*west)[1]))&&
           !map.pixel(uint32_t((*east)[0]),uint32_t((*east)[1]))&&
           !points.select({12,116},[](AiMapPoint){return false;}),
           "Staging fallback used an invalid or disconnected sector");
    AiMoveToWaypoints route(4,2,std::vector<AiMoveToWaypoint>{{V3{45,0,46},5},{V3{120,0,116},7}});
    route.approachFlag({120,0,116},{120,0,116},6);
    route.replaceInvalidPoint(1,{(*west)[0],0,(*west)[1]});
    demand(!route.hasFlag()&&route.points().front().position.x==45&&
           route.points().back().strategicObject==7&&route.points().size()==2,
           "A perimeter approach changed the strategic mission or the capture radius");
}
void strategicHandover(){
    auto move=[](int id){
        return std::make_unique<AiMoveToWaypoints>(2.f,2u,std::vector<V3>{{float(id),1,2}},id);
    };
    AiBotWaypoints list;
    auto which=[&]{V3 p{};demand(list.require().goalPoint(p),"Missing objective");return int(p.x);};
    list.replace(move(9));
    auto interim=move(3);
    demand(list.stageHome(interim,41,1,3)&&!interim&&which()==9,"Returned to base before allocation");
    list.replace(move(7));
    demand(!list.finishAllocation(41,1,7,true)&&which()==7,"A temporary local order superseded a strategic order");
    interim=move(3);list.stageHome(interim,41,1,3);
    demand(list.finishAllocation(41,1,-1,true)==list.get()&&which()==3,"Unallocated driver lost its local order");
    for(unsigned n=0;n<3;++n){
        interim=move(4);list.stageHome(interim,41,1,4);
        list.finishAllocation(n==0?42:41,1,n==1?7:-1,n!=2);
        list.finishAllocation(41,1,-1,true);
        demand(which()==3,"Stale fallback survived a transfer, reallocation or death");
    }
    list.replace(move(-1));interim=move(3);
    demand(!list.stageHome(interim,41,1,3)&&interim,"Local script was treated as a strategic order");
}
void capture(){
    AiWaypointServices services;
    services.maximumPathPositionRemovalDistance=[]{return 1.f;};
    services.area=[](int)->std::optional<AiWaypointArea>{return {};};
    const V3 goal={70,20,65};
    AiMoveToWaypoints wp(19,2,std::vector<V3>{V3{40,20,40},V3{80,20,70}},-1);
    wp.approachFlag(goal,goal,5);
    V3 p;
    demand(wp.radius()==19&&wp.goalPoint(p)&&p.x==40,"Intermediate strategic leg lost");
    wp.urgency({40,20,40},services);
    demand(wp.goalPoint(p)&&p.x==70&&wp.radius()<5,"Terminal tolerance stayed too large");
    demand(wp.urgency({64,20,65},services)>0&&!wp.completed(),"Assault stopped short");
    demand(wp.urgency({70,27,65},services)>0&&!wp.completed(),"Capture through a different floor");
    demand(wp.urgency({70,20,67},services)==0&&wp.completed(),"Capture not held");
    demand(wp.urgency({70,20,72},services)>0&&!wp.completed(),"Did not return to objective");
    AiMoveToWaypoints ordinary(19,2,std::vector<V3>{goal},-1);
    demand(ordinary.urgency({64,20,65},services)==0&&ordinary.completed(),"Ordinary order changed");
}
}
int main(){
    try{
        fieldPreferences();blockedOrders();strategicHandover();driverQueue();consecutiveSearchSlices();reusableSearch();drivingRoutes();deployment();secureFlags();observation();traffic();
        groundCandidates();planRotation();layers();sharing();passages();avoidance();shallows();landing();capture();
        std::cout<<"PASS driver queue, road targets, clearance, respawn waves, guard rotation, mobile observations, multi-vehicle traffic, plan rotation, ground candidate order, team navigation layers, shared routes, local obstruction, detours, shallows, landing and objective approach\n";
        return 0;
    }catch(const std::exception& e){
        std::cerr<<"FAIL "<<e.what()<<"\n";return 1;
    }
}
