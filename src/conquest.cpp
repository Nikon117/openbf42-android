// SPDX-License-Identifier: GPL-3.0-or-later
#include "conquest.hpp"
#include "ai_startup.hpp"
#include "object_game_context.hpp"
#include "level_object_scripts.hpp"
#include "console_vector.hpp"
#include "console_arguments.hpp"
#include "original_object_template_methods160.hpp"
#include "binary.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <type_traits>
#pragma STDC FP_CONTRACT OFF
namespace bf {
std::vector<int> conquestControlHud(const ConquestState& game) {
    size_t count=0,allied=0,axis=0;
    for(size_t i=0;i<game.points().size();++i)if(!game.catalog().points[i].unableToChangeTeam) {
        ++count;if(game.points()[i].team==2)++allied;else if(game.points()[i].team==1)++axis;
    }
    return conquestControlHud(count,allied,axis);
}
std::vector<int> conquestControlHud(size_t count,size_t allied,size_t axis) {
    demand(allied<=count&&axis<=count-allied,"More owned control points than counted");
    std::vector<int> row(count,0);
    for(size_t i=0;i<allied;++i)row[i]=2;
    for(size_t i=0;i<axis;++i)row[count-i-1]=1;
    return row;
}
std::string conquestDebriefingHeading(const ConquestState& game,int localTeam) {
    return game.playing()?std::string{}:roundDebriefingHeading(game.winner(),game.victoryType(),localTeam,2);
}
std::string roundDebriefingHeading(int winner,int victoryType,int localTeam,int gameMode){
    if(victoryType==4)return {}; // ScoreManager's initial, unclassified result.
    if(victoryType==0)return "DEBRIEFING_DRAW";
    if(gameMode==5)return winner==localTeam?"VICTORY":"DEFEAT";
    const char* size=victoryType==3?"TOTAL":victoryType==2?"MAJOR":"MINOR";
    return std::string("DEBRIEFING_")+size+(winner==localTeam?"_VICTORY":"_DEFEAT");
}
namespace {
void demand(bool ok,const std::string& why){if(!ok)throw std::runtime_error(why);}
template<class T>T number(const std::string& s){T value{};std::istringstream in(s);demand(bool(in>>value),"Invalid Conquest numeric argument: "+s);if constexpr(std::is_floating_point_v<T>)demand(std::isfinite(value),"Non-finite Conquest value");return value;}
bool closeTo(const ConquestControlPointDefinition& d,const ConquestPlayer& p){
    auto v=p.controlledPosition-d.position;
    // Original fmuls(y,y), fmadds(x,x,...), fmadds(z,z,...), sqrt/frsp.
    float squared=std::fma(v.z,v.z,std::fma(v.x,v.x,float(v.y*v.y)));
    return float(std::sqrt(double(squared)))<=d.radius;
}
bool teamAllowed(const ConquestControlPointDefinition& d,int t){return d.onlyTakeableByTeam==0||d.onlyTakeableByTeam==uint32_t(t);}
int truncatedTickets(float n){demand(std::isfinite(n)&&n>=0&&double(n)<2147483648.,"Conquest ticket conversion outside supported signed range");return int(n);}
}
void ConquestControlPointDefinition::applyName(const std::vector<std::string>& args,std::map<std::string,std::string>& retained){
    originalConsoleArgumentCount(args.size(),0,1);
    if(!args.empty())label=originalRetainedConsoleWord(retained,"controlpointname",args.front());
}
bool ConquestControlPointDefinition::command(const std::string& name,const std::string& args){
    auto n=canonical(name);
    if(n=="radius")radius=number<float>(args);
    else if(n=="team")team=number<int>(args);
    else if(n=="timetogetcontrol")getTime=number<float>(args);
    else if(n=="timetolosecontrol")loseTime=number<float>(args);
    else if(n=="spawngroupid")spawnGroup=number<int>(args);
    else if(n=="secondspawngroupid")secondSpawnGroup=number<int>(args);
    else if(n=="objectspawnerid")objectSpawnerGroup=number<int>(args);
    else if(n=="minnrtotakecontrol")minimumPlayers=number<uint32_t>(args);
    else if(n=="onlytakeablebyteam")onlyTakeableByTeam=number<uint32_t>(args);
    else if(n=="areavalue")areaValue[1]=areaValue[2]=number<uint32_t>(args);
    else if(n=="areavalueteam1")areaValue[1]=number<uint32_t>(args);
    else if(n=="areavalueteam2")areaValue[2]=number<uint32_t>(args);
    else if(n=="disableifenemyinsideradius")disableIfEnemyInside=number<int>(args)!=0;
    else if(n=="disablewhenlosingcontrol")disableWhenLosing=number<int>(args)!=0;
    else if(n=="losecontrolwhenenemyclose")loseWhenEnemyClose=number<int>(args)!=0;
    else if(n=="losecontrolwhennotclose")loseWhenNotClose=number<int>(args)!=0;
    else if(n=="unabletochangeteam")unableToChangeTeam=number<int>(args)!=0;
    else if(n=="setteamgeometry"){std::istringstream in(args);int t;std::string g;if(in>>t>>g)teamGeometry.emplace(t,g);}
    else return false;
    return true;
}
void ConquestSettings::command(const std::string& name,const std::string& args){
    auto n=canonical(name);std::istringstream in(args);
    if(n=="game.setnumberoftickets"||n=="game.setticketlostpermin"){
        int t;std::string value;demand(bool(in>>t>>value),"Invalid team ticket command");if(t!=1&&t!=2)return;
        if(n=="game.setnumberoftickets")authoredTickets[t]=number<uint32_t>(value);else ticketLossPerMinute[t]=number<float>(value);
    }else if(n=="game.setticketlostatendpermin"){endTicketLossPerMinute=number<float>(args);scaleEndTicketLoss=true;}
    else if(n=="game.setticketloseperdeath")ticketLossPerDeath=number<uint32_t>(args);
    else if(n=="game.setticketratio")ticketRatio=number<float>(args);
    else if(n=="game.setminorvictory")minorVictory=number<float>(args);
    else if(n=="game.setmajorvictory")majorVictory=number<float>(args);
    else if(n=="game.settimelimit")timeLimitSeconds=number<uint32_t>(args);
}
void ConquestCatalogBuilder::observe(const std::string& path,size_t lineNo,const std::string& cmd,
        const std::vector<std::string>& words,std::optional<size_t>& object){
    std::string args;
    for(const auto& word:words){if(!args.empty())args+=' ';args+=word;}
    if (cmd.rfind("game.", 0) == 0) {
        catalog_.settings.command(cmd, args);
        if (cmd == "game.setnumberoftickets" || cmd == "game.setticketlostpermin") {
            const int team = number<int>(args);
            if (team == 1 || team == 2) {
                auto& declarations = cmd == "game.setnumberoftickets" ? tickets_ : rates_;
                declarations[team] = true;
            }
        }
    } else if (cmd == "objecttemplate.effectonspawn" || cmd == "objecttemplate.seteffectonspawn") {
        if (!words.empty() && !words.front().empty()) catalog_.spawnerEffectResources.insert(canonical(words.front()));
    } else if (cmd == "objecttemplate.create") {
        std::istringstream create(args);
        std::string type, name;
        demand(bool(create >> type >> name), "Invalid template declaration");
        current_.clear();
        if (canonical(type) == "controlpoint") {
            current_ = canonical(name);
            ConquestControlPointDefinition definition;
            definition.name = name;
            definition.source = path;
            definitions_.insert_or_assign(current_, std::move(definition));
        }
    } else if (cmd == "objecttemplate.active") {
        current_ = canonical(args);
    } else if (cmd.rfind("objecttemplate.", 0) == 0) {
        auto found = definitions_.find(current_);
        if (found != definitions_.end()){
            const auto property=cmd.substr(15);
            if(originalObjectTemplateMember(property)=="controlpointname"){
                try {found->second.applyName(words,stringArguments_);}
                catch(const OriginalConsoleRejectedCommand& error){
                    std::clog<<path<<':'<<lineNo<<": "<<error.what()<<'\n';
                }
            }else found->second.command(property,args);
        }
    } else if (cmd == "object.create") {
        object.reset();
        auto found = definitions_.find(canonical(args));
        if (found != definitions_.end()) {
            object = catalog_.points.size();
            catalog_.points.push_back(found->second);
            catalog_.points.back().source = path + ":" + std::to_string(lineNo);
        }
    } else if (cmd == "object.absoluteposition" && object) {
        catalog_.points[*object].position = originalConsoleVector3(args);
    }
}

ConquestCatalog ConquestCatalogBuilder::finish(bool requireTicketSettings){
    demand(!requireTicketSettings||(tickets_[1] && tickets_[2] && rates_[1] && rates_[2]),
        "Conquest projection requires authored ticket totals/rates for both teams");
    return std::move(catalog_);
}
namespace {
bool rosterCommand(const std::string& key){
    return key=="game.setkit"||key=="game.setteamskin"||key=="game.setbeforespawncameraposition";
}
// Some older side-specific runners still name a flat SinglePlayer layout
// after the map moved its flags and vehicles into variants. Only complete
// an otherwise empty roster and objective set when ALL four attempted reads
// failed, including their mounted dependencies. Keep the single-player
// settings, spawns, AI startup, team arguments and reinforcement timing.
std::vector<AiStartupInvocation> singlePlayerSupplements(
        Vfs& v,const std::string& prefix,const AiStartupConsole& selected){
    const auto dir=prefix+"singleplayer/";
    std::set<std::string> missing{"controlpointtemplates.con","controlpoints.con","objectspawntemplates.con","objectspawns.con"};
    for(const auto& name:missing){
        if(v.modeSources.count(name)||v.contains(dir+name))return {};
        if(std::none_of(selected.diagnostics.begin(),selected.diagnostics.end(),[&](const auto& d){
            return d.originalError&&!d.source.line&&originalArchivePath(d.source.file)==dir+name;
        }))return {};
    }
    if(!v.contains(dir+"kits.con")||!v.contains(prefix+"coop.con"))return {};

    // Only inspect the co-op runner's control flow. Do not apply its game
    // settings or initialize AI a second time. The mounted session retains
    // its actual role and properties throughout this lookup.
    AiStartupConsole probe([&](const std::string& file)->std::optional<std::string>{
        const auto path=originalArchivePath(file);
        if(path==prefix+"ai.con")return std::string{};
        if(!v.contains(path))return {};
        return v.text(path);
    },[](const AiStartupCommand&){return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};});
    probe.projectCommand=[](const std::string&){return false;};
    probe.relativePaths=true;probe.constant=originalAiStartupConstant;probe.readProperty=selected.readProperty;
    loadLevelScriptDefaults(v,probe);
    probe.run({"bf1942/game/init.con"});
    probe.run({prefix+"init.con"});
    const auto start=probe.opened.size();
    if(!probe.run({prefix+"coop.con",{"host"}}))return {};
    for(const auto& d:probe.diagnostics)if(!d.originalError)return {};

    missing.insert("kits.con");
    std::vector<AiStartupInvocation> extra;
    for(size_t i=start;i<probe.opened.size();++i){
        const auto& source=probe.opened[i];
        const auto path=originalArchivePath(source.file);
        if(path.rfind(dir,0)!=0)continue;
        const auto name=std::filesystem::path(path).filename().string();
        if(!missing.erase(name))continue;
        if(std::any_of(selected.opened.begin(),selected.opened.end(),[&](const auto& existing){
            return originalArchivePath(existing.file)==path;
        }))return {};
        extra.push_back(source);
    }
    if(!missing.empty())return {};
    return extra;
}
struct RosterBuilder {
    ObjectGameContext game;
    std::map<int,simd::float3> cameras;

    AiStartupCommandResult apply(const AiStartupCommand& command){
        if(canonical(command.name)!="game.setbeforespawncameraposition")return game.dispatch(command);
        // A missing team rejects just this statement. The spawn catalogue
        // derives a view from that team's spawn point if it has no camera.
        if(command.args.size()!=2)throw OriginalConsoleError("Game.setBeforeSpawnCameraPosition expects a team and a position");
        cameras[number<int>(command.args[0])]=originalConsoleVector3(command.args[1]);
        return {AiStartupCommandStatus::Applied,{}};
    }
    std::shared_ptr<const LevelSoldierRoster> finish(){
        auto roster=std::make_shared<LevelSoldierRoster>();
        roster->skins=game.teamSkins();
        // Win32 0x40ED70 stores team * 256 + slot. Like the team skin
        // setter (0x40ECF0), 0x40E6C0 keeps the first registered value.
        for(const auto& [id,name]:game.kitTemplates())
            roster->kits.emplace(std::make_pair(id>>8,id&255),name);
        roster->cameras=std::move(cameras);
        return roster;
    }
};
}
std::shared_ptr<const LevelSoldierRoster> LevelSoldierRoster::loadInit(Vfs& v,const std::string& prefix){
    RosterBuilder roster;
    AiStartupConsole console([&](const std::string& name)->std::optional<std::string>{
        const auto path=originalArchivePath(name);
        if(!v.contains(path))return {};
        return v.text(path);
    },[&](const AiStartupCommand& command){return roster.apply(command);});
    console.relativePaths=true;
    console.constant=originalAiStartupConstant;
    console.readProperty=[&](const std::string& key){return v.levelScriptMode.readProperty(key);};
    console.projectCommand=rosterCommand;
    runLevelObjectScripts(v,prefix,console);
    for(const auto& d:console.diagnostics)if(!d.originalError)
        throw std::runtime_error(d.source.file+":"+std::to_string(d.source.line)+": "+d.message);
    return roster.finish();
}
static ConquestCatalog loadModeCatalog(Vfs& v,const std::string& levelPrefix,const std::string& modeScript,bool hosting=true){
    RosterBuilder roster;
    ConquestCatalogBuilder builder;auto prefix=canonical(levelPrefix);if(!prefix.empty()&&prefix.back()!='/')prefix+='/';
    std::optional<size_t> object;
    AiStartupConsole console([&](const std::string& name)->std::optional<std::string>{
        const auto path=originalArchivePath(name);
        // AI startup owns the map's AI entry. It cannot place Conquest control points.
        if(path==prefix+"ai.con")return std::string{};
        if(!v.contains(path))return {};
        return v.text(path);
    },[&](const AiStartupCommand& command){
        const auto key=canonical(command.name);
        if(rosterCommand(key))return roster.apply(command);
        builder.observe(originalArchivePath(command.source.file),command.source.line,key,command.args,object);
        return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
    });
    console.relativePaths=true;
    console.constant=originalAiStartupConstant;
    console.readProperty=[&](const std::string& key){return v.levelScriptMode.readProperty(key);};
    console.projectCommand=[&](const std::string& key){
        if(key.rfind("game.",0)==0)return rosterCommand(key)||key.find("ticket")!=std::string::npos||key=="game.setminorvictory"||
            key=="game.setmajorvictory"||key=="game.settimelimit";
        if(key=="object.create"||key=="object.absoluteposition"||key=="objecttemplate.create"||
           key=="objecttemplate.active"||key=="objecttemplate.effectonspawn"||key=="objecttemplate.seteffectonspawn")return true;
        return key.rfind("objecttemplate.",0)==0&&builder.hasActiveControlPoint();
    };
    loadLevelScriptDefaults(v,console);
    console.run({"bf1942/game/init.con"});
    console.run({prefix+"init.con"});
    v.modeSources.clear();
    console.sourceOpened=[&](const std::string& path,const std::string&,bool){
        const auto key=canonical(path);
        if(key.rfind(prefix,0)!=0)return;
        auto file=std::filesystem::path(key).filename().string();
        // Follow the file actually executed by this mode, including
        // qualified variants such as SoldierSpawns_8km.con. Never choose
        // another mode's similarly named file just because it exists.
        if(std::filesystem::path(file).extension()!=".con")return;
        const auto stem=std::filesystem::path(file).stem().string();
        for(std::string id:{"controlpointtemplates","controlpoints","soldierspawntemplates","soldierspawns",
                            "spawnpointmanagersettings","objectspawntemplates","objectspawns"})
            if(stem==id||stem.rfind(id+"_",0)==0){
                v.modeSources[id+".con"]=key;break;
            }
    };
    console.run({prefix+modeScript,{hosting?"host":"client"}});
    std::vector<AiStartupInvocation> extra;
    const auto entry=canonical(modeScript);
    if(hosting&&v.levelScriptMode.role==LevelScriptMode::Role::Single&&
       (entry=="singleplayeraxis.con"||entry=="singleplayerallied.con")&&
       roster.game.teamSkins().empty()&&roster.game.kitTemplates().empty()&&builder.catalog().points.empty()){
        extra=singlePlayerSupplements(v,prefix,console);
        for(const auto& invocation:extra)console.run(invocation);
    }
    for(const auto& diagnostic:console.diagnostics){
        const auto message=diagnostic.source.file+":"+std::to_string(diagnostic.source.line)+": "+diagnostic.message;
        if(!diagnostic.originalError)throw std::runtime_error(message);
        std::clog<<"Conquest console: "<<message<<'\n';
    }
    const bool ctf=v.levelScriptMode.gameplay==1;
    auto result=builder.finish(hosting&&!ctf);
    result.settings.captureTheFlag=ctf;
    result.startupScript=originalArchivePath(prefix+modeScript);
    result.roster=roster.finish();
    result.supplementalScripts=std::move(extra);
    return result;
}
ConquestCatalog ConquestCatalog::load(Vfs& assets,const std::string& prefix){return loadModeCatalog(assets,prefix,"conquest.con");}
ConquestCatalog ConquestCatalog::loadCoop(Vfs& assets,const std::string& prefix){return loadModeCatalog(assets,prefix,"coop.con");}
ConquestCatalog ConquestCatalog::loadScript(Vfs& assets,const std::string& prefix,const std::string& modeScript,bool hosting){return loadModeCatalog(assets,prefix,modeScript,hosting);}
std::vector<ConquestGroupAssignment> conquestGroupAssignments(const ConquestControlPointDefinition& d,const ConquestControlEvent& e){
    std::vector<ConquestGroupAssignment> result;
    if(e.binding==ConquestBindingChange::Disable){if(d.spawnGroup!=-1)result.push_back({d.spawnGroup,0});if(d.secondSpawnGroup!=-1)result.push_back({d.secondSpawnGroup,0});}
    else if(e.binding==ConquestBindingChange::Enable&&d.spawnGroup!=-1){
        if(d.secondSpawnGroup==-1||e.team==1)result.push_back({d.spawnGroup,e.team});
        else if(e.team==2)result.push_back({d.secondSpawnGroup,e.team});
    }return result;
}
std::array<ConquestTeamAvailability,3> conquestAvailability(const std::vector<ConquestSpawnGroupInput>& groups,const std::vector<ConquestPlayer>& players){
    std::array<ConquestTeamAvailability,3> out{};
    for(int team:{1,2})for(const auto& g:groups)if(g.pointCount){if(g.team==team)++out[team].groups;else if(g.teamCanChange)out[team].canGetAnotherGroup=true;}
    for(const auto& p:players)if(p.alive&&(p.team==1||p.team==2))out[p.team].alive=true;
    return out;
}
ConquestState::ConquestState(ConquestCatalog c):catalog_(std::move(c)){
    const auto& s=catalog_.settings;
#ifdef __ANDROID__
    constexpr int maxLocalPlayers=257;
#else
    constexpr int maxLocalPlayers=64;
#endif
    demand(s.maxPlayers>0&&s.maxPlayers<=maxLocalPlayers,"Invalid Conquest server capacity");
    demand(s.ticketLossPerDeath<=uint32_t(INT32_MAX),"Conquest death loss exceeds supported signed range");
    if(s.captureTheFlag)for(const auto& base:catalog_.bases){
        demand((base.team==1||base.team==2)&&base.pickupRadius>0&&base.captureRadius>0&&
            std::isfinite(base.pickupRadius)&&std::isfinite(base.captureRadius)&&
            base.returnSeconds>=0&&std::isfinite(base.returnSeconds),"Invalid flag base settings");
        CaptureFlagState state;state.position=base.position;flags_.push_back(state);
    }
    float scale=float(float(s.maxPlayers)*.0625f);
    if(!s.captureTheFlag)for(int t:{1,2}){
        demand(s.ticketLossPerMinute[t]>=0&&s.ticketRatio>=0,"Negative Conquest ticket configuration");
        // Both restartMap and gameStatusPlaying multiply ratio*authored
        // first, then capacity scale. The score stores its truncated result;
        // victory fractions divide by the untruncated float.
        initialTotal_[t]=float(scale*float(s.ticketRatio*float(s.authoredTickets[t])));
        tickets_[t]=truncatedTickets(initialTotal_[t]);
        rate_[t]=float(s.ticketLossPerMinute[t]*scale);countdown_[t]=60.f/rate_[t];
    }
    endRate_=s.scaleEndTicketLoss?float(s.endTicketLossPerMinute*scale):s.endTicketLossPerMinute;
    demand(endRate_>0&&std::isfinite(endRate_),"Invalid Conquest end-loss rate");
    for(const auto& d:catalog_.points){ConquestControlPointState p;p.team=d.team;p.getRemaining=d.getTime;p.loseRemaining=d.loseTime;p.enabled=d.team!=0;p.state=p.enabled?4:1;points_.push_back(p);}
}
std::vector<ConquestControlEvent> ConquestState::initialControlEvents() const{
    std::vector<ConquestControlEvent> result;
    for(size_t n=0;n<points_.size();++n)if(points_[n].enabled)result.push_back({n,points_[n].team,points_[n].team,false,ConquestBindingChange::Enable,{}});
    return result;
}
std::vector<ConquestControlEvent> ConquestState::advanceFrame(float dt,const std::vector<ConquestPlayer>& players){
    demand(std::isfinite(dt)&&dt>=0,"Invalid Conquest frame delta");std::vector<ConquestControlEvent> out;if(!playing())return out;
    for(size_t n=0;n<points_.size();++n){auto& p=points_[n];const auto& d=catalog_.points[n];auto before=p;
        bool friendly=false,mixed=false;int enemyTeam=0;uint32_t enemyCount=0;
        for(const auto& player:players)if(player.alive&&closeTo(d,player)){
            if(player.team==p.team)friendly=true;
            else {if(enemyCount&&enemyTeam!=player.team){mixed=true;break;}enemyTeam=player.team;++enemyCount;}
        }
        if(mixed)continue;
        ConquestControlEvent event;event.point=n;event.previousTeam=p.team;
        auto reset=[&]{p.getRemaining=d.getTime;p.loseRemaining=d.loseTime;};
        auto fail=[&]{p.gettingTeam=0;reset();};
        auto control=[&](int enemy){p.state=4;reset();p.enabled=enemy==0;};
        auto lose=[&](int team){if(!teamAllowed(d,team))return;p.state=2;p.loseRemaining=float(p.loseRemaining-dt);p.enabled=!d.disableWhenLosing;};
        auto neutralize=[&](int team){if(!teamAllowed(d,team))return;p.state=1;if(!d.unableToChangeTeam)p.team=0;p.enabled=false;};
        if(friendly){
            if(!enemyTeam)control(0);
            else if(d.loseWhenEnemyClose){if(p.loseRemaining>0)lose(enemyTeam);else if(p.state==2)neutralize(enemyTeam);}
            else control(d.disableIfEnemyInside?enemyTeam:0);
        }else if(!enemyTeam){
            if(p.team==0)fail();
            else if(d.loseWhenNotClose){if(p.loseRemaining>0)lose(-1);else if(p.state==2)neutralize(-1);}
            else control(0);
        }else if(p.team==0||p.loseRemaining<=0){
            if(p.team!=0)neutralize(enemyTeam);
            else if((p.gettingTeam==0||p.gettingTeam==enemyTeam)&&enemyCount>=d.minimumPlayers){
                if(p.getRemaining>0){if(teamAllowed(d,enemyTeam)){p.state=3;p.gettingTeam=enemyTeam;p.getRemaining=float(p.getRemaining-dt);}}
                else {
                    if(teamAllowed(d,enemyTeam)){p.state=4;reset();if(!d.unableToChangeTeam)p.team=enemyTeam;p.enabled=true;}
                    // Original scoring pass follows gotControl even if its
                    // onlyTakeableByTeam guard returns without changing team.
                    for(const auto& player:players)if(player.alive&&player.team==enemyTeam&&closeTo(d,player))event.captureScorePlayers.push_back(player.id);
                }
            }else fail();
        }else lose(enemyTeam);
        event.team=p.team;event.teamChanged=before.team!=p.team;
        if(before.enabled!=p.enabled)event.binding=p.enabled?ConquestBindingChange::Enable:ConquestBindingChange::Disable;
        if(event.teamChanged||event.binding!=ConquestBindingChange::None||!event.captureScorePlayers.empty())out.push_back(std::move(event));
    }return out;
}
int ConquestState::flagCarriedBy(int id)const{
    for(size_t i=0;i<flags_.size();++i)if(flags_[i].location==CaptureFlagState::Location::Carried&&flags_[i].carrier==id)
        return catalog_.bases[i].team;
    return 0;
}
std::vector<std::pair<int,int>> ConquestState::advanceFlags(float dt,const std::vector<ConquestPlayer>& players){
    using Location=CaptureFlagState::Location;
    std::vector<std::pair<int,int>> captures;
    if(!playing()||flags_.empty())return captures;
    const auto& bases=catalog_.bases;
    auto near=[](const auto& p,simd::float3 position,float r){
        return p.alive&&(p.team==1||p.team==2)&&simd_length_squared(p.controlledPosition-position)<=r*r;
    };
    auto home=[&](size_t i){flags_[i]={};flags_[i].position=bases[i].position;};
    // Resolve lost carriers and friendly returns before either team's capture
    // check so the order of bases in the script cannot turn a return into a steal.
    for(size_t i=0;i<flags_.size();++i){
        auto& f=flags_[i];const auto& d=bases[i];
        if(f.location==Location::Carried){
            auto carrier=std::find_if(players.begin(),players.end(),[&](const auto& p){
                return p.alive&&p.id==f.carrier&&p.team==3-d.team;
            });
            if(carrier!=players.end()){f.position=carrier->controlledPosition;continue;}
            f.location=Location::Dropped;f.carrier=-1;f.remaining=d.returnSeconds;
        }
        if(f.location==Location::Dropped){
            f.remaining-=dt;
            if(f.remaining<=0||std::any_of(players.begin(),players.end(),[&](const auto& p){
                return p.team==d.team&&near(p,f.position,d.pickupRadius);
            }))home(i);
        }
    }
    for(size_t i=0;i<flags_.size();++i){
        auto& f=flags_[i];const auto& d=bases[i];
        if(f.location==Location::Carried)continue;
        for(const auto& p:players)if(p.team!=d.team&&near(p,f.position,d.pickupRadius)&&!flagCarriedBy(p.id)){
            f.location=Location::Carried;f.carrier=p.id;f.position=p.controlledPosition;
            break;
        }
    }
    for(size_t i=0;i<flags_.size();++i){
        const auto& f=flags_[i];if(f.location!=Location::Carried)continue;
        const int team=3-bases[i].team;
        for(size_t j=0;j<flags_.size();++j)if(bases[j].team==team&&flags_[j].location==Location::Home&&
                simd_length_squared(f.position-bases[j].position)<=bases[j].captureRadius*bases[j].captureRadius){
            captures.emplace_back(f.carrier,team);home(i);++captures_[team];
            break;
        }
    }
    return captures;
}
unsigned ConquestState::playerDied(int team,bool ai,bool network){
    if(catalog_.settings.captureTheFlag)return 0;
    demand(team==1||team==2,"Invalid Conquest death team");if(!playing())return 0;
    unsigned loss=ai||network?1:catalog_.settings.ticketLossPerDeath;
    unsigned deducted=std::min(uint32_t(tickets_[team]),loss);tickets_[team]-=int(deducted);return deducted;
}
void ConquestState::advanceTickets(float dt,double worldTime,const std::array<ConquestTeamAvailability,3>& availability){
    demand(std::isfinite(dt)&&dt>=0&&std::isfinite(worldTime),"Invalid Conquest ticket time");if(!playing())return;
    if(catalog_.settings.captureTheFlag){
        const auto& settings=catalog_.settings;
        if((settings.timeLimitSeconds&&worldTime>=settings.timeLimitSeconds)||
           (settings.scoreLimit&&unsigned(std::max(captures_[1],captures_[2]))>=settings.scoreLimit)){
            winner_=captures_[1]==captures_[2]?0:captures_[1]>captures_[2]?1:2;
            victory_=winner_?3:0;
        }
        return;
    }
    std::array<uint32_t,3> area={0,0,0};for(size_t i=0;i<points_.size();++i){const auto& p=points_[i];if(p.enabled&&(p.team==1||p.team==2))area[p.team]+=catalog_.points[i].areaValue[p.team];}
    // The original skips its player scan when BOTH teams have groups, leaving
    // both noAlive booleans true. Preserve that even for mod areaValue>100.
    const bool scanAlive=availability[1].groups==0||availability[2].groups==0;
    for(int t:{2,1}){
        const auto& a=availability[t];bool noAlive=scanAlive?!a.alive:true;
        bool noPotential=a.groups==0&&!a.canGetAnotherGroup;
        bool exhausted=a.groups==0&&(noAlive||noPotential);
        bool bleed=exhausted||int32_t(area[3-t])>=100;bleeding_[t]=bleed;
        if(!bleed){countdown_[t]=60.f/rate_[t];continue;}
        float decrement=noAlive||noPotential?dt:float(float(dt*float(int32_t(area[3-t])))/100.f);
        countdown_[t]=float(countdown_[t]-decrement);
        if(countdown_[t]<0){
            float period=60.f/(exhausted?endRate_:rate_[t]);
            float overdue=float(-countdown_[t]/period);
            demand(std::isfinite(overdue)&&overdue<2147483520.f,"Conquest loss conversion outside supported range");
            int amount=int(overdue)+1;tickets_[t]=std::max(0,tickets_[t]-std::min(tickets_[t],amount));
            countdown_[t]=std::fma(float(amount),period,countdown_[t]);
        }
    }
    int win=-1;if(tickets_[1]<1&&tickets_[2]<1)win=0;else if(tickets_[1]<1)win=2;else if(tickets_[2]<1)win=1;
    const auto& s=catalog_.settings;
    auto fraction=[&](int t){return float(float(tickets_[t])/initialTotal_[t]);};
    if(s.timeLimitSeconds&&double(s.timeLimitSeconds)<worldTime){
        if(s.forcedTimeLimitWinner)win=s.forcedTimeLimitWinner==1?2:1;
        else {float a=fraction(1),b=fraction(2);win=!(a<=b)?1:!(a>=b)?2:0;}
    }
    if(win!=-1){winner_=win;victory_=0;if(win){float difference=0,a=fraction(1),b=fraction(2);if(win==1&&a>b)difference=float(a-b);else if(win==2&&b>a)difference=float(b-a);victory_=difference<s.minorVictory?1:difference<s.majorVictory?2:3;}}
}
}
