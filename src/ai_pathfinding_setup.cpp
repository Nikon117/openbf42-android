// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_pathfinding_setup.hpp"
#include "binary.hpp"
#include "terrain.hpp"
#include "scene.hpp"
#include "ai_template_registry.hpp"
#include "vehicle_model.hpp"
#include <iostream>
#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
namespace bf { namespace {
std::string lower(std::string s){for(char& c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}
float number(const std::string& s){size_t n=0;float f=std::stof(s,&n);demand(n==s.size()&&std::isfinite(f),"Native AI guard: invalid numeric argument");return f;}
uint32_t integer(const std::string& s){size_t n=0;long long v=std::stoll(s,&n);demand(n==s.size()&&v>=INT32_MIN&&v<=UINT32_MAX,"Native AI guard: invalid 32-bit argument");return uint32_t(v);}
bool boolean(const std::string& s){const float v=number(s);demand(v==0||v==1,"Expected AI boolean 0 or 1");return v==1;}
void count(const AiStartupCommand& c,size_t n){demand(c.args.size()==n,"Incorrect AI command argument count");}
AiStartupCommandResult applied(){return {AiStartupCommandStatus::Applied,{}};}
std::vector<std::array<float,2>> points(const std::string& s){
    std::vector<std::array<float,2>> out;size_t begin=0;
    do{const auto end=s.find(',',begin);const auto item=s.substr(begin,end==std::string::npos?end:end-begin);const auto split=item.find('/');
        demand(split!=std::string::npos&&item.find('/',split+1)==std::string::npos,"Invalid AI spawn point (expected x/z)");
        out.push_back({number(item.substr(0,split)),number(item.substr(split+1))});
        if(end==std::string::npos)break;begin=end+1;
    }while(true);return out;
}
}
AiStartupCommandResult AiWorldMapSettings::dispatch(const AiStartupCommand& c){
    if(lower(c.name)!="aisettings.setworldmapsize")return {};
    try{count(c,2);const float a=number(c.args[0]),b=number(c.args[1]);x=a;z=b;return applied();}
    catch(const std::exception& e){return {AiStartupCommandStatus::Rejected,e.what()};}
}
AiWorldMapBits originalAiWorldMapBits(const AiWorldMapSettings& p){
    // AIMain 0x72f2dc..0x72f334: log(double), frsp on every log, fdivs,
    // fadds(0.1f), then fctiwz. This is not ceil/log2 or integer bit_width.
    auto bits=[](float f){demand(std::isfinite(f)&&f>0,"Native AI guard: positive finite world size required");
        const float divisor=float(std::log(2.0)),value=float(std::log(double(f)));
        const float rounded=float(float(value/divisor)+0.1f);
        demand(rounded>=0&&rounded<31,"Native AI guard: world map bits outside supported range");return uint32_t(rounded);};
    return {bits(p.x),bits(p.z)};
}
AiPathfindingSetup::AiPathfindingSetup(Vfs& v,std::string prefix,const AiWorldMapSettings& settings)
    :vfs_(v),prefix_(std::move(prefix)),bits_(originalAiWorldMapBits(settings)){}
AiPathfindingSetup::AiPathfindingSetup(Vfs& v,std::string prefix,uint32_t xBits,uint32_t zBits)
    :vfs_(v),prefix_(std::move(prefix)),bits_{xBits,zBits}{
    demand(xBits<31&&zBits<31,"Native AI guard: prepared MapPos bits outside supported range");
}
int AiPathfindingSetup::vehicleIndex(const std::string& name)const{
    for(size_t n=0;n<vehicles_.size();++n)if(vehicles_[n].name==name)return int(n);return -1;
}
bool AiPathfindingSetup::isVehicleUsed(int vehicle)const{
    if(vehicle==-1)return true;
    demand(vehicle>=0&&hasVehicle(size_t(vehicle)),"Native AI guard: Mobile search type outside catalog");
    // addSearchType's admitted native declaration links a local map and its
    // strategic catalog entry together. A missing strategic file keeps the
    // constructed map; this tests the declaration, not file-load success.
    return size_t(vehicle)>=vehicles_.size()||vehicles_[size_t(vehicle)].strategic.has_value();
}
AiPathfindingSetup::GridView AiPathfindingSetup::grid(size_t vehicle)const{
    demand(loaded_.has_value(),"AI navigation requires loaded maps");
    if(vehicle>=vehicles_.size()){
        const auto& m=mobileGrids_.at(vehicle);
        return {m.settings,m.local,m.strategic,m.level};
    }
    const auto& settings=vehicles_[vehicle];
    demand(settings.strategic.has_value(),"Native AI guard: search type has no strategic map");
    const auto index=*settings.strategic;
    const auto& type=strategic_.at(index);
    return {settings,loaded_->local.at(type.map),loaded_->strategic.at(index),type.level};
}
const AiSearchMapSetup* AiPathfindingSetup::groundDefinition(size_t vehicle)const{
    if(!hasVehicle(vehicle))return nullptr;
    if(vehicle>=vehicles_.size()){
        const auto& grid=mobileGrids_.at(vehicle);
        return grid.water?nullptr:&maps_.at(grid.basis);
    }
    const auto& index=vehicles_[vehicle].strategic;
    if(!index)return nullptr;
    const auto& source=maps_.at(strategic_.at(*index).map);
    return source.water?nullptr:&source;
}
bool AiPathfindingSetup::isValidPosition(int vehicle,std::array<float,2> point)const{
    if(vehicle==-1)return true;
    auto coordinate=[](float f){demand(std::isfinite(f)&&double(f)>=double(INT32_MIN)&&double(f)<=double(INT32_MAX),
        "Native AI guard: Mobile position outside signed conversion range");return uint32_t(int32_t(f));};
    const auto x=coordinate(point[0]),z=coordinate(point[1]);
    // 0x72bfb8 tests unscaled truncated coordinates against MapPos masks first.
    // AIMain supplies scale1, so the later fmuls/fctiwz yields the same words.
    if(x>=(1u<<bits_.x)||z>=(1u<<bits_.z))return false;
    if(!isVehicleUsed(vehicle))return false;
    const auto search=grid(size_t(vehicle));
    return search.local.level(search.level).pixel(x,z)==0;
}
bool AiPathfindingSetup::addSearchType(const std::string& name,uint32_t map,uint32_t level){
    if(map>=maps_.size()){
        if(map==UINT32_MAX)vehicles_.push_back({name,std::nullopt,5,0,{}});return false;
    }
    if(level<maps_[map].map.firstLevel)return false;
    std::vector<uint32_t> costs;for(uint32_t n=0;n<=maps_[map].map.lastLevel;++n)costs.push_back(maps_[map].map.lastLevel-n);
    for(size_t n=0;n<strategic_.size();++n)if(strategic_[n].map==map&&strategic_[n].level==level){
        vehicles_.push_back({name,n,5,level,std::move(costs)});return false;
    }
    const auto n=strategic_.size();strategic_.push_back({name,map,level});vehicles_.push_back({name,n,5,level,std::move(costs)});
    loaded_.reset();return true;
}
namespace {
// Rebuild absent grids and grids for a different terrain extent. The original
// local search and strategic search consume the same packed maps as usual.
AiCellMap terrainGrid(const Terrain& terrain,const Scene& scene,const AiSearchMapSetup& map,
                      const AiCellMapLayout& layout,const AiCellMap* ground=nullptr){
    demand(layout.worldXBits==layout.worldZBits&&layout.worldXBits<=13&&layout.cellBits<=layout.worldXBits,
        "Cannot build navigation grid outside the supported terrain extent");
    const int size=1<<layout.worldXBits,step=1<<layout.level,n=size/step;
    const float angle=std::clamp(map.maxSlope,0.f,89.f)*.01745329252f;
    const float slope=std::tan(angle),rise=std::cos(angle);
    Bytes blocked(size_t(n)*n);
    const float reach=std::max(.5f*step,std::min(12.f,map.brush));
    const float difference=4*reach*reach*slope*slope;
    for(int j=0;j<n;++j)for(int i=0;i<n;++i){
        float x=(i+.5f)*step,z=(j+.5f)*step;
        float h=terrain.heightAt(x,z),depth=terrain.waterLevelAt(x,z)-h;
        bool solid=x>=terrain.worldSize||z>=terrain.worldSize;
        if(map.water)solid|=depth<map.waterDepth;
        else if(depth>map.waterDepth)solid=true;
        else{
            float dx=terrain.heightAt(x+reach,z)-terrain.heightAt(x-reach,z);
            float dz=terrain.heightAt(x,z+reach)-terrain.heightAt(x,z-reach);
            solid|=dx*dx+dz*dz>difference||terrain.materialAt(x,z)==7;
        }
        blocked[j*n+i]=solid;
    }
    // Project steep collision surfaces within the authored height band.
    // Leave passable floors, openings, elevated spans and roofs clear.
    for(auto& c:scene.colliders)for(auto& tri:c.triangles){
        auto a=tri.a,b=tri.b,d=tri.c;
        auto normal=simd_cross(b-a,d-a);
        if(std::abs(normal.y)>=rise*simd_length(normal))continue;
        auto lo=simd_min(a,simd_min(b,d)),hi=simd_max(a,simd_max(b,d));
        if(!simd::all(simd::isfinite(lo))||!simd::all(simd::isfinite(hi)))continue;
        auto cell=[&](float x){return int(std::clamp(x/step,0.f,float(n-1)));};
        const float pad=std::clamp(map.brush,0.f,8.f)+step*.5f;
        for(int j=cell(lo.z-pad);j<=cell(hi.z+pad);++j)
            for(int i=cell(lo.x-pad);i<=cell(hi.x+pad);++i){
                if(blocked[j*n+i])continue;
                float x=(i+.5f)*step,z=(j+.5f)*step;
                float h=map.water?terrain.waterLevelAt(x,z):terrain.heightAt(x,z);
                if(h+map.lowClip>hi.y||h+map.highClip<lo.y)continue;
                // Clip each projected edge to the vertical band. The line
                // intersects the triangle in at most two distinct points.
                float y=std::clamp(h+(map.lowClip+map.highClip)*.5f,lo.y,hi.y);
                V2 first{},last{};bool seen=false;
                auto edge=[&](V3 u,V3 v){
                    if((u.y>y&&v.y>y)||(u.y<y&&v.y<y)||u.y==v.y)return;
                    V3 point=u+(v-u)*((y-u.y)/(v.y-u.y));
                    V2 p{point.x,point.z};
                    if(!seen)first=last=p;
                    else if(simd_length(p-first)>simd_length(last-first))last=p;
                    seen=true;
                };
                edge(a,b);edge(b,d);edge(d,a);
                if(!seen)continue;
                V2 dir=last-first,offset=V2{x,z}-first;
                float u=std::clamp(simd_dot(offset,dir)/std::max(1e-6f,simd_dot(dir,dir)),0.f,1.f);
                if(simd_length(offset-u*dir)<=pad)blocked[j*n+i]=1;
            }
    }
    // Restore the original passable ground cells after clipping the water
    // surface. Retain authored bridges, ramps and blockages on dry land.
    if(ground)for(int j=0;j<n;++j)for(int i=0;i<n;++i)
        if(!ground->pixel(i*step,j*step))blocked[j*n+i]=0;
    return AiCellMap::raster(layout,blocked);
}
}
void AiPathfindingSetup::supplyMobileMaps(const VehicleModels& models,const AiTemplateRegistry& declarations){
    if(!loaded_||!terrain_||!scene_)return;
    struct Domain {bool ground=false,water=false;};
    std::map<size_t,Domain> missing;
    const auto land=1u<<originalAiInformationType("ITGround");
    const auto naval=1u<<originalAiInformationType("ITNaval");
    auto inspect=[&](const VehicleModel& model){
        if(model.nodes.empty())return;
        const auto& root=model.nodes.front();
        const auto entry=root.properties.find("aitemplate");
        if(entry==root.properties.end())return;
        const auto* ai=declarations.definition(entry->second);
        if(!ai||!ai->plugins[2]||!ai->plugins[2]->mobile)return;
        const int index=ai->plugins[2]->mobile->vehicleNumber;
        if(index<0||hasVehicle(size_t(index)))return;
        const bool ground=ai->informationTypes&land;
        const bool water=(ai->informationTypes&naval)||(ground&&std::any_of(model.nodes.begin(),model.nodes.end(),
            [](const auto& node){return node.type=="floatingbundle";}));
        if(!ground&&!water)return;
        auto& mode=missing[size_t(index)];mode.ground|=ground;mode.water|=water;
    };
    for(const auto& model:models.vehicles)inspect(model);
    for(const auto& [_,model]:models.spawnTemplates)inspect(model);
    for(const auto& [_,model]:models.weaponTargets)inspect(model);
    for(const auto& [index,mode]:missing){
        // Reuse vehicle clearance, slopes, resolution, smoothing and A* costs
        // from this level. Prefer a ground-vehicle grid to the infantry grid.
        const AiVehicleSearchSetup* base=nullptr;
        int best=-1;
        for(const auto& candidate:vehicles_)if(candidate.strategic){
            const auto& spec=maps_.at(strategic_.at(*candidate.strategic).map);
            if(mode.ground&&spec.water)continue;
            const int score=2*(spec.water==!mode.ground)+!spec.considerAiTypes;
            if(score>best){base=&candidate;best=score;}
        }
        if(!base)continue;
        const auto& type=strategic_.at(*base->strategic);
        const auto& source=loaded_->local.at(type.map);
        auto spec=maps_.at(type.map);
        MobileGrid m; m.settings=*base;m.settings.strategic.reset();m.level=type.level;
        m.basis=type.map;m.water=mode.water||spec.water;
        m.local.definition=source.definition;
        if(mode.water&&!spec.water){
            // The ground map's maximum wading depth is the threshold at
            // which an amphibious hull can cross on buoyancy instead.
            spec.water=true;
            for(const auto& level:source.levels)
                m.local.levels.push_back(terrainGrid(*terrain_,*scene_,spec,level.layout(),mode.ground?&level:nullptr));
            m.strategic=AiStrategicMap::fromLocal(m.local.level(m.level));
        }else{
            m.local=source;m.strategic=loaded_->strategic.at(*base->strategic);
        }
        std::clog<<"Mobile navigation "<<prefix_<<" index="<<index<<" basis="<<base->name
            <<" ground="<<mode.ground<<" water="<<mode.water<<" levels="<<m.local.levels.size()<<'\n';
        mobileGrids_.emplace(index,std::move(m));
    }
}
void AiPathfindingSetup::loadMaps(){
    mobileGrids_.clear();
    std::vector<AiLocalMapDefinition> declarations;
    std::function<AiCellMap(size_t,const AiCellMapLayout&)> generate;
    const auto path=prefix_+(prefix_.empty()||prefix_.back()=='/'?"":"/")+"Pathfinding/";
    for(auto& m:maps_){
        auto& d=m.map;
        auto provided=[&](uint32_t level){return vfs_.contains(path+d.name+"Level"+std::to_string(level)+"Map.raw");};
        // Some old editors wrote empty, negative-dimension headers for
        // levels coarser than the world itself. Keep every usable level.
        if(terrain_&&scene_){
            uint32_t minimum=d.firstLevel;
            for(const auto& type:strategic_)if(type.map==declarations.size())minimum=std::max(minimum,type.level);
            const bool existing=provided(d.firstLevel);
            while(d.lastLevel>minimum&&(d.lastLevel+6>std::min(bits_.x,bits_.z)||(existing&&!provided(d.lastLevel))))--d.lastLevel;
            if(!existing||(bits_.x==bits_.z&&bits_.x<=13&&terrain_->worldSize==float(1u<<bits_.x)))generate=[&](size_t index,const AiCellMapLayout& layout){
                auto& source=maps_.at(index);
                std::clog<<"Terrain navigation "<<prefix_<<source.map.name<<" level "<<layout.level<<'\n';
                return terrainGrid(*terrain_,*scene_,source,layout);
            };
        }
        declarations.push_back(d);
    }
    // A failed strategic file open retains all local maps and every preceding
    // strategic load. Later strategic maps keep their original ctor state.
    std::string missing;loaded_.reset();
    loaded_=AiNavigationMaps::load(vfs_,prefix_,bits_.x,bits_.z,declarations,strategic_,&missing,generate);
    if(!missing.empty())throw std::runtime_error(missing);
}
AiSearchResult AiPathfindingSetup::strategicSearch(int resource,size_t vehicle,AiMapPosition start,AiMapPosition goal,float tolerance,double budget,const std::function<double()>& clock,bool resume){
    demand(resources_&&loaded_,"AI strategic search requires actual maps and resource pool");
    const auto type=grid(vehicle);
    const auto& local=type.local.level(type.level);
    auto valid=[&](AiMapPosition p){return p.x<(1u<<bits_.x)&&p.z<(1u<<bits_.z)&&local.pixel(p.x,p.z)==0;};
    if(!valid(start)||!valid(goal))return AiSearchResult::Failed;
    AiStrategicSearch query(type.strategic,start,goal,tolerance);
    return resources_->resource(resource).perform(query,resume,budget,clock);
}
AiLocalSearchVehicle AiPathfindingSetup::localVehicle(size_t vehicle)const{
    const auto type=grid(vehicle);
    auto snapshot=AiLocalSearchVehicle::original(type.local,type.level);
    snapshot.setLevelCosts(type.settings.localLevelCosts);
    snapshot.strategicMap=&type.strategic;return snapshot;
}
AiSearchResult AiPathfindingSetup::localSearch(int resource,size_t vehicle,AiMapPosition start,AiMapPosition goal,float tolerance,const AiLocalTerrain& terrain,double budget,const std::function<double()>& clock,bool resume){
    demand(resources_,"AI local search requires actual resource pool");auto snapshot=localVehicle(vehicle);
    auto valid=[&](AiMapPosition p){return p.x<(1u<<bits_.x)&&p.z<(1u<<bits_.z)&&snapshot.map->level(snapshot.minimumLevel).pixel(p.x,p.z)==0;};
    if(!valid(start)||!valid(goal))return AiSearchResult::Failed;
    if(resume)return resources_->resource(resource).resume(budget,clock);
    AiLocalSearch query(std::move(snapshot),terrain,start,goal,tolerance);
    return resources_->resource(resource).perform(query,false,budget,clock);
}
AiSearchResult AiPathfindingSetup::restrictedLocalSearch(int resource,size_t vehicle,AiMapPosition& start,AiMapPosition goal,float tolerance,
    const std::vector<AiLocalRestriction>& restrictions,const AiLocalTerrain& terrain,double budget,const std::function<double()>& clock,bool resume,AiLocalProjectionTrace* trace){
    // 0x72cefc skips ALL fresh query initialization on resume. The retained
    // AStar clone keeps its old restrictions even if the caller's list changes.
    if(resume||restrictions.empty())return localSearch(resource,vehicle,start,goal,tolerance,terrain,budget,clock,resume);
    demand(resources_,"AI restricted local search requires actual resource pool");auto snapshot=localVehicle(vehicle);
    auto valid=[&](AiMapPosition p){return p.x<(1u<<bits_.x)&&p.z<(1u<<bits_.z)&&snapshot.map->level(snapshot.minimumLevel).pixel(p.x,p.z)==0;};
    if(!valid(start)||!valid(goal))return AiSearchResult::Failed;
    auto query=AiLocalSearch::restricted(std::move(snapshot),terrain,start,goal,tolerance,restrictions,trace);
    if(!query)return AiSearchResult::Failed;
    return resources_->resource(resource).perform(*query,false,budget,clock);
}
AiStartupCommandResult AiPathfindingSetup::dispatch(const AiStartupCommand& c){
    const auto name=lower(c.name);const auto& a=c.args;
    try{
        if(name=="ai.addsearchmap"){
            demand(a.size()>=7&&a.size()<=10,"Incorrect addSearchMap argument count");AiSearchMapSetup m;
            // Early editors serialize level brush widths as a slash-separated
            // vector instead of an explicit highest grid level.
            uint32_t first=a.size()>8?integer(a[8]):0,last=2;
            if(a.size()>9){
                if(a[9].find('/')==std::string::npos)last=integer(a[9]);
                else{
                    std::istringstream widths(a[9]);std::string part;last=first;
                    while(std::getline(widths,part,'/')){demand(number(part)>=0,"Invalid AI level brush");++last;}
                    --last;
                }
            }
            m.map={a[0],first,last};
            m.water=boolean(a[1]);m.waterDepth=number(a[2]);m.maxSlope=number(a[3]);m.brush=number(a[4]);m.lowClip=number(a[5]);m.highClip=number(a[6]);m.considerAiTypes=a.size()>7&&boolean(a[7]);
            demand(m.map.firstLevel<=m.map.lastLevel&&m.map.lastLevel<25,"Native AI guard: invalid map-level allocation");
            maps_.push_back(std::move(m));loaded_.reset();return applied();
        }
        if(name=="ai.addsearchtype"){
            // Console wrapper 0x774528: one, two or three arguments. Omitted
            // map AND minimum level are UINT_MAX (not zero). A null-map type
            // still occupies its authored vehicle-number slot.
            demand(a.size()>=1&&a.size()<=3,"Incorrect addSearchType argument count");
            addSearchType(a[0],a.size()>1?integer(a[1]):UINT32_MAX,a.size()>2?integer(a[2]):UINT32_MAX);return applied();
        }
        if(name=="ai.setmapspawnpoints"){
            demand(a.size()>=2,"Missing AI spawn point coordinates");const auto index=integer(a[0]);
            std::string coordinates;for(size_t i=1;i<a.size();++i)coordinates+=a[i];
            auto p=points(coordinates);if(index<maps_.size())maps_[index].spawnPoints=std::move(p);return applied();
        }
        if(name=="ai.setsmoothing"||name=="ai.setsmoothinglevel"){
            count(c,2);const auto index=integer(a[0]);auto value=integer(a[1]);
            if(index<vehicles_.size()&&vehicles_[index].strategic){auto& vehicle=vehicles_[index];
                if(name=="ai.setsmoothing")vehicle.smoothing=value;
                else {const auto& type=strategic_[*vehicle.strategic];value=std::max(value,type.level);value=std::min(value,maps_[type.map].map.lastLevel);vehicle.smoothingLevel=value;}}
            return applied();
        }
        if(name=="ai.loadmaps"){count(c,0);loadMaps();return applied();}
        if(name=="ai.numastarresources"&&resources_){count(c,1);resources_->resize(integer(a[0]));return applied();}
        // Do not mark ai.init, unbound resource service or authored misspellings as
        // handled: their missing native consumers must remain visible.
        return {};
    }catch(const std::exception& e){return {AiStartupCommandStatus::Rejected,e.what()};}
}
}
