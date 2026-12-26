// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "painter.hpp"
#include "player_nametags.hpp"
#include "submarine_systems.hpp"
#include "artillery_hud.hpp"
#include "gameplay_hud_layout.hpp"
#include "player_score.hpp"

namespace mobile {
// Local-player adapters for the same menu profiles, world font, cast and
// per-player exposure clocks used by the desktop client.
struct FieldHud {
    VehicleHudCrewState crew;
    std::vector<VehicleHudSeat> seats;
    GameplayMapScoutState scout;
    GameplayMapRadarState radar;
    SubmarineHud sub;
    SpawnMenuProfile depth,mask,artillery,clock;
    std::map<std::string,float> depthNumbers,direction;
    PlayerNameTags tags;
    RenderFont font;
    NameTagRanges ranges;
    float elapsed=0;
    unsigned tagCount=0;
    int lastAimed=-1;
    std::vector<std::string> labels;

    void load(Match& m,const Bytes& menu){
        clock=SpawnMenuProfile::roundClockFromMenu(menu);
        depth=SpawnMenuProfile::submarineFromMenu(menu);
        mask=SpawnMenuProfile::submarineFromMenu(menu,true);
        depthNumbers=depth.numericDefaults();
        for(auto& entry:mask.numericDefaults())depthNumbers.insert(entry);
        artillery=SpawnMenuProfile::artilleryFromMenu(menu);
        direction=artillery.numericDefaults();
        m.world->artilleryAimRecorded=[this]{rememberArtilleryDirectionHud(direction);};
        if(m.bots){
            font=RenderFont::parse(m.assets.text("font/BF1942.font"));
            ranges=originalNameTagSettings(m.assets.text("Settings/ServerSettings.con"));
            for(size_t i=0;i<m.bots->botCount();++i)labels.push_back("["+m.bots->botName(i)+"]");
        }
    }
    void update(Match& m,float dt,HudProfile& hud,const PlayerScoreState& scores,bool spawn,bool& fullscreen){
        auto& w=*m.world;
        elapsed+=dt;scout.advance(dt);
        const void* local=nullptr;
        bool showSub=false;
        seats.clear();
        if(auto index=w.drivenModel()){
            auto owner=*w.occupiedControlNode();
            auto& body=w.dynamics(*index);
            local=&body.graph.nodes.at(owner)->object;
            seats=vehicleHudSeatSnapshot(w,[&](int id){
                auto* record=scores.player(id);
                return record?record->name:std::string{};
            });
            if(auto* state=body.submarineState(owner);state&&state->settings.position&&w.playerState().alive){
                showSub=true;
                auto pose=w.controlledObjectWorld(*m.soldier);
                auto at=pose.columns[3].xyz;
                if(sub.update(*state,body.submarineDepth(owner),body.submarineWantedDepth(owner),pose,
                    m.camera.columns[2].xyz,m.terrain.facetedCollisionSurfaceAt(at.x,at.z).height,
                    m.terrain.waterLevel))fullscreen=false;
            }
        }
        if(showSub||sub.shown){
            if(!showSub)sub.hide();
            for(auto& [name,v]:sub.numbers())depthNumbers[name]=v;
            const int mode=w.driving()?int(w.vehicleCameraMode()):-1;
            depthNumbers["CrossHair/ShowCrossHair"]=!spawn&&(mode==0||mode==3);
            depthNumbers["Kit/ShowKit"]=spawn;
            depth.updateNumbers(depthNumbers,dt,[&](const std::string& action){
                if(action=="Submarine/ShowDepthHudDone")fullscreen=true;
            });
        }
        crew.observe(local,seats);
        if(local)hud.updateCrew(crew,dt,w.playerState().alive&&!spawn);
        updateArtilleryDirectionHud(direction,w.artilleryHudInput());
        w.updateArtilleryHud();
    }
    void names(Match& m,Painter& out,bool shown){
        tagCount=0;lastAimed=-1;
        if(!m.bots||!shown||!m.world->playerState().alive){elapsed=0;tags.players.clear();return;}
        auto& local=m.world->playerState();
        const auto dt=tags.update(elapsed,local.id);elapsed=0;
        auto* hit=dt>0?m.world->weaponProjectiles().nameTagTarget(m.camera,ranges.aim):nullptr;
        auto* aimed=hit?&hit->root():nullptr;
        auto zoom=m.world->soldierZoomView();
        float fov=m.world->driving()?m.vehicleFov:zoom?zoom->fieldOfView:m.fov;
        const float focal=out.ui.height*.5f/std::tan(fov*.5f);
        const auto eye=m.camera.columns[3].xyz;
        const auto right=m.camera.columns[0].xyz,up=m.camera.columns[1].xyz,forward=m.camera.columns[2].xyz;
        const float scale=std::max(1.f,out.ui.scale);
        for(size_t i=0;i<m.bots->botCount();++i){
            auto& owner=m.bots->bot(i);
            auto& p=owner.player;
            auto* obj=owner.controlledObject();
            if(!p.alive||!obj||obj->flags&1||p.id==local.id)continue;
            bool friendly=p.team==local.team;
            if(aimed&& &obj->root()==aimed){
                lastAimed=p.id;tags.expose(p.id,dt);
            }
            auto state=tags.players.find(p.id);
            if(!friendly&&(state==tags.players.end()||(!state->second.hold&&!state->second.exposure)))continue;
            const auto pose=obj->worldTransform();
            const auto delta=pose.columns[3].xyz-eye;
            const auto distance=simd_length(delta);
            if(distance>ranges.aim||simd_dot(forward,delta)<0)continue;
            int a=originalNameTagAlpha(tags.players[p.id],distance,friendly,ranges);
            if(a<=0)continue;
            V3 offset={0,0,0};
            if(obj->templateClass==0x9493){
                if(auto* body=m.bots->body(i))offset=body->definition.nameTagOffset;
            }else if(auto value=m.world->playerObjectNameTagOffset(*obj))offset=*value;
            V3 point=delta+pose.columns[0].xyz*offset.x+pose.columns[1].xyz*(1.5f+offset.y)+pose.columns[2].xyz*offset.z;
            float z=simd_dot(forward,point);
            if(z<=.05f)continue;
            float x=out.ui.width*.5f+focal*simd_dot(right,point)/z;
            float y=out.ui.height*.5f-focal*simd_dot(up,point)/z;
            if(x<0||x>out.ui.width||y<0||y>out.ui.height)continue;
            const auto rgb=originalNameTagTeamColor(p.team);
            const auto& name=labels[i];
            auto at=out.ui.unproject({std::round(x-font.width(name)*scale*.5f),std::round(y)});
            float s=scale/out.ui.scale;
            for(auto& glyph:font.layout(name,0,0)){
                if(glyph.width<=0)continue;
                out.rect({at.x+glyph.x*s,at.y+glyph.y*s,glyph.width*s,glyph.height*s},
                    {float((rgb>>16)&255)/255,float((rgb>>8)&255)/255,float(rgb&255)/255,float(a)/255},font.texture,glyph.uv);
            }
            ++tagCount;
        }
        tags.drew();
    }
    void overlay(Painter& out,JeepLiveWorld& w,const PlayerScoreState& scores,const MenuLexicon& lex,bool spawn){
        auto shroud=[&](const SpawnMenuFrame& f){
            if(f.draws.empty())return;
            auto& r=f.draws.front().rectangle;
            auto edge=out.ui.rightGutter();
            if(edge>0&&r[0]<=0&&r[1]<=0&&r[0]+r[2]>=800&&r[1]+r[3]>=600){
                out.rect({-edge,0,edge,600},{0,0,0,1});out.rect({800,0,edge,600},{0,0,0,1});
            }
            out.paint(f);
        };
        SpawnMenuView v;v.alive=w.playerState().alive;v.shown=spawn;v.team=w.playerState().team;
        if(sub.shown){
            v.numbers=depthNumbers;
            shroud(mask.paint(v));
            out.paint(alignHudEquipment(depth.paint(v),out.ui.rightGutter()));
        }
        if(w.artilleryScopeActive()){
            v.numbers=direction;
            v.numbers["CrossHair/ScopeIndex"]=1;v.numbers["CrossHair/ShowCrossHair"]=v.alive&&!spawn;
            std::string name;
            for(auto& camera:w.scoutCameras())if(camera.identity==w.artillerySelection().selected())
                if(auto* record=scores.player(camera.player))name=record->name;
            bindArtilleryCameraHud(v,w.artillerySelection().timer(),menuUTF8(lex.at("SCOUT")),name);
            shroud(artillery.paint(v));
        }
    }
};
}
