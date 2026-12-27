// SPDX-License-Identifier: GPL-3.0-or-later
#include "render.hpp"
#include <fstream>
#include <iostream>
using namespace mobile;
int main(int argc,char** argv){
    if(argc<2)return 2;
    try{
        auto match=std::make_unique<Match>(argv[1],argc>4?atoi(argv[4]):2,argc>5?atoi(argv[5]):1,
            argc>2?atoi(argv[2]):7,[](int stage){std::cerr<<"stage "<<stage<<"\n";});
        auto& m=*match;
        for(const auto& g:m.world->spawnMenuGroups())
            if(g.team==m.team&&g.active&&m.world->chooseSpawnGroup(g.id))break;
        Controls keys;
        bool spawned=false;
        int playing=0;
        for(int i=0;i<(argc>3?atoi(argv[3]):300);i++){
            if(m.world->playerState().alive){
                spawned=true;
                keys.forward=playing<90?1:0;
                keys.dx=playing<30?2:0;
                keys.held=playing>=30&&playing<60?Controls::Fire:0;
                if(playing==70)keys.pressed=Controls::Reload;
                if(playing==120)keys.pressed=Controls::Next;
                ++playing;
            }
            m.frame(1.0/30,keys);
            if(i%30==0){
                auto p=m.camera.columns[3];
                auto hud=m.world->soldierWeaponHudSample();
                std::cerr<<i<<" group="<<m.world->selectedSpawnGroup()<<" alive="<<m.world->playerState().alive
                    <<" bots="<<m.botLives()<<" xyz="<<p.x<<","<<p.y<<","<<p.z
                    <<" "<<hud.templateName<<" ammo="<<hud.currentAmmo<<"\n";
            }
            m.finish(1.f/30);
        }
        if(argc>6){
            Display display;
            display.open(nullptr);
            Renderer render(m,[](int p){std::cerr<<"render stage "<<p<<"\n";});
            render.render(display.w,display.h,.033f);
            const int bytes=4*display.w*display.h;
            std::vector<uint8_t> data(bytes);
            glReadPixels(0,0,display.w,display.h,GL_RGBA,GL_UNSIGNED_BYTE,data.data());
            for(int i=0;i<bytes;i+=4)std::swap(data[i],data[i+2]);
            uint32_t header[]={uint32_t(54+bytes),0,54,40,unsigned(display.w),unsigned(display.h),0x200001,0,unsigned(bytes),0,0,0,0};
            std::ofstream(argv[6],std::ios::binary).write("BM",2).write((char*)header,sizeof(header)).write((char*)data.data(),bytes);
        }
        return spawned?0:3;
    }catch(std::exception& e){std::cerr<<"ERROR "<<e.what()<<"\n";return 1;}
}
