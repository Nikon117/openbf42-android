// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/tactics/ai_team_tactics_internal.hpp"
#include "ai/strategy/ai_strategic_distribution.hpp"
#include "ai_navigation_layer.hpp"
#include "ai_bot_construction.hpp"
#include "ai_waypoints.hpp"
#include "terrain.hpp"

namespace bf {
using namespace tactics;
// Only the original strategic object can nominate an approach. A vehicle
// unable to enter an indoor or infantry-only flag supports it from an
// accessible perimeter. Never move the flag, enlarge it or teleport a unit.
bool AiTeamTactics::Impl::validateRoute(AiMoveToWaypoints& route,const AiLiveInformation& info,
                                        int side,int type,bool headOnly){
    if(route.points().empty()||side<1||side>2||type<0||
       !navigation.hasVehicle(size_t(type))||!navigation.isVehicleUsed(type))return false;
    const auto p=info.position();
    V3 origin{p[0],p[1],p[2]};
    bool changed=false;
    for(size_t i=0;i<route.points().size()&&(!headOnly||i==0);++i){
        const auto& stepPoint=route.points()[i];
        const int id=stepPoint.strategicObject;
        if(id<0||available(stepPoint.position,type)){origin=stepPoint.position;continue;}
        const auto* area=areas.areaById(id);
        const int equipment=orders.ground.unitEquipmentType(info);
        if(!area||equipment<0||!permits(areas.areaFor(*area),orders.vehicleGroup(equipment),equipment))continue;
        const auto v=navigation.localVehicle(size_t(type));
        const auto& fine=v.map->level(v.minimumLevel);
        const auto& map=*v.strategicMap;
        auto encode=[&](AiMapPoint point,AiMapPosition& encoded){
            const AiMapPosition cell{uint32_t(point[0]),0,uint32_t(point[1])};
            if(!originalAiEncodeMapPosition(map,fine,cell,encoded))return false;
            if(originalAiSameStrategicArea(map,encoded,encoded))return true;
            const int layer=aiConnectedStrategicLayer(map,fine,cell);
            if(layer<0)return false;
            encoded.layer=uint32_t(layer);
            return originalAiSameStrategicArea(map,encoded,encoded);
        };
        if(!available(origin,type))continue;
        const AiMapPoint from{origin.x,origin.z};
        AiMapPosition start{};
        if(!encode(from,start))continue;
        const auto& metadata=areas.areaFor(*area);
        const size_t team=size_t(side-1);
        const auto center=area->spatial.sidePosition[team];
        const auto anchor=size_t(type)<metadata.orderPositions.size()?metadata.orderPositions[size_t(type)]:center;
        auto checked=[&](AiMapPoint q){
            if(!navigation.isValidPosition(type,q))return false;
            AiMapPosition goal{};
            if(!encode(q,goal))return false;
            if(originalAiSameStrategicArea(map,start,goal))return true;
            AiBotPath test;
            test.encodedStart=start;test.encodedGoal=goal;test.phase=AiBotPathPhase::Strategic;
            return connectAreas(map,test,approachBudget);
        };
        std::optional<AiMapPoint> usable;
        if(checked(anchor))usable=anchor;
        else{
            auto key=std::make_tuple(id,type,side);
            auto where=approachOptions.find(key);
            if(where==approachOptions.end()){
                const float reach=std::clamp(area->spatial.extentRadius[team]+12.f,24.f,64.f);
                where=approachOptions.try_emplace(key,fine,center,reach).first;
            }
            usable=where->second.select(from,checked);
        }
        if(!usable){++stats.unavailableApproaches;continue;}
        const auto x=(*usable)[0],z=(*usable)[1];
        const auto ground=terrain.facetedCollisionSurfaceAt(x,z);
        origin=V3{x,ground.height+AiMoveToWaypoint::terrainLift,z};
        route.replaceInvalidPoint(i,origin,true);
        ++stats.validatedApproaches;
        changed=true;
    }
    return changed;
}
}
