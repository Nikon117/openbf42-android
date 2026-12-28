// SPDX-License-Identifier: GPL-3.0-or-later
#include "dds.hpp"
#ifdef __ANDROID__
#include "frame_workers.hpp"
#endif
#include "binary.hpp"
#include <array>
#include <algorithm>
namespace bf {
Image decodeDDS(const Bytes& bytes) {
    return decodeDDSForUpload(bytes,8192);
}
Image decodeDDSForUpload(const Bytes& bytes,uint32_t limit) {
    demand(limit>0,"DDS upload limit must be positive");
    Reader r{bytes};demand(r.u32()==0x20534444 && r.u32()==124,"Not a DDS texture");
    auto headerFlags=r.u32();auto h=r.u32(),w=r.u32();auto pitch=r.u32();r.skip(52);
    demand(r.u32()==32,"Invalid DDS pixel format");auto flags=r.u32(),fourcc=r.u32(),bits=r.u32();
    uint32_t masks[4];for(auto& m:masks)m=r.u32();r.skip(20);
    demand(w>0 && h>0 && w<=8192 && h<=8192 && uint64_t(w)*h<=16777216,"DDS dimensions exceed limit");
    uint32_t width=w,height=h,step=1;
    while(width>limit||height>limit){
        width=std::max(1u,width/2);height=std::max(1u,height/2);step*=2;
    }
    Image image{width,height,Bytes(size_t(width)*height*4)};
    // Always split on a complete output block row. This includes odd
    // dimensions and reductions where one DXT block produces one pixel.
    auto rows=[&](uint32_t side,const auto& write){
#ifdef __ANDROID__
        const uint32_t groups=(height+side-1)/side;
        const size_t pixels=size_t(width)*height;
        if(auto* pool=FrameWorkers::current();pool&&groups>=8&&pixels>=65536&&
                pool->allows(FrameWorkers::Stage::Texture)){
            const auto grain=std::max(1u,groups/16);
            pool->run(FrameWorkers::Stage::Texture,groups,grain,1+unsigned(pixels/131072),
                [&](size_t first,size_t last){write(uint32_t(first)*side,std::min(height,uint32_t(last)*side));});
            return;
        }
#endif
        write(0,height);
    };
    if(!(flags&4)) {
        demand((flags&64) && (bits==16 || bits==24 || bits==32),"Unsupported uncompressed DDS format");
        size_t stride=(headerFlags&8)&&pitch ? pitch : size_t(w)*(bits/8);demand(stride>=size_t(w)*(bits/8),"Invalid DDS pitch");
        demand(stride<=bytes.size()/h && 128+stride*h<=bytes.size(),"Truncated DDS pixels");
        unsigned shift[4]{};
        for(int c=0;c<4;++c)if(masks[c]){
            while(!(masks[c]&1)){masks[c]>>=1;++shift[c];}
            demand((masks[c]&(masks[c]+1))==0,"Noncontiguous DDS mask");
        }
        rows(1,[&](uint32_t first,uint32_t end){
            for(uint32_t y=first;y<end;++y)for(uint32_t x=0;x<width;++x){
                size_t at=128+y*step*stride+x*step*(bits/8);
                uint32_t pixel=0;
                for(uint32_t i=0;i<bits/8;++i)pixel|=uint32_t(bytes[at+i])<<(i*8);
                for(int c=0;c<4;++c){
                    const uint32_t mask=masks[c],value=(pixel>>shift[c])&mask;
                    image.rgba[(size_t(y)*width+x)*4+c]=mask==255?uint8_t(value):
                        mask?uint8_t(uint64_t(value)*255/mask):uint8_t(c==3?255:0);
                }
            }
        });
        return image;
    }
    bool dxt1=fourcc==0x31545844,dxt3=fourcc==0x33545844,dxt5=fourcc==0x35545844;
    demand(dxt1||dxt3||dxt5,"Unsupported DDS FourCC (supports DXT1/3/5)");
    const size_t blockBytes=dxt1?8:16,rowBlocks=(w+3)/4;
    r.need(rowBlocks*((h+3)/4)*blockBytes);
    const uint32_t blockSide=std::max(1u,4/step);
    // Validate the full base level first, then visit only needed blocks.
    // Original author mip levels are not necessarily the same samples.
    rows(blockSide,[&](uint32_t first,uint32_t end){
        for(uint32_t by=first;by<end;by+=blockSide)for(uint32_t bx=0;bx<width;bx+=blockSide){
            const auto* block=bytes.data()+r.p+((by*step/4)*rowBlocks+bx*step/4)*blockBytes;
            uint8_t a[8]{};
            uint64_t alphaCodes=0;
            if(dxt5) {
                a[0]=block[0];a[1]=block[1];
                if(a[0]>a[1])for(int i=2;i<8;++i)a[i]=uint8_t(((8-i)*a[0]+(i-1)*a[1])/7);
                else {for(int i=2;i<6;++i)a[i]=uint8_t(((6-i)*a[0]+(i-1)*a[1])/5);a[6]=0;a[7]=255;}
                for(int i=0;i<6;++i)alphaCodes|=uint64_t(block[i+2])<<(i*8);
            }
            const auto* rgb=block+blockBytes-8;
            uint16_t c0=rgb[0]|(rgb[1]<<8),c1=rgb[2]|(rgb[3]<<8);
            uint8_t colors[4][4]={{0}};
            for(int i=0;i<2;++i){auto c=i?c1:c0;colors[i][0]=uint8_t(((c>>11)*255+15)/31);colors[i][1]=uint8_t((((c>>5)&63)*255+31)/63);colors[i][2]=uint8_t(((c&31)*255+15)/31);colors[i][3]=255;}
            for(int c=0;c<3;++c) {
                colors[2][c]=dxt1&&c0<=c1 ? (colors[0][c]+colors[1][c])/2 : (2*colors[0][c]+colors[1][c])/3;
                colors[3][c]=dxt1&&c0<=c1 ? 0 : (colors[0][c]+2*colors[1][c])/3;
            }
            colors[2][3]=255;colors[3][3]=dxt1&&c0<=c1?0:255;
            for(uint32_t y=0;y<std::min(blockSide,height-by);++y){
                uint8_t row=rgb[4+y*step];
                for(uint32_t x=0;x<std::min(blockSide,width-bx);++x){
                    const auto index=(4*y+x)*step;
                    const auto code=(row>>(2*x*step))&3;
                    auto* pixel=image.rgba.data()+((by+y)*size_t(width)+bx+x)*4;
                    std::memcpy(pixel,colors[code],4);
                    if(dxt3)pixel[3]=uint8_t(((block[index/2]>>((index&1)*4))&15)*17);
                    if(dxt5)pixel[3]=a[(alphaCodes>>(index*3))&7];
                }
            }
        }
    });
    return image;
}
static std::vector<Image> readLevels(const Bytes& bytes,uint32_t tile) {
    std::vector<Image> images;
    auto u32=[&](size_t at){Reader r{bytes};r.skip(at);return r.u32();};
    uint32_t flags=u32(8),count=flags&0x20000?u32(28):1;
    demand(count>=1&&count<=14,"Invalid DDS mip count");
    demand(u32(0)==0x20534444&&u32(4)==124&&u32(76)==32,"Not a DDS texture");
    uint32_t w=u32(16),h=u32(12);
    demand(w>0&&h>0&&w<=8192&&h<=8192&&uint64_t(w)*h<=16777216,"DDS dimensions exceed limit");
    if(!tile)images.push_back(decodeDDS(bytes));
    else if(count==1||std::max(w,h)/2<tile){
        images.push_back(decodeDDSForUpload(bytes,tile*2));
        return images;
    }
    bool compressed=u32(80)&4;uint32_t code=u32(84),bits=u32(88);
    auto size=[&](uint32_t width,uint32_t height,bool base) -> size_t {
        if(compressed)return size_t((width+3)/4)*((height+3)/4)*(code==0x31545844?8:16);
        size_t stride=base&&(flags&8)&&u32(20)?u32(20):size_t(width)*(bits/8);
        return stride*height;
    };
    size_t offset=128+size(w,h,true);
    for(uint32_t level=1;level<count;++level) {
        demand(w>1||h>1,"DDS mip chain extends beyond one pixel");
        w=std::max(w/2,1u);h=std::max(h/2,1u);size_t length=size(w,h,false);
        demand(offset<=bytes.size()&&length<=bytes.size()-offset,"Truncated DDS mip level");
        if(tile&&level+1<count&&std::max(w,h)/2>=tile){offset+=length;continue;}
        Bytes image(bytes.begin(),bytes.begin()+128);
        auto put=[&](size_t at,uint32_t value){for(unsigned i=0;i<4;++i)image[at+i]=uint8_t(value>>(8*i));};
        put(12,h);put(16,w);put(20,compressed?uint32_t(length):w*(bits/8));put(28,1);
        image.insert(image.end(),bytes.begin()+offset,bytes.begin()+offset+length);
        images.push_back(tile?decodeDDSForUpload(image,tile*2):decodeDDS(image));
        if(tile)break;
        offset+=length;
    }
    return images;
}
std::vector<Image> decodeDDSMipmaps(const Bytes& bytes) {
    return readLevels(bytes,0);
}
Image decodeDDSForTile(const Bytes& bytes,uint32_t side) {
    demand(side>0&&side<=8192,"Invalid DDS tile size");
    auto mip=readLevels(bytes,side);
    return std::move(mip.front());
}
}
