// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "radio_wheel.hpp"
#include "radio_message.hpp"
#include "conquest_round.hpp"
#include "conquest_feedback.hpp"
#include "combat_area.hpp"
#include "vehicle_console_enums.hpp"
#include "gameplay_audio.hpp"

namespace mobile {
struct RoundFeedback {
    Match& m;
    JeepLiveWorld& w;
    const MenuLexicon& lex;
    ConquestCaptureMessages& messages;
    GameplayMapState& map;
    GameplayMapProfile& icons;
    std::string nickname,font;
    RadioWheel wheel;
    RadioControls radio;
    ConquestFeedback score;
    bool outsideArmed=true;
    std::map<int,std::string> language;
    decltype(JeepLiveWorld::conquestControlChanged) previous;

    RoundFeedback(Match& game,const MenuLexicon& strings,ConquestCaptureMessages& feed,
                  GameplayMapState& state,GameplayMapProfile& profile,const std::string& local):
        m(game),w(*game.world),lex(strings),messages(feed),map(state),icons(profile),nickname(local){
        radio.numberOfControlPoints=int(m.conquest.points.size());
        for(auto& [team,id]:w.spawnCatalog().soldierTemplates)
            language[team]=canonical(SoldierVisualDefinition::load(m.assets,id).radioLanguage);
        wheel.enabled=true;
    }
    void connect(const SpawnMenuProfile& messagesProfile){
        float error=INFINITY;
        for(const auto& id:messagesProfile.fonts()){
            auto face=MenuFont::load(m.assets,id);
            float d=std::abs(face.height-15.f);
            if(d<error){font=id;error=d;}
        }
        previous=w.conquestControlChanged;
        w.conquestControlChanged=[this](auto& point,auto& event){
            if(previous)previous(point,event);
            auto context=feedbackContext();
            messages.capture(point,event,context.playing,lex);
            if(auto patch=conquestCaptureSound(event,context))play(*patch);
        };
        w.scoutCameraPlaced=[this]{
            messages.gameInfo(menuUTF8(lex.at("PLAYER_CALLED_FOR_ARTILLERY")),w.playerState().team);
            if(auto command=radio.sendRadioMessage(59))dispatch(*command);
        };
    }
    ~RoundFeedback(){
        if(previous)w.conquestControlChanged=std::move(previous);
        w.scoutCameraPlaced={};
    }
    ConquestFeedbackContext feedbackContext()const{
        ConquestFeedbackContext context;
        context.localTeam=w.playerState().team;context.playing=w.conquestState()->playing();
        context.audioEnabled=bool(w.weaponSound);
        return context;
    }
    void play(unsigned patch,const std::string& script={},uint64_t id=1){
        if(!w.weaponSound)return;
        GameplaySoundEvent event;event.owner=(uint64_t(4)<<60)+id;
        event.performance=script.empty()?"bf1942/game/gameplay.ssc@"+language[w.playerState().team]:script;
        event.patches={patch};event.attachToListener=true;
        w.weaponSound(event);
    }
    void feedback(const ConquestFeedbackOutput& out){
        if(!w.weaponSound)return;
        for(auto patch:out.gameplayPatches)play(patch);
        using Beat=ConquestFeedbackOutput::Heartbeat;
        if(out.heartbeat==Beat::Unchanged)return;
        GameplaySoundEvent e;e.owner=(uint64_t(4)<<60)+2;e.performance="bf1942/game/heartbeats.ssc";
        e.stop=out.heartbeat==Beat::Stop;e.attachToListener=true;
        e.controls.engine=out.heartbeatPitch;e.controls.external1=out.heartbeatVolume;
        w.weaponSound(e);
    }
    RadioContext context(){
        RadioContext c;c.hasLocalPlayer=true;c.alive=w.playerState().alive;
        c.controlledIsSoldier=!w.driving();c.controlledIsPlayerControl=w.driving();
        c.controlledPosition=w.controlledObjectWorld(*m.soldier).columns[3].xyz;
        if(auto index=w.drivenModel())c.controlledVehicleCategory=vehicleCategory(w.modelDefinition(*index).nodes.at(*w.occupiedControlNode()));
        for(auto& point:m.conquest.points)c.controlPoints.emplace_back(point.position);
        return c;
    }
    void dispatch(RadioCommand command){
        auto& p=w.playerState();if(!p.alive)return;
        auto msg=command.message;
        if(m.bots)m.bots->sendPlayerRadio(msg,command.radio);
        if(!command.radio){
            auto signal=soldierRadioAnimation(w.spawnCatalog().soldierTemplates.at(p.team),msg);
            if(!signal)return;
            if(w.weaponSound){
                GameplaySoundEvent e;e.owner=(uint64_t(4)<<60)+4;e.performance="radio@"+language[p.team];
                e.patches={signal->voice};e.pose=m.soldier->state().object.worldTransform();e.position=e.pose->columns[3].xyz;
                w.weaponSound(e);
            }
            if(!w.driving())m.soldier->speakAnimation(signal->handSign,signal->symbols);
        }else{
            RadioMessageInput input;input.senderId=input.localId=p.id;input.senderTeam=p.team;
            input.senderExists=input.localExists=input.senderAlive=input.localAlive=true;
            input.gameMode=radio.gameMode;input.senderName=nickname;input.controlledPosition=context().controlledPosition;
            if(msg>=22&&msg<=28&&msg-22<m.conquest.points.size()){
                auto idx=msg-22;auto& cp=m.conquest.points[idx];
                input.controlPoint=RadioMessageInput::Point{cp.position,w.conquestState()->points()[idx].team,menuUTF8(lex.at(cp.label))};
            }
            RadioGridInput grid;grid.worldMapSize={m.terrain.worldSize,m.terrain.worldSize};
            grid.setupWorldSize=int(m.terrain.worldSize);
            const auto& area=w.combatAreaSettings();
            grid.battleAreaEnabled=area.useActiveArea;grid.battleAreaMinimum=area.minimum;grid.battleAreaSize=area.size;
            auto result=originalRadioMessage(msg,input,grid,lex);
            if(!result)return;
            if(result->blinkPlayer)map.radio.receive(icons,*result->blinkPlayer);
            if(result->text)messages.radio(*result->text,result->team);
            if(result->soundPatch)play(*result->soundPatch,"menu/menuradiosound.ssc",3);
        }
        LOGI("Radio message %u, broadcast %d",msg,int(command.radio));
    }
    void begin(int aimed){
        if(font.empty()||!w.playerState().alive||!w.conquestState()->playing()||map.fullscreen)return;
        wheel.begin();
        if(m.bots)for(size_t i=0;i<m.bots->botCount();++i){
            auto& owner=m.bots->bot(i);
            if(owner.player.id!=aimed||owner.player.team==w.playerState().team||!owner.player.alive)continue;
            auto* obj=owner.controlledObject();if(!obj)break;
            if(obj->templateClass==0x9493)wheel.spot=owner.primarySoldierKitClass==0?21:16;
            else if(auto index=w.modelForObject(obj->root())){
                const auto& node=w.modelDefinition(*index).nodes.front();
                if(node.type!="playercontrolobject")break;
                auto type=node.properties.find("setvehicletype");
                wheel.spot=vehicleSpottedCall(type==node.properties.end()?20:originalVehicleTypeValue(type->second),vehicleCategory(node));
            }
            break;
        }
    }
    void pointer(V2 at,bool commit){
        if(!wheel.open)return;
        auto d=at-V2{400,300};wheel.cursor={};wheel.move(d);
        if(!commit)return;
        if(simd_length(d)>188){wheel.open=false;return;}
        const auto c=context();int sector=wheel.sector();
        std::optional<RadioCommand> selected;
        if(sector<0){
            if(wheel.spot)selected=radio.resolve(3,wheel.spot-14,c);
        }else{
            const auto choice=wheel.choices(radio,c)[sector];
            if(choice.nextPage>=0){wheel.page=unsigned(choice.nextPage);wheel.cursor={};return;}
            if(choice.label.empty())return;
            selected=radio.resolve(choice.group,choice.key,c);
        }
        wheel.open=false;
        if(auto command=radio.select(selected))dispatch(*command);
    }
    void update(float seconds,bool blocked){
        radio.updateMessageTime(seconds);
        if(blocked||!w.playerState().alive||!w.conquestState()->playing())wheel.open=false;
        feedback(score.updateScore(*w.conquestState(),feedbackContext()));
        CombatAreaWarning warning{int(w.combatAreaState().elapsed()),w.combatAreaSettings().timeAllowed};
        if(warning.takeVoice(outsideArmed))play(4);
    }
};
}
