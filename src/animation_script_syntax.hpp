// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "original_console_float.hpp"
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
namespace bf {
// The original shake setters extract each float from a separate stringstream.
// A trailing nonnumeric character leaves the successfully extracted value intact.
inline float animationCameraShakeValue(const std::string& text){
    std::istringstream argument(text);
    float value;
    if(!readOriginalConsoleFloat(argument,value)||!std::isfinite(value))
        throw std::runtime_error("Invalid camera shake argument: "+text);
    return value;
}
// OldConsole checks the registration's min/max before invoking the handler
// (Win32 0x59f2e2..0x59f3ae, PPC 0x296c6c..0x296f34). A rejected line
// leaves the active state, last transition and retained arguments untouched.
inline std::string animationScriptArgumentError(std::string_view key,size_t words){
    constexpr std::string_view prefix="animationstatemachine.";
    if(key.substr(0,prefix.size())!=prefix)return {};
    key.remove_prefix(prefix.size());
    // The 42 Win32 ASM registrations have equal minimum and maximum counts.
    // Retain the combined speed command and alternate random-start spelling.
    static const std::unordered_map<std::string_view,unsigned> arity{
        {"init",0},{"saveanimationcache",0},{"addspeakconnectionsymbol",1},{"writeanimationspeedchanges",0},
        {"createstate",1},{"copystate",6},{"copystate2",2},{"setactivestate",1},{"saveall",1},{"debugmode",1},
        {"resetskeleton",0},{"setanimationgroup",1},{"addanimation",3},{"removexyzonanimations",3},
        {"addtransitionone",4},{"addtolatesttransition",3},{"addtransitionwhendone",1},{"setotherstate",2},
        {"returntostate",1},{"addidle",1},{"clearallidles",0},{"setspeed",3},{"addrandomtransition",1},
        {"setmorphfactor",1},{"setanimationinfo",3},{"setflag",1},{"addtransitionitem",0},
        {"setuserandomstarttime",1},{"setuserrandomstarttime",1},{"setsoundtrigger",1},
        {"setcamerashakepitch",3},{"setcamerashakeyaw",3},{"setcamerashakeroll",3},
        {"setcamerashakeleftright",3},{"setcamerashakeupdown",3},{"setcamerashakeinout",3},
        {"setcamerashakefadein",2},{"setcamerashakefadeout",2},{"setcamerashakeminfactor",2},
        {"setcamerashaketimetoshake",2},{"list",0},{"set1panimationspeed",2},{"set3panimationspeed",2},
        {"setanimationspeed",3}
    };
    const auto it=arity.find(key);
    if(it==arity.end()||words==it->second+1)return {};
    return std::string(words<it->second+1?"Too few arguments, the min no of arguments is ":
                                           "Too many arguments, the max no of arguments is ")+
           std::to_string(it->second)+"!";
}
enum class AnimationScriptSeparator { None, Decoration, WrongSyntax, WrongHeading, UnknownNumericMethod };
// Keep the existing stock decorative-line dialect. OldConsole::handleCommand
// 0x296418..0x29649c sends a bare dash token to Wrong syntax!/status 2;
// executeLine 0x2997dc..0x299bd0 reports it and proceeds to the next line.
// This bounded classifier never accepts an unknown qualified engine command.
inline AnimationScriptSeparator animationScriptSeparator(const std::vector<std::string>& words){
    if(words.empty()||words.front().empty())return AnimationScriptSeparator::None;
    const auto& token=words.front();
    // Some editors join REM directly to a divider. Never interpret a
    // qualified command or an identifier beginning with "rem" as a divider.
    if(token.size()>3&&(token[0]=='r'||token[0]=='R')&&(token[1]=='e'||token[1]=='E')&&
       (token[2]=='m'||token[2]=='M')&&token.find_first_not_of("-*=~_",3)==std::string::npos)
        return AnimationScriptSeparator::Decoration;
    if(words.front().rfind("---",0)==0)return AnimationScriptSeparator::Decoration;
    // An unqualified asterisk heading is not a registered control command;
    // the original missing-dot branch 0x296418..0x29649c reports Wrong syntax.
    if(words.front().front()=='*'&&words.front().find('.')==std::string::npos)
        return AnimationScriptSeparator::WrongHeading;
    if(words.front().front()=='-'&&words.front().find('.')==std::string::npos)
        return AnimationScriptSeparator::WrongSyntax;
    // A decimal on a line by itself is split at the dot for a console
    // object/method lookup (e.g. object "0", method "86" on Forgotten Hope).
    if(words.size()==1&&token.find_first_not_of("0123456789.")==std::string::npos){
        const auto dot=token.find('.');
        if(dot!=std::string::npos&&dot>0&&dot+1<token.size()&&token.find('.',dot+1)==std::string::npos)
            return AnimationScriptSeparator::UnknownNumericMethod;
    }
    return AnimationScriptSeparator::None;
}
}
