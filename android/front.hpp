// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "painter.hpp"
#include "front_skirmish.hpp"
#include "front_profiles.hpp"
#include "front_controls.hpp"
#include "front_levels.hpp"
#include "game_mods.hpp"
#include "spawn_map.hpp"
#include "compat/registry.hpp"
#include <iomanip>
namespace mobile {
using Page=RetailFrontPage;
using Widget=RetailFrontWidget;
struct Front {
    GameModActivation mod;
    Vfs files;
    MenuLexicon lex;
    AdditionalModes extensions;
    RetailFrontMenu menu;
    FrontCreateSettings host;
    FrontSkirmishSettings single;
    FrontProfiles profiles;
    FrontKeyBindings keys;
    FrontAirSettings air;
    RetailFrontFrame layout;
    Page page=Page::Profile;
    std::map<std::string,float> numbers;
    std::string nickname,profile,edit,editText;
    std::string layer="CommonControlsMenu",layerPage="CommonControlsPage1";
    bool popup=false,creating=false,ready=false,load=false,exit=false,resume=false,drop=false,intro=false,live=false;
    bool dirty=true;
    int team=2,maxChars=24;
    float percent=0;
    size_t first=0,selected=0,focus=0,rotationRow=0,rotationTop=0,profileTop=0;
    V2 mouse={-1,-1};
    std::optional<Widget> drag;
    float dragY=0;
    std::vector<FrontLevel> catalog,levels;
    std::vector<size_t> available,rotation;
    std::filesystem::path prefs;
    std::optional<FrontMatchSettings> settings;
    std::vector<GameModDescriptor> games;
    size_t selectedMod=0,modTop=0;
    std::string activate;
    void discover(){
        games=GameModCatalog::discover(mod.dataDirectory()).mods();
        modTop=selectedMod=0;
        for(size_t i=0;i<games.size();i++)if(canonical(games[i].id)==canonical(mod.mod().id))selectedMod=i;
        dirty=true;
    }
    Front(const std::filesystem::path& root,const std::string& game="bf1942"):
        mod(GameModCatalog::discover(root).activate(game)),prefs(root/"mobile.cfg"){
        mod.mountShared(files);
        lex=activeLexicon(mod,files,extensions);
        menu=RetailFrontMenu::load(files);
        single=FrontSkirmishSettings::load(mod);
        host=FrontCreateSettings::load(mod);
        air=FrontAirSettings::load(mod,"Default");
        keys=FrontKeyBindings::load(mod,"Default");
        profiles=FrontProfiles::installed(mod.mod().directory);
        numbers["Options/Controls/Tab"]=1;
        std::ifstream in(prefs);std::string kind,key,value;
        while(in>>kind>>std::quoted(key)>>std::quoted(value)){
            if(kind=="profile")profiles.set(key,value);
            if(kind=="selected"&&profiles.find(key)<profiles.rows.size())profiles.selected=profiles.find(key);
            if(kind=="number")number(key,std::strtof(value.c_str(),nullptr));
            if(kind=="server")host.strings["Host/Create/ServerName"]=value;
        }
        selectProfile(profiles.selected);
    }
    void save(){
        std::ofstream out(prefs);
        for(auto& p:profiles.rows)out<<"profile "<<std::quoted(p.name)<<" "<<std::quoted(p.nickname)<<"\n";
        out<<"selected "<<std::quoted(profiles.rows.at(profiles.selected).name)<<" \"\"\n";
        SpawnMenuView state;host.bind(state);single.bind(state);air.bind(state);
        for(auto& [key,value]:state.numbers)out<<"number "<<std::quoted(key)<<" "<<value<<"\n";
        out<<"server \"\" "<<std::quoted(host.strings["Host/Create/ServerName"])<<"\n";
    }
    std::string label(const std::string& name){
        if(name=="Custom"||name=="Default")return menuUTF8(lex.at(name));
        return name;
    }
    void selectProfile(size_t index){
        profiles.selected=index;auto& row=profiles.rows.at(index);
        nickname=row.nickname;profile=label(row.name);dirty=true;
    }
    void number(const std::string& key,float value){
        if(single.set(key,value)||air.set(key,value))return;
        if(FrontCreateSettings::editable(key)&&host.numbers.count(key))host.numbers[key]=value;
        else numbers[key]=value;
    }
    void go(Page next){
        page=next;dirty=true;drag.reset();edit.clear();
        if(next==Page::CustomGame)discover();
        if(next!=Page::InstantBattle&&next!=Page::CreateGame)return;
        first=selected=focus=rotationRow=rotationTop=0;
        levels.clear();available.clear();rotation.clear();
        if(catalog.empty()){
            catalog=FrontLevel::catalog(mod);
            if(!extensions.empty())for(auto& level:catalog){
                auto it=extensions.find(canonical(level.archive.stem().string()));
                if(it==extensions.end())continue;
                std::istringstream input(it->second);
                for(std::string mode;input>>mode;){
                    if(mode=="axis"||mode=="allied"){
                        int side=mode=="axis"?1:2;
                        if(!level.playerLimit[side])level.playerLimit[side]=level.playerLimit[3-side].value_or(16);
                        level.available[side]=true;
                    }else if(mode=="coop"&&std::none_of(level.modes.begin(),level.modes.end(),
                        [](const auto& value){return canonical(value)=="coop";}))level.modes.push_back("Coop");
                }
            }
        }
        if(next==Page::InstantBattle)levels=FrontLevel::skirmishRows(catalog,files,lex);
        else{
            const auto type=host.numbers.at("Host/Create/GameType");
            const std::string mode=type==4?"coop":type==1?"ctf":"conquest";
            for(auto& l:catalog)for(auto& m:l.modes)if(canonical(m)==mode){levels.push_back(l);break;}
        }
        for(size_t i=0;i<levels.size();i++)available.push_back(i);
        if(next==Page::InstantBattle&&!levels.empty()&&!levels[0].available[team])team=3-team;
        LOGI("Menu page %d - %zu maps",int(next),levels.size());
    }
    void back(){
        if(!edit.empty()){edit.clear();dirty=true;return;}
        if(numbers["Exit/ShowExit"]||numbers["Profile/ShowDeleteProfile"]||numbers["Profile/ShowProfileError"]){
            numbers["Exit/ShowExit"]=numbers["Profile/ShowDeleteProfile"]=numbers["Profile/ShowProfileError"]=0;dirty=true;return;
        }
        if(page==Page::Loading){drop=true;go(creating?Page::CreateGame:Page::InstantBattle);}
        else if(page==Page::InstantBattle)go(Page::SinglePlayer);
        else if(page==Page::CreateGame||page==Page::Internet||page==Page::Local)go(Page::Multiplayer);
        else if(page==Page::GeneralOptions||page==Page::Controls)go(Page::Options);
        else if(page==Page::Home&&live)resume=true;
        else if(page==Page::Home||page==Page::Profile&&!popup){numbers["Exit/ShowExit"]=1;dirty=true;}
        else go(Page::Home);
    }
    void bindLevels(SpawnMenuView& s,const SpawnMapProfile* teams){
        if(page==Page::CreateGame){
            auto& a=s.lists["Host/Create/LevelsList"];a.columns={0,18};
            a.totalRows=available.size();a.firstRow=first;
            for(size_t i=first;i<available.size();i++){
                SpawnMenuListCell name;name.text=levels.at(available[i]).name;a.rows.push_back({{},name});
                if(selected==available[i])a.selectedRow=i-first;
            }
            auto& b=s.lists["Host/Create/SelectedLevelsList"];b.columns={0};
            b.totalRows=rotation.size();b.firstRow=rotationTop;
            for(size_t i=rotationTop;i<rotation.size();i++){
                SpawnMenuListCell name;name.text=levels.at(rotation[i]).name;b.rows.push_back({name});
                if(i==rotationRow)b.selectedRow=i-rotationTop;
            }
            auto& modes=s.lists["Host/Create/GameTypeList"];modes.columns={0};
            for(auto key:{"CONQUEST","COOP","CTF"}){
                if(std::string_view(key)=="CTF"&&std::none_of(catalog.begin(),catalog.end(),[](const auto& level){
                    return std::any_of(level.modes.begin(),level.modes.end(),[](const auto& mode){return canonical(mode)=="ctf";});
                }))continue;
                SpawnMenuListCell cell;cell.text=menuUTF8(lex.at(key));
                std::replace(cell.text.begin(),cell.text.end(),'\n',' ');modes.rows.push_back({cell});
            }
            const auto type=host.numbers.at("Host/Create/GameType");
            modes.selectedRow=type==4?1:type==1?2:0;
        }
        if(focus>=levels.size())return;
        auto& level=levels[focus];
        if(page==Page::InstantBattle){
            single.bind(s);
            auto& a=s.lists["Skirmish/SkirmishLevelsList"];a.columns={0,18};a.firstRow=first;a.totalRows=levels.size();
            for(size_t i=first;i<levels.size();i++){
                SpawnMenuListCell icon,name;icon.picture=levels[i].serverInfoIcon;icon.pictureRect={-5,14,16,16};
                name.text=menuUTF8(lex.at(levels[i].name));a.rows.push_back({icon,name});
            }
            if(selected>=first)a.selectedRow=selected-first;
            s.strings["Skirmish/SkirmishMap"]=level.thumbnail;
        }
        if(page==Page::CreateGame)s.strings["Host/Create/LevelPicture"]=level.thumbnail;
        if(page==Page::Loading){
            auto label=[&](const std::string& text){return level.localized?menuUTF8(lex.at(text)):text;};
            s.numbers["Load/LoadState"]=ready?4:1;
            s.numbers["StartingGame"]=creating?3:0;
            s.numbers["Load/LoadPercent"]=ready?100:percent;
            s.strings["Load/LevelName"]=level.name;
            s.strings["Load/LoadPicture"]=level.loadPicture;
            s.strings["Briefing/BriefingPicture"]=level.briefingPicture;
            s.strings["Briefing/BriefingText"]=label(level.briefing.at(team));
            s.strings["Briefing/ObjectivesText"]=label(level.objectives.at(team));
            s.strings["InfoMenu/InfoMenuHeading"]=level.name;
            auto& type=s.strings["InfoMenu/InfoMenuGameType"];
            const bool ctf=creating&&settings->captureTheFlag;
            type=menuUTF8(lex.at(ctf?"CTF":creating&&settings->cooperative?"COOP":"CONQUEST"));
            if(!ctf&&!level.conquestType.empty())type+=" "+label(level.conquestType);
            s.strings["InfoMenu/InfoMenuObjectives"]=label(ctf?level.objectives.at(team):level.conquestObjectives);
            single.bindWelcome(s,lex,teams,100,creating?std::optional<float>(settings->ticketRatio):std::nullopt);
            for(int i=1;i<=5;i++)s.strings["InfoMenu/InfoMenuComments"+std::to_string(i)]="";
        }
    }
    void refresh(const SpawnMapProfile* teams=nullptr){
        SpawnMenuView s;s.numbers=numbers;s.mouseX=mouse.x;s.mouseY=mouse.y;
        s.numbers["PlayBink"]=1;s.numbers["Campaign/Team"]=team;
        s.numbers["Join/Disconnect/ShowDisconnect"]=live?(creating?1:2):0;
        s.strings["Version"]=OPENBF42_ANDROID_VERSION;
        s.strings["Options/General/PlayerName"]=nickname;s.strings["ConfirmEdit/PlayerNameEditData"]=nickname;
        s.strings["Profile/ProfileName"]=profile;
        if(page==Page::Profile){
            s.numbers["Profile/ShowMainProfile"]=!popup;s.numbers["Profile/ShowProfile"]=popup;
            auto& list=s.lists["Profile/ProfileList"];list.columns={0,250};
            list.firstRow=profileTop;list.totalRows=profiles.rows.size();
            for(size_t i=profileTop;i<profiles.rows.size();i++){
                auto& p=profiles.rows[i];SpawnMenuListCell n,id;n.text=p.nickname;id.text=label(p.name);list.rows.push_back({n,id});
            }
            if(profiles.selected>=profileTop)list.selectedRow=profiles.selected-profileTop;
        }
        host.bind(s);
        if(page==Page::GeneralOptions)single.bind(s);
        if(page==Page::Controls){
            bindFrontControlKeys(keys,frontControlsContext(layer),s,&lex);
            air.bind(s);s.strings["OpenBF42/ControlsLayer"]=layer;s.strings["OpenBF42/ControlsPageLayer"]=layerPage;
        }
        if(page==Page::CustomGame&&selectedMod<games.size()){
            const auto& d=games[selectedMod];auto& list=s.lists["CustomGame/CustomGameList"];
            list.columns={0,8,170,210};list.totalRows=games.size();list.firstRow=modTop;
            if(selectedMod>=modTop)list.selectedRow=selectedMod-modTop;
            for(size_t i=modTop;i<games.size();++i){
                auto& game=games[i];SpawnMenuListCell icon,n,v;
                n.text=menuUTF8(lex.at(game.displayName));v.text=game.version;
                icon.picture=game.icon;icon.pictureRect={-5,14,16,16};
                if(canonical(game.id)==canonical(mod.mod().id))n.rgba=v.rgba={.6796f,.7109f,.5195f,1};
                list.rows.push_back({icon,n,v,{}});
            }
            s.strings["CustomGame/CustomGameInfo"]=menuUTF8(lex.at(d.description));
            if(!d.diagnostics.empty())s.strings["CustomGame/CustomGameInfo"]+="\n"+d.diagnostics.front().message;
            s.strings["CustomGame/CustomGameUrl"]=d.url;
        }
        if(page==Page::Local||page==Page::Internet){
            s.numbers["Join/NumServers"]=s.numbers["Join/TotServers"]=s.numbers["Join/NumPlayers"]=0;
            s.numbers["Join/ShowServerInfo"]=0;
            s.lists["Join/Lan/LanServerList"].columns={0,20,280,340,385,445};
            s.lists["Join/Internet/InternetServerList"].columns={0,18,36,54,240,320,360,405};
        }
        bindLevels(s,teams);
        if(!edit.empty())s.strings[edit]=editText;
        layout=menu.frame(page,s,[&](const std::string& a)->bool{
            if(numbers["Exit/ShowExit"])return a=="Exit/Exit"||a=="Exit/ShowExit";
            if(numbers["Profile/ShowProfileError"])return a=="Profile/ShowProfileError";
            if(numbers["Profile/ShowDeleteProfile"])return a=="Profile/DeleteProfile"||a=="Profile/ShowDeleteProfile";
            if(numbers["Join/Disconnect/ShowDisconnectConfirm"])return a=="Join/Disconnect/Disconnect"||a=="Join/Disconnect/ShowDisconnectConfirm";
            if(page==Page::Profile&&a.rfind("Profile/",0)!=0&&a!="Options/General/PlayerName"&&(popup||a.rfind("MainNavigation",0)!=0))return false;
            if(a=="Host/Create/AddLevel")return selected!=SIZE_MAX&&std::find(available.begin(),available.end(),selected)!=available.end();
            if(a=="Host/Create/RemoveLevel")return rotationRow<rotation.size();
            if(a=="Host/Create/MoveUpLevelsList")return rotationRow>0&&rotationRow<rotation.size();
            if(a=="Host/Create/MoveDownLevelsList")return rotationRow<rotation.size()&&rotationRow+1<rotation.size();
            if(a=="Host/Lan/HostLanGame")return !rotation.empty();
            if(a=="Join/Disconnect/ShowDisconnectConfirm")return live;
            if(a=="InfoMenu/DeActivateInfoMenu")return ready;
            if(a=="Join/Lan/JoinLanGame")return live;
            if(a=="CustomGame/ActivateCustomGame")return selectedMod<games.size()&&games[selectedMod].diagnostics.empty();
            if(!frontControlsContext(a).empty()||frontControlsPageFor(frontControlsContext(layer),a))return true;
            return supported.count(a)||FrontCreateSettings::editable(a);
        });
        dirty=false;
    }
    void scroll(const std::string& binding,int delta){
        bool queue=binding=="Host/Create/SelectedLevelsList",prof=binding=="Profile/ProfileList";
        bool custom=binding=="CustomGame/CustomGameList";
        auto& row=custom?modTop:prof?profileTop:queue?rotationTop:first;
        int count=custom?games.size():prof?profiles.rows.size():queue?rotation.size():page==Page::CreateGame?available.size():levels.size();
        int rows=1;for(auto& w:layout.widgets)if(w.binding==binding&&w.visibleRows)rows=int(w.visibleRows);
        row=size_t(std::clamp(int(row)+delta,0,std::max(0,count-rows)));dirty=true;
    }
    void action(std::string a){
        LOGI("Action %s",a.c_str());dirty=true;
        if(a=="MainNavigationSingleplayer"||a=="SingleplayerNavigation")go(Page::SinglePlayer);
        else if(a=="SkirmishNavigation"||a=="SkirmishMenu"||a=="Skirmish/InitSkirmish")go(Page::InstantBattle);
        else if(a=="MainNavigationMultiplayer"||a=="MultiplayerNavigation")go(Page::Multiplayer);
        else if(a=="InternetNavigation"||a=="InternetMenu")go(Page::Internet);
        else if(a=="LocalNavigation"||a=="LocalMenu")go(Page::Local);
        else if(a=="Join/Lan/JoinLanGame"&&live)resume=true;
        else if(a=="Join/Disconnect/Disconnect"){drop=true;numbers["Join/Disconnect/ShowDisconnectConfirm"]=0;go(Page::Home);}
        else if(a=="CreateGameNavigation"||a=="CreateGameMenu")go(Page::CreateGame);
        else if(a=="CreateGameMenuPage1"||a=="CreateGameMenuPage2")numbers["OpenBF42/CreatePage"]=a.back()-'0';
        else if(a=="Host/Create/AddLevel"){
            auto i=std::find(available.begin(),available.end(),selected);
            if(i==available.end())return;
            focus=selected;rotation.push_back(selected);rotationRow=rotation.size()-1;
            auto row=i-available.begin();available.erase(i);selected=row?available[row-1]:SIZE_MAX;
            scroll("Host/Create/LevelsList",0);
        }else if(a=="Host/Create/RemoveLevel"&&rotationRow<rotation.size()){
            focus=selected=rotation[rotationRow];available.push_back(selected);
            rotation.erase(rotation.begin()+rotationRow);rotationRow=rotationRow?rotationRow-1:SIZE_MAX;
            scroll("Host/Create/SelectedLevelsList",0);
        }else if(a=="Host/Create/MoveUpLevelsList"||a=="Host/Create/MoveDownLevelsList"){
            size_t next=rotationRow+(a=="Host/Create/MoveUpLevelsList"?-1:1);
            if(next<rotation.size()&&rotationRow<rotation.size()){std::swap(rotation[next],rotation[rotationRow]);rotationRow=next;}
        }else if(a.find("Scroll")!=std::string::npos){
            std::string key=a.find("CustomGame")!=std::string::npos?"CustomGame/CustomGameList":a.find("Profile")!=std::string::npos?"Profile/ProfileList":a.find("Skirmish")!=std::string::npos?
                "Skirmish/SkirmishLevelsList":a.find("SelectedLevels")!=std::string::npos?"Host/Create/SelectedLevelsList":"Host/Create/LevelsList";
            scroll(key,a.find("ScrollUp")==std::string::npos?1:-1);
        }else if(a=="MainNavigationOptions"||a=="OptionsNavigation")go(Page::Options);
        else if(a=="GeneralOptionsMenu"||a=="GeneralOptionsNavigation")go(Page::GeneralOptions);
        else if(a=="ControlsMenu"||a=="ControlsNavigation")go(Page::Controls);
        else if(a=="MainNavigationIntro"||a=="IntroNavigation")go(Page::Intro);
        else if(a=="PlayIntro")intro=true;
        else if(a=="MainNavigationCustomGame"||a=="CustomGameMenu"||a=="CustomGameNavigation")go(Page::CustomGame);
        else if(a=="CustomGame/ActivateCustomGame"&&selectedMod<games.size())activate=games[selectedMod].id;
        else if(a=="Profile/ShowMainProfile"||a=="Profile/ShowProfile"||a=="Profile/InitProfile"){
            popup=true;selectProfile(profiles.selected);go(Page::Profile);
        }else if(a=="Profile/UseProfile"){
            auto name=profile==label("Custom")||profile==label("Default")?"Custom":profile;
            if(!FrontProfiles::validName(name)){numbers["Profile/ShowProfileError"]=1;return;}
            profiles.selected=profiles.set(name,nickname);save();popup=false;go(Page::Home);
        }else if(a=="Profile/NewProfile"){profile.clear();nickname.clear();}
        else if(a=="Profile/ShowDeleteProfile"||a=="Exit/ShowExit")numbers[a]=!numbers[a];
        else if(a=="Profile/ShowProfileError")numbers[a]=0;
        else if(a=="Profile/DeleteProfile"){
            if(profiles.rows.size()>1&&profiles.rows[profiles.selected].name!="Custom"){
                profiles.rows.erase(profiles.rows.begin()+profiles.selected);selectProfile(0);save();
            }
            numbers["Profile/ShowDeleteProfile"]=0;
        }else if(a=="Options/General/SaveGeneralOptions"){profiles.rows[profiles.selected].nickname=nickname;save();}
        else if(a=="Options/Controls/SaveAllControls")save();
        else if(a=="Options/Controls/DefaultAllControls"){keys.reset();air=FrontAirSettings::load(mod,"Default");}
        else if(auto context=frontControlsContext(a);!context.empty()){layer=a;layerPage=context+"ControlsPage1";}
        else if(frontControlsPageFor(frontControlsContext(layer),a))layerPage=a;
        else if(a=="Skirmish/StartSkirmish"||a=="Host/Lan/HostLanGame"){
            creating=a=="Host/Lan/HostLanGame";
            if(creating)selected=rotation.at(0);
            auto& l=levels.at(selected);
            if(l.vehiclePark){
                // Use the full multiplayer object graph, including seats that
                // mod scripts intentionally omit in single player and co-op.
                // Do not mutate the user's bot, ticket or host preferences.
                settings=FrontMatchSettings{};
                settings->team=team;settings->players=1;settings->versusAI=false;
                settings->spawnTime=1;settings->spawnDelay=1;
            }else settings=creating?host.match(team):single.match(l.playerLimit[team].value(),team);
            focus=selected;ready=false;percent=0;load=true;save();go(Page::Loading);
        }else if(a=="InfoMenu/DeActivateInfoMenu"&&ready)resume=true;
        else if(a=="CancelLoading")back();
        else if(a=="Exit/Exit")exit=true;
    }
    void input(V2 p,int phase){
        mouse=p;dirty=true;
        if(phase==0){mouse=V2{-1,-1};drag.reset();return;}
        if(phase==2){
            if(!drag)return;
            auto& w=*drag;
            if(w.kind==Widget::Kind::Slider){
                float width=w.rectangle[2]-w.thumbWidth;
                if(width<=0)return;
                float v=w.minimum+std::clamp((p.x-w.rectangle[0]-.5f*w.thumbWidth)/width,0.f,1.f)*(w.maximum-w.minimum);
                if(w.integerValue)v=int(v);
                if(w.interval>0)v=std::ceil(v/w.interval)*w.interval;
                number(w.binding,std::clamp(v,w.minimum,w.maximum));
            }else if(w.scrollStep>0){
                int rows=int((p.y-dragY)/w.scrollStep);
                if(rows){scroll(w.binding,rows);dragY=p.y;}
            }
            return;
        }
        auto hit=[&](const auto& r){return p.x>=r[0]&&p.y>=r[1]&&p.x<r[0]+r[2]&&p.y<r[1]+r[3];};
        for(const auto& w:layout.widgets)if(w.enabled&&hit(w.rectangle)){
            auto& b=w.binding;
            if(w.kind==Widget::Kind::Slider){drag=w;input(p,2);return;}
            if(w.kind==Widget::Kind::Edit){
                edit=b;maxChars=w.maximumCharacters>0?w.maximumCharacters:24;
                if(w.numeric){
                    SpawnMenuView s;host.bind(s);single.bind(s);air.bind(s);editText=std::to_string(int(s.numbers[b]));
                }else editText=b=="Profile/ProfileName"?profile:b=="Host/Create/ServerName"?host.strings[b]:nickname;
                return;
            }
            if(w.paintedRows&&hit(w.scrollHit)){
                if(p.y<w.scrollThumb[1])scroll(b,-int(w.paintedRows));
                else if(p.y>w.scrollThumb[1]+w.scrollThumb[3])scroll(b,int(w.paintedRows));
                else{drag=w;dragY=p.y;}
                return;
            }
            if(w.rowHeight<=0||p.y<w.firstRowY||p.y>=w.firstRowY+w.rowHeight*w.visibleRows)continue;
            size_t i=size_t((p.y-w.firstRowY)/w.rowHeight);
            if(b=="CustomGame/CustomGameList"&&modTop+i<games.size())selectedMod=modTop+i;
            if(b=="Profile/ProfileList"&&profileTop+i<profiles.rows.size())selectProfile(profileTop+i);
            if(b=="Skirmish/SkirmishLevelsList"&&first+i<levels.size()){
                selected=focus=first+i;if(!levels[selected].available[team])team=3-team;
            }
            if(b=="Host/Create/LevelsList"&&first+i<available.size())selected=focus=available[first+i];
            if(b=="Host/Create/SelectedLevelsList"&&rotationTop+i<rotation.size()){rotationRow=rotationTop+i;focus=rotation[rotationRow];}
            if(b=="Host/Create/GameTypeList"&&i<3){host.numbers["Host/Create/GameType"]=i==2?1:i?4:2;go(Page::CreateGame);}
            return;
        }
        for(auto it=layout.buttons.rbegin();it!=layout.buttons.rend();++it)if(it->contains(p.x,p.y)){
            if(it->action=="Campaign/Team"){
                if(it->selectedTeam>=1&&it->selectedTeam<=2&&selected<levels.size()&&levels[selected].available[it->selectedTeam])team=it->selectedTeam;
                return;
            }
            for(auto& [k,v]:it->numericWrites)number(k,v);
            action(it->action);return;
        }
    }
    void submit(std::string value){
        dirty=true;
        if(edit=="Profile/ProfileName")profile=value;
        else if(edit=="Options/General/PlayerName")nickname=value;
        else if(edit=="Host/Create/ServerName")host.strings[edit]=value;
        else if(!edit.empty()){
            for(auto& w:layout.widgets)if(w.numeric&&w.binding==edit){
                float v=std::atoi(value.c_str());
                if(w.minimum!=-1)v=std::max(w.minimum,v);
                if(w.maximum!=-1)v=std::min(w.maximum,v);
                number(edit,v);
            }
        }
        edit.clear();editText.clear();
    }
    static const std::set<std::string> supported;
};
}
inline const std::set<std::string> mobile::Front::supported={
        "MainNavigationIntro","IntroNavigation","PlayIntro",
        "MainNavigationSingleplayer","SingleplayerNavigation","SkirmishMenu","SkirmishNavigation","Skirmish/InitSkirmish",
        "MainNavigationOptions","OptionsNavigation","GeneralOptionsMenu","GeneralOptionsNavigation",
        "ControlsMenu","ControlsNavigation","ControlsAirMenu","CommonControlsMenu",
        "Options/Controls/SaveAllControls","Options/Controls/Air/AirMouseInvert","Options/Controls/Air/AirMouseSensitivity",
        "Options/Controls/LandSea/LandSeaMouseInvert","Options/Controls/LandSea/LandSeaMouseSensitivity",
        "Profile/ShowMainProfile","Profile/ShowProfile","Profile/InitProfile","Options/General/SaveGeneralOptions",
        "Profile/UseProfile","Profile/NewProfile","Profile/SelectProfile","Profile/ScrollDownProfileList",
        "Profile/ScrollUpProfileList","Profile/ShowDeleteProfile","Profile/DeleteProfile","Profile/ShowProfileError","Skirmish/StartSkirmish","InfoMenu/DeActivateInfoMenu","CancelLoading",
        "Skirmish/ScrollDownSkirmishLevelsList","Skirmish/ScrollUpSkirmishLevelsList","Skirmish/SelectSkirmishLevel","Campaign/Team","Exit/ShowExit","Exit/Exit",
        "Skirmish/SkirmishDifficultyLevel","Skirmish/SkirmishAiSkill","Skirmish/SkirmishNrOfLives","Skirmish/SkirmishBotRatio",
        "Options/General/SkirmishPercentageOfBots","Options/General/SkirmishPercentageOfCpu",
        "Options/General/PlayerName","Profile/ProfileName",
        "MainNavigationCustomGame","CustomGameNavigation","CustomGameMenu","CustomGame/SelectCustomGame","CustomGame/ScrollUpCustomGameList","CustomGame/ScrollDownCustomGameList",
        "MainNavigationMultiplayer","MultiplayerNavigation","LocalNavigation","LocalMenu","CreateGameNavigation","CreateGameMenu",
        "InternetNavigation","InternetMenu","Join/Internet/SelectInternetServer","Join/Internet/ScrollUpInternetServerList","Join/Internet/ScrollDownInternetServerList",
        "Join/AddServer/ShowAddServer","Join/AddServer/IP1","Join/AddServer/Port",
        "CreateGameMenuPage1","CreateGameMenuPage2","Host/Create/SelectLevel","Host/Create/SelectSelectedLevel","Host/Create/SelectGameType",
        "Host/Create/ScrollUpLevelsList","Host/Create/ScrollDownLevelsList",
        "Host/Create/ScrollUpSelectedLevelsList","Host/Create/ScrollDownSelectedLevelsList","Join/Lan/ClearLanServers","Join/Lan/SelectLanServer"
    };
