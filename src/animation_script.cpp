// SPDX-License-Identifier: GPL-3.0-or-later
#include "animation_script.hpp"
#include "level_object_scripts.hpp"
#include "animation_script_syntax.hpp"
#include "binary.hpp"
#include "vehicle_turret.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <sstream>
namespace bf {
namespace {
float number(const std::string& s) {
    size_t n=0;float v=std::stof(s,&n);demand(n==s.size()&&std::isfinite(v),"Nonliteral animation number");return v;
}
bool replace(std::string& text,const std::string& old,const std::string& replacement) {
    // replaceSubString 0x3a6754: empty/equal operands fail, exact byte search,
    // replace all occurrences and resume after the inserted substring.
    if(text.empty()||old.empty()||replacement.empty()||old==replacement)return false;
    bool changed=false;size_t p=0;
    while((p=text.find(old,p))!=std::string::npos){text.replace(p,old.size(),replacement);p+=replacement.size();changed=true;}
    return changed;
}
int integerArgument(const std::string& arg){
    if(auto id=originalAnimationConsoleConstant(arg))return *id;
    if(auto channel=VehicleTurretInput::namedChannel(canonical(arg)))return int(*channel);
    size_t used=0;const auto value=std::stoi(arg,&used);
    demand(used==arg.size(),"Invalid animation integer");return value;
}
}
std::optional<int> originalAnimationConsoleConstant(const std::string& name){
    static const std::map<std::string,int> values={{"c_sststand",1},{"c_sstwalk",2},{"c_sstrun",3},{"c_sstjump",4},
        {"c_ssttocrouch",6},{"c_sstfromcrouch",7},{"c_sstcrouchmove",8},{"c_ssttocrawl",9},{"c_sststandup",10},
        {"c_sstcrawlmove",11},{"c_ssttoswim",12},{"c_sstswim",13},{"c_sstswimstand",14},{"c_sstfromswim",15},
        {"c_sstopenparachute",16},{"c_sstfallinghigh",17},{"c_sstparachuteland",18},{"c_sstkilled",21},{"c_sstclimbladder",23},
        {"c_asmislying",64},{"c_asmiscrouching",32},{"c_asmhideweapon",2},{"c_asmisswimming",8},
        {"c_asmisclimbing",16},{"c_asmlockfreelook",4},{"c_asmfacestate",0},{"c_asmweaponstate",1},
        {"c_asmplaylooping",1},{"c_asmlooping",1},{"c_asmplayonce",0}};
    const auto found=values.find(canonical(name));
    if(found==values.end())return {};return found->second;
}
void AnimationScriptBuilder::execute(const std::vector<std::string>& w,const std::string& where,
    const std::function<bool(const std::string&)>& clipExists){
    auto& out=profile;const auto key=canonical(w.at(0));
    auto addClip=[&](AnimationState& state,const std::string& path,float speed,bool loop,const std::string& where) {
        if(state.clips.size()==2)return;
        if(path.empty()||!clipExists(path)){out.missingClips.push_back(where+": "+path);return;}
        state.clips.push_back({path,speed,loop});
        // addAnimation 0x3a7680 reserves a null third-person slot only when the
        // FIRST successfully loaded filename contains the exact bytes "1p".
        if(state.clips.size()==1&&path.find("1p")!=std::string::npos){
            state.clips.push_back(state.clips.front());state.clips.front().present=false;
        }
    };
    if(auto error=animationScriptArgumentError(key,w.size());!error.empty()){
        out.diagnostics.push_back(where+": "+error);return;
    }
    auto count=[&](size_t n){demand(w.size()==n,"Unsupported animation command arguments");};
    if(key=="animationstatemachine.init"){
        count(1);demand(!initialized&&out.definitions.states.empty(),"Repeated animation initialization");
        initialized=true;active=-1;return;
    }
    if(key=="animationstatemachine.createstate"){
        count(2);demand(out.definitions.find(w[1])<0,"Duplicate animation state unsupported");
        AnimationState s;s.name=w[1];out.definitions.states.push_back(s);pending.emplace_back();active=int(pending.size()-1);return;
    }
    if(key=="animationstatemachine.setactivestate"){
        count(2);auto it=std::find_if(out.definitions.states.begin(),out.definitions.states.end(),[&](const auto& s){return s.name==w[1];});
        // Unlike findState, this setter scans exact string equality.
        if(it==out.definitions.states.end())out.diagnostics.push_back(where+": active state not found: "+w[1]);
        else active=int(it-out.definitions.states.begin());return;
    }
    if(key=="animationstatemachine.set3panimationspeed"||key=="animationstatemachine.set1panimationspeed"||key=="animationstatemachine.setanimationspeed"){
        count(key=="animationstatemachine.setanimationspeed"?4:3);
        float speed=0;
        if(w.size()==3){
            // Console wrapper 0x3b6a84 extracts into static storage.
            // num_get<float> 0x8026d0 leaves it intact on failbit.
            // This matters for retail's literal "--1.0" typo.
            std::istringstream value(w[2]);double parsed=0;
            if(value>>parsed){demand(std::isfinite(parsed)&&std::isfinite(float(parsed)),"Invalid animation speed");namedSpeedArgument[key]=float(parsed);}
            else out.diagnostics.push_back(where+": failed speed extraction retained "+std::to_string(namedSpeedArgument[key]));
            speed=namedSpeedArgument[key];
        }
        int id=out.definitions.find(w[1]);
        if(id<0){out.diagnostics.push_back(where+": speed state not found: "+w[1]);return;}
        auto& clips=out.definitions.states[id].clips;
        auto set=[&](size_t i,float speed){if(speed!=4711.f&&i<clips.size())clips[i].speed=speed;};
        if(w.size()==4){set(0,number(w[2]));set(1,number(w[3]));}
        else set(key=="animationstatemachine.set1panimationspeed"?1:0,speed);
        return;
    }
    demand(active>=0,"Animation mutation without active state");
    if(key=="animationstatemachine.copystate2"||key=="animationstatemachine.copystate"){
        count(key=="animationstatemachine.copystate2"?3:7);
        const auto original=out.definitions.states.at(active);auto copy=original;auto p=pending.at(active);
        if(!replace(copy.name,w[2],w[1])||out.definitions.find(copy.name)>=0){out.omittedCopies.push_back(where+": "+original.name+" -> "+w[1]);return;}
        for(auto& n:p.transitions)replace(n,w[2],w[1]);
        for(auto& n:p.idles)replace(n,w[2],w[1]);
        for(auto* n:{&p.returns,&p.done,&copy.faceState,&copy.weaponState})replace(*n,w[2],w[1]);
        // copyStateData copies random lists without name replacement.
        copy.clips.clear();
        for(size_t i=0;i<original.clips.size()&&i<2;++i){
            const bool firstPerson=i==1||(original.clips.size()==1&&canonical(copy.name).rfind("ub_",0)!=0);
            const auto& c=original.clips[i];std::string clip=c.present?c.path:std::string{};
            const auto replacement=w.size()==3?w[1]:w[firstPerson?5:3];
            const float speed=w.size()==3?(firstPerson?(original.clips.size()>1?original.clips[1].speed:0.f):original.clips[0].speed):number(w[firstPerson?6:4]);
            replace(clip,w[2],replacement);addClip(copy,clip,speed,c.loop,where);
        }
        if(copy.clips.empty()&&!original.clips.empty()){out.omittedCopies.push_back(where+": missing clips for "+copy.name);return;}
        out.definitions.states.push_back(std::move(copy));pending.push_back(std::move(p));
        // Original restores the source state, not the new clone.
        return;
    }
    auto& s=out.definitions.states.at(active);auto& p=pending.at(active);
    if(key=="animationstatemachine.addanimation"){
        count(4);const auto mode=originalAnimationConsoleConstant(w[3]);
        const float loop=mode?float(*mode):number(w[3]);
        demand(loop==0||loop==1,"Invalid animation loop");addClip(s,w[1],number(w[2]),loop!=0,where);
    }else if(key=="animationstatemachine.setsoundtrigger"){count(2);s.sound=integerArgument(w[1]);}
    else if(key=="animationstatemachine.setflag"){
        count(2);s.flags|=uint32_t(integerArgument(w[1]));
    }else if(key=="animationstatemachine.setotherstate"){
        count(3);const int layer=integerArgument(w[1]);
        demand(layer==0||layer==1,"Unsupported other animation state");
        (layer==0?s.faceState:s.weaponState)=w[2];
    }else if(key=="animationstatemachine.setspeed"){count(4);s.movement={number(w[1]),number(w[2]),number(w[3])};}
    else if(key=="animationstatemachine.setmorphfactor"){count(2);s.morph=number(w[1]);}
    else if(key=="animationstatemachine.addtransitionone"){
        count(5);s.transitions.push_back({{{unsigned(integerArgument(w[1])),number(w[2]),number(w[3])}},-1});p.transitions.push_back(w[4]);
    }else if(key=="animationstatemachine.addtolatesttransition"){
        count(4);demand(!s.transitions.empty()&&s.transitions.back().conditions.size()==1,"Invalid second animation condition");
        s.transitions.back().conditions.push_back({unsigned(integerArgument(w[1])),number(w[2]),number(w[3])});
    }else if(key=="animationstatemachine.addtransitionwhendone"){count(2);p.done=w[1];}
    else if(key=="animationstatemachine.returntostate"){count(2);p.returns=w[1];}
    else if(key=="animationstatemachine.addidle"){count(2);p.idles.push_back(w[1]);}
    else if(key=="animationstatemachine.clearallidles"){count(1);p.idles.clear();}
    else if(key=="animationstatemachine.addrandomtransition"){count(2);p.random.push_back(w[1]);}
    else if(key=="animationstatemachine.addtransitionitem"){count(1);s.itemTransition=true;}
    else if(key=="animationstatemachine.resetskeleton"){count(1);s.resetSkeleton=true;}
    else if(key=="animationstatemachine.setuserandomstarttime"||key=="animationstatemachine.setuserrandomstarttime"){
        count(2);const auto value=canonical(w[1]);
        demand(value=="true"||value=="false"||value=="1"||value=="0","Nonliteral random start");
        s.randomizeLoop=value=="true"||value=="1";
    }else if(key=="animationstatemachine.addspeakconnectionsymbol"){
        count(2);demand(!w[1].empty()&&uint8_t(w[1][0])<128,"Unsupported speech symbol");
        out.speechConnections[uint8_t(w[1][0])]=int(out.definitions.states.size()-1);
    }else if(key.rfind("animationstatemachine.setcamerashake",0)==0){
        demand(w.size()==3||w.size()==4,"Unsupported camera shake arguments");
        int stage=int(number(w[1]));demand(number(w[1])==stage&&stage>=0&&stage<2,"Unsupported camera shake stage");
        auto property=key.substr(std::string("animationstatemachine.setcamerashake").size());
        static const std::set<std::string> axes={"pitch","yaw","roll","updown","leftright","inout"},scalars={"fadein","fadeout","minfactor","timetoshake"};
        demand((axes.count(property)&&w.size()==4)||(scalars.count(property)&&w.size()==3),"Unsupported camera shake property");
        std::vector<float> values;for(size_t n=2;n<w.size();++n)values.push_back(animationCameraShakeValue(w[n]));
        s.cameraShake[stage][property]=std::move(values);++out.visualCommands;
    }else throw std::runtime_error("Unsupported animation command: "+w[0]);
}

AnimationScriptProfile AnimationScriptBuilder::finish(){
    demand(initialized,"Animation script lacks initialization");
    auto& out=profile;
    // Index once, before resolving edges. Validate the completed script
    // below, then share that same index across all animation instances.
    out.definitions.indexNames();
    auto resolve=[&](const std::string& name,const std::string& owner){
        if(name=="_POSE_")return 65535;int id=out.definitions.find(name);
        if(id<0&&!name.empty())out.unresolvedReferences.push_back(owner+": "+name);return id;
    };
    for(size_t i=0;i<pending.size();++i){
        auto& s=out.definitions.states[i];const auto& p=pending[i];
        if(!p.returns.empty()&&!s.itemTransition){s.returnState=resolve(p.returns,s.name);if(s.returnState<0)s.returnState=-2;}
        if(!p.done.empty()){s.doneState=resolve(p.done,s.name);if(s.doneState<0)s.doneState=-2;}
        for(size_t n=0;n<p.transitions.size();++n)s.transitions[n].target=resolve(p.transitions[n],s.name);
        for(const auto& n:p.idles){int id=out.definitions.find(n);if(id>=0)s.idleStates.push_back(id);else out.unresolvedReferences.push_back(s.name+": "+n);}
        for(const auto& n:p.random){int id=out.definitions.find(n);s.randomStates.push_back(id);if(id<0)out.unresolvedReferences.push_back(s.name+": "+n);}
    }
    // A two-way posture change may reuse one crouch-to-prone clip. If
    // both directions play it forward, the torso goes down a second time
    // while the legs stand up. Follow the actual reverse lower-body clock
    // only for that contradictory pair of third-person declarations.
    auto bodyClip=[&](const std::string& name)->const AnimationClip*{
        const int id=out.definitions.find(name);
        if(id<0)return nullptr;
        auto& clips=out.definitions.states[id].clips;
        return clips.empty()||!clips[0].present?nullptr:&clips[0];
    };
    for(auto& state:out.definitions.states){
        if(state.clips.empty()||!state.clips[0].present)continue;
        auto& body=state.clips[0];
        const auto name=canonical(state.name);
        for(const std::string action:{"lietostand","lietocrouch"}){
            auto prefix="ub_"+action;
            if(name.rfind(prefix,0)!=0||body.loop||body.speed<=0)continue;
            const auto* down=bodyClip("Ub_CrouchToLie"+state.name.substr(prefix.size()));
            const auto* up=bodyClip("Lb_"+action);
            if(up&&!up->loop&&up->speed<0&&down&&!down->loop&&down->speed>0&&
               canonical(down->path)==canonical(body.path))body.speed=up->speed;
        }
        // First-person-only idle variations otherwise leave a freshly
        // visible third-person skeleton in its bind pose. Use the pose
        // that owns the idle, retaining its timing and completion rules.
        if(name.rfind("ub_standaim",0)!=0&&name.rfind("ub_lie",0)!=0&&name.rfind("ub_crouch",0)!=0)continue;
        for(int idle:state.idleStates){
            if(idle<0)continue;
            auto& slots=out.definitions.states.at(idle).clips;
            if(slots.size()==2&&!slots[0].present&&slots[1].present){
                slots[0].path=body.path;
                slots[0].present=true;
            }
        }
    }
    out.definitions.validate();return std::move(out);
}
static void readAnimationScript(AnimationScriptBuilder& builder,
    const std::function<std::optional<std::string>(const std::string&)>& read,
    const std::function<bool(const std::string&)>& clipExists,const std::string& root) {
    auto& out=builder.profile;std::set<std::string> stack;
    std::function<void(const std::string&,const std::vector<std::string>&)> visit;
    visit=[&](const std::string& path,const std::vector<std::string>& args) {
        demand(stack.size()<32&&stack.insert(path).second,"Recursive animation script");
        auto source=read(path);
        if(!source){out.absentModHooks.push_back(path);stack.erase(path);return;}
        if(std::find(out.scripts.begin(),out.scripts.end(),path)==out.scripts.end())out.scripts.push_back(path);
        std::istringstream lines(*source);std::string line;bool block=false;size_t lineNumber=0;
        while(std::getline(lines,line)) {
            ++lineNumber;const auto where=path+":"+std::to_string(lineNumber);
            try {
                std::istringstream tokens(line);std::vector<std::string>w;std::string word;while(tokens>>word)w.push_back(word);
                if(w.empty())continue;auto key=canonical(w[0]);
                if(key=="beginrem"){block=true;continue;}if(key=="endrem"){block=false;continue;}
                if(block||key=="rem"||key.rfind("rem***",0)==0)continue;
                const auto separator=animationScriptSeparator(w);
                if(separator!=AnimationScriptSeparator::None){
                    if(separator==AnimationScriptSeparator::WrongSyntax)
                        out.diagnostics.push_back(where+": Wrong syntax! (dash separator)");
                    if(separator==AnimationScriptSeparator::UnknownNumericMethod)
                        out.diagnostics.push_back(where+": Unknown object or method!");
                    if(separator==AnimationScriptSeparator::WrongHeading)
                        out.diagnostics.push_back(where+": Wrong syntax! (asterisk heading)");
                    continue;
                }
                for(auto& token:w)if(token.rfind("v_arg",0)==0){
                    demand(token.size()==6&&token[5]>='1'&&token[5]<='8',"Unsupported animation argument");
                    size_t n=size_t(token[5]-'1');token=n<args.size()?args[n]:std::string{};
                }
                if(key=="run"||key=="include"){
                    demand(w.size()>=2&&w.size()<=10&&!w[1].empty(),"Invalid animation include");
                    auto child=std::filesystem::path(path).parent_path()/w[1];if(!child.has_extension())child+=".con";
                    visit(canonical(child.lexically_normal().generic_string()),{w.begin()+2,w.end()});continue;
                }
                builder.execute(w,where,clipExists);
            }catch(const std::exception& e){throw std::runtime_error(where+": "+e.what());}
        }
        demand(!block,"Unclosed animation comment");stack.erase(path);
    };
    visit(canonical(root),{});
}
AnimationScriptProfile loadAnimationScript(
    const std::function<std::optional<std::string>(const std::string&)>& read,
    const std::function<bool(const std::string&)>& clipExists,const std::string& root) {
    AnimationScriptBuilder builder;
    readAnimationScript(builder,read,clipExists,root);
    return builder.finish();
}
AnimationScriptProfile loadArmedAnimations(Vfs& v,const std::string& modeScript){
    AnimationScriptBuilder builder;
    auto read=[&](const std::string& path)->std::optional<std::string>{
        if(!v.contains(path))return {};return v.text(path);
    };
    auto exists=[&](const std::string& path){return v.contains(path);};
    readAnimationScript(builder,read,exists,"animations/animationstates.con");
    // Mode scripts can add states, clips and transitions of their own. Append
    // only the executed commands, before resolving edges and freezing the index.
    const auto& prefix=v.levelPrefix();
    if(!prefix.empty()&&!modeScript.empty()){
        AiStartupConsole console(read,[&](const AiStartupCommand& command){
            const auto key=canonical(command.name);
            std::vector<std::string> words{key};
            words.insert(words.end(),command.args.begin(),command.args.end());
            if(key=="animationstatemachine.addanimation"&&words.size()>1&&!words[1].empty())
                words[1]=resolveLevelFile(v,prefix,words[1]);
            const auto where=command.source.file+":"+std::to_string(command.source.line);
            try{builder.execute(words,where,exists);}
            catch(const std::exception& e){throw std::runtime_error(where+": "+e.what());}
            return AiStartupCommandResult{AiStartupCommandStatus::Applied,{}};
        });
        console.relativePaths=true;
        console.readProperty=[&](const std::string& name){return v.levelScriptMode.readProperty(name);};
        console.constant=[](const std::string& name)->std::optional<std::string>{
            if(auto v=originalAnimationConsoleConstant(name))return std::to_string(*v);
            return originalAiStartupConstant(name);
        };
        console.retainExternalConstantNames=true;
        console.projectCommand=[](const std::string& key){return key.rfind("animationstatemachine.",0)==0;};
        runLevelObjectScripts(v,prefix,console);
        runLevelStaticObjects(v,prefix,console);
        const auto mode=originalArchivePath(prefix+"/"+modeScript);
        if(v.contains(mode))console.run({mode,{"host"}});
    }
    return builder.finish();
}
}
