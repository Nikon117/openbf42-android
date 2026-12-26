// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/mesh/async_routes.hpp"
#include "bfnav/mesh/route_tasks.hpp"
#include "bfnav/routing/ai_team_navigation.hpp"
#include "terrain.hpp"
#include "ai_waypoints.hpp"
#include "bfnav/routing/bfnav_surface.hpp"
#include <chrono>
#include <future>
#include <iostream>
#include <thread>
#include <atomic>

namespace {
using namespace bf;
using namespace bfnav::mesh;

void generationTest(){
    const AiMoveToWaypoint upper{{17,42,90},1},ground{{17,42,90},1,true};
    demand(upper.navigationPosition().y==42.f&&ground.navigationPosition().y==17.f,
           "Geometric height and lifted strategic order were conflated");
    AiBotPath path;
    path.phase=AiBotPathPhase::Local;
    path.strategic={{30,1,37},{43,2,19}};
    const auto gate=path.nextGate();
    demand(path.matchesGate(gate),"Active route gate rejected");
    path.strategic.pop_front();
    demand(!path.matchesGate(gate),"An outdated gate survived advancement");
    path.phase=AiBotPathPhase::Ready;
    demand(path.matchesGate({})&&!path.matchesGate(gate),"Terminal leg still used an old gate");
    path.reset();
    demand(!path.matchesGate({}),"Cancelled path accepted a route");
    using Pool=RouteTasks<int,int>;
    std::promise<void> started,resume;
    auto latch=resume.get_future();
    std::atomic<unsigned> calls{0};
    std::vector<int> sequence;
    Pool pool(512,1,[&](size_t,int task){
        ++calls;sequence.push_back(task);
        if(task==1){
            started.set_value();
            latch.wait();
        }
        return task;
    });
    auto first=pool.submit(15,1);
    started.get_future().wait();
    pool.background(2,[&]{sequence.push_back(-2);});
    pool.background(1,[&]{sequence.push_back(-1);});
    const auto replacement=pool.submit(15,2);
    pool.cancel(first);
    const auto cancelled=pool.submit(16,3);
    pool.cancel(cancelled);
    std::vector<Pool::Ticket> stale;
    for(int i=0;i<512;++i)stale.push_back(pool.submit(17,100+i));
    const bool pending=!pool.poll(first)&&!pool.poll(replacement);
    resume.set_value();
    pool.drain();
    demand(pending&&calls==3,"Nonblocking poll or pending-slot coalescing failed");
    demand(sequence==std::vector<int>({1,2,611,-1,-2}),"Live query or tile group priority changed");
    demand(!pool.poll(first)&&!pool.poll(cancelled)&&pool.poll(replacement)==2,"Cancelled or superseded path exposed");
    const auto last=stale.back();stale.pop_back();
    for(const auto ticket:stale)demand(!pool.poll(ticket),"Old generation returned");
    demand(pool.poll(last)==611&&!pool.poll(last),"Latest path must be consumed once");
}

void awaitReady(AsyncRoutes& service,const AiCellMap& map,Profile profile){
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while(!service.prepare(map,profile)){
        const auto totals=service.totals();
        demand(!totals.empty&&!totals.errors&&!totals.skipped&&std::chrono::steady_clock::now()<deadline,
               "Timed out publishing fixture mesh");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
Answer take(AsyncRoutes& service,AsyncRoutes::Ticket ticket){
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(std::chrono::steady_clock::now()<deadline){
        if(auto result=service.poll(ticket))return std::move(*result);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("Timed out waiting for fixture query");
}
void contactLayers(){
    Terrain terrain{};
    terrain.side=32;terrain.yScale=1;terrain.worldSize=128;terrain.waterLevel=-1;
    terrain.heightSamples.assign(32*32,2560);
    Scene scene{};
    Instance placed{};
    placed.mesh="fixture";placed.matrix=matrix_identity_float4x4;
    placed.matrix.columns[3]={64,10,0,1};
    scene.instances.push_back(placed);
    auto& levels=scene.meshes[placed.mesh].collisionLods;
    levels.resize(2);
    auto wall=[](CollisionMeshData& lod,float start,float end){
        const auto n=uint16_t(lod.vertices.size());
        lod.vertices.push_back({{0,0,start}});
        lod.vertices.push_back({{0,0,end}});
        lod.vertices.push_back({{0,5,end}});
        lod.vertices.push_back({{0,5,start}});
        lod.faces.push_back({{n,uint16_t(n+1),uint16_t(n+2)},1});
        lod.faces.push_back({{n,uint16_t(n+2),uint16_t(n+3)},1});
    };
    wall(levels[0],0,128);
    wall(levels[1],0,60);wall(levels[1],68,128);
    const auto& coarse=levels[0];
    Collider proxy{{64,10,0},{64,15,128},{},0};
    for(const auto& f:coarse.faces){
        auto v=[&](int i){return coarse.vertices[f.vertices[i]].position+V3{64,10,0};};
        proxy.triangles.push_back({v(0),v(1),v(2),f.material});
    }
    scene.colliders.push_back(std::move(proxy));
    const auto view=std::make_shared<bfnav::StaticCollision>(scene);
    demand(view->size()==1&&view->faces(0,true)->triangles.size()==4&&
           view->faces(0,false)->triangles.size()==2,"Physical collision projection lost one LOD");
    auto ground=[](float,float){return bfnav::SurfaceNav::Ground{10,1,-1};};
    bfnav::SurfaceNav local(scene,128,ground,view);
    demand(bool(local.trace({61,10,64},{67,10,64}))&&
           !local.trace({61,10,52},{67,10,52}),"Infantry must pass through the door, not the wall");
    demand(local.roadWalls({64,10,64},8,10.2f,12,0,false).blocked({61,10,64},{1,0,0},1,0,6)&&
           !local.roadWalls({64,10,64},8,10.2f,12,0,true).blocked({61,10,64},{1,0,0},1,0,6),
           "Vehicle probes did not respect contact LOD");
    const auto open=AiCellMap::constructed(AiCellMapLayout::local(0,7,7));
    const Profile soldier{.36f,1.8f,.55f,30,0,false};
    const Profile smallVehicle{1,2,.55f,25,0,true,true};
    const Profile largeVehicle{1,2,.55f,25,0,true,false};
    AsyncRoutes routes(terrain,scene,4,2,view);
    for(auto profile:{soldier,smallVehicle,largeVehicle}){
        awaitReady(routes,open,profile);
        auto ticket=routes.submit(2,open,profile,{{20,10,64},{108,10,64}});
        demand(ticket.has_value(),"Contact fixture was not ready");
        const auto result=take(routes,*ticket);
        const auto expected=profile.detailed()?State::WithinMask:State::Partial;
        demand(result.status==expected,"Tiled geometry and local physical contact disagreed");
    }
}
void stackedSurfaces(){
    Terrain terrain{};
    terrain.side=32;terrain.yScale=1;terrain.worldSize=128;terrain.waterLevel=-1;
    terrain.heightSamples.assign(32*32,2560);
    Scene scene{};
    const auto grid=AiCellMap::constructed(AiCellMapLayout::local(0,7,7));
    // An elevated, isolated bridge crosses a lower road and a tile boundary.
    // Both floors contain identical XZ test points but no connecting ramp.
    Collider deck{{10,12.55f,51},{118,12.55f,77},{},SIZE_MAX};
    const V3 a{10,12.55f,51},b{118,12.55f,51},c{10,12.55f,77},d{118,12.55f,77};
    deck.triangles={{a,c,d},{a,d,b}};
    scene.colliders.push_back(std::move(deck));
    bfnav::SurfaceNav elevated(scene,128,[](float,float){return bfnav::SurfaceNav::Ground{10,1,-1};});
    const auto support=elevated.roadSupport({60,12.55f,64},{66,10,64},0,false);
    demand(support&&std::fabs(support->height-12.55f)<.02f&&
           !elevated.roadSupport({60,10,64},{66,10,64},0,false),
           "Vehicle support jumped from the road onto the overhead deck");
    const auto lower=elevated.roadTrace({60,10,64},{66,10,64},0,false);
    demand(lower&&std::fabs(lower->height-10.f)<.02f,"Lower road lost under bridge");
    const Profile actor{.36f,1.8f,.55f,30,0,false};
    AsyncRoutes service(terrain,scene,8,2);
    awaitReady(service,grid,actor);
    for(unsigned i=0;i<4;++i){
        const bool upperStart=i&1,upperEnd=i&2;
        const float startY=upperStart?12.55f:10.f,goalY=upperEnd?12.55f:10.f;
        auto t=service.submit(i,grid,actor,{{30,startY,64},{101,goalY,64}});
        demand(t.has_value(),"Stacked layer admission failed");
        const auto result=take(service,*t);
        auto horizontal=service.submit(i,grid,actor,{{30,startY,64},{101,goalY,64},true});
        const auto level=take(service,*horizontal);
        demand(level.status==State::WithinMask&&!level.route.empty()&&
               std::fabs(level.route.back().y-startY)<.3f,"A planar order lost its connected layer");
        if(upperStart!=upperEnd){
            demand(result.status==State::Partial&&result.route.empty(),"Changed levels without a connecting ramp");
        }else{
            demand(result.status==State::WithinMask&&result.route.size()>=2,"Same-floor route lost at tile boundary");
            for(auto p:result.route)demand(std::fabs(p.y-startY)<.3f,"Route jumped to a parallel floor");
        }
    }
}
void tileTest(){
    Terrain terrain{};
    terrain.side=32;terrain.yScale=1;terrain.worldSize=128;terrain.waterLevel=-1;
    terrain.heightSamples.assign(32*32,2560);
    const auto layout=AiCellMapLayout::local(0,7,7);
    const auto open=AiCellMap::constructed(layout);
    Bytes pixels(128*128);
    for(int z=0;z<128;++z)for(int x=60;x<67;++x)
        if(z<73||z>=82)pixels[z*128+x]=1;
    const auto gate=AiCellMap::raster(layout,pixels);
    for(int z=73;z<82;++z)for(int x=60;x<67;++x)pixels[z*128+x]=1;
    const auto divided=AiCellMap::raster(layout,pixels);
    Scene scene{};
    const Profile soldier{.36f,1.8f,.55f,30,0,false};
    const Profile hull{1.5f,2.6f,.55f,25,0,true};
    AsyncRoutes service(terrain,scene,512,3);
    const Request order{{20,10,32},{108,10,32}};
    demand(!service.submit(0,open,soldier,order),"Order admitted before a mesh was published");
    awaitReady(service,open,soldier);awaitReady(service,gate,hull);awaitReady(service,divided,hull);
    auto totals=service.totals();
    demand(totals.ready==3&&totals.tiles==12&&totals.layers==3,"Wrong mesh cache or tile count");
    std::vector<AsyncRoutes::Ticket> tickets;
    for(int i=0;i<512;++i){
        const auto& grid=i%3==0?open:i%3==1?gate:divided;
        auto ticket=service.submit(i,grid,i%3?hull:soldier,order);
        demand(ticket.has_value(),"Ready mesh rejected a valid slot");
        tickets.push_back(*ticket);
    }
    for(int i=0;i<512;++i){
        auto answer=take(service,tickets[i]);
        if(i%3==2){
            demand(answer.status==State::Partial&&answer.route.empty(),"Incomplete route escaped");
            continue;
        }
        demand(answer.status==State::WithinMask&&answer.route.size()>=2,"Valid tiled corridor missing");
        if(i%3==1){
            bool reachedGate=false;
            for(size_t j=1;j<answer.route.size();++j){
                const auto a=answer.route[j-1],b=answer.route[j];
                reachedGate|=b.z>=73;
                demand(tactics::roadGridTrace(gate,{a.x,a.z},{b.x,b.z}),"Route cuts through RFA corner");
            }
            demand(reachedGate,"Cross-tile route ignored closed gate");
        }
    }
    auto high=service.submit(0,open,soldier,{{20,30,32},order.to});
    demand(high&&take(service,*high).status==State::NoStart,"Upper floor matched ground");
    for(int i=0;i<12;++i){
        AsyncRoutes changing(terrain,scene,8,2);
        changing.prepare(gate,hull);
        if(i&1)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    for(int i=0;i<512;++i)service.submit(i,open,soldier,order);
    // The scope closes while queries remain pending. Do not drain the queue.
}
}
void runMeshTests(){
    generationTest();tileTest();contactLayers();stackedSurfaces();
    std::cout<<"PASS BFNav live tiles, 512 mixed queries, contact LOD, bridge separation, map barriers, height, churn, cancellation and round teardown\n";
}
