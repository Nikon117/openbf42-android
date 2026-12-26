// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_navigation_layer.hpp"
#include "binary.hpp"
#include <list>
namespace bf {
int aiConnectedStrategicLayer(const AiStrategicMap& strategic,const AiCellMap& map,AiMapPosition p){
    if(p.x>=(strategic.width()<<6)||p.z>=(strategic.height()<<6)||map.pixel(p.x,p.z))return -1;
    const auto active=strategic.cell(p.x,p.z).packed[8]>>4;
    if(!active)return -1;
    const uint32_t left=p.x&~63u,bottom=p.z&~63u;
    std::array<uint8_t,4096> seen{};
    std::array<uint16_t,4096> queue;
    unsigned end=0;
    auto visit=[&](unsigned x,unsigned z){
        if(x>=64||z>=64)return;
        const uint32_t at=x+(z<<6);
        if(seen[at])return;
        seen[at]=1;
        if(map.pixel(left+x,bottom+z)==0){seen[at]=2;queue[end++]=uint16_t(at);}
    };
    visit(p.x&63u,p.z&63u);
    for(unsigned i=0;i<end;++i){
        const unsigned x=queue[i]&63u,z=queue[i]>>6;
        visit(x-1,z);visit(x+1,z);visit(x,z-1);visit(x,z+1);
    }
    int layer=-1;
    for(unsigned i=0;i<4;++i)if(active&(1u<<i)){
        const auto q=strategic.position(p.x,p.z,i);
        if(seen[(q.x&63u)+((q.z&63u)<<6)]!=2)continue;
        if(layer!=-1)return -1;
        layer=int(i);
    }
    return layer;
}
int originalAiStrategicLayer(const AiStrategicMap& strategic,const AiCellMap& minimum,
    AiMapPosition position,AiStrategicLayerTrace* trace){
    if(trace)*trace={};
    const auto& layout=minimum.layout();
    demand((1u<<layout.worldXBits)==(strategic.width()<<6)&&(1u<<layout.worldZBits)==(strategic.height()<<6),
        "Strategic layer query has mismatched original map dimensions");
    auto blocked=[&](uint32_t x,uint32_t z){if(trace)++trace->minimumMapQueries;return minimum.pixel(x,z)!=0;};
    if(blocked(position.x,position.z))return -1;
    const auto info=strategic.info().pixel(position.x,position.z);
    if(info!=3)return int(info);
    const auto& cell=strategic.cell(position.x,position.z);
    if(!(cell.packed[0]&0x40))return 3;
    if(trace)trace->flooded=true;
    const uint32_t originX=position.x&~63u,originZ=position.z&~63u;
    const uint32_t targetX=cell.packed[6]&63u,targetZ=cell.packed[7]&63u;
    // Retail clears the same static4096-bit scratch buffer for every query.
    // Private scratch preserves its cleared contents without shared mutable state.
    std::array<uint32_t,128> visited{};
    auto seen=[&](uint32_t x,uint32_t z){const auto bit=x+(z<<6);return (visited[bit>>5]>>(bit&31))&1u;};
    std::list<std::pair<uint32_t,uint32_t>> queue;
    auto enqueue=[&](uint32_t x,uint32_t z){
        if(!blocked(originX+x,originZ+z)){queue.emplace_back(x,z);if(trace)++trace->enqueued;}
    };
    enqueue(position.x&63u,position.z&63u); // Original repeats initial min-map query.
    while(!queue.empty()){
        const auto [x,z]=queue.front();
        // Mark on visit, not insertion: duplicate entries are retained. A newly
        // visited front is popped by the next loop, after its neighbors enqueue.
        if(seen(x,z)){queue.pop_front();if(trace)++trace->popped;continue;}
        const auto bit=x+(z<<6);visited[bit>>5]|=1u<<(bit&31);
        if(trace)trace->visited.push_back({originX+x,0,originZ+z});
        if(x==targetX&&z==targetZ)return 3;
        for(const auto [nextX,nextZ]:std::array<std::pair<uint32_t,uint32_t>,4>{{{x-1,z},{x+1,z},{x,z-1},{x,z+1}}})
            if(nextX<64&&nextZ<64&&!seen(nextX,nextZ))enqueue(nextX,nextZ);
    }
    return -1;
}
}
