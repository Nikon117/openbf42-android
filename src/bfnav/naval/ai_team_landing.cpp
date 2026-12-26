// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai_bot_construction.hpp"
#include "ai_server_vehicle_positions.hpp"
#include "ai_main_construction.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "ai/strategy/ai_strategic_roster.hpp"
#include "ai_waypoint_orders.hpp"
#include "terrain.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace bf {
using namespace tactics;
// A remote base can have no infantry route to the opposite shore.
// Stage once on the friendly bank, near the group's own transport lanes.
// The ordinary seat search remains responsible for boarding and landing.
void AiTeamTactics::Impl::stage(Task& t,AiBotMainOwner& bot,const Area& from,int type,bool idle){
    if(!idle||t.staged||t.contact||t.approaching!=UINT32_MAX||now-t.born<48||
       !(from.objectTypeFlags&(1u<<5))||from.neighbours.empty()||!available(t.position,type))return;
    const auto si=size_t(t.side-1);
    const auto& base=from.spatial.sidePosition[si];
    const unsigned slot=bot.id();
    for(size_t k=0;k<from.neighbours.size();++k){
        auto* lane=from.neighbours[(k+slot/4)%from.neighbours.size()];
        if(!lane||!(lane->objectTypeFlags&(1u<<15)))continue;
        const auto& loading=lane->spatial.sidePosition[si];
        const float length=std::hypot(loading[0]-base[0],loading[1]-base[1]);
        if(length<12||length>150)continue;
        const float dx=(loading[0]-base[0])/length,dz=(loading[1]-base[1])/length;
        const auto v=navigation.localVehicle(type);
        for(unsigned j=0;j<10;++j){
            const float row=9.f+float(slot%4)*2.3f+2.f*j;
            const float offset=(fraction(slot/4+j*79u)-.5f)*32.f;
            V3 p={loading[0]-dx*row+dz*offset,0,loading[1]-dz*row-dx*offset};
            if(!available(p,type)||distanceXZ(p,t.position)<8.f)continue;
            const auto ground=terrain.facetedCollisionSurfaceAt(p.x,p.z);
            if(ground.height<terrain.waterLevelAt(p)+.15f||ground.normal.y<.65f)continue;
            if(!originalAiMapTrace(v.map->level(v.minimumLevel),{t.position.x,t.position.z},{p.x,p.z}))continue;
            p.y=ground.height;
            auto group=std::make_unique<AiMoveToWaypoints>(5.f,2,std::vector<V3>{p},-1);
            bot.waypoints.replace(std::move(group));
            t.staged=true;t.lastOrder=now;bot.invalidatePending=true;++stats.staged;
            return;
        }
    }
}

void AiTeamTactics::Impl::findWaterExit(Task& t,AiBotMainOwner& bot,const AiLiveInformation& info,float water){
    if(!sight||now<t.exitRetry||probeBudget<6||t.position.y-water>6.4f)return;
    const auto p=t.position;
    const float bearing=std::atan2(t.bank.z-p.z,t.bank.x-p.x);
    // A landing deck is often long and narrow. Test for an open water
    // column beyond its side before following the shore vector. This
    // avoids steering down the length of the hull into its superstructure.
    const int side=(bot.id()+t.exitAttempt++)%2?1:-1;
    t.exitRetry=now+36;
    for(float offset:{.82f,-.82f,1.42f,-1.42f,.12f,1.98f,-1.98f}){
        const float yaw=bearing+side*offset;
        const V3 dir={std::cos(yaw),0,std::sin(yaw)};
        for(float span:{7.f,12.f,17.f}){
            if(probeBudget<4)return;
            const auto to=p+dir*span;
            if(to.x<0||to.x>=terrain.worldSize||to.z<0||to.z>=terrain.worldSize)break;
            const float surface=terrain.waterLevelAt(to);
            if(std::fabs(surface-water)>.5f||terrain.facetedCollisionSurfaceAt(to.x,to.z).height>=surface-1.2f)break;
            if(!clearRay(*info.object,to+V3{0,1,0},V3{to.x,surface-.7f,to.z}))continue;
            const V3 head={0,1.3f,0};
            if(!clearRay(*info.object,p+head,to+head))break;
            const V3 edge={dir.z*.3f,.95f,-dir.x*.3f};
            if(!clearRay(*info.object,p+edge,to+edge)||
               !clearRay(*info.object,p+V3{0,1.9f,0}-edge,to+V3{0,1.9f,0}-edge))break;
            t.exitPoint=to;t.exitUntil=now+126;t.exitRetry=t.exitUntil;
            ++stats.exits;
            return;
        }
    }
}

void AiTeamTactics::Impl::chooseFooting(size_t slot,Task& t,const AiLiveInformation& actor){
    auto& order=shoreOrders[slot];
    const auto& arrival=lastLandings[slot];
    t.disembarking=order.landed&&!arrival.dry&&now<order.until;
    if(!t.disembarking)return;
    if(order.review&&now-order.review<45&&t.haveBank&&distanceXZ(t.bank,t.position)>1.f)return;
    order.review=now;
    const auto pos=t.position;
    const int type=orders.ground.mobileSearchType(actor);
    if(type<0||!navigation.hasVehicle(size_t(type))||!navigation.isVehicleUsed(type))return;
    // A common decision to unload does not imply a common exit point.
    // Soldiers spawned on opposite sides of the hull should not turn
    // back through it to reach a location chosen from the boat's centre.
    const AiSpawnPosition start{pos.x,pos.z};
    const float dx=start[0]-order.boat[0],dz=start[1]-order.boat[1];
    const float reach=std::hypot(dx,dz);
    const float heading=reach>1.f?std::atan2(dz,dx):
        std::atan2(order.point[1]-pos.z,order.point[0]-pos.x);
    const auto goal=tactics::findShore(start,{std::cos(heading),std::sin(heading)},pos.y,1.5f,
        [&](AiSpawnPosition q)->std::optional<tactics::ShoreCell>{
            if(q[0]<0||q[1]<0||q[0]>=terrain.worldSize||q[1]>=terrain.worldSize)return {};
            const auto ground=terrain.facetedCollisionSurfaceAt(q[0],q[1]);
            const float water=terrain.waterLevelAt(q[0],q[1])-ground.height;
            const bool ahead=(q[0]-pos.x)*dx+(q[1]-pos.z)*dz>=-.35f*reach;
            const bool pass=water<=-.08f&&ahead&&available({q[0],ground.height,q[1]},type);
            return tactics::ShoreCell{water,ground.height,ground.normal.y,pass};
        },tactics::LandingProgress::range(order.point,start)+12.f);
    if(goal)order.point=*goal;
    auto next=order.point;
    if(auto* hull=orders.liveInformation(order.hull);hull&&hull->object){
        const auto p=hull->position();
        if(tactics::LandingProgress::range(order.boat,{p[0],p[2]})<8.f)
            next=tactics::aroundHull(start,{p[0],p[2]},order.point,order.halfWidth,unsigned(slot));
    }
    if(next[0]<0||next[0]>=terrain.worldSize||next[1]<0||next[1]>=terrain.worldSize)next=order.point;
    t.bank={next[0],0,next[1]};t.bankSince=now;t.haveBank=true;
}


bool AiTeamTactics::landingReady(AiBotMainOwner& bot,const AiLiveInformation& hull,
        const AiServerVehiclePositions& boat,int footMap,float bow,float stern,float beam,bool touching,float speed,bool nativeLanding){
    auto& a=*impl_;
    if(!a.enabled||bot.id()>=a.shoreOrders.size()||bot.side<1||bot.side>2||
       !hull.object||!(hull.types&0x40u)||(hull.types&0x10u)||!(hull.flags&4u)||
       footMap<0||!a.navigation.hasVehicle(size_t(footMap))||!a.navigation.isVehicleUsed(footMap))return false;
    const auto xyz=hull.position();
    const V3 p={xyz[0],xyz[1],xyz[2]};
    const auto& t=a.terrain;
    auto inside=[&](V3 q){return q.x>=0&&q.z>=0&&q.x<t.worldSize&&q.z<t.worldSize;};
    if(!inside(p))return false;
    const auto id=a.key(bot.side,hull.handle);
    auto& run=a.crossings[id];
    run.observe({p.x,p.z},a.now);
    const bool zone=a.areas.landingZoneAt({p.x,p.z})!=nullptr;
    if(!run.underway&&!zone)return false;
    const auto f=hull.transformation().columns[2];
    const float norm=std::hypot(float(f.x),float(f.z));
    if(norm<.25f)return false;
    const V3 forward={f.x/norm,0,f.z/norm};
    auto depth=[&](V3 q){
        if(!inside(q))return std::numeric_limits<float>::infinity();
        return t.waterLevelAt(q)-t.facetedCollisionSurfaceAt(q.x,q.z).height;
    };
    // A landing boat may have a dry bow and a floating stern, or be
    // broadside on a sandbar. Do not require a foot cell under every seat.
    const auto nose=p+forward*std::clamp(bow,0.f,18.f);
    const auto tail=p-forward*std::clamp(stern,0.f,18.f);
    const float shallows=std::min({depth(p),depth(nose),depth(tail)});
    if(!run.ready(a.now,speed,shallows,touching,zone)&&
       !(nativeLanding&&touching&&zone&&speed<2.f&&shallows<=2.f))return false;
    if(!run.committed||a.now-run.committed>=240||run.infantryType!=footMap){
        if(run.retry>a.now&&run.infantryType==footMap)return false;
        run.retry=a.now+24;run.infantryType=footMap;
        const auto landing=tactics::findShore({p.x,p.z},{forward.x,forward.z},p.y,
                std::clamp(std::max(bow,stern),0.f,18.f),[&](AiSpawnPosition point)
                ->std::optional<tactics::ShoreCell>{
            const V3 q={point[0],p.y,point[1]};
            if(!inside(q))return {};
            const auto ground=t.facetedCollisionSurfaceAt(q.x,q.z);
            const float water=t.waterLevelAt(q)-ground.height;
            return tactics::ShoreCell{water,ground.height,ground.normal.y,
                                      water<=-.08f&&a.available(q,footMap)};
        });
        if(!landing)return false;
        run.shore=*landing;run.committed=a.now;
        ++a.stats.beached;
    }
    // Crew members have different decision phases. Publish one landing
    // to all real seats on THIS hull while it is still in contact. A human
    // pilot, carried vehicle and independent gun stay under their own control.
    const auto& pending=a.shoreOrders[bot.id()];
    if(pending.hull!=hull.handle||pending.seat!=bot.currentEquipment||pending.landed||
       a.now-a.lastLandings[bot.id()].signal>=120){
        for(size_t n=0;n<a.shoreOrders.size();++n){
            auto* crew=a.orders.bot(int(n));
            if(!crew||crew->side!=bot.side||crew->currentEquipment==UINT32_MAX)continue;
            const auto* player=crew->player().getPlayer();
            if(!player||!player->player.alive||!player->soldier()||!player->soldier()->seated())continue;
            const auto* seat=a.orders.liveInformation(crew->currentEquipment);
            if(!seat||!seat->object||seat->object!=player->controlledObject())continue;
            if(!boat.owns(*seat->object))continue;
            const auto& position=boat.position(*seat->object);
            const auto* primary=position.isPrimary()?&position:position.primary;
            if(!primary||&primary->object!=hull.object)continue;
            const auto& rows=crew->decisions().behaviors();
            if(!std::any_of(rows.begin(),rows.end(),[](const auto& r){
                return r&&*r&&(*r)->definition.urgencyGenerator=="BBChangeLandingCraft";
            }))continue;
            auto& move=a.shoreOrders[n];
            if(move.hull==hull.handle&&move.seat==seat->handle&&!move.landed&&
               a.now-a.lastLandings[n].signal<120)continue;
            ++a.stats.unload;
            a.lastLandings[n]={hull.handle,a.now,0,0,shallows,speed,
                tactics::LandingProgress::range({p.x,p.z},run.shore),touching,zone};
            move={hull.handle,a.now+1350,run.shore,false,{p.x,p.z},0,seat->handle,beam};
        }
    }
    return true;
}

bool AiTeamTactics::exitLandingCraft(AiBotMainOwner& bot)const{
    auto& a=*impl_;
    if(!a.enabled||bot.id()>=a.shoreOrders.size())return false;
    const auto& move=a.shoreOrders[bot.id()];
    if(move.landed||move.seat==UINT32_MAX||move.seat!=bot.currentEquipment||
       a.now-a.lastLandings[bot.id()].signal>=120||!bot.input.admits(10))return false;
    auto* player=bot.player().getPlayer();
    if(!player||!player->player.alive||player->aiLifecycle.inTransition||
       !player->soldier()||!player->soldier()->seated())return false;
    const auto* boat=a.orders.liveInformation(move.hull);
    const auto* seat=a.orders.liveInformation(move.seat);
    if(!boat||!boat->object||!seat||!seat->object||seat->object!=player->controlledObject())return false;
    auto* ancestor=seat->object;
    while(ancestor&&ancestor!=boat->object)ancestor=ancestor->parent;
    if(!ancestor)return false;
    const auto p=boat->position();
    return tactics::LandingProgress::range(move.boat,{p[0],p[2]})<4.f;
}


bool AiTeamTactics::planLanding(AiBotMainOwner& bot,const AiLiveInformation& info,AiGroundOrderResult& order){
    auto& a=*impl_;
    if(!a.enabled||!a.main.actionState().strategicEnabled||bot.id()>=a.tasks.size()||
       bot.side<1||bot.side>2||!(info.types&0x40u)||(info.flags&12u)!=12u||!a.landingUsers||
       bot.orders().hasDirectedOrder())return false;
    const int equipment=a.orders.ground.unitEquipmentType(info);
    if(equipment<0||!originalAiLandingZoneUser(a.landingUsers,equipment))return false;
    auto& t=a.tasks[bot.id()];
    const auto p=info.position();
    const V3 position={p[0],p[1],p[2]};
    auto* old=dynamic_cast<const AiBeachWaypoints*>(bot.waypoints.get());
    // Repeated automatic resource-distribution passes can send a loaded
    // landing craft back to a sea-sector waypoint it has already passed.
    // Retain a viable run until arrival, blockage or a change in ownership.
    if(old&&!old->error()&&t.equipment==info.handle&&t.landing&&bot.landingZone==t.landing){
        const auto* area=a.areas.areaById(t.beach);
        const bool held=area&&area->controlPointId>=0&&size_t(area->controlPointId)<a.game.points().size()&&
                        a.game.points()[area->controlPointId].team==bot.side;
        if(area&&!held&&a.now-t.sailedAt<7200&&
           (old->insideLandingZone()||a.now-t.moved<300)){
            ++a.stats.retainedLandings;
            return true;
        }
    }
    t.landing=nullptr;
    if(order.kind!=AiStrategicOrderKind::RequiresLandingZone)return false;
    order.useLandingTolerance=true;
    const auto* original=a.areas.areaById(order.landingObject);
    if(!original)return false;
    const int type=order.searchType,group=a.orders.vehicleGroup(equipment);
    if(type<0||group<0||!a.navigation.hasVehicle(size_t(type))||!a.navigation.isVehicleUsed(type)||
       !a.available(position,type))return false;
    const auto* roster=a.main.strategicRoster(bot.side);
    const auto* from=roster?a.areas.areaById(roster->currentObject(int(bot.id()))):nullptr;
    const auto v=a.navigation.localVehicle(type);
    const auto& mask=v.map->level(v.minimumLevel);
    const size_t si=size_t(bot.side-1);
    const Area* chosen=original;
    const auto& aim=original->spatial.sidePosition[si];
    float limit=std::hypot(aim[0]-p[0],aim[1]-p[2]);
    for(auto* area:a.areas.areas()){
        if(!area||!area->objectId)continue;
        const auto& def=a.areas.areaFor(*area);
        if(def.landingZones.size()!=1||!originalAiLandingZoneUser(def.landingZoneUsers,equipment)||
           originalAiLandingZoneUser(def.expelledUnits,equipment)||
           !originalAiLandingZoneUser(def.allowedGroups,group))continue;
        // Only a directly connected beach in the vessel's present sea area
        // can replace a much longer automatic approach to another sector.
        if(area!=original){
            if(!from||!area->takeable[si]||
               std::find(area->neighbours.begin(),area->neighbours.end(),from)==area->neighbours.end())continue;
            if(area->controlPointId>=0&&size_t(area->controlPointId)<a.game.points().size()){
                const auto& f=a.game.catalog().points[area->controlPointId];
                if(a.game.points()[area->controlPointId].team==bot.side||f.unableToChangeTeam||
                   (f.onlyTakeableByTeam&&f.onlyTakeableByTeam!=unsigned(bot.side)))continue;
            }
        }
        auto* zone=def.landingZones.front();
        if(!zone||zone->direction<0||zone->direction>=4)continue;
        const unsigned axis=zone->direction&1,other=1-axis;
        auto lo=zone->minimum,hi=zone->maximum;
        for(unsigned trial=0;trial<6;++trial){
            const float offset=.18f+.64f*fraction(bot.id()+trial*113u);
            AiSpawnPosition entry{};
            const float inset=std::min(16.f,.25f*(hi[axis]-lo[axis]));
            entry[axis]=zone->direction<2?hi[axis]-inset:lo[axis]+inset;
            entry[other]=lo[other]+(hi[other]-lo[other])*offset;
            const float range=std::hypot(entry[0]-p[0],entry[1]-p[2]);
            if((area!=original&&range>.60f*limit)||(area==original&&chosen!=original&&range>limit))break;
            if(entry[axis]<lo[axis]||entry[axis]>hi[axis]||!a.navigation.isValidPosition(type,entry)||
               !originalAiMapTrace(mask,{p[0],p[2]},entry))continue;
            chosen=area;limit=range;
            order.landingObject=*area->objectId;
            order.checkedApproach=entry;
            order.precedingPoints.clear();
            break;
        }
    }
    if(order.checkedApproach)++a.stats.approachesByWater;
    const auto& zones=a.areas.areaFor(*chosen).landingZones;
    if(zones.size()==1&&t.equipment==info.handle){
        t.beach=order.landingObject;t.landing=zones.front();t.sailedAt=a.now;
    }
    return false;
}

}
