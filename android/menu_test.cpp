// SPDX-License-Identifier: GPL-3.0-or-later
#include "front.hpp"
#include "game_ui.hpp"
#include <iostream>
using namespace mobile;
int main(int argc,char** argv){
    if(argc<2)return 2;
    try{
        Front f(argv[1]);
        Display d;d.open(nullptr);
        Painter paint(d,f.files,f.lex,"");
        if(argc>2){
            f.go(Page::InstantBattle);
            for(size_t i=0;i<f.levels.size();i++)if(canonical(f.levels[i].directory)==canonical(argv[2])||
                canonical(f.levels[i].archive.stem().string())==canonical(argv[2]))f.selected=f.focus=i;
            f.action("Skirmish/StartSkirmish");
            auto l=f.levels.at(f.selected);
            auto game=std::make_unique<Match>(l.archive,f.team,1,f.settings->players-1,[](int){},&*f.settings);
            GameUI ui(*game,f.lex,f.nickname);f.ready=true;f.refresh(&ui.picture);
            for(auto& b:f.layout.buttons)std::cout<<"briefing "<<b.action<<" "<<b.rectangle[0]+b.rectangle[2]/2<<","<<b.rectangle[1]+b.rectangle[3]/2<<std::endl;
            Controls keys;
            for(int i=0;i<1100;i++){
                game->frame(1./30,keys);ui.update(1.f/30);
                if(i==35||i==85||i==1050||i==1080){
                    ui.board=i==1080;
                    ui.paint(paint);
                    if(i==35){
                        auto p=ui.player();
                        for(auto& group:game->world->spawnMenuGroups())if(group.active&&group.team==p.team){
                            auto xy=ui.map.fullMapMarkerScreen(group.position);
                            std::cout<<"spawn "<<group.id<<" "<<xy.x<<","<<xy.y<<std::endl;
                            ui.click(xy);break;
                        }
                        for(auto& b:ui.frame.buttons)if(b.action=="Kit/DoneSpawnInterface"){
                            auto x=b.rectangle[0]+b.rectangle[2]/2,y=b.rectangle[1]+b.rectangle[3]/2;
                            std::cout<<"Done "<<x<<","<<y<<std::endl;ui.click(V2{x,y});break;
                        }
                    }
                }
                game->finish(1.f/30);
            }
            std::cout<<"Player "<<game->world->playerState().alive<<" bots "<<game->botLives()<<std::endl;
            return 0;
        }
        for(int i=0;i<=int(Page::Intro);i++){
            if(Page(i)==Page::Loading){f.go(Page::InstantBattle);f.settings=f.single.match(16,2);}
            f.go(Page(i));f.refresh();
            std::cout<<"page "<<i<<" draws="<<f.layout.draws.size()<<" levels="<<f.levels.size()<<std::endl;
            paint.begin(f.files);paint.paint(f.layout,&f.layout);paint.end();
            if(!f.layout.draws.size())return 3;
            for(auto& b:f.layout.buttons)std::cout<<b.action<<" "<<b.rectangle[0]+b.rectangle[2]/2<<","<<b.rectangle[1]+b.rectangle[3]/2<<"\n";
            for(auto& w:f.layout.widgets)std::cout<<"@ "<<w.binding<<" y="<<w.firstRowY<<" count="<<w.visibleRows<<"\n";
        }
        return 0;
    }catch(std::exception& e){std::cerr<<"ERROR "<<e.what()<<std::endl;return 1;}
}
