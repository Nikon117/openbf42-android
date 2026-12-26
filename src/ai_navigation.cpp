// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_navigation.hpp"
#include "binary.hpp"
#include <algorithm>

namespace bf { namespace {
uint32_t power(uint32_t n) {demand(n<31,"AI map shift outside native range");return 1u<<n;}
void validate(const AiCellMapLayout& p) {
    demand(p.logPixelBits<=5 && p.level<=p.cellBits && p.cellBits<=p.worldXBits &&
        p.cellBits<=p.worldZBits,"Invalid AI CellMap layout");
    demand(p.worldXBits<=20 && p.worldZBits<=20,"AI map dimensions exceed native allocation limit");
    demand(p.worldXBits+p.worldZBits-2*p.cellBits<=24,"AI cell table exceeds native allocation limit");
    demand(p.logPixelBits+2*(p.cellBits-p.level)<=29,"AI cell storage exceeds native allocation limit");
}
std::string directory(const std::string& p) {return p.empty()||p.back()=='/'?p:p+'/';}
}
AiCellMapLayout AiCellMapLayout::local(uint32_t l,uint32_t x,uint32_t z) {
    demand(l<=24,"AI local level out of range");return {l,0,l+6,x,z};
}
AiCellMapLayout AiCellMapLayout::strategicInfo(uint32_t l,uint32_t x,uint32_t z) {
    demand(l<6,"AI strategic vehicle level out of range");return {l+1,1,6,x,z};
}
AiCellMap AiCellMap::constructed(const AiCellMapLayout& p){
    validate(p);AiCellMap out;out.layout_=p;
    // CellMap ctor0x64d034 registers all-zero and all-one special cells, then
    // assigns every cell reference to the former (0x64d13c..0x64d1ac).
    const size_t words=power(std::max(1,int(p.logPixelBits+2*(p.cellBits-p.level))-5));
    out.cells_={std::vector<uint32_t>(words,0),std::vector<uint32_t>(words,UINT32_MAX)};
    out.references_.assign(power(p.worldXBits+p.worldZBits-2*p.cellBits),0);return out;
}
AiCellMap AiCellMap::raster(const AiCellMapLayout& p,const Bytes& pixels){
    validate(p);
    demand(p.worldXBits==p.worldZBits&&p.worldXBits<=13&&p.logPixelBits<=1,"Invalid generated AI map dimensions");
    const uint32_t side=power(p.worldXBits-p.level),block=power(p.cellBits-p.level);
    demand(pixels.size()==size_t(side)*side,"Invalid AI raster length");
    AiCellMap out=constructed(p);
    const unsigned bpp=power(p.logPixelBits);
    size_t ref=0;
    for(uint32_t z=0;z<side;z+=block)for(uint32_t x=0;x<side;x+=block){
        std::vector<uint32_t> cell(out.cells_[0].size());
        for(uint32_t dz=0;dz<block;++dz)for(uint32_t dx=0;dx<block;++dx){
            const auto value=pixels[(z+dz)*side+x+dx];
            demand(value<(1u<<bpp),"Out-of-range AI raster pixel");
            uint32_t shift=(dz*block+dx)*bpp;
            cell[shift>>5]|=uint32_t(value)<<(shift&31);
        }
        if(cell==out.cells_[0])out.references_[ref++]=0;
        else if(cell==out.cells_[1])out.references_[ref++]=1;
        else{out.references_[ref++]=uint32_t(out.cells_.size());out.cells_.push_back(std::move(cell));}
    }
    return out;
}
AiCellMap AiCellMap::decode(const Bytes& bytes,const AiCellMapLayout& p) {
    validate(p);Reader r{bytes};AiCellMap out;out.layout_=p;
    const auto xCells=p.worldXBits-p.cellBits,zCells=p.worldZBits-p.cellBits;
    const std::array<uint32_t,5> expected{xCells,zCells,p.cellBits,p.level,p.logPixelBits};
    for(auto v:expected)demand(r.u32()==v,"AI CellMap header disagrees with authored layout");
    const uint32_t wordBits=std::max(1,int(p.logPixelBits+2*(p.cellBits-p.level))-5);
    const size_t words=power(wordBits),count=power(xCells+zCells);
    const uint32_t special=r.u32();
    demand(special<=(bytes.size()-r.p)/4,"Truncated AI special cell table");
    for(uint32_t i=0;i<special;++i) {
        const uint32_t value=r.u32();
        // addSpecialCell checks pointer identity, not value equality. Retain
        // repeated values as distinct entries because file indices address them.
        demand(out.cells_.size()<(1u<<26)/words,"AI decoded cells exceed native allocation limit");
        out.cells_.emplace_back(words,value);
    }
    const size_t specialCount=out.cells_.size();
    demand(count<=(bytes.size()-r.p)/4,"Truncated AI cell reference table");
    out.references_.reserve(count);
    for(size_t i=0;i<count;++i) {
        const uint32_t reference=r.u32();
        if(reference&0x80000000u) {
            demand(out.cells_.size()<(1u<<26)/words,"AI decoded cells exceed native allocation limit");
            r.need(words*4);out.references_.push_back(uint32_t(out.cells_.size()));
            auto& cell=out.cells_.emplace_back();cell.reserve(words);
            for(size_t j=0;j<words;++j)cell.push_back(r.u32());
        } else {
            demand(reference<specialCount,"AI CellMap invalid special cell index");
            out.references_.push_back(reference);
        }
    }
    // Original closes at this point; trailing bytes are likewise ignored.
    return out;
}
AiCellMap AiCellMap::load(Vfs& v,const std::string& path,const AiCellMapLayout& p) {
    try{return decode(v.read(path),p);}catch(const std::exception& e){throw std::runtime_error(path+": "+e.what());}
}
uint32_t AiCellMap::pixel(uint32_t x,uint32_t z) const {
    const auto& p=layout_;validate(p);
    demand(x<power(p.worldXBits)&&z<power(p.worldZBits),"AI map query outside bounds");
    const uint32_t mask=power(p.cellBits)-1;
    const uint32_t localX=(x&mask)>>p.level,localZ=(z&mask)>>p.level;
    const uint32_t linear=localX+(localZ<<(p.cellBits-p.level));
    // Retail getPixel shifts the Z cell by worldZBits-cellBits (not X).
    // Preserve that instruction even though the shipped Wake maps are square.
    const size_t index=((z>>p.cellBits)<<(p.worldZBits-p.cellBits))+(x>>p.cellBits);
    demand(index<references_.size(),"AI map rectangular stride outside cell table");
    const auto& cell=cells_.at(references_[index]);
    const uint32_t bits=power(p.logPixelBits),word=linear>>(5-p.logPixelBits);
    const uint32_t shift=(linear&((1u<<(5-p.logPixelBits))-1))*bits;
    demand(word<cell.size(),"AI map pixel outside packed cell");
    const uint32_t valueMask=bits==32?0xffffffffu:(1u<<bits)-1;
    return (cell[word]>>shift)&valueMask;
}
AiStrategicMap AiStrategicMap::constructed(uint32_t l,uint32_t x,uint32_t z){
    demand(x>=6&&z>=6&&x<=20&&z<=20,"Invalid AI strategic map dimensions");
    AiStrategicMap out;out.xBits_=x-6;out.zBits_=z-6;
    // StrategicCell ctor0x8db580 clears all interpreted packed fields. Padding
    // is not consulted. A missing .raw file returns false without altering it.
    out.cells_.resize(size_t(out.width())*out.height());
    out.info_=AiCellMap::constructed(AiCellMapLayout::strategicInfo(l,x,z));return out;
}
// Build the four connected layers per 64-unit sector from the actual
// local grid. Each portal must cross a walkable pair on the shared edge.
AiStrategicMap AiStrategicMap::fromLocal(const AiCellMap& local){
    auto p=local.layout();
    demand(p.worldXBits==p.worldZBits&&p.worldXBits<=13&&p.level<6,"Invalid strategic source grid");
    auto out=constructed(p.level,p.worldXBits,p.worldZBits);
    const int step=1<<p.level,n=64/step,side=(1<<p.worldXBits)/step;
    Bytes layer(side*side,255);
    for(int z=0;z<side;++z)for(int x=0;x<side;++x)if(local.pixel(x*step,z*step))layer[z*side+x]=254;
    for(int z=0;z<side;z+=n)for(int x=0;x<side;x+=n){
        auto& cell=out.cells_[(z/n)*(side/n)+x/n];
        std::vector<std::vector<int>> areas;
        for(int j=z;j<z+n;++j)for(int i=x;i<x+n;++i){
            int start=j*side+i;
            if(layer[start]!=255)continue;
            auto& region=areas.emplace_back();region.push_back(start);layer[start]=253;
            auto add=[&](int k){if(layer[k]==255){layer[k]=253;region.push_back(k);}};
            for(size_t pos=0;pos<region.size();++pos){
                int k=region[pos],u=k%side,v=k/side;
                if(u>x)add(k-1);
                if(u<x+n-1)add(k+1);
                if(v>z)add(k-side);
                if(v<z+n-1)add(k+side);
            }
        }
        std::stable_sort(areas.begin(),areas.end(),[](auto& a,auto& b){return a.size()>b.size();});
        for(size_t a=0;a<std::min<size_t>(4,areas.size());++a){
            int best=INT32_MAX;
            for(int k:areas[a]){
                layer[k]=uint8_t(a);
                int u=(k%side-x)*step,v=(k/side-z)*step;
                int d=(u-32)*(u-32)+(v-32)*(v-32);
                if(d<best){best=d;cell.packed[2*a]=uint8_t(u);cell.packed[2*a+1]=uint8_t(v);}
            }
            cell.packed[8]|=uint8_t(16u<<a);
        }
        if(areas.size()>4)cell.packed[0]|=0x40;
    }
    Bytes info(size_t(side/2)*(side/2),3);
    for(int z=0;z<side;++z)for(int x=0;x<side;++x){
        int k=z*side+x;unsigned a=layer[k];
        if(a>=4)continue;
        auto& value=info[(z/2)*(side/2)+x/2];value=std::min(value,uint8_t(a));
        auto& cell=out.cells_[(z/n)*(side/n)+x/n];
        if((x+1)%n==0&&x+1<side&&layer[k+1]<4)cell.word|=1u<<(16+4*a+layer[k+1]);
        if((z+1)%n==0&&z+1<side&&layer[k+side]<4)cell.word|=1u<<(4*a+layer[k+side]);
    }
    out.info_=AiCellMap::raster(AiCellMapLayout::strategicInfo(p.level,p.worldXBits,p.worldZBits),info);
    return out;
}
AiStrategicMap AiStrategicMap::decode(const Bytes& bytes,const Bytes& info,uint32_t l,uint32_t x,uint32_t z) {
    demand(x>=6&&z>=6&&x<=20&&z<=20,"Invalid AI strategic map dimensions");
    Reader r{bytes};AiStrategicMap out;out.xBits_=x-6;out.zBits_=z-6;
    demand(r.u32()==out.width()&&r.u32()==out.height(),"AI strategic map header disagrees with authored layout");
    const size_t count=size_t(out.width())*out.height();r.need(count*16);out.cells_.reserve(count);
    for(size_t i=0;i<count;++i) {
        AiStrategicCell c;c.word=r.u32();for(auto& b:c.packed)b=r.u8();out.cells_.push_back(c);
    }
    out.info_=AiCellMap::decode(info,AiCellMapLayout::strategicInfo(l,x,z));return out;
}
AiStrategicMap AiStrategicMap::load(Vfs& v,const std::string& prefix,const std::string& name,uint32_t l,uint32_t x,uint32_t z) {
    auto file=directory(prefix)+name;
    try{auto cells=v.read(file+".raw");auto info=v.read(file+"Info.raw");return decode(cells,info,l,x,z);}
    catch(const std::exception& e){throw std::runtime_error(file+": "+e.what());}
}
const AiStrategicCell& AiStrategicMap::cell(uint32_t x,uint32_t z) const {
    demand(x<(width()<<6)&&z<(height()<<6),"AI strategic query outside bounds");
    return cells_.at(((z>>6)<<xBits_)+(x>>6));
}
unsigned AiStrategicMap::positionCount(uint32_t x,uint32_t z,bool* flag) const {
    const auto& c=cell(x,z);if(flag)*flag=(c.packed[0]&0x40)!=0;
    const unsigned b=c.packed[8];return ((b>>4)&1)+((b>>5)&1)+((b>>6)&1)+(b>>7);
}
AiMapPosition AiStrategicMap::position(uint32_t x,uint32_t z,unsigned index) const {
    demand(index<4,"AI strategic position index outside packed record");
    const auto& c=cell(x,z);return {(x&~63u)+(c.packed[index*2]&63u),index,(z&~63u)+(c.packed[index*2+1]&63u)};
}
const AiCellMap& AiLocalMap::level(uint32_t l) const {
    demand(l>=definition.firstLevel&&l<=definition.lastLevel,"AI local map level not loaded");
    return levels.at(l-definition.firstLevel);
}
AiNavigationMaps AiNavigationMaps::load(Vfs& v,const std::string& prefix,uint32_t x,uint32_t z,
    const std::vector<AiLocalMapDefinition>& maps,const std::vector<AiSearchTypeDefinition>& types,
    std::string* missingStrategicFile,const std::function<AiCellMap(size_t,const AiCellMapLayout&)>& generate) {
    const auto path=directory(prefix)+"Pathfinding/";AiNavigationMaps out;
    if(missingStrategicFile)missingStrategicFile->clear();
    // AIPathfinding::loadMaps short-circuits: every local map in registration
    // order, then every unique search type in registration order.
    std::vector<bool> rebuilt(maps.size(),false);
    for(const auto& d:maps) {
        demand(d.firstLevel<=d.lastLevel&&d.lastLevel<25,"Invalid AI map level interval");
        AiLocalMap m;m.definition=d;
        for(uint32_t l=d.firstLevel;l<=d.lastLevel;++l){
            auto file=path+d.name+"Level"+std::to_string(l)+"Map.raw";
            auto layout=AiCellMapLayout::local(l,x,z);
            auto index=out.local.size();
            if(!generate){
                m.levels.push_back(AiCellMap::load(v,file,layout));continue;
            }
            // Some levels ship a complete navigation set copied from a
            // smaller world. Keep valid authored data byte-for-byte, and
            // regenerate the affected search type for the live terrain.
            if(v.contains(file)){
                auto data=v.read(file);
                Reader header{data};
                const auto cx=header.u32(),cz=header.u32(),cell=header.u32();
                const auto level=header.u32(),bits=header.u32();
                const bool differentExtent=cell==layout.cellBits&&level==l&&bits==layout.logPixelBits&&
                    cx==cz&&cx<=20&&cx+cell<=20&&(cx+cell!=x||cz+cell!=z);
                if(!differentExtent){
                    try{m.levels.push_back(AiCellMap::decode(data,layout));}
                    catch(const std::exception& e){throw std::runtime_error(file+": "+e.what());}
                    continue;
                }
            }
            m.levels.push_back(generate(index,layout));rebuilt[index]=true;
        }
        out.local.push_back(std::move(m));
    }
    for(const auto& t:types) {
        demand(t.map<out.local.size()&&t.level>=maps[t.map].firstLevel,"AI search type references unadmitted map level");
        out.strategic.push_back(AiStrategicMap::constructed(t.level,x,z));
    }
    for(size_t i=0;i<types.size();++i){
        const auto& t=types[i];const auto file=path+t.name+".raw";
        // AIPathfinding::loadMaps leaves earlier loads and constructed later
        // maps intact when file open fails. It does not disable the local maps.
        // Malformed/partially read files still fail explicitly in this port.
        const auto infoPath=path+t.name+"Info.raw";
        bool incompatible=false;
        if(generate&&v.contains(infoPath)){
            auto raw=v.read(infoPath);
            Reader header{raw};
            const auto cx=header.u32(),cz=header.u32(),cell=header.u32();
            const auto level=header.u32(),bits=header.u32();
            const auto expected=AiCellMapLayout::strategicInfo(t.level,x,z);
            // An older strategic bake may point at a different detail
            // level. Its portal bitmap cannot index this local grid.
            incompatible=cell==expected.cellBits&&bits==expected.logPixelBits&&
                (cx!=x-cell||cz!=z-cell||level!=expected.level);
        }
        if(generate&&(incompatible||rebuilt.at(t.map)||!v.contains(file)||!v.contains(infoPath))){
            out.strategic[i]=AiStrategicMap::fromLocal(out.local.at(t.map).level(t.level));
            continue;
        }
        if(missingStrategicFile&&!v.contains(file)){
            *missingStrategicFile="Asset not found: "+file;break;
        }
        out.strategic[i]=AiStrategicMap::load(v,path,t.name,t.level,x,z);
    }
    return out;
}
}
