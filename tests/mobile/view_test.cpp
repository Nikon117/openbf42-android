// SPDX-License-Identifier: GPL-3.0-or-later
#include "front.hpp"
#include "camera.hpp"
#include "collision_transform.hpp"
#include "vehicle_entry.hpp"
#include <iostream>
using namespace mobile;
static void shot(Display& d,const std::string& path){
    int bytes=d.w*d.h*4;
    std::vector<uint8_t> pixels(bytes);
    glReadPixels(0,0,d.w,d.h,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
    for(int i=0;i<bytes;i+=4)std::swap(pixels[i],pixels[i+2]);
    uint32_t header[]={uint32_t(54+bytes),0,54,40,unsigned(d.w),unsigned(d.h),0x200001,0,unsigned(bytes),0,0,0,0};
    std::ofstream(path,std::ios::binary).write("BM",2).write((char*)header,sizeof(header)).write((char*)pixels.data(),bytes);
}
int main(int argc,char** argv){
    if(argc<4)return 2;
    try{
        std::string which=argv[2],out=argv[3];
        bool actors=which=="bots";
        auto ptr=std::make_unique<Match>(std::filesystem::path(argv[1])/"Mods/bf1942/Archives/bf1942/levels"/(actors?"Berlin.rfa":"Wake.rfa"),2,1,actors?15:0,[](int){});
        auto& g=*ptr;auto& w=*g.world;
        auto& player=*g.soldier;
        for(auto& p:w.spawnMenuGroups())if(p.team==2&&p.active&&w.chooseSpawnGroup(p.id))break;
        Controls keys;
        auto frame=[&](){g.frame(1./30,keys);g.finish(1.f/30);};
        for(int i=0;i<836;i++)frame();
        demand(w.playerState().alive,"Spawn rejected");
        Display d;d.open(nullptr);
        Renderer render(g,[](int){});
        if(actors){
            std::map<std::pair<std::string,std::string>,size_t> observations;
            std::set<unsigned> seen;
            std::vector<int> lie(g.bots->botCount());
            for(int n=0;n<1550;n++){
                frame();
                for(size_t i=0;i<g.bots->botCount();i++){
                    auto& b=g.bots->bot(i);auto* a=b.soldier();
                    if(!a||a->seated()||a->dead()||!a->lowerAnimation()||a->pose()!=2){lie[i]=0;continue;}
                    if(++lie[i]<28)continue;
                    const auto& l=a->lowerAnimation()->name();const auto& u=a->upperAnimation()->name();
                    if(!observations[{l,u}]++)std::cout<<"observed "<<l<<" "<<u<<std::endl;
                    if(seen.size()>=8||!seen.insert(i).second)continue;
                    auto root=a->state().object.worldTransform();
                    auto eye=originalTransformPoint(root,V3{2.25f,.10f,.15f});
                    g.camera=originalRigidInverse(viewMatrix(eye,originalTransformPoint(root,V3{0,-.5f,0})));
                    render.render(d.w,d.h,1.f/30);shot(d,out+"/bot-"+std::to_string(i)+".bmp");
                }
            }
            for(auto& [pose,total]:observations)std::cout<<pose.first<<" "<<pose.second<<" "<<total<<std::endl;
            return observations.empty()?4:0;
        }
        auto screen=[&](std::string tag){
            auto p=g.camera.columns[3].xyz;
            std::cout<<tag<<" pose="<<player.pose()<<" lower="<<player.lowerAnimation()->name()
                <<" upper="<<player.upperAnimation()->name()<<" camera="<<p.x<<"/"<<p.y<<"/"<<p.z
                <<" first="<<player.firstPersonAnimation()<<" disabled="<<bool(player.state().object.flags&1)
                <<" field="<<g.fov<<std::endl;
            render.render(d.w,d.h,1.f/30);shot(d,out+"/"+which+"-"+tag+".bmp");
        };
        if(which=="prone"||which=="body"){
            const bool record=argc>4&&std::string(argv[4])=="record";
            for(int i=0;i<210;i++){
                if(i==4||i==150)keys.pressed=Controls::Prone;
                keys.forward=i>=55&&i<102?1:0;
                if(i>=105&&i<118)keys.dx=3;
                if(which=="body"){
                    player.setFirstPersonAnimation(false);
                    w.update(1./30,player,[&](bool){return keys.sample(w);});
                    auto root=player.state().object.worldTransform();
                    auto eye=originalTransformPoint(root,V3{2.6f,.05f,-.32f});
                    g.camera=originalRigidInverse(viewMatrix(eye,originalTransformPoint(root,V3{0,-.23f,0})));
                    w.finishCameraFrame(1.f/30);
                    player.finishAnimationFrame();
                    w.finishSoldierWeaponFrame(1.f/30);
                }else frame();
                if(i==46||i==67||i==86||i==123){
                    demand(player.pose()==2,"Lost prone stance");
                    demand(player.upperAnimation()->name().find("Lie")!=std::string::npos,"Prone torso not sampled");
                }
                if(i==200)demand(player.pose()==0,"Failed to stand");
                if(record||i==2||i==14||i==46||i==67||i==86||i==123||i==162||i==200)screen(std::to_string(i));
            }
            return 0;
        }
        size_t model=0;
        for(;model<w.modelCount();model++)if(w.modelDefinition(model).name==which&&!w.modelRemoved(model))break;
        if(model==w.modelCount()){
            for(size_t i=0;i<w.modelCount();i++)std::cout<<w.modelDefinition(i).name<<" ";
            std::cout<<std::endl;return 3;
        }
        auto& graph=w.dynamics(model).graph;
        auto entry=vehicleEntryPoint(graph,0);demand(bool(entry),"No entry");
        player.state().object.setPhysicsPosition(graph.nodes[*entry]->object.worldPosition());
        keys.pressed=Controls::Use;
        for(int n=0;n<20;n++)frame();
        demand(w.drivenModel()==model,"Could not enter");
        for(auto& pos:vehiclePositions(graph)){
            auto& node=graph.model.nodes[pos.owner];
            std::cout<<"seat="<<pos.id<<" owner="<<node.name<<" seatless="<<pos.seatless
                <<" parent="<<graph.model.nodes[pos.seatless?pos.owner:pos.seat].name<<std::endl;
        }
        for(auto& node:graph.model.nodes)if(node.seatedAlternative||!node.seatedMesh.empty())
            std::cout<<"shell="<<node.name<<" cockpit="<<node.seatedMesh<<" keep="<<node.seatedUntilExit<<std::endl;
        screen("first");
        w.selectCamera(VehicleCameraCommand::Chase);
        for(int n=0;n<25;n++)frame();screen("chase");
        auto close=[&](const char* tag){
            auto center=player.state().object.worldPosition();
            auto root=w.modelWorld(model,0);
            auto eye=center+root.columns[0].xyz*2.95f+root.columns[2].xyz*.8f+V3{0,.85f,0};
            g.camera=originalRigidInverse(viewMatrix(eye,center));screen(tag);
        };
        close("side");
        if(vehiclePositions(graph).size()>1){
            keys.pressed=Controls::Seat;
            for(int n=0;n<12;n++)frame();
            w.selectCamera(VehicleCameraCommand::Chase);
            for(int n=0;n<20;n++)frame();
            screen("second");close("passenger");
        }
    }catch(const std::exception& e){std::cerr<<"ERROR "<<e.what()<<std::endl;return 1;}
}
