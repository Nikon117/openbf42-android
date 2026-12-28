// SPDX-License-Identifier: GPL-3.0-or-later
#include "soldier_lifecycle.hpp"
#include "collision_transform.hpp"
#include "level_textures.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>
#pragma STDC FP_CONTRACT OFF

namespace bf {
float RespawnClock::joinDelay() const {
    float delay=waves?(waiting<=windowDuration?float(windowDuration+waitInterval):waiting):fixedDelay;
    // 3e495c/3e4974 branch on !GT/!LT: unordered and signed zero survive.
    if(delay>127.f)return 127.f;
    if(delay<0.f)return 0.f;
    return delay;
}
float RespawnClock::deathDelay(unsigned kills) const {
    float delay=fixedDelay;
    if(waves){
        delay=waiting;
        if(delay<=windowDuration)delay=delay+float(windowRemaining+waitInterval);
        float penalty=float(std::ceil(double(float(teamKillPenalty*float(kills)))));
        delay=std::fma(float(waitInterval+windowDuration),penalty,delay);
    }
    return std::min(127.f,std::max(0.f,delay));
}
void RespawnClock::killed(RespawnPlayer& p) const {
    if(!p.alive)return;
    p.alive=false;p.remaining=deathDelay(p.punishedTeamKills);if(waves)p.punishedTeamKills=0;
}
void HostedSpawnQueue::poll(const RespawnClock& clock,float dt,const std::vector<RespawnPlayer*>& players,
                            const RespawnClock::SpawnAttempt& attempt,bool ordinary){
    ++tick_;
    const size_t first=std::min(localCount,players.size());
    const size_t bots=players.size()-first;
    const auto pending=[](const RespawnPlayer* p){
        return p&&!p->alive&&p->requestedGroup!=0&&!(p->remaining>0);
    };
    bool localSpawn=false;
    if(ordinary)for(size_t i=0;i<first;++i){
        auto* p=players[i];
        if(!pending(p))continue;
        attempt(*p);
        if(p->alive){localSpawn=true;break;}
    }
    if(!bots)return;
    // Preserve the configured death delay, wave and team-kill penalties.
    // A 5 s window at 30 Hz used to service just 50 slots across both teams.
    // Spread large waves across simulation ticks, never across render frames.
    const auto steps=[dt](float seconds){
        if(!(dt>0&&seconds>0))return size_t(1);
        return size_t(std::clamp(std::floor(double(seconds)/dt+.0001),1.,1.e6));
    };
    const auto window=steps(clock.waves?clock.windowDuration:std::max(1.f,clock.fixedDelay));
    const bool crowded=bots>window/3;
    const bool closing=clock.waves&&clock.waiting<=dt&&clock.windowRemaining<=3.f*dt;
    if(!crowded&&!closing&&(!ordinary||localSpawn))return;
    for(auto& list:ready_)list.clear();
    for(size_t i=first;i<players.size();++i){
        const auto* p=players[i];
        if(pending(p)&&p->team>=1&&p->team<=2)ready_[p->team-1].push_back(i);
    }
    const size_t count=ready_[0].size()+ready_[1].size();
    if(!count)return;
    for(unsigned team=0;team<2;++team){
        auto& list=ready_[team];
        std::rotate(list.begin(),std::lower_bound(list.begin(),list.end(),next_[team]),list.end());
    }
    const size_t remaining=clock.waves?steps(clock.windowRemaining):window;
    const size_t pace=1+(bots-1)/window;
    // Catch up late requests without creating the entire roster in one tick.
    const size_t quota=std::min(2*pace,std::max(pace,1+(count-1)/remaining));
    spacing_=crowded?unsigned(steps(.5f)):0;
    std::array<size_t,2> index{};
    size_t admitted=0;
    while(admitted<quota){
        if(index[side_]==ready_[side_].size())side_^=1;
        if(index[side_]==ready_[side_].size())break;
        const auto side=side_;
        const auto slot=ready_[side][index[side]++];
        next_[side]=slot+1;
        side_^=1;
        auto& player=*players[slot];
        if(!pending(&player)||player.team!=int(side)+1)continue;
        attempt(player);
        if(player.alive)++admitted;
    }
}
std::optional<size_t> HostedSpawnQueue::point(const std::vector<size_t>& eligible,uint32_t random)const{
    if(eligible.empty())return {};
    const size_t first=random%eligible.size();
    if(!spacing_)return eligible[first];
    // Keep the normal random choice when clear. Avoid simultaneous spawns
    // on one marker and favour the least recently used legal alternative.
    std::optional<size_t> best;
    uint64_t oldest=tick_;
    for(size_t j=0;j<eligible.size();++j){
        const auto i=eligible[(first+j)%eligible.size()];
        const auto last=i<used_.size()?used_[i]:0;
        if(!last||tick_-last>=spacing_)return i;
        if(last<oldest){best=i;oldest=last;}
    }
    return best;
}
void HostedSpawnQueue::occupied(size_t index){
    if(index>=used_.size())used_.resize(index+1);
    used_[index]=tick_;
}
void RespawnClock::update(float dt,const std::vector<RespawnPlayer*>& players,
    const SpawnAttempt& attempt,HostedSpawnQueue* bots) {
    for(auto* p:players)if(p&&!p->alive)p->remaining=std::max(float(p->remaining-dt),0.f);
    if(spawnPlayers){
        if(bots)bots->poll(*this,dt,players,attempt,pollCountdown==0);
        if(pollCountdown==0){
            if(!bots)for(auto* p:players)if(p&&!p->alive&&p->requestedGroup!=0&&!(p->remaining>0)){
                attempt(*p);if(p->alive)break;
            }
            pollCountdown=2;
        }else --pollCountdown;
    }
    if(waves){
        waiting=float(waiting-dt);
        if(waiting<0){
            windowRemaining=float(windowRemaining+waiting);
            if(windowRemaining>=0)waiting=0;
            else {
                waiting=waitInterval;windowRemaining=windowDuration;
                for(auto* p:players)if(p&&!p->alive&&p->remaining==0)p->remaining=waitInterval;
            }
        }
    }
}
uint32_t originalSpawnRandom(uint32_t& state){state=state*0x41c64e6du+0x3039u;return(state>>16)&0x7fffu;}
V3 originalSoldierSpawnPosition(const M4& m){return V3{m.columns[3].x,float(double(m.columns[3].y)+1.),m.columns[3].z};}
bool originalSpawnPointActive(const SoldierSpawnPoint& p,const SpawnPointInputs& in,bool bot){
    if(!p.active||!in.active||in.ancestorArmorCritical)return false;
    auto v=in.worldPosition;
    if(v.x<in.boundsMinimum.x||v.z<in.boundsMinimum.y||in.boundsMaximum.x<v.x||in.boundsMaximum.y<v.z)return false;
    if(in.terrainMaterial==(in.deadlyMaterial&255u))return false;
    if(p.minimumHeight!=-1&&float(v.y-std::max(in.terrainHeight,in.waterLevel))<p.minimumHeight)return false;
    if(p.enterOnSpawn||(bot&&p.aiEnterOnSpawn))
        return in.queryEnterableVehicle?in.queryEnterableVehicle():in.enterableVehicleAvailable;
    return true;
}
void SoldierSpawnCatalog::assignControlPointGroup(int id,int team) {
    const auto found = groups.find(id);
    if(found!=groups.end()){
        if(found->second.teamCanChange)found->second.team=team;
    }else if(auto empty=emptyGroups.find(id);empty!=emptyGroups.end()&&empty->second.teamCanChange)
        empty->second.team=team;
}
std::vector<size_t> SoldierSpawnCatalog::eligible(int group,int team,
    const std::function<SpawnPointInputs(const SoldierSpawnPoint&)>& input,bool bot) const {
    std::vector<size_t> found;auto g=groups.find(group);
    if(g==groups.end()||g->second.team!=team||!g->second.active||
       (bot?g->second.disableBots:g->second.disableHumans))return found;
    for(auto i:g->second.points)if(originalSpawnPointActive(points.at(i),input(points.at(i)),bot))found.push_back(i);
    return found;
}
std::optional<size_t> SoldierSpawnCatalog::choose(int group,int team,uint32_t randomValue,
    const std::function<SpawnPointInputs(const SoldierSpawnPoint&)>& input,bool bot) const {
    auto found=eligible(group,team,input,bot);if(found.empty())return std::nullopt;
    return found[randomValue%found.size()];
}
namespace {
using Fields=std::map<std::string,std::string>;
std::string strip(std::string s){auto a=s.find_first_not_of(" \t\r\n");if(a==std::string::npos)return {};return s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);}
template<class F>void lines(const std::string& text,F f){
    std::istringstream input(text);std::string line;bool comment=false;
    while(std::getline(input,line)){
        std::istringstream words(line);std::string cmd;words>>cmd;cmd=canonical(cmd);
        if(cmd=="beginrem"){comment=true;continue;}
        if(cmd=="endrem"){comment=false;continue;}
        if(comment)continue;
        std::string rest;std::getline(words,rest);f(cmd,strip(rest));
    }
}
int integer(const Fields& f,const std::string& key,int fallback=0){auto i=f.find(key);if(i==f.end())return fallback;
    try{return std::stoi(i->second);}catch(const std::exception&){throw std::runtime_error("Unresolved spawn property "+key+": "+i->second);}}
float scalar(const Fields& f,const std::string& key,float fallback=0){auto i=f.find(key);return i==f.end()?fallback:std::stof(i->second);}
V3 vector(std::string s){for(auto& c:s)if(c=='/')c=' ';std::istringstream in(s);float x=0,y=0,z=0;if(!(in>>x>>y>>z))throw std::runtime_error("Invalid spawn vector");return V3{x,y,z};}
std::map<std::string,Fields> templates(const std::string& text){std::map<std::string,Fields> found;std::string current;lines(text,[&](auto cmd,auto args){if(cmd=="objecttemplate.create"){std::istringstream in(args);std::string type;in>>type>>current;current=canonical(current);found[current]["type"]=canonical(type);}else if(cmd=="objecttemplate.active")current=canonical(args);else if(!current.empty()&&cmd.rfind("objecttemplate.",0)==0){if(cmd=="objecttemplate.setspawnid"&&args.empty())return;found[current][cmd.substr(15)]=args;}});return found;}
SoldierSpawnPoint point(const std::string& name,const Fields& props){SoldierSpawnPoint p;p.name=name;p.group=integer(props,"setgroup");p.spawnId=integer(props,"setspawnid");p.minimumHeight=scalar(props,"setminspawnheight",-1);p.enterOnSpawn=integer(props,"setenteronspawn")!=0;p.aiEnterOnSpawn=integer(props,"setaienteronspawn")!=0;p.parachute=integer(props,"setspawnasparatroper")!=0;return p;}
float dot(V3 a,V3 b){return std::fma(a.z,b.z,std::fma(a.x,b.x,float(a.y*b.y)));}
V3 unit(V3 v){float l=dot(v,v);if(std::fabs(float(l-1))<0x1p-23f)return v;if(std::fabs(l)<0x1p-23f)return V3{0,0,0};return v*float(1.f/float(std::sqrt(double(l))));}
V3 cross(V3 a,V3 b){return V3{std::fma(a.y,b.z,-float(a.z*b.y)),std::fma(a.z,b.x,-float(a.x*b.z)),std::fma(a.x,b.y,-float(a.y*b.x))};}
M4 lookAt(V3 eye,V3 target,V3 up){
    M4 m=matrix_identity_float4x4;auto delta=target-eye;
    float length=float(std::sqrt(double(dot(delta,delta))));if(length<0x1p-23f)return m;
    auto forward=delta*float(1.f/length);float d=dot(forward,up);
    if(std::fabs(float(d-1))<0x1p-23f||std::fabs(float(d+1))<0x1p-23f)return m;
    auto right=unit(cross(up,forward));up=unit(cross(forward,right));
    m.columns[0]={right.x,right.y,right.z,0};m.columns[1]={up.x,up.y,up.z,0};m.columns[2]={forward.x,forward.y,forward.z,0};m.columns[3]={eye.x,eye.y,eye.z,1};return m;
}
}
V3 originalSoldierSpawnAngles(const M4& m){
    constexpr float degrees=57.2957763671875f;
    auto acos=[](float v){return float(std::acos(double(std::clamp(v,-1.f,1.f))));};
    V3 right=m.columns[0].xyz,forward=m.columns[2].xyz;
    auto reference=unit(cross(forward,V3{0,1,0}));
    float roll=float(180.f-float(acos(std::clamp(dot(right,reference),-1.f,1.f))*degrees));
    if(right.y<0)roll=-roll;
    float pitch=float(-float(std::asin(double(std::clamp(forward.y,-1.f,1.f))))*degrees);
    V3 axis=std::fabs(forward.y)<.95?forward:m.columns[1].xyz;axis.y=0;axis=unit(axis);
    float yaw=float(acos(axis.z)*degrees);
    if(!(std::fabs(forward.y)<.95)&&pitch<0)yaw=float(yaw+180);
    if(axis.x<0)yaw=float(360-yaw);
    if(yaw>180)yaw=float(yaw-360);if(yaw< -180)yaw=float(yaw+360);
    return V3{yaw,pitch,roll};
}
void SoldierSpawnCatalog::registerVehicle(size_t vehicle,const VehicleModel& model,bool instance){
    for(size_t node=0;node<model.nodes.size();++node){
        const auto& n=model.nodes[node];if(n.type!="spawnpoint")continue;
        auto p=point(n.name,n.properties);p.vehicle=int(vehicle);p.node=int(node);p.vehicleInstance=instance;
        p.authoredWorld=originalMatrixMultiply(n.model,model.world);
        if(auto empty=emptyGroups.extract(p.group);!empty.empty())groups.insert(std::move(empty));
        auto& group=groups[p.group];group.id=p.group;
        group.points.push_back(points.size());points.push_back(std::move(p));++group.membershipRevision;
    }
}
size_t SoldierSpawnCatalog::registerWorn(int carrier,uint64_t kit,const std::string& name,
                                        const Fields& properties,const M4& relative){
    auto p=point(name,properties);p.carrier=carrier;p.kitOwner=kit;
    auto vec=[&](const char* key){
        const auto it=properties.find(key);
        return it==properties.end()?V3{0,0,0}:vector(it->second);
    };
    const auto offset=placementTransform(vec("setspawnpositionoffset"),vec("setspawnrotation"));
    p.authoredWorld=originalMatrixMultiply(offset,relative);
    if(auto empty=emptyGroups.extract(p.group);!empty.empty())groups.insert(std::move(empty));
    auto& group=groups[p.group];group.id=p.group;
    size_t index=points.size();
    if(freeWornPoints.empty())points.push_back(std::move(p));
    else{index=freeWornPoints.back();freeWornPoints.pop_back();points.at(index)=std::move(p);}
    group.points.push_back(index);++group.membershipRevision;
    return index;
}
void SoldierSpawnCatalog::removePoint(size_t index){
    const int id=points.at(index).group;
    auto group=groups.find(id);if(group==groups.end())return;
    auto& members=group->second.points;
    auto member=std::find(members.begin(),members.end(),index);
    if(member==members.end())return;
    members.erase(member);++group->second.membershipRevision;
    if(points[index].carrier>=0){
        points[index].active=false;points[index].carrier=-1;points[index].kitOwner=0;
        freeWornPoints.push_back(index);
    }
    if(members.empty())emptyGroups.insert(groups.extract(group));
}
SoldierSpawnCatalog SoldierSpawnCatalog::load(Vfs& v,const std::string& levelPrefix,const VehicleModels& models){
    return load(v,levelPrefix,models,"conquest");
}
SoldierSpawnCatalog SoldierSpawnCatalog::load(Vfs& v,const std::string& levelPrefix,const VehicleModels& models,const std::string& modeDirectory){
    SoldierSpawnCatalog c;std::string prefix=canonical(levelPrefix);if(!prefix.empty()&&prefix.back()!='/')prefix+='/';
    const auto directory=prefix+canonical(modeDirectory)+"/";
    const auto& mode=models.levelSpawns;
    const LevelTexturePaths textures(v,prefix);
    auto groups=[&](const std::string& script,bool labelsOnly=false){int current=0;std::string label;lines(script,[&](auto cmd,auto args){
        if(cmd=="rem"&&args.rfind("*** ",0)==0){label=strip(args.substr(4));auto a=label.find("***");if(a!=std::string::npos)label=strip(label.substr(0,a));}
        else if(cmd=="spawnpointmanager.group"){current=std::stoi(args);auto&g=c.groups[current];g.id=current;if(!label.empty())g.name=label;}
        else if(current&&cmd=="spawnpointmanager.groupicon"){
            std::istringstream input(args);std::string name;input>>name;
            const auto path=textures.resolve(v,"menu/texture/"+name);
            c.groups[current].icon=!name.empty()&&v.contains(path)?path:"";
        }
        else if(current&&!labelsOnly){auto&g=c.groups[current];if(cmd=="spawnpointmanager.groupteam")g.team=std::stoi(args);else if(cmd=="spawnpointmanager.groupactive")g.active=std::stoi(args)!=0;else if(cmd=="spawnpointmanager.groupenabletochangeteam")g.teamCanChange=std::stoi(args)!=0;else if(cmd=="spawnpointmanager.onlyforhuman")g.disableBots=std::stoi(args)!=0;else if(cmd=="spawnpointmanager.onlyforai")g.disableHumans=std::stoi(args)!=0;}
    });};
    const auto defaults="bf1942/game/globalspawngroups.con";
    const auto settings=v.modeFile(directory,"spawnpointmanagersettings.con");
    if(v.contains(defaults))groups(v.text(defaults));
    if(v.contains(settings))groups(v.text(settings),bool(mode));
    if(mode)groups(mode->groups);
    const auto templatesPath=v.modeFile(directory,"soldierspawntemplates.con"),pointsPath=v.modeFile(directory,"soldierspawns.con");
    auto t=!mode&&v.contains(templatesPath)?templates(v.text(templatesPath)):std::map<std::string,Fields>{};
    auto add=[&](SoldierSpawnPoint p){auto&g=c.groups[p.group];g.id=p.group;g.points.push_back(c.points.size());c.points.push_back(std::move(p));};
    if(mode)for(const auto& entry:mode->soldiers){
        const auto& p=entry.pose;
        auto sp=point(p.name,entry.properties);
        sp.authoredWorld=placementTransform(p.position,p.rotation,p.scale);
        add(std::move(sp));
    }else if(v.contains(pointsPath))for(const auto& p:parsePlacements(v.text(pointsPath))){
        auto found=t.find(canonical(p.name));
        if(found==t.end()){std::clog<<pointsPath<<": undefined spawn point "<<p.name<<"\n";continue;}
        auto sp=point(p.name,found->second);sp.authoredWorld=placementTransform(p.position,p.rotation,p.scale);add(std::move(sp));
    }
    for(size_t vi=0;vi<models.vehicles.size();++vi)c.registerVehicle(vi,models.vehicles[vi],false);
    const auto controlsPath=v.modeFile(directory,"controlpointtemplates.con"),placementPath=v.modeFile(directory,"controlpoints.con");
    auto controls=!mode&&v.contains(controlsPath)?templates(v.text(controlsPath)):std::map<std::string,Fields>{};
    auto setControl=[&](const Fields& fields){
        int group=integer(fields,"spawngroupid",-1);if(group<0)return;
        auto& g=c.groups[group];g.id=group;g.team=integer(fields,"team",0);
        auto name=fields.find("setcontrolpointname");if(name!=fields.end())g.name=name->second;
    };
    if(mode)for(const auto& entry:mode->controls)setControl(entry.properties);
    else if(v.contains(placementPath))for(const auto& p:parsePlacements(v.text(placementPath))){
        auto found=controls.find(canonical(p.name));
        if(found!=controls.end())setControl(found->second);
    }
    const auto roster=models.roster?models.roster:LevelSoldierRoster::loadInit(v,levelPrefix);
    c.preSpawnCameras=roster->cameras;
    c.soldierTemplates=roster->skins;
    c.kits=roster->kits;
    for(auto i=c.groups.begin();i!=c.groups.end();){
        if(i->second.name.empty())i->second.name="Group "+std::to_string(i->first);
        if(i->second.points.empty())c.emptyGroups.insert(c.groups.extract(i++));else ++i;
    }
    // A map may use the default deployment camera. Derive one from
    // a stationary team start, also used for the round-end view.
    for(const auto& [team,skin]:c.soldierTemplates)if(!c.preSpawnCameras.count(team)){
        for(const auto& [id,group]:c.groups)if(group.team==team&&!group.points.empty()){
            const auto& point=c.points.at(group.points.front());
            c.preSpawnCameras[team]=point.authoredWorld.columns[3].xyz+V3{0,12,0};
            break;
        }
    }
    return c;
}
void SoldierDeathCamera::preSpawn(V3 p){active=true;elapsed=-1;view_=matrix_identity_float4x4;view_.columns[3]={p.x,p.y,p.z,1};}
void SoldierDeathCamera::begin(const M4& object,V3 velocity,V3 before){
    death_=object;view_=object;active=true;elapsed=0;V3 p{object.columns[3].x,object.columns[3].y,object.columns[3].z};
    if(std::isnan(p.x)||std::isnan(p.y)||std::isnan(p.z)||(p.x==0&&p.y==0&&p.z==0)){preSpawn(before);return;}
    if(float(std::sqrt(double(dot(velocity,velocity))))>.05f)view_=lookAt(p-velocity*.25f,p+velocity,V3{0,1,0});
}
void SoldierDeathCamera::update(float dt,const std::function<float(float,float)>& terrain){
    if(!active)return;if(elapsed!=-1)elapsed=float(elapsed+dt);
    view_.columns[3].y=std::max(view_.columns[3].y,float(terrain(view_.columns[3].x,view_.columns[3].z)+1));
}
M4 SoldierDeathCamera::transformation(float water,const std::function<float(float,float)>& terrain){
    if(!active||elapsed==-1)return view_;
    if(elapsed<3){
        V3 target{death_.columns[3].x,death_.columns[3].y,death_.columns[3].z},eye=target;
        double phase=std::clamp(3.14*double(float(elapsed/3.f))*.5,-1000.,1000.);
        eye.y=float(double(target.y)+std::fma(29.,std::sin(phase),1.));
        double roll=std::clamp(double(float(.5f*elapsed)),-1000.,1000.);
        view_=lookAt(eye,target,V3{float(std::cos(roll)),0,float(std::sin(roll))});
    }
    view_.columns[3].y=std::max(view_.columns[3].y,float(std::max(water,terrain(view_.columns[3].x,view_.columns[3].z))+1));return view_;
}
}
