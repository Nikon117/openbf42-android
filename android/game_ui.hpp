// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "painter.hpp"
#include "hud_cache.hpp"
#include "crosshair.hpp"
#include "field_hud.hpp"
#include "round_feedback.hpp"
#include "gameplay_hud_layout.hpp"
#include "conquest_round.hpp"
#include "conquest_feedback.hpp"
#include "player_score.hpp"
#include "combat_area.hpp"
#include "damage_hud.hpp"
#include "ai_spawn_selection.hpp"
namespace mobile {
struct GameUI {
    Match& m;
    JeepLiveWorld& world;
    const MenuLexicon& lex;
    SpawnMenuState spawn;
    SpawnMenuMap map;
    GameplayMapState state;
    SpawnMapProfile picture;
    GameplayMapProfile icons;
    std::vector<SpawnMenuGroup> deploymentGroups;
    std::vector<GameplayMapVehicle> markers;
    std::vector<const VehicleModel*> markerModels;
    std::vector<GameplayMapInfantry> people;
    HudProfile hud;
    HudCache layout;
    FieldHud field;
    KitMenuInteraction kit;
    CrosshairProfile cross;
    SpawnMenuProfile deployment,tickets,results,scoreboard,outside,messages,damage,hit;
    SpawnMenuFrame frame;
    ConquestRoundText notes;
    PlayerScoreState scores;
    ConquestCaptureMessages feed;
    RoundFeedback responses;
    std::map<std::string,float> scoreValues,endValues,damageValues;
    V2 mouse={-1,-1};
    bool board=false;
    bool staticMap=true;
    float viewDistance=500;
    ConquestRoundAction result=ConquestRoundAction::None;
    GameUI(Match& match,const MenuLexicon& strings,const std::string& name):
        m(match),world(*m.world),lex(strings),responses(m,strings,feed,state,icons,name){
        spawn.selectedKit=kit.selectedKit=m.kit;
        auto& files=m.assets;auto& prefix=m.terrain.prefix;
        auto data=files.read("menu/ingame");
        deployment=SpawnMenuProfile::load(files);
        tickets=SpawnMenuProfile::conquestFromMenu(data);
        scoreValues=tickets.numericDefaults();
        results=SpawnMenuProfile::debriefingFromMenu(files.read("menu/loadmenu"));
        endValues=results.numericDefaults();
        scoreboard=SpawnMenuProfile::scoreboardFromMenu(data);
        messages=SpawnMenuProfile::messagesFromMenu(data);
        outside=SpawnMenuProfile::combatAreaFromMenu(data);
        hit=SpawnMenuProfile::hitIndicationFromMenu(data);
        damage=SpawnMenuProfile::damageFromMenu(data);
        damageValues=damage.numericDefaults();
        notes=ConquestRoundText::load(files,prefix);
        picture=SpawnMapProfile::load(files,prefix,m.conquest);
        icons=GameplayMapProfile::load(files,prefix);
        hud=HudProfile::load(files);field.load(m,data);
        cross=CrosshairProfile::load(files,files.text("Settings/Profiles/Default/GeneralOptions.con"),files.text("Settings/ServerSettings.con"));
        viewDistance=m.levelRender.fog.viewDistance;
        std::istringstream options(files.text("Settings/Profiles/Default/GeneralOptions.con"));
        for(std::string line;std::getline(options,line);){
            std::istringstream in(line);std::string name;int value;
            if(in>>name>>value&&canonical(name)=="game.setstaticminimap")staticMap=value!=0;
        }
        responses.connect(messages);
        spawn.activate(true);
        map.configureWorld(int(m.terrain.worldSize),world.combatAreaSettings());
        scores.weights=PlayerScoreWeights::load(files,m.conquest.settings.captureTheFlag?1:2);
        world.playerDamageFeedback=[this](int id,const DamageHudEvent& e){
            if(id==world.playerState().id)bindDamageHudEvent(damageValues,e);
        };
        world.playerHitIndication=[this](int id){
            if(cross.hitIndication&&id==world.playerState().id)world.localHitIndicationTime=1.f;
        };
        scores.addPlayer(world.playerState().id,name,m.team,0);
        if(m.bots)for(size_t i=0;i<m.bots->botCount();i++){
            auto& player=m.bots->bot(i).player;
            scores.addPlayer(player.id,menuByteStringUTF8(m.bots->botName(i)),player.team,m.bots->botConnectedTime(i));
        }
        world.playerScored=[this](int id,int team,unsigned event){
            auto record=scores.player(id);if(!record)return;
            record->team=team;scores.event(id,PlayerScoreEvent(event),world.serverGameStatus());
        };
        world.playerKilled=[this](int a,int v,bool friendly,const std::string& weapon){
            auto killer=scores.player(a),victim=scores.player(v);
            if(killer&&victim)feed.kill(killer->name,victim->name,killer->team,friendly,weapon,lex,v==world.playerState().id);
        };
    }
    ~GameUI(){world.artilleryAimRecorded={};world.playerScored={};world.playerKilled={};world.playerHitIndication={};world.playerDamageFeedback={};}
    SpawnMenuPlayerView player() const{
        auto& p=world.playerState();
        return {p.alive,p.team,p.requestedGroup,world.serverGameStatus(),p.remaining};
    }
    void update(float dt){
        auto p=player();
        if(p.alive)feed.clearLocalKill();
        bool before=spawn.wasAlive;
        // The live branch never reads groups. Reserve the full eligibility
        // walk for the lost-spawn check and the actual deployment map.
        spawn.update(dt,p,!p.alive?world.spawnMenuGroups():std::vector<SpawnMenuGroup>{});
        if(before&&!p.alive)state.fullscreen=false;
        auto pose=world.controlledObjectWorld(*m.soldier);
        responses.update(dt,spawn.visible||board||state.fullscreen);
        field.update(m,dt,hud,scores,spawn.visible&&map.panelReady(),state.fullscreen);
        state.update(map,dt,pose.columns[3].xyz,pose.columns[2].xyz,p.alive,spawn.visible,staticMap);
        state.radio.advance(icons,dt);
        spawn.updateLostPointTimeout(dt);
        tickets.updateNumbers(scoreValues,dt,{});
        damage.updateNumbers(damageValues,dt,{});
        if(!world.conquestState()->playing()){
            spawn.activate(true);
            // The graph reads ShowDebriefing and StartingGame on update as well as paint.
            SpawnMenuView end;
            end.numbers=std::move(endValues);
            bindConquestDebriefing(end,*world.conquestState(),p.team,lex,notes,
                picture.teams.at(2).teamFlagIcon,picture.teams.at(1).teamFlagIcon);
            endValues=std::move(end.numbers);
            results.updateNumbers(endValues,dt,[&](const auto& action){
                auto next=conquestRoundAction(action,true);
                if(next!=ConquestRoundAction::None)result=next;
            });
        }
    }
    void click(V2 point){
        mouse=point;
        if(board){board=false;return;}
        if(!spawn.visible)return;
        auto p=player();
        for(auto& b:frame.buttons)if(b.contains(point.x,point.y)){
            LOGI("Deployment %s",b.action.c_str());
            if(!world.conquestState()->playing()){results.activateButton(b.action,endValues);return;}
            if(b.selectedKit>=0){
                if(m.kits.hasKit(p.team,b.selectedKit)&&kit.select(b))spawn.selectedKit=m.kit=kit.selectedKit;
            }else if(b.selectedTeam>=0){
                // Team-specific menus may expose different extra slots.
                if(m.kits.teams.count(b.selectedTeam)&&spawn.requestTeam(b.selectedTeam,p.team)&&
                   world.changeTeam(*m.soldier,b.selectedTeam)&&!m.kits.hasKit(b.selectedTeam,m.kit))
                    spawn.selectedKit=kit.selectedKit=m.kit=m.kits.teams.at(b.selectedTeam).begin()->first;
            }else if(b.action=="Kit/CloseSpawnInterface")spawn.close();
            else if(b.action=="Kit/DoneSpawnInterface"){
                if(auto group=spawn.confirm(p.alive))world.chooseSpawnGroup(*group);
            }else if(b.action=="Suicide/Suicide")world.suicide(*m.soldier);
            return;
        }
        spawn.click(point,1,p,world.spawnMenuGroups(),map);
        LOGI("Selected group %d",spawn.chosenGroup);
    }
    void enter(){
        if(auto group=spawn.enter(player().alive))world.chooseSpawnGroup(*group);
    }
    void paintSpawn(Painter& out){
        auto p=player();
        SpawnMenuView v;v.team=p.team;v.alive=p.alive;v.mouseX=mouse.x;v.mouseY=mouse.y;
        if(!world.conquestState()->playing()){
            v.numbers=endValues;
            auto a=picture.teams.at(2).teamFlagIcon,b=picture.teams.at(1).teamFlagIcon;
            bindConquestDebriefing(v,*world.conquestState(),p.team,lex,notes,a,b);
            bindLocalPlayerDebriefing(v,scores,world.playerState().id,a,b);
            layout.deployment.reset();
            frame=results.paint(v);
        }else{
            v.shown=spawn.visible&&map.panelReady();v.includeTeamSelection=true;
            v.numbers["ChangeTeam/AllowTeamChange"]=spawn.teamChanges;
            v.numbers["ShowSpawnText"]=spawn.showSpawnText;
            v.numbers["ShowLostSpawnPoint"]=spawn.lostSpawnPoint;
            v.numbers["Timer"]=p.alive?0:SpawnMenuState::countdown(p.remaining);
            v.strings["SpawnText"]=menuUTF8(lex.at(spawn.spawnTextKey(p)));
            v.strings["TimerText"]=menuUTF8(lex.at(SpawnMenuState::countdownKey(p.gameState)));
            auto* roster=&world.hostedDamagePlayers;
            std::vector<const SoldierPlayerOwner*> localRoster;
            if(roster->empty()){
                for(auto& record:world.playerOwners().records())localRoster.push_back(record.get());
                roster=&localRoster;
            }
            m.kits.bind(v,kit.selectedKit,originalKitClassCounts(world.localPlayerOwner(),*roster));
            kit.bind(v);
            if(v.shown){kit.move(deployment.paint(v),mouse.x,mouse.y);kit.bind(v);}
            if(!layout.deployment||!HudCache::sameDeployment(*layout.deployment,v)){
                frame=deployment.paint(v);
                layout.deployment=std::move(v);
            }
        }
        out.paint(frame);
    }
    void paintMap(Painter& out,GameplayMapPlayer local){
        responses.feedback(responses.score.mapPaint(world.conquestMapBlinkRequests(spawn.visible),responses.feedbackContext()));
        local.vehicleViewDistance=viewDistance;
        size_t used=0;
        for(size_t i=0;i<world.modelCount();i++){
            if(world.modelRemoved(i))continue;
            const auto& model=world.modelDefinition(i);
            auto& root=model.nodes.front();
            if(root.type!="playercontrolobject")continue;
            auto& body=world.dynamics(i);auto& node=body.graph.nodes.front()->object;
            if(used==markers.size()){markers.emplace_back();markerModels.push_back(nullptr);}
            auto& marker=markers[used];
            if(markerModels[used]!=&model){
                markerModels[used]=&model;
                marker.icon=originalVehicleMinimapIcon(root);
                marker.iconSize=root.properties.count("setminimapiconsize")?int(root.scalar("setminimapiconsize")):16;
            }
            ++used;
            marker.hitPoints.reset();marker.remoteOccupantTeam.reset();
            marker.occupied=false;marker.iconPlayer=-1;
            marker.pose=node.worldTransform();marker.flags=node.flags;marker.root=!node.parent;marker.destroyed=node.destroyed;
            marker.team=model.spawnPlacement&&model.spawnPlacement->teamOnVehicle?int(model.team):0;
            if(auto crew=world.mapVehicleOccupant(i)){
                marker.occupied=true;marker.iconPlayer=crew->player.id;
                if(world.drivenModel()!=i)marker.remoteOccupantTeam=crew->player.team;
            }
            if(auto armor=body.armorFor(0))marker.hitPoints=armor->hitpoints;
            if(world.drivenModel()==i){local.vehicleIconSize=marker.iconSize;local.vehicleIcon=marker.icon;local.vehicleIconPose=marker.pose;local.vehicleIconPlayer=marker.iconPlayer;}
        }
        markers.resize(used);markerModels.resize(used);
        people.clear();
        if(m.bots)for(size_t i=0;i<m.bots->botCount();i++){
            auto& bot=m.bots->bot(i);auto soldier=bot.soldier();
            if(bot.player.alive&&soldier&&bot.controlledObject()==&soldier->state().object)
                people.push_back({bot.player.team,soldier->state().object.worldTransform(),bot.player.id});
        }
        bool spot=false;
        if(auto index=world.drivenModel()){
            auto node=*world.occupiedControlNode();
            const auto& control=world.modelDefinition(*index).nodes.at(node);
            spot=control.properties.count("artpos")&&control.scalar("artpos")!=0;
            if(auto sub=world.dynamics(*index).submarineState(node))local.submarinePosition=sub->settings.position;
        }
        auto scouts=field.scout.prepare(icons,spot,artilleryMapMarkers(world.scoutCameras(),local.team,world.artillerySelection().selected()));
        auto radar=field.radar.prepare(icons,vehicleRadarInput(world));
        if(spawn.visible)deploymentGroups=world.spawnMenuGroups();
        else if(local.alive)deploymentGroups.clear();
        out.map(paintGameplayMap(icons,picture.withConquest(*world.conquestState()),map,state,local,spawn.visible,
            deploymentGroups,spawn.chosenGroup,markers,scouts,people,radar));
    }
    int preparedTeam=-1,preparedKit=-1;
    std::vector<std::string> pendingHudImages;
    void warmKitHud(Painter& out,int team){
        if(team!=preparedTeam||m.kit!=preparedKit){
            preparedTeam=team;preparedKit=m.kit;pendingHudImages.clear();
            if(!m.kits.hasKit(team,m.kit))return;
            const auto& selection=m.kits.teams.at(team).at(m.kit);
            auto def=m.inventory.kits.find(canonical(selection.objectTemplate));
            if(def==m.inventory.kits.end())return;
            // The pickup sequence finishes by enabling slot 3. Use only
            // declared images. Random variants resolve normally at spawn.
            const auto& kit=def->second;
            for(size_t n=std::min<size_t>(10,kit.weaponIcons.size());n>0;--n)
                pendingHudImages.push_back(kit.weaponIcons[n-1]);
            auto it=kit.items.find(3);
            if(it!=kit.items.end()&&!kit.weaponVariants.count(3)){
                auto item=m.inventory.items.find(it->second);
                if(item!=m.inventory.items.end()){
                    const auto& zoom=item->second.zoom;
                    ScopeHudView sight;
                    sight.showCrossHair=true;sight.sniperSight=zoom.sniperSight;
                    sight.sightIcon=zoom.sightIcon;sight.scopeIcon=zoom.scopeIcon;
                    auto mask=hud.paintScope(sight);
                    for(const auto& d:mask.draws)if(d.kind==SpawnMenuDraw::Kind::Texture)
                        pendingHudImages.push_back(d.texture);
                    const auto reticle=MountedCrosshairDefinition::fromProperties(item->second.properties);
                    if(auto icon=cross.paintMounted(reticle,CrosshairState{},0))
                        pendingHudImages.push_back(icon->texture);
                }
            }
        }
        // Spread optional uploads across waiting frames. Never postpone spawn.
        if(!pendingHudImages.empty()){
            out.warmHudImage(pendingHudImages.back());
            pendingHudImages.pop_back();
        }
    }
    void paint(Painter& out){
        FrameWorkers::Scope decode(m.workers);
        out.begin(m.assets,m.terrain.prefix);
        const auto& p=world.playerState();
        auto& round=*world.conquestState();
        if(!p.alive&&round.playing())warmKitHud(out,p.team);
        map.compactRightOffset=out.ui.rightGutter();
        GameplayMapPlayer local;local.hasControlObject=true;local.alive=p.alive;local.team=p.team;local.onFoot=!world.driving();
        local.pose=world.controlledObjectWorld(*m.soldier);
        HudView v;v.alive=p.alive;v.team=p.team;v.kit=m.kit;v.occupied=world.driving();v.pose=m.soldier->pose();
        field.names(m,out,!spawn.visible&&!board&&!state.fullscreen);
        field.overlay(out,world,scores,lex,spawn.visible);
        if(auto* inv=world.soldierInventory();inv&&inv->kit()){
            const auto held=canonical(inv->kit()->name);
            for(auto& [team,list]:m.kits.teams)for(auto& [id,def]:list)if(def.objectTemplate==held)v.heldKit=&def;
        }
        v.spawnMenu=spawn.visible;v.spawnPanelReady=map.panelReady();
        auto supply=world.supplyHud();v.nearHealing=supply.heal;v.nearAmmunition=supply.ammo;v.nearRepair=supply.repair;
        v.recovery=world.soldierRecoveryHud();
        ConquestPlayer capture{p.id,p.team,p.alive,local.pose.columns[3].xyz};
        v.carriedFlag=round.flagCarriedBy(p.id);
        v.nearCapturableFlag=conquestNearbyCapturableFlag(round,&capture);
        if(auto a=m.soldier->obstacleArmor()){v.soldierHitPoints=a->hitpoints;v.soldierMaxHitPoints=a->maxHitpoints;}
        MountedCrosshairDefinition reticle;float deviation=0;int mode=0;
        if(auto model=world.drivenModel()){
            auto& props=world.modelDefinition(*model).nodes.at(*world.occupiedControlNode()).properties;
            v.seats=field.seats;v.vehiclePlayersVisible=field.crew.visible();
            v.vehicle=VehicleHudDefinition::fromProperties(props);v.vehicleIcon=v.vehicle.icon;v.weapons=world.weaponHudSamples();
            mode=int(world.vehicleCameraMode());v.turret=vehicleTurretHud(v.vehicle,mode,local.pose,m.camera.columns[2].xyz);
            reticle=MountedCrosshairDefinition::fromProperties(props);deviation=originalMountedCrosshairDeviation(v.weapons).value_or(0);
            if(auto a=world.dynamics(*model).armorFor(0)){
                v.vehicleHitPoints=a->hitpoints;v.vehicleMaxHitPoints=a->maxHitpoints;v.vehicleCriticalDamage=a->parameters.criticalDamage;
            }
        }else if(auto inv=world.soldierInventory()){
            if(auto item=inv->selectedItem()){
                auto& def=item->definition();
                v.hasSoldierWeapon=true;v.soldierWeapon=SoldierAmmoHudDefinition::fromProperties(def.properties);
                v.soldierAmmo=world.soldierWeaponHudSample();reticle=MountedCrosshairDefinition::fromProperties(def.properties);
                deviation=item->firearms().deviation();
                v.scope.showCrossHair=p.alive&&!spawn.visible;
                if(auto zoom=world.soldierZoomView())v.scope.scopeIndex=zoom->scopeVisible?1:0;
                v.scope.sniperSight=def.zoom.sniperSight;v.scope.scopeIcon=def.zoom.scopeIcon;v.scope.sightIcon=def.zoom.sightIcon;
            }
        }
        if(auto sel=world.soldierWeaponSelection()){
            v.selectingWeapon=sel->visible;v.highlightedWeapon=sel->selected;v.activeWeapon=sel->current;v.weaponIcons=world.soldierWeaponIcons();
        }
        if(p.alive&&!spawn.visible){
            CrosshairState s;s.centerPoint=cross.centerPoint;s.scopeIndex=v.scope.scopeIndex;
            for(auto& q:cross.paintMountedQuads(reticle,s,deviation,out.ui.width,out.ui.height,mode)){
                auto b=out.ui.unproject(V2{q.x0,q.y0});
                out.rect({b.x,b.y,(q.x1-q.x0)/out.ui.scale,(q.y1-q.y0)/out.ui.scale},q.rgba);
            }
            auto mask=hud.paintScope(v.scope);
            if(!mask.draws.empty()&&v.scope.scopeIndex&&out.ui.rightGutter()>0){
                auto gutter=out.ui.rightGutter();
                out.rect({-gutter,0,gutter,600},{0,0,0,1});
                out.rect({800,0,gutter,600},{0,0,0,1});
            }
            out.paint(mask);
            if(auto icon=cross.paintMounted(reticle,s,mode))out.rect(icon->rectangle,icon->rgba,icon->texture,icon->uv);
        }
        paintMap(out,local);
        paintSpawn(out);
        SpawnMenuView hurt;hurt.shown=spawn.visible;hurt.alive=p.alive;hurt.numbers=damageValues;
        auto shade=damage.paint(hurt);
        for(auto& d:shade.draws)if(d.texture.empty()&&!d.clip&&!d.corners&&d.rectangle==std::array<float,4>{0,0,damage.width,damage.height})
            d.rectangle={-out.ui.origin.x/out.ui.scale,-out.ui.origin.y/out.ui.scale,out.ui.width/out.ui.scale,out.ui.height/out.ui.scale};
        out.paint(shade);
        if(world.localHitIndicationTime>0&&p.alive&&!spawn.visible){
            SpawnMenuView mark;mark.alive=true;mark.shown=false;
            mark.numbers["CrossHair/HitIndicationTime"]=world.localHitIndicationTime;
            mark.numbers["CrossHair/ShowCrossHair"]=!v.occupied||mode==0||mode==3;
            mark.numbers["Submarine/ShowPeriscope"]=field.sub.periscope;
            const char* colors[]={"CrossHair/CrossHairRed","CrossHair/CrossHairGreen","CrossHair/CrossHairBlue"};
            for(int i=0;i<3;i++)mark.numbers[colors[i]]=cross.colorValues[i];
            mark.numbers["CrossHair/CrossHairAlpha"]=cross.rgba[3];
            out.paint(hit.paint(mark));
        }
        out.paint(layout.panel(hud,m.kits,std::move(v),out.ui.rightGutter()));
        SpawnMenuView score;score.numbers=scoreValues;score.alive=p.alive;score.team=p.team;score.shown=spawn.visible;
        auto& allied=picture.teams.at(2).teamFlagIcon;auto& axis=picture.teams.at(1).teamFlagIcon;
        bindConquestHud(score,round,allied,axis,state.expanded(spawn.visible),responses.score.blink());
        out.paint(moveHudPanel(tickets.paint(score),map.horizontalOffset()));
        if(round.playing())if(auto text=originalRoundClockText(round.catalog().settings.timeLimitSeconds,world.roundWorldSeconds())){
            score.numbers["Time/ShowTime"]=1;score.strings["Time/Time"]=*text;
            out.paint(moveHudPanel(field.clock.paint(score),map.horizontalOffset()));
        }
        SpawnMenuView text;text.shown=spawn.visible;text.alive=p.alive;text.team=p.team;text.numbers=messages.numericDefaults();
        feed.bind(text,notes,allied,axis);out.paint(messages.paint(text));
        int remaining=CombatAreaWarning{int(world.combatAreaState().elapsed()),world.combatAreaSettings().timeAllowed}.countdown();
        if(remaining>0){
            SpawnMenuView warning;warning.shown=false;warning.alive=p.alive;
            warning.numbers["Outside/OutsideTime"]=remaining;
            warning.strings["Outside/OutsideText"]=menuUTF8(lex.at("DESSERTION_MESSAGE"));
            out.paint(outside.paint(warning));
        }
        if(board){
            SpawnMenuView table;table.shown=false;table.includeScoreboard=true;table.team=p.team;
            table.numbers=scoreboard.numericDefaults();
            table.strings["Scoreboard/MapName"]=m.terrain.name;
            table.strings["AlliedTicketFlag"]=allied;table.strings["AxisTicketFlag"]=axis;
            bindPlayerScoreboard(table,scores,[&](int id)->std::optional<ScoreboardParticipant>{
                auto entry=[&](const SoldierPlayerOwner& player){
                    auto held=player.hand.inventory?player.hand.inventory->kit():nullptr;
                    return ScoreboardParticipant{player.player.team,held?originalAiKitType(held->type):0,
                        player.bot,player.player.alive,id==p.id};
                };
                if(id==p.id)return entry(world.localPlayerOwner());
                if(m.bots)for(size_t i=0;i<m.bots->botCount();i++){
                    auto& b=m.bots->bot(i).player;
                    if(b.id==id)return entry(m.bots->bot(i));
                }
                return {};
            });
            out.paint(scoreboard.paint(table));
        }
        if(responses.wheel.open)out.paint(responses.wheel.paint(responses.radio,responses.context(),responses.font));
        out.end();
    }
};
}
