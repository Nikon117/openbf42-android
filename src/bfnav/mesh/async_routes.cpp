// SPDX-License-Identifier: GPL-3.0-or-later
#include "bfnav/mesh/async_routes.hpp"
#include "bfnav/mesh/route_tasks.hpp"
#include "bfnav/mesh/tiled_mesh.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

namespace bf::bfnav::mesh {
namespace {
using Clock=std::chrono::steady_clock;
uint64_t micros(Clock::time_point start){
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
}
enum class Phase {Building,Ready,Empty,OverBudget,Error};
struct Layer {
    const AiCellMap& grid;
    const Profile agent;
    const size_t group;
    std::atomic<Phase> phase{Phase::Building};
    std::unique_ptr<dtNavMesh> mesh;
    std::unique_ptr<Connectivity> components;
    size_t tileCount=0,polyCount=0,bytes=0;
    uint64_t buildTime=0;
    Layer(const AiCellMap& map,Profile profile,size_t id):grid(map),agent(profile),group(id){}
    bool matches(const AiCellMap& map,const Profile& p)const{
        return &grid==&map&&agent.vehicle==p.vehicle&&agent.smallHull==p.smallHull&&agent.radius==p.radius&&agent.height==p.height&&
               agent.slope==p.slope&&agent.climb==p.climb&&agent.depth==p.depth;
    }
};
// Reserve before publication as well as while tiles are in flight.
// The accounting outlives all jobs, including queued work at shutdown.
struct TileMemory {
    static constexpr size_t limit=96u*1024*1024;
    std::atomic<size_t> used{0};
    bool acquire(size_t bytes){
        auto n=used.load(std::memory_order_relaxed);
        do{
            if(bytes>limit-n)return false;
        }while(!used.compare_exchange_weak(n,n+bytes,std::memory_order_relaxed));
        return true;
    }
};
struct Build {
    Layer& target;
    Clock::time_point started=Clock::now();
    Source source;
    std::vector<Tile> tiles;
    std::atomic<unsigned> next{0},remaining;
    TileMemory& memory;
    std::atomic<size_t> bytes{0};
    bool reserve(size_t amount){
        if(!memory.acquire(amount))return false;
        bytes+=amount;
        return true;
    }
    ~Build(){
        // Published data belongs to the round until all its readers exit.
        if(target.phase!=Phase::Ready)memory.used-=bytes.load();
    }
    Build(const Terrain& terrain,const Scene& scene,Layer& layer,std::shared_ptr<const StaticCollision> geometry,TileMemory& budget)
        :target(layer),source(terrain,scene,layer.agent,terrain.worldSize<=1024,&layer.grid,terrain.worldSize>2048,std::move(geometry)),
         tiles(source.colliders.size()),remaining(unsigned(tiles.size())),memory(budget){}
};
struct Job {const Layer* layer;Request route;};
void fail(Layer& layer,const char* reason){
    Phase building=Phase::Building;
    if(layer.phase.compare_exchange_strong(building,Phase::Error))
        std::fprintf(stderr,"BFNav tile build failed: %s\n",reason);
}
}

struct AsyncRoutes::Impl {
    const Terrain& terrain;
    const Scene& scene;
    const unsigned lanes;
    std::shared_ptr<const StaticCollision> geometry;
    std::vector<std::unique_ptr<Layer>> layers;
    std::vector<std::unique_ptr<Query>> readers;
    std::atomic<uint64_t> queries{0},queryUs{0};
    std::atomic<bool> stopping{false};
    TileMemory memory;
    using Pool=RouteTasks<Job,Answer>;
    // Workers must be joined before destroying any layer, reader or map.
    Pool pool;

    Impl(const Terrain& ground,const Scene& scene,size_t slots,unsigned workers,std::shared_ptr<const StaticCollision> shared)
        :terrain(ground),scene(scene),lanes(workers),geometry(shared?std::move(shared):std::make_shared<StaticCollision>(scene)),readers(workers),
         pool(slots,workers,[this](size_t lane,const Job& job){return solve(lane,job);}){}
    ~Impl(){stopping=true;pool.shutdown();}

    Answer solve(size_t lane,const Job& job){
        const auto start=Clock::now();
        const auto& layer=*job.layer;
        auto& query=readers[lane];
        try{
            if(!query)query=std::make_unique<Query>(*layer.mesh,layer.grid,*layer.components,true);
            else query->bind(*layer.mesh,layer.grid,*layer.components,true);
            auto answer=query->solve(job.route);
            queryUs+=micros(start);++queries;
            return answer;
        }catch(const std::exception& error){
            std::fprintf(stderr,"BFNav route query failed: %s\n",error.what());
            query.reset();
            return {State::Exhausted};
        }
    }
    void finish(Build& build){
        auto& layer=build.target;
        unsigned populated=0;
        for(const auto& tile:build.tiles)populated+=bool(tile.buffer);
        if(!populated){layer.phase=Phase::Empty;return;}
        const unsigned bits=dtIlog2(dtNextPow2(populated));
        dtNavMeshParams spec{};
        spec.orig[1]=build.source.bottom;
        spec.tileWidth=spec.tileHeight=build.source.size;
        spec.maxTiles=int(1u<<bits);
        spec.maxPolys=int(1u<<(22-bits));
        const auto directory=size_t(spec.maxTiles)*(sizeof(dtMeshTile)+sizeof(size_t)+sizeof(void*));
        if(!build.reserve(directory)){layer.phase=Phase::OverBudget;return;}
        auto mesh=std::make_unique<dtNavMesh>();
        demand(dtStatusSucceed(mesh->init(&spec)),"Live Detour initialization failed");
        size_t tiles=0,polys=0;
        for(auto& tile:build.tiles){
            if(stopping)return;
            if(!tile.buffer)continue;
            demand(tile.polygons<=spec.maxPolys,"Live Detour polygon index overflow");
            demand(dtStatusSucceed(mesh->addTile(tile.buffer.get(),tile.bytes,DT_TILE_FREE_DATA,0,nullptr)),
                   "Live Detour tile publication failed");
            tile.buffer.release();
            ++tiles;polys+=tile.polygons;
        }
        layer.components=std::make_unique<Connectivity>(*mesh);
        layer.mesh=std::move(mesh);
        layer.tileCount=tiles;layer.polyCount=polys;layer.bytes=build.bytes.load();
        layer.buildTime=micros(build.started);
        // Release publishes all tiles, their ordered links and connectivity
        // together. No queued query can observe a partially built mesh.
        layer.phase.store(Phase::Ready,std::memory_order_release);
    }
    void tile(const std::shared_ptr<Build>& build){
        Layer& layer=build->target;
        if(stopping||layer.phase!=Phase::Building)return;
        const unsigned i=build->next.fetch_add(1);
        if(i>=build->tiles.size())return;
        try{
            auto& entry=build->tiles[i];
            const auto& src=build->source;
            entry=buildOne(src,int(i%src.across),int(i/src.across));
            if(entry.buffer&&!build->reserve(size_t(entry.bytes)+size_t(entry.polygons)*sizeof(size_t))){
                Phase phase=Phase::Building;
                layer.phase.compare_exchange_strong(phase,Phase::OverBudget);
                return;
            }
            // Each worker writes exactly one tile. The last decrement
            // acquires prior writes before linking in row-major order.
            if(build->remaining.fetch_sub(1)==1){
                if(!stopping)finish(*build);
            }else if(build->next<build->tiles.size()&&!stopping){
                pool.background(layer.group,[this,build]{tile(build);});
            }
        }catch(const std::exception& error){fail(layer,error.what());}
    }
    void begin(Layer& layer){
        if(stopping)return;
        try{
            auto build=std::make_shared<Build>(terrain,scene,layer,geometry,memory);
            for(unsigned i=0;i<lanes;++i)
                pool.background(layer.group,[this,build]{tile(build);});
        }catch(const std::exception& error){fail(layer,error.what());}
    }
    Layer* find(const AiCellMap& map,const Profile& agent)const{
        for(const auto& layer:layers)if(layer->matches(map,agent))return layer.get();
        return nullptr;
    }
};
AsyncRoutes::AsyncRoutes(const Terrain& terrain,const Scene& scene,size_t slots,unsigned lanes,
                         std::shared_ptr<const StaticCollision> collision)
    :impl_(std::make_unique<Impl>(terrain,scene,slots,lanes,std::move(collision))){}
AsyncRoutes::~AsyncRoutes()=default;
bool AsyncRoutes::prepare(const AiCellMap& map,Profile p){
    auto& service=*impl_;
    if(auto* layer=service.find(map,p))return layer->phase.load(std::memory_order_acquire)==Phase::Ready;
    const auto& layout=map.layout();
    if(layout.worldXBits!=layout.worldZBits||layout.worldXBits>13||
       float(1u<<layout.worldXBits)!=service.terrain.worldSize||service.terrain.landscape)return false;
    auto& layer=service.layers.emplace_back(std::make_unique<Layer>(map,p,service.layers.size()));
    service.pool.background(layer->group,[&service,ptr=layer.get()]{service.begin(*ptr);});
    return false;
}
std::optional<AsyncRoutes::Ticket> AsyncRoutes::submit(size_t slot,const AiCellMap& map,Profile p,Request r){
    auto* layer=impl_->find(map,p);
    if(!layer||layer->phase.load(std::memory_order_acquire)!=Phase::Ready)return {};
    auto ticket=impl_->pool.submit(slot,{layer,r});
    return Ticket{ticket.slot,ticket.generation};
}
void AsyncRoutes::cancel(Ticket ticket){impl_->pool.cancel({ticket.slot,ticket.generation});}
std::optional<Answer> AsyncRoutes::poll(Ticket ticket){return impl_->pool.poll({ticket.slot,ticket.generation});}
AsyncRoutes::Totals AsyncRoutes::totals()const{
    Totals out;
    out.workers=impl_->lanes;
    out.layers=unsigned(impl_->layers.size());
    out.queries=impl_->queries.load();out.queryUs=impl_->queryUs.load();
    for(auto& layer:impl_->layers){
        switch(layer->phase.load(std::memory_order_acquire)){
        case Phase::Ready:
            ++out.ready;out.bytes+=layer->bytes;out.tiles+=layer->tileCount;
            out.polygons+=layer->polyCount;out.bakeUs+=layer->buildTime;
            break;
        case Phase::Empty: ++out.empty;break;
        case Phase::OverBudget: ++out.skipped;break;
        case Phase::Error: ++out.errors;break;
        case Phase::Building:break;
        }
    }
    return out;
}
}
