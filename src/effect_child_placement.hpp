// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "scene.hpp"
#include "template_child_transform.hpp"
#include <map>
namespace bf {
// Keep member ordinals intact while reading a bundle. A later setter can
// repair the affected axis group before the sound or particle graph uses it.
class EffectChildPlacementEdits {
    TemplatePlacementHistory placements;
    std::vector<std::string> overwrites;
    int selected=-1;
public:
    bool apply(const std::string& property,const std::string& arguments,std::vector<Placement>& children){
        if(property=="addtemplate"){
            children.push_back({canonical(arguments)});
            selected=int(children.size()-1);
            return true;
        }
        if(property=="setactivetemplate"){
            selectTemplateChild(originalConsoleArguments(arguments),selected,children.size());
            return true;
        }
        if(property!="setposition"&&property!="setrotation")return false;
        const auto words=originalConsoleArguments(arguments);
        const auto member=originalTemplateChildMember(words,selected,children.size());
        if(!member)return true;
        try{
            placements.assign(property=="setposition",words,selected,children,{});
        }catch(const std::runtime_error& error){
            if(!placements.invalid.count({*member,property=="setposition"}))
                overwrites.push_back(" child "+std::to_string(*member)+": "+error.what());
        }
        return true;
    }
    void finish(const std::string& owner,std::vector<Placement>& children,std::vector<std::string>& issues){
        for(const auto& issue:overwrites)issues.push_back(owner+issue);
        overwrites.clear();
        auto& invalid=placements.invalid;
        for(auto it=invalid.rbegin();it!=invalid.rend();){
            const size_t member=it->first.first;
            const auto name=children.at(member).name;
            while(it!=invalid.rend()&&it->first.first==member){
                issues.push_back(owner+" child "+std::to_string(member)+" ("+name+"): "+it->second);
                ++it;
            }
            children.erase(children.begin()+member);
        }
        invalid.clear();placements.established.clear();
    }
};
}
