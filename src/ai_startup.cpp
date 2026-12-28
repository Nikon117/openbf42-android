// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_startup.hpp"
#include "vehicle_turret.hpp"
#include "console_arguments.hpp"
#include "binary.hpp"
#include <algorithm>
#include <cctype>
#include <sstream>
namespace bf {
namespace {
std::string lower(std::string s){for(char& c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}
bool aiPath(const std::string& p){return p.find("/ai/")!=std::string::npos||p.find("\\ai\\")!=std::string::npos;}
template<class T>void required(const T& p){demand(bool(p),"Missing original AI startup provider");}
}
std::vector<std::string> originalConsoleArguments(const std::string& text){
    std::vector<std::string> out;size_t i=0;
    while(i<text.size()){
        while(i<text.size()&&(text[i]==' '||text[i]=='\t'))++i;if(i==text.size())break;
        // Each invocation receives one console line. A missing closing
        // quote consumes the rest of this argument, never the next command.
        bool quoted=false;std::string word;
        while(i<text.size()) {char c=text[i++];if(c=='"'){if(quoted)break;quoted=true;}
            else if(!quoted&&(c==' '||c=='\t'))break;else word+=c;}
        out.push_back(std::move(word));
    }return out;
}
std::optional<std::string> originalAiStartupConstant(const std::string& name){
    // io::Module::init0x2a50e8..0x2a5104 -> addConstantFloatHelper. The
    // original float is -1.0 (0x8efecc), formatted by a default stringstream.
    // OldConsole constant lookup uses NoCaseStringCompare.
    // ObjTemplBFModule::init 0xf4c08..0xf4d2c registers these names.
    // SittingSoldier and SeatHalfBodySoldier (without Show) are not aliases.
    static const std::map<std::string,std::string> values{
        // ObjTemplBFModule::init0xf46c0..0xf4704, integer helper0xf409c.
        {"c_true","1"},{"c_false","0"},
        // ObjTemplVehicleModule::init0x42d3c registers these six integer flags.
        {"c_etplane","1"},{"c_etcar","2"},{"c_ettank","6"},{"c_etship","9"},{"c_etrocket","17"},{"c_ettorpedo","25"},
        // Physics module 0x34314..0x343fc registers the authored grip byte before spring occupancy is applied.
        {"c_pgfnogrip","0"},{"c_pgfcontactgrip","1"},{"c_pgfrollgrip","2"},{"c_pgfenginegrip","4"},
        {"c_pgfrollgripwhenoccupied","8"},{"c_pgfdummygrip","32"},{"c_pgfenginedummygrip","36"},
        {"c_nighostalways","-1"},
        {"c_seatshowhalfbodysoldier","1"},{"c_seatshowfullbodysoldier","2"},
        {"c_seatshowheadofsoldier","4"},{"c_seatshowstandingsoldier","16"},{"c_seatisoutside","8"},
        {"c_cglandscape","1"},{"c_cgstaticobjects","2"},{"c_cgladders","4"},{"c_cgprojectiles","8"}};
    const auto key=lower(name);
    if(key.rfind("c_pi",0)==0)if(auto id=VehicleTurretInput::namedChannel(key))return std::to_string(*id);
    const auto i=values.find(key);return i==values.end()?std::nullopt:std::optional<std::string>{i->second};
}
void originalAiConfigureMode(bool single,int mode,int side,const AiStartupModeProviders& p){
    required(p.setModeScript);required(p.setGameMode);
    if(single||mode==4){required(p.run);p.run({"Bf1942/Game/AIDefault.con"});p.run({"Bf1942/Game/AIBehaviours.con"});}
    if(single){p.setGameMode(2);p.setModeScript(side==1?"SinglePlayerAxis.con":"SinglePlayerAllied.con");return;}
    const char* script=nullptr;switch(mode){case 1:script="ctf.con";break;case 2:script="conquest.con";break;case 3:script="tdm.con";break;case 4:script="coop.con";break;case 5:script="ObjectiveMode.con";break;default:demand(false,"Original Setup game type is not defined");}
    p.setModeScript(script);p.setGameMode(mode);
}
std::vector<std::string> originalAiObjectConOrder(const std::string& prefix,const std::vector<AiObjectConEntry>& input,bool ai){
    std::map<std::string,std::string> ordered;
    for(const auto& item:input)if(item.isFile&&item.relativeName.find(".con")!=std::string::npos){
        const auto name=lower(item.relativeName);if(!ai&&aiPath(name))continue;
        const auto path=prefix+name;ordered.emplace(lower(path),path);
    }
    std::vector<std::string> result;for(const auto& x:ordered)result.push_back(x.second);return result;
}
void originalAiRunObjectDeclarations(const std::vector<std::string>& ordered,const std::function<bool()>& get,const std::function<void(bool)>& set,const std::function<void(const AiStartupInvocation&)>& run){
    required(run);for(const auto& path:ordered){bool restore=false;if(aiPath(path)){required(get);restore=get();if(restore){required(set);set(false);}}
        run({path});if(restore)set(true);}
}
AiStartupConsole::AiStartupConsole(Reader r,Dispatcher d):read_(std::move(r)),dispatch_(std::move(d)){required(read_);required(dispatch_);}
std::string AiStartupConsole::resolveRunPath(const std::string& name,bool relative,const std::string& working,bool included){
    std::string path=name;if(path.find('.')==std::string::npos)path+=included?".inc":".con";
    if(relative&&!path.empty()){
        if(path.front()!='/'&&path.front()!='\\')path=working+path;
        else if(included||(path.find("Settings/")==std::string::npos&&path.find("save/")==std::string::npos))path.erase(path.begin());
    }
    std::replace(path.begin(),path.end(),'\\','/');return path;
}
std::string AiStartupConsole::substitute(const std::string& word,bool retainExternal)const{
    const auto key=lower(word);
    if(key.substr(0,2)=="v_"){
        for(auto i=scopes_.rbegin();i!=scopes_.rend();++i){const auto found=i->variables.find(key);if(found!=i->variables.end())return found->second;}
        throw OriginalConsoleError("Unknown variable "+word+"!");
    }
    for(auto i=scopes_.rbegin();i!=scopes_.rend();++i){const auto found=i->constants.find(key);if(found!=i->constants.end())return found->second;}
    if(retainExternal&&key.rfind("c_",0)==0)return word;
    if(constant)if(const auto value=constant(word))return *value;
    if(key.substr(0,2)=="c_"){
        if(knownMissingConstant&&knownMissingConstant(word))throw OriginalConsoleError("Unknown constant "+word+"!");
        throw std::runtime_error("Unrecovered original console constant "+word);
    }
    return word;
}
bool AiStartupConsole::expression(const std::vector<std::string>& a)const{
    if(a.size()==1&&(a[0]=="1"||a[0]=="0"))return a[0]=="1";
    demand(a.size()==3,"Unsupported console expression (expected a boolean or comparison)");
    if(a[0].empty()||a[2].empty())throw OriginalConsoleError("Error: Syntax error in expression!");
    if(a[1]=="="||a[1]=="=="||a[1]=="equals")return a[0]==a[2];
    if(a[1]=="!="||a[1]=="notEquals")return a[0]!=a[2];
    throw std::runtime_error("Unsupported console boolean operator "+a[1]);
}
bool AiStartupConsole::setVariable(const std::string& key,const std::string& value){
    for(auto i=scopes_.rbegin();i!=scopes_.rend();++i){
        auto found=i->variables.find(key);
        if(found!=i->variables.end()){found->second=value;return true;}
    }
    return false;
}
bool AiStartupConsole::run(const AiStartupInvocation& invocation){return executeFile(invocation,false);}
bool AiStartupConsole::include(const AiStartupInvocation& invocation){return executeFile(invocation,true);}
// Most files never need this check. Some authored scripts use annotated
// conditions with end-of-line rem text. Retry their nested branches only
// if the entire file has locally paired blocks. Other files can depend on
// the retail skipped-branch counter, including deliberately unpaired chains.
struct AiStartupConsole::SourceConditions {
    const std::string& text;
    std::optional<bool> checked;
    bool annotatedBlocks(){
        if(checked)return *checked;
        checked=false;
        unsigned comments=0;
        bool annotated=false;
        std::vector<bool> hadElse;
        std::istringstream input(text);
        for(std::string raw;std::getline(input,raw);){
            std::istringstream tokens(raw);
            std::string command;tokens>>command;command=lower(command);
            if(command=="beginrem"){++comments;continue;}
            if(command=="endrem"){if(!comments)return false;--comments;continue;}
            if(comments)continue;
            if(command=="if")hadElse.push_back(false);
            else if(command=="elseif"||command=="else"){
                if(hadElse.empty()||hadElse.back())return false;
                if(command=="else")hadElse.back()=true;
            }else if(command=="endif"){
                if(hadElse.empty())return false;
                hadElse.pop_back();
            }else continue;
            const auto terms=originalConsoleArguments(raw);
            const size_t end=command=="if"||command=="elseif"?4:1;
            annotated|=terms.size()>end&&lower(terms[end])=="rem";
        }
        checked=annotated&&!comments&&hadElse.empty();
        return *checked;
    }
};
void AiStartupConsole::executeLine(AiStartupSource source,const std::string& text){line(std::move(source),text);}
size_t AiStartupConsole::pushSourceScope(){
    demand(scopes_.size()<10,"Native guard: original console depth9 exceeded");
    const auto depth=scopes_.size();scopes_.emplace_back();return depth;
}
void AiStartupConsole::popSourceScope(size_t depth){
    demand(depth>0&&depth<scopes_.size(),"Invalid native console source-scope unwind");scopes_.resize(depth);
}
bool AiStartupConsole::executeFile(const AiStartupInvocation& invocation,bool included){
    // Includes deliberately share a variable scope. Bound the native file
    // stack separately so a recursive include cannot overflow that stack.
    // Sequential includes (also with different arguments) stay independent.
    if(fileDepth_>=64){
        diagnostics.push_back({{invocation.file,0},"Console file nesting limit reached: "+invocation.file,false});
        return false;
    }
    struct Depth {unsigned& count;~Depth(){--count;}} depthGuard{fileDepth_};
    ++fileDepth_;
    auto path=resolveRunPath(invocation.file,relativePaths,workingPath,included);auto content=read_(path);
    if(!content){
        // Try the original lookup first. A dot in a parent path (including
        // ../) prevents the original constructor appending a default suffix.
        const auto slash=path.find_last_of('/');
        if(slash!=std::string::npos&&path.find('.',slash+1)==std::string::npos){
            auto withExtension=path+(included?".inc":".con");
            if(auto fallback=read_(withExtension)){path=std::move(withExtension);content=std::move(fallback);}
        }
    }
    if(!content){diagnostics.push_back({{path,0},"Could not open file: "+path,true});return false;}
    opened.push_back({path,invocation.args});
    if(sourceOpened)sourceOpened(path,*content,included);
    if(content->empty())return true;
    const auto depth=included?scopes_.size():pushSourceScope();const auto oldPath=workingPath;
    if(relativePaths){auto pos=path.find_last_of('/');workingPath=pos==std::string::npos?std::string():path.substr(0,pos+1);}
    auto& vars=scopes_.back().variables;unsigned count=0;
    // addVariable assigns an existing entry before returning false (2926e4..2926f4).
    // An include therefore updates these names in its caller, including empty arguments.
    for(size_t n=0;n<invocation.args.size();++n){
        vars["v_arg"+std::to_string(n+1)]=invocation.args[n];
        if(!invocation.args[n].empty())count=unsigned(n+1);
    }
    vars["v_noarg"]=std::to_string(count);vars["v_result"]="";
    // OldConsole hashes the complete file first, then constructs the command
    // string from a NUL-terminated buffer (run 0x29bc24, include 0x29c564).
    if(const auto end=content->find('\0');end!=std::string::npos)content->resize(end);
    SourceConditions conditions{*content,{}};
    std::istringstream lines(*content);std::string text;size_t number=0;
    while(std::getline(lines,text)){++number;if(!text.empty()&&text.back()=='\r')text.pop_back();line({path,number},text,&conditions);}
    if(!included)popSourceScope(depth);workingPath=oldPath;return true;
}
void AiStartupConsole::line(AiStartupSource source,const std::string& text,SourceConditions* conditions){
    bool structural=false,enteringIf=false,testingElseIf=false;
    auto rejectCondition=[&](){
        // An unresolved condition must not fall through into either
        // alternative or consume the rest of this object's declarations.
        if(testingElseIf&&scopes_.size()>1&&scopes_.back().condition)scopes_.pop_back();
        else if(!enteringIf)return false;
        scopes_.back().rejectedIf=1;
        return true;
    };
    try{
        // rem's remainder is never parsed as quoted arguments.
        std::istringstream head(text);std::string command;head>>command;const auto name=lower(command);
        if(name.empty()||scopes_.back().returned)return;
        if(auto alias=aliases.find(name);alias!=aliases.end()){
            if(expandingAlias_){
                expandingAlias_=false;
                throw OriginalConsoleError("Alias Error: Max alias depth has been reached!");
            }
            std::string expanded=alias->second;
            // handleCommand copies the raw tail, including its quoting, before
            // it recursively dispatches the expanded line. The limit is bytes.
            const auto end=text.find(command)+command.size();
            if(end<text.size())expanded+=" "+text.substr(end+1,256);
            expandingAlias_=true;
            line(std::move(source),expanded,conditions);
            expandingAlias_=false;
            return;
        }
        structural=name=="if"||name=="elseif"||name=="else"||name=="endif"||name=="while"||name=="endwhile"||name=="include"||name=="beginnoexecution"||name=="endnoexecution";
        if(name=="rem")return;
        auto& current=scopes_.back();
        if(name=="beginrem"){
            if(current.remDepth==10)throw OriginalConsoleError("\"beginRem\" max depth has been reached!");
            ++current.remDepth;
            return;
        }
        if(name=="endrem"){
            if(current.remDepth==0)throw OriginalConsoleError("Can not have a \"endRem\" without a \"beginRem\"!");
            --current.remDepth;
            return;
        }
        if(current.remDepth)return;
        if(current.rejectedIf){
            if(name=="if")++current.rejectedIf;
            if(name=="endif")--current.rejectedIf;
            return;
        }
        // Preserve the original skipped nested-if counter, including its
        // decrement for nested else/elseIf tokens (not a cleaned-up parser).
        if(current.condition&&!current.execute){
            if(name=="if"){++current.skippedIf;return;}
            if(name!="else"&&name!="elseif"&&name!="endif")return;
            if(current.skippedIf){
                if(name=="endif"||!conditions||!conditions->annotatedBlocks())--current.skippedIf;
                return;
            }
        }
        const bool internal=structural||name=="run"||name=="const"||name=="var"||name=="echo"||name=="return"||
            name=="alias"||name=="unalias"||name=="listalias"||name=="console.userelativepaths"||name.substr(0,2)=="v_";
        const bool excluded=!internal&&projectCommand&&!projectCommand(name);
        if(excluded&&text.find("->")==std::string::npos)return;
        enteringIf=name=="if";testingElseIf=name=="elseif";
        std::vector<std::string> words;
        // An otherwise complete icon token sometimes lacks its last quote.
        // Admit only a single closed-by-EOL texture path, never another
        // command, a redirect, or a general string with broken quoting.
        const auto quote=text.find('"');
        if(quote!=std::string::npos&&name.rfind("objecttemplate.",0)==0&&name.size()>=4&&
           name.compare(name.size()-4,4,"icon")==0&&text.find_first_of(" \t\"",quote+1)==std::string::npos&&
           text.find("->")==std::string::npos&&text.size()>=quote+6&&
           text.find_first_not_of(" \t",text.find(command)+command.size())==quote&&
           (lower(text.substr(text.size()-4))==".tga"||lower(text.substr(text.size()-4))==".dds")){
            words=originalConsoleArguments(text+'"');
            diagnostics.push_back({source,"Recovered missing end quote on texture path: "+text.substr(quote+1),true});
        }else words=originalConsoleArguments(text);
        words.erase(words.begin());
        // Never trim quoted command data or a comparison whose operand is
        // the literal "rem". Only a complete condition can have a tail.
        if(name=="if"||name=="elseif"||name=="else"||name=="endif"){
            const size_t n=name=="if"||name=="elseif"?3:0;
            if(words.size()>n&&lower(words[n])=="rem"){
                diagnostics.push_back({source,"Recovered trailing rem on "+command,true});
                words.resize(n);
            }
        }
        const auto arrow=std::find(words.begin(),words.end(),"->");
        if(excluded&&arrow==words.end())return;
        std::optional<std::string> target;
        if(arrow!=words.end()){
            if(arrow+1==words.end())throw OriginalConsoleError("A variable is required after \"->\"!");
            if(arrow+2!=words.end())throw OriginalConsoleError("There can only be one variable after \"->\"!");
            target=lower(arrow[1]);
            if(target->rfind("v_",0)!=0)throw OriginalConsoleError("The variable after \"->\" must begin with \"v_\"!");
            words.erase(arrow,words.end());
            if(name!="echo"&&name!="utils.expr"&&!words.empty())throw std::runtime_error("Unrecovered redirected console output for "+command);
        }
        if(name=="const"||name=="var"){
            // getArgs rejects quotes anywhere in its exempt declaration name.
            size_t pos=text.find(command)+command.size();
            while(pos<text.size()&&(text[pos]==' '||text[pos]=='\t'))++pos;
            while(pos<text.size()&&text[pos]!=' '&&text[pos]!='\t'){
                if(text[pos++]=='"')throw OriginalConsoleError("'\"' not allowed in arg 0!");
            }
        }
        // getArgs 0x29282c exempts the first declaration argument; RHS remains
        // normally expanded, including a quoted constant or variable token.
        if((name=="if"||name=="elseif"||name=="utils.expr")&&words.size()==2&&words[1].size()>2&&
            (words[1].rfind("==",0)==0||words[1].rfind("!=",0)==0)){
            words.push_back(words[1].substr(2));words[1].resize(2);
        }
        const bool roleTest=(name=="if"||name=="elseif")&&words.size()==3&&
            lower(words[0])=="v_arg1"&&(words[2]=="host"||words[2]=="client");
        for(size_t i=name=="const"||name=="var"?1:0;i<words.size();++i)words[i]=substitute(words[i],retainExternalConstantNames&&!internal&&!target);
        if(roleTest&&words[0].empty()){
            // Some retail patch RFAs add host/client guards below old
            // zero-argument runners. Recover only a role comparison from
            // the nearest explicit caller. Other arguments, empty values,
            // ordinary variable queries and the native v_noarg stay local.
            for(auto scope=scopes_.rbegin();scope!=scopes_.rend();++scope){
                const auto it=scope->variables.find("v_arg1");
                if(it==scope->variables.end()||it->second.empty())continue;
                if(it->second=="host"||it->second=="client")words[0]=it->second;
                break;
            }
            // Standalone ObjectTemplate scripts have no enclosing mode runner.
            // Resolve only role guards, without changing the argument list.
            if(words[0].empty()&&readProperty&&lower(source.file).rfind("objects/",0)==0){
                if(auto mode=readProperty("game.gamemode")){
                    if(*mode=="GMClient")words[0]="client";
                    else if(*mode=="GMSingle"||*mode=="GMServer"||*mode=="GMClientServer")words[0]="host";
                }
            }
        }
        if(name=="echo"||target){
            std::string output;
            if(name=="echo"){
                for(const auto& word:words)output+=word;
            }else if(name=="utils.expr")output=expression(words)?"1":"0";
            else{
                const auto value=readProperty?readProperty(name):std::nullopt;
                if(!value){
                    // Win32 OldConsole (0x59d950, 0x59f1c6) splits only at
                    // the first dot. There is no server object and controlMap
                    // exposes methods, never nested map/button properties.
                    // A rejected query leaves its destination unchanged.
                    if(name.rfind("server.",0)==0||
                       (name.rfind("controlmap.",0)==0&&name.find('.',11)!=std::string::npos))
                        throw OriginalConsoleError("Unknown object or method: "+command);
                    // Registered as void(bool), not a reversible property.
                    if(name=="game.setenvironmentmapping")
                        throw OriginalConsoleError("Too few arguments for "+command+" (expected one boolean)");
                    throw std::runtime_error("No result provider for redirected console property "+command);
                }
                output=*value;
            }
            if(target&&!setVariable(*target,output))current.variables.emplace(*target,std::move(output));
            return;
        }
        if(name=="var"){
            if(words.size()!=1&&(words.size()!=3||words[1]!="="))throw OriginalConsoleError("Invalid variable declaration");
            const auto key=lower(words[0]);
            if(key.rfind("v_",0)!=0)throw OriginalConsoleError("The variable name must begin with \"v_\"!");
            const auto assigned=current.variables.insert_or_assign(key,words.size()==3?words[2]:std::string{});
            if(!assigned.second)throw OriginalConsoleError("Variable redefinition \""+words[0]+"\"!");
            return;
        }
        if(name.rfind("v_",0)==0){
            if(words.empty()){(void)substitute(name);return;}
            if(words.size()!=2||words[0]!="=")throw OriginalConsoleError("Wrong syntax!");
            if(!setVariable(name,words[1]))throw OriginalConsoleError("Unknown variable "+command+"!");
            return;
        }
        if(name=="alias"){
            if(words.size()==1)return; // Console text query, no script-state change.
            if(words.size()!=2)throw OriginalConsoleError("Wrong syntax!: most have 2 arg.");
            auto key=lower(words.front());
            const bool allowed=std::all_of(key.begin(),key.end(),[](char c){
                return (c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_';
            });
            if(!allowed||key=="run"||key=="include"||key=="alias"||key=="unalias"||key=="listalias"||key=="exit"||key=="quit"){
                if(key=="quit")key="exit";
                if(key=="listalias")key="unalias";
                throw OriginalConsoleError("Wrong syntax!: \""+key+"\" not allowed as alias.");
            }
            aliases.emplace(std::move(key),words[1]);
            return;
        }
        if(name=="unalias"){
            if(words.size()!=1)throw OriginalConsoleError("Wrong syntax!: most have 1 arg.");
            aliases.erase(lower(words.front()));return;
        }
        if(name=="listalias"){
            if(!words.empty())throw OriginalConsoleError("Wrong syntax!");
            return;
        }
        if(name=="const"){
            if(words.size()!=3||words[1]!="=")throw OriginalConsoleError("\"const\" syntax: (constName = value)!");
            const auto key=lower(words[0]);
            if(key.substr(0,2)!="c_")throw OriginalConsoleError("The constant name must begin with \"c_\"!");
            if((scopes_.size()==1&&constant&&constant(words[0]))||!current.constants.emplace(key,words[2]).second)
                throw OriginalConsoleError("Constant redefinition \""+words[0]+"\"!");
            return;
        }
        if(name=="if"){
            const bool yes=expression(words);demand(scopes_.size()<10,"Native guard: original console depth9 exceeded");
            Scope s;s.condition=true;s.execute=s.matched=yes;scopes_.push_back(std::move(s));return;
        }
        if(name=="else"||name=="elseif"){
            if(!current.condition||current.hadElse)throw OriginalConsoleError("else/elseIf without if or after else");
            if(name=="else"){demand(words.empty(),"else takes no arguments");current.execute=!current.matched;current.hadElse=true;}
            else {const bool yes=!current.matched&&expression(words);current.execute=yes;current.matched|=yes;}return;
        }
        if(name=="endif"){if(!words.empty()||!current.condition)throw OriginalConsoleError("endIf without if or with arguments");scopes_.pop_back();return;}
        if(name=="return"){demand(words.empty(),"Unsupported return arguments");current.returned=true;return;}
        if(name=="run"||name=="include"){
            // Win32 0x59d950 dispatches both operations with a file and
            // up to eight script arguments. Reject overflow before copying.
            AiStartupInvocation nested;
            if(words.empty()||words.size()>nested.args.size()+1)
                throw OriginalConsoleError("Expected a file and up to eight arguments for "+command);
            nested.file=words.front();for(size_t n=1;n<words.size();++n)nested.args[n-1]=words[n];
            if(name=="run")run(nested);else include(nested);return;
        }
        if(name=="console.userelativepaths"){
            demand(words.size()==1&&(words[0]=="0"||words[0]=="1"),"Unsupported useRelativePaths argument");relativePaths=words[0]=="1";return;
        }
        demand(name!="while"&&name!="endwhile"&&name!="beginnoexecution"&&name!="endnoexecution",("Unsupported original console control/assignment command "+command).c_str());
        const auto result=dispatch_({source,command,std::move(words)});
        if(result.status!=AiStartupCommandStatus::Applied)diagnostics.push_back({source,result.diagnostic.empty()?"Unsupported or rejected command: "+command:result.diagnostic});
    }catch(const OriginalConsoleError& e){diagnostics.push_back({source,e.what(),true});rejectCondition();
    }catch(const std::exception& e){diagnostics.push_back({source,e.what()});if(structural&&!rejectCondition())scopes_.back().returned=true; // Native admission guard: never execute an unresolved branch body.
    }
}
}
