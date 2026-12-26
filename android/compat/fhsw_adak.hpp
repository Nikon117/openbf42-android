// SPDX-License-Identifier: GPL-3.0-or-later
// Adak Race is a separate ruleset over the Adak Island heightfield.
// Use its own soldier, vehicle, control-point and ticket declarations.
#pragma once
namespace adak {
const std::string race="bf1942/levels/adak_race/";
const std::string island="bf1942/levels/adak_island/";
template<class P> bool terrainMatches(P& p){
    auto config=lower(p.read(race+"init/terrain.con"));
    std::replace(config.begin(),config.end(),'\\','/');
    return config.find(island+"heightmap")!=std::string::npos&&
        config.find("worldsize 2048")!=std::string::npos&&
        config.find("yscale 0.600000")!=std::string::npos&&
        config.find("waterlevel 36.000000")!=std::string::npos&&
        !p.read(island+"pathfinding/infantry.raw").empty();
}
template<class P> void menu(P& p){
    if(!p.read(race+"singleplayerallied.con").empty()&&terrainMatches(p))
        p.set("@modes/adak_race","axis allied coop");
}
template<class P> void setup(P& p){
    const std::string soldier="objects/soldiers/italiandesertsoldier/";
    auto body=p.read(soldier+"objects.con");
    if(!body.empty()&&lower(body).find("create simpleobject itsoldier1pbody")==std::string::npos){
        auto common=p.read("objects/soldiers/italiansoldier/objects.con");
        auto offset=lower(common).find("objecttemplate.create simpleobject itsoldier1pbody");
        if(offset==std::string::npos)throw std::runtime_error("Italian soldier parts not found");
        p.set(soldier+"objects.con",body+"\n"+common.substr(offset));
        if(p.read(soldier+"geometries.con").empty())
            p.set(soldier+"geometries.con",p.read("objects/soldiers/italiansoldier/geometries.con"));
    }
    if(std::string(p.api.level)+"/"!=race||lower(p.api.mode)=="conquest.con")return;
    if(!p.read(race+"ai.con").empty()&&!p.read(race+"singleplayer/soldierspawns.con").empty())return;
    if(!terrainMatches(p))throw std::runtime_error("Adak Race needs its matching Adak Island terrain and navigation archive");
    auto provide=[&](const std::string& name,const std::string& bytes){
        if(bytes.empty())throw std::runtime_error("Missing Adak resource: "+name);
        if(p.read(race+name).empty())p.set(race+name,bytes);
    };
    for(auto file:{"spawnpointmanagersettings","soldierspawntemplates","soldierspawns",
                   "objectspawntemplates","objectspawns","controlpointtemplates","controlpoints"}){
        auto path=std::string(file)+".con";
        auto data=p.read(race+"conquest/"+path);
        if(path=="soldierspawntemplates.con"){
            std::istringstream rows(data);
            std::string line;data.clear();
            while(std::getline(rows,line)){
                data+=line+'\n';
                auto w=tokens(line);
                if(w.size()==3&&w[0]=="objecttemplate.create"&&w[1]=="spawnpoint"&&
                   (w[2]=="axisbase_spawn2"||w[2]=="axisbase_spawn4"||w[2]=="axisbase_spawn6"||
                    w[2]=="usbase_spawn2"||w[2]=="usbase_spawn4"||w[2]=="usbase_spawn9"))
                    data+="ObjectTemplate.setAIEnterOnSpawn 1\n";
            }
        }
        provide("singleplayer/"+path,data);
    }
    auto script=p.read(race+"singleplayerallied.con");
    provide("singleplayeraxis.con",script);
    provide("coop.con",script);
    const std::string names="console.useRelativePaths 0\nrun bf1942/game/common/GermanNames\n"
                            "run bf1942/game/common/ItalianNames\nconsole.useRelativePaths 1\n";
    provide("singleplayer/bots.con",names);
    provide("singleplayer/skirmish.con",names);
    for(auto stem:{"tank","infantry","boat","landingcraft"}){
        auto path=std::string("pathfinding/")+stem;
        for(auto ext:{".raw","info.raw"})provide(path+ext,p.read(island+path+ext));
    }
    for(auto stem:{"tank0","infantry1","boat2","landingcraft3"}){
        auto first=stem[0]=='t'||stem[0]=='i'?0:2;
        for(int i=first;i<=first+2+(first!=0);++i){
            auto path=std::string("pathfinding/")+stem+"level"+std::to_string(i)+"map.raw";
            provide(path,p.read(island+path));
        }
    }
    auto pf=p.read(island+"aipathfinding.con");
    provide("aipathfinding.con",pf);
    auto main=p.read(island+"ai.con");
    auto pos=lower(main).find("run ai/strategicareas");
    if(pos==std::string::npos)throw std::runtime_error("Unrecognized Adak AI settings");
    main.resize(pos);
    main+="run ai/StrategicAreas\nrun ai/Strategies\nai.addSAIStrategy 1 Race\nai.addSAIStrategy 2 Race\n";
    provide("ai.con",main);
    auto areas=p.read(island+"ai/strategicareas.con");
    auto at=lower(areas).find("aistrategicarea.create ");
    if(at==std::string::npos)throw std::runtime_error("Unrecognized Adak strategic groups");
    areas.resize(at);
    // Base and finish bounds enclose the three control points from the
    // race's Conquest/ControlPoints.con. Only the finish can change owner.
    areas+=
        "aiStrategicArea.create USbase 892/224 946/268 156 land\n"
        "aiStrategicArea.create AXISbase 978/239 1026/286 156 land\n"
        "aiStrategicArea.create GOAL 1265/1745 1307/1788 165 land\n";
    for(auto name:{"USbase","AXISbase","GOAL"}){
        const bool goal=std::string(name)=="GOAL",axis=std::string(name)=="AXISbase";
        areas+=std::string("aiStrategicArea.setActive ")+name+"\n"
            "aiStrategicArea.addAllowedVehicleGroup land\naiStrategicArea.addAllowedVehicleGroup all\n";
        areas+=goal?"aiStrategicArea.addNeighbour USbase\naiStrategicArea.addNeighbour AXISbase\n":
                    "aiStrategicArea.addNeighbour GOAL\n";
        areas+="aiStrategicArea.addObjectTypeFlag ControlPoint\n";
        areas+=goal?"aiStrategicArea.addObjectTypeFlag Front\n":"aiStrategicArea.addObjectTypeFlag Base\n";
        std::string order=goal?"1287/1766":axis?"1002/262":"917/246";
        areas+="aiStrategicArea.setOrderPosition Tank "+order+"\naiStrategicArea.setOrderPosition Infantry "+order+"\n";
        areas+=std::string("aiStrategicArea.setSide ")+(goal?"0":axis?"1":"2")+"\n";
    }
    provide("ai/strategicareas.con",areas);
    provide("ai/strategies.con",
        "aiStrategy.createConstantCondition RaceStart Crisp EqualGreater Friendly Base 1\n"
        "aiStrategy.setConditionStrength Required\n"
        "aiStrategy.createPrerequisite RaceActive\naiStrategy.addCondition RaceStart 1.0\n"
        "aiStrategy.createStrategy Race\naiStrategy.Aggression 1.0\n"
        "aiStrategy.NumberOfAttacks 1\naiStrategy.NumberOfDefences 0\n"
        "aiStrategy.TimeLimit 600\naiStrategy.setPrerequisite RaceActive\n"
        "aiStrategy.setStrategicObjectsModifier Front 4.0\n");
    p.log("Adak Race: two starts, GOAL and terrain-matched navigation");
}
// The two starts face one another across the pier. The trail follows
// contiguous dry ground on the referenced 4 m grid, around the bay.
inline void drive(ModDriverInput* in,ModDriverState* state){
    struct Point{float x,z;};
    static const Point path[]={{949,339},{921,339},{907,341},{900,353},{900,380},{900,420},
        {900,460},{896,500},{888,540},{868,560},{868,584},{848,600},{872,628},{908,668},
        {948,708},{988,748},{1028,784},{1064,812},{1044,844},{1048,884},{1040,924},{1020,956},
        {980,976},{940,1008},{924,1048},{908,1088},{948,1128},{960,1160},{948,1200},{976,1240},
        {988,1276},{1016,1304},{1056,1340},{1064,1380},{1096,1420},{1120,1460},{1160,1488},
        {1200,1504},{1224,1536},{1224,1576},{1216,1616},{1216,1656},{1244,1696},{1284,1736},{1287,1766}};
    auto& index=state->point;
    const float step=std::hypot(in->x-state->lastX,in->z-state->lastZ);
    if(step>75)*state={};
    else if(in->seconds>0){
        // Several controlled passenger bodies expose only their pose during
        // the input phase. Use actual frame travel for the stuck detector.
        const auto speed=std::min(50.f,step/in->seconds);
        state->travelSpeed+=.25f*(speed-state->travelSpeed);
    }
    const auto speed=std::max(in->speed,state->travelSpeed);
    state->lastX=in->x;state->lastZ=in->z;
    if(in->z>365&&index<4)index=4;
    auto distance=[&](size_t i){return std::hypot(in->x-path[i].x,in->z-path[i].z);};
    while(index+1<std::size(path)&&(distance(index)<(index<5?6.f:14.f)||
           (index>3&&index+1<std::size(path)&&distance(index+1)<distance(index))))++index;
    if(index+1==std::size(path)&&distance(index)<2){in->throttle=0;in->yaw=0;return;}
    float dx=path[index].x-in->x,dz=path[index].z-in->z;
    float angle=std::atan2(dx*in->forwardZ-dz*in->forwardX,dx*in->forwardX+dz*in->forwardZ);
    if(speed<.8f)state->stillTime+=in->seconds;else state->stillTime=0;
    if(state->stillTime>3.f){state->reverseTime=1.15f;state->stillTime=0;}
    bool reverse=state->reverseTime>0;
    state->reverseTime=std::max(0.f,state->reverseTime-in->seconds);
    in->yaw=std::clamp(angle*1.4f,-1.f,1.f)*(reverse?-1.f:1.f);
    float limit=index<6?7.f:std::abs(angle)>.6f?9.f:16.f;
    in->throttle=reverse?-.8f:std::clamp(.4f*(limit-speed),-.25f,1.f);
}
}
extern "C" __attribute__((visibility("default"))) DriveRoute openbf42_driver_for(const char* level){
    return level&&std::string(level)+"/"==adak::race?adak::drive:nullptr;
}
