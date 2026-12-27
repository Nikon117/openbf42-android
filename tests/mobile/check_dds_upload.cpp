// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone pixel-equivalence and malformed-input checks. Optional arguments
// are local RFA archives. The program writes no images or game data.
#include "dds.hpp"
#ifdef __ANDROID__
#include "frame_workers.hpp"
#endif
#include "binary.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>

#ifdef OPENBF42_REFERENCE_DDS
namespace bf { Image referenceDDS(const Bytes&); }
#else
namespace bf { static Image referenceDDS(const Bytes& b){return decodeDDS(b);} }
#endif

using namespace bf;
#ifdef __ANDROID__
static FrameWorkers workers;
#endif
static uint64_t samples=0,images=0;
static void verify(const Bytes& bytes,bool synthetic){
    Image before=referenceDDS(bytes);
#ifdef __ANDROID__
    FrameWorkers::Scope decode(workers);
#endif
    for(unsigned cap:{8192u,512u,241u,67u,16u,3u,1u}){
        if(!synthetic&&cap!=512&&cap!=8192)continue;
        auto frame=decodeDDSForUpload(bytes,cap);
        unsigned step=1,w=before.width,h=before.height;
        while(w>cap||h>cap){w=std::max(1u,w/2);h=std::max(1u,h/2);step*=2;}
        demand(frame.width==w&&frame.height==h&&frame.rgba.size()==size_t(w)*h*4,"Upload dimensions");
        for(unsigned y=0;y<h;y++)for(unsigned x=0;x<w;x++){
            auto* source=before.rgba.data()+size_t(y*before.width+x)*step*4;
            demand(!std::memcmp(source,frame.rgba.data()+(y*w+x)*4,4),"DDS pixel mismatch");
        }
        samples+=size_t(w)*h;
    }
    ++images;
}
int main(int argc,char** argv){
#ifdef __ANDROID__
    workers.measure=true;
#endif
    std::mt19937 rng(1975);
    for(auto f:{16u,24u,32u,0x31545844u,0x33545844u,0x35545844u}){
        for(unsigned n=0;n<55;++n){
            unsigned w=n==0?1:n==1?2048:n==2?8192:1+rng()%669;
            unsigned h=n==0?4096:n==1?1024:n==2?1:1+rng()%343;
            bool plain=f<=32;
            unsigned pitch=plain?w*(f/8)+n%4:0;
            Bytes b(128+(plain?pitch*h:((w+3)/4)*((h+3)/4)*(f==0x31545844u?8:16)));
            auto field=[&](unsigned i,uint32_t v){std::memcpy(b.data()+i,&v,4);};
            field(0,0x20534444);field(4,124);field(8,plain?8:0);field(12,h);field(16,w);field(20,pitch);
            field(76,32);field(80,plain?64:4);field(84,plain?0:f);field(88,plain?f:0);
            field(92,f==16?0xf800:0xff0000);field(96,f==16?0x7e0:0xff00);
            field(100,f==16?31:255);field(104,f==32?0xff000000u:0);
            for(size_t i=128;i<b.size();++i)b[i]=uint8_t(rng());
            verify(b,true);
            b.pop_back();
            bool rejected=false;
            try{decodeDDSForUpload(b,1);}catch(const std::runtime_error&){rejected=true;}
            demand(rejected,"Truncated level accepted");
        }
    }
    for(int i=1;i<argc;i++){
        Archive a(argv[i]);
        uint64_t unsupported=0,total=0;
        for(auto& entry:a.entries()){
            auto name=canonical(entry.name);
            if(name.size()<4||name.substr(name.size()-4)!=".dds")continue;
            auto bytes=a.read(entry);
#ifdef __ANDROID__
            if(entry.size>=196608){
                FrameWorkers::Scope inflate(workers);
                demand(a.read(entry)==bytes,"Parallel archive read mismatch");
            }
#endif
            ++total;
            try{verify(bytes,false);}
            catch(const std::exception& err){
                bool rejected=false;
                try{referenceDDS(bytes);}catch(const std::exception&){rejected=true;}
                if(!rejected)throw;
                try{decodeDDSForUpload(bytes,512);}catch(const std::exception&){++unsupported;continue;}
                throw;
            }
        }
        std::cout<<"DATA "<<argv[i]<<" total="<<total<<" bothRejected="<<unsupported<<std::endl;
    }
#ifdef __ANDROID__
    for(auto phase:{FrameWorkers::Stage::Archive,FrameWorkers::Stage::Texture}){
        const auto& stats=workers.stats[size_t(phase)];
        std::cout<<(phase==FrameWorkers::Stage::Texture?"DDS_ROWS":"LZO_BLOCKS")
            <<" batches="<<stats.batches<<" items="<<stats.items<<" offloaded="<<stats.offloaded<<std::endl;
    }
#endif
    std::cout<<"DDS_OK images="<<images<<" exactPixels="<<samples<<std::endl;
}
