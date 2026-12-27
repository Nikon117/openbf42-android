// SPDX-License-Identifier: GPL-3.0-or-later
// Recorded-order verification uses the same tile builder and Detour query as a live round.
#include "ai_navigation.hpp"
#include "bfnav/routing/ai_team_navigation.hpp"
#include "binary.hpp"
#include "conquest.hpp"
#include "scene.hpp"
#include "terrain.hpp"
#include "DetourCommon.h"
#include "DetourNavMeshBuilder.h"
#include "DetourNavMeshQuery.h"
#include "Recast.h"
#include "bfnav/mesh/route_tasks.hpp"
#include "bfnav/mesh/tiled_mesh.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

namespace bf::navtest {
using namespace bfnav::mesh;
namespace {
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point start){
    return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}
// Use recorded orders, never the exact position of an unobserved enemy.
// The trace stores waypoint XZ only, so its endpoint is projected on
// terrain. Report missing endpoints separately from unreachable paths.
std::vector<Request> requests(const Terrain& terrain,const std::string& name,bool vehicle){
    std::ifstream stream(name);
    demand(bool(stream),"Pass an existing mod_test behavior trace from this level");
    std::set<std::tuple<int,int,int>> selected;
    std::set<int> drivers;
    std::vector<Request> out;
    for(std::string row;std::getline(stream,row)&&out.size()<512;){
        if(row.empty())continue;
        if(row[0]=='T'){drivers.clear();continue;}
        if(row[0]=='Q'){drivers.insert(std::stoi(row.substr(2)));continue;}
        if(row[0]!='B')continue;
        std::istringstream s(row);
        char mark;
        int slot,side,role,id,locked,invalid,lod,wp,complete,failed,destination;
        uint32_t equipment;
        float x,y,z,gx,gz;
        std::string action,choice;
        s>>mark>>slot>>side>>equipment>>role>>x>>y>>z>>action>>choice>>id>>locked>>invalid>>lod
         >>wp>>complete>>failed>>destination>>gx>>gz;
        if(!s||wp!=1||complete||failed||!destination||locked||invalid||action!="BBMoveTo")continue;
        if(vehicle?(role!=1||!drivers.count(slot)):role!=0)continue;
        if(!(gx>=0&&gz>=0&&gx<terrain.worldSize&&gz<terrain.worldSize&&std::isfinite(y)))continue;
        if(std::hypot(x-gx,z-gz)<15.f)continue;
        if(!selected.emplace(slot,int(gx/8),int(gz/8)).second)continue;
        const auto h=terrain.facetedCollisionSurfaceAt(gx,gz).height;
        out.push_back({{x,y,z},{gx,h,gz},true});
    }
    return out;
}
void validate(const dtNavMesh& nav,const AiCellMap& map,const Source& src,
              const ConquestCatalog& flags,const std::string& trace,unsigned lanes){
    auto todo=requests(src.ground,trace,src.agent.vehicle);
    demand(!todo.empty(),"No valid ground orders in this trace");
    const Connectivity connectivity(nav);
    Query serial(nav,map,connectivity,src.mask!=nullptr);
    for(size_t i=0;i<flags.points.size();++i){
        const auto& flag=flags.points[i];if(flag.unableToChangeTeam)continue;
        float p[3]{};
        const auto hit=serial.snap(flag.position,flag.radius,2.8f,p);
        const bool usable=hit&&p[0]>=0&&p[2]>=0&&p[0]<src.ground.worldSize&&p[2]<src.ground.worldSize&&
                          std::hypot(p[0]-flag.position.x,p[2]-flag.position.z)<flag.radius;
        std::cout<<"NAV_FLAG index="<<i<<" insideXZ="<<usable;
        if(usable)std::cout<<" x="<<p[0]<<" y="<<p[1]<<" z="<<p[2]
            <<" declared="<<int(!map.pixel(uint32_t(p[0]),uint32_t(p[2])));
        std::cout<<std::endl;
    }
    std::vector<Answer> expected;
    std::array<unsigned,6> counts{};
    for(const auto& job:todo){
        auto answer=serial.solve(job);expected.push_back(answer);++counts[size_t(answer.status)];
        if(answer.status==State::NoStart||answer.status==State::NoGoal){
            const V3 p=answer.status==State::NoStart?job.from:job.to;
            std::cout<<"NAV_SNAP_MISS type="<<(answer.status==State::NoStart?"start":"goal")
                     <<" x="<<p.x<<" y="<<p.y<<" z="<<p.z<<std::endl;
        }
    }
    const auto complete=counts[4]+counts[5];
    std::cout<<"NAV_ORDERS selected="<<todo.size()<<" noStart="<<counts[0]<<" noGoal="<<counts[1]
       <<" partial="<<counts[2]<<" exhausted="<<counts[3]<<" complete="<<complete
       <<" crossedMask="<<counts[4]<<" withinMask="<<counts[5]
       <<" repaired="<<std::count_if(expected.begin(),expected.end(),[](const Answer& a){return a.rerouted;})<<std::endl;
    constexpr unsigned batch=512;
    std::vector<std::unique_ptr<Query>> jobs;
    for(unsigned i=0;i<lanes;++i)jobs.emplace_back(std::make_unique<Query>(nav,map,connectivity,src.mask!=nullptr));
    using Pool=RouteTasks<Request,Answer>;
    Pool pool(batch,lanes,[&](size_t lane,const Request& r){return jobs[lane]->solve(r);});
    std::vector<Pool::Ticket> tickets;
    auto start=Clock::now();
    for(unsigned i=0;i<batch;++i){
        const auto answer=serial.solve(todo[i%todo.size()]);
        demand(answer==expected[i%todo.size()],"Serial path instability");
    }
    const double reference=elapsed(start);
    start=Clock::now();
    for(unsigned i=0;i<batch;++i)tickets.push_back(pool.submit(i,todo[i%todo.size()]));
    const double submitTime=elapsed(start);
    pool.drain();
    for(unsigned i=0;i<batch;++i){
        const auto answer=pool.poll(tickets[i]);
        demand(answer&&*answer==expected[i%todo.size()],"Asynchronous corridor disagrees with serial query");
    }
    const double total=elapsed(start);
    std::vector<Pool::Ticket> superseded;
    for(unsigned i=0;i<batch;++i){
        superseded.push_back(pool.submit(i,todo[i%todo.size()]));
        tickets[i]=pool.submit(i,todo[(i+1)%todo.size()]);
        if(i%3==0)pool.cancel(tickets[i]);
        else pool.cancel(superseded[i]);
    }
    pool.drain();
    for(unsigned i=0;i<batch;++i){
        demand(!pool.poll(superseded[i]),"Stale navigation result committed");
        auto answer=pool.poll(tickets[i]);
        if(i%3==0)demand(!answer,"Cancelled navigation result committed");
        else demand(answer&&*answer==expected[(i+1)%todo.size()],"Latest query was dropped");
    }
    std::cout<<"NAV_QUEUE lanes="<<lanes<<" submitted="<<batch<<" verified="<<batch
             <<" staleRejected="<<batch<<" cancelled="<<(batch+2)/3
             <<" referenceMs="<<reference<<" submitMs="<<submitTime<<" asyncMs="<<total<<std::endl;
}
}

int runNavigationLab(const Terrain& terrain,const Scene& scene,const ConquestCatalog& flags,Vfs& files,
                     int argc,char** argv){
    demand(argc==14,"navprobe expects grid, foot|vehicle, radius, height, step, slope, depth, trace path");
    const std::string grid=canonical(argv[6]),kind=argv[7];
    demand((kind=="foot"||kind=="vehicle")&&!grid.empty()&&
           grid.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz_")==std::string::npos,"Invalid grid or movement class");
    const Profile agent{std::stof(argv[8]),std::stof(argv[9]),std::stof(argv[10]),std::stof(argv[11]),
                        std::stof(argv[12]),kind=="vehicle"};
    const auto world=uint32_t(terrain.worldSize);
    demand(world&&!(world&(world-1)),"Nav test requires a power of two map");
    const auto bits=dtIlog2(world);
    auto authored=AiCellMap::load(files,terrain.prefix+"/pathfinding/"+grid+"level0map.raw",
                                 AiCellMapLayout::local(0,bits,bits));
    const auto begin=Clock::now();
    const char* precision=std::getenv("OB42_NAV_FINE");
    const auto* mode=std::getenv("OB42_NAV_AUTHORED");
    Source source(terrain,scene,agent,precision&&std::string(precision)=="1",
                  mode&&std::string(mode)=="1"?&authored:nullptr);
    dtNavMesh nav;
    const unsigned n=unsigned(source.colliders.size());
    const unsigned tileBits=dtIlog2(dtNextPow2(n));
    dtNavMeshParams spec{};
    spec.orig[1]=source.bottom;
    spec.tileWidth=spec.tileHeight=source.size;
    spec.maxTiles=int(1u<<tileBits);spec.maxPolys=int(1u<<(22-tileBits));
    demand(dtStatusSucceed(nav.init(&spec)),"Tiled query init failed");
    const unsigned lanes=std::clamp(std::thread::hardware_concurrency(),1u,4u);
    // Workers write distinct byte arrays. Publish in stable tile order
    // only after every tile has completed and before any query can start.
    std::vector<Tile> data(n);
    std::atomic<unsigned> cursor{0};
    std::mutex lock;
    std::exception_ptr failed;
    auto bake=[&]{
        try{
            for(;;){
                const unsigned i=cursor.fetch_add(1);
                if(i>=n)break;
                data[i]=buildOne(source,int(i%source.across),int(i/source.across));
            }
        }catch(...){
            cursor.store(n);
            std::lock_guard<std::mutex> guard(lock);
            if(!failed)failed=std::current_exception();
        }
    };
    std::vector<std::thread> helpers;
    try{for(unsigned i=1;i<lanes;++i)helpers.emplace_back(bake);}
    catch(...){cursor.store(n);for(auto& h:helpers)h.join();throw;}
    bake();for(auto& h:helpers)h.join();
    if(failed)std::rethrow_exception(failed);
    size_t bytes=0,tiles=0,polys=0,layers=0;
    for(auto& part:data)if(part.buffer){
        demand(part.polygons<=spec.maxPolys,"Detour polygon index overflow");
        demand(dtStatusSucceed(nav.addTile(part.buffer.get(),part.bytes,DT_TILE_FREE_DATA,0,nullptr)),
               "Failed to publish a valid tile");
        part.buffer.release();
        bytes+=part.bytes;polys+=part.polygons;layers+=part.layers;++tiles;
    }
    demand(tiles>0&&polys>0,"No traversable geometry for the selected profile");
    std::cout<<"NAV_BAKE authored="<<int(source.mask!=nullptr)<<" world="<<world<<" grid="<<grid<<" cells="<<source.cs<<" tiles="<<tiles
             <<" considered="<<n<<" polygons="<<polys<<" stackedCells="<<layers
             <<" bytes="<<bytes<<" ms="<<elapsed(begin)<<std::endl;
    validate(nav,authored,source,flags,argv[13],lanes);
    std::cout<<"PASS navprobe "<<argv[2]<<" "<<argv[3]<<" "<<grid<<std::endl;
    return 0;
}
}
