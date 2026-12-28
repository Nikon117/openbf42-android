// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "console_arguments.hpp"
#include "console_reused_float.hpp"
#include <simd/simd.h>
#include <algorithm>
#include <optional>
#include <map>
#include <vector>
#include <utility>
namespace bf {
// BundleTemplate holds one shared selection for the ordered declaration
// stream. Re-selecting the parent does not select its final child. An invalid
// selection leaves the previous member unchanged.
inline void selectTemplateChild(const std::vector<std::string>& words,int& activeMember,size_t childCount) {
    if(words.size()!=1)return;
    std::istringstream in(words.front());in.imbue(std::locale::classic());
    int member;
    if((in>>member)&&member>=0&&size_t(member)<childCount)activeMember=member;
}
// BundleTemplate::removeTemplate (PC 0x566ef0) erases one zero-based
// member and closes the gap. Some scripts supply a name. Accept that form
// only when it identifies exactly one child of this particular parent.
template<class Children>std::optional<size_t> removeTemplateChild(
        const std::string& token,int& active,Children& children){
    if(token.empty())return {};
    size_t index=0;std::istringstream word(token);word.imbue(std::locale::classic());
    if(!(word>>index)||!(word>>std::ws).eof()){
        index=children.size();
        for(size_t i=0;i<children.size();++i)if(children[i].name==token){
            if(index!=children.size())return {};
            index=i;
        }
    }
    if(index>=children.size())return {};
    children.erase(children.begin()+index);
    if(active==int(index))active=-1;
    else if(active>int(index))--active;
    return index;
}
template<class Map,class List>void remapChildMetadata(size_t removed,Map& variants,List& ik){
    Map retained;
    for(const auto& [id,count]:variants)if(id!=removed)retained.emplace(id-(id>removed),count);
    variants.swap(retained);
    ik.erase(std::remove_if(ik.begin(),ik.end(),[&](auto& slot){
        if(slot.childIndex==int(removed))return true;
        if(slot.childIndex>int(removed))--slot.childIndex;
        return false;
    }),ik.end());
}
inline std::optional<size_t> originalTemplateChildMember(
        const std::vector<std::string>& words,int activeMember,size_t childCount){
    if(words.size()!=1&&words.size()!=2)return {};
    // Both bundle setters accept a vector and an optional integer member index.
    // Formatted integer extraction leaves an authored suffix unread.
    int member=activeMember;
    if(words.size()==2){
        std::istringstream in(words[1]);in.imbue(std::locale::classic());
        if(!(in>>member))throw std::runtime_error("Unresolved template member index: "+words[1]);
    }
    if(member<0||size_t(member)>=childCount)return {};
    return size_t(member);
}
template<class Children>void setTemplateChildVariants(const std::vector<std::string>& words,int active,Children& children){
    const auto index=originalTemplateChildMember(words,active,children.size());
    if(!index)return;
    int count=0;std::istringstream in(words[0]);in.imbue(std::locale::classic());
    if(in>>count)children[*index].variants=unsigned(std::max(0,count));
}
inline std::optional<std::pair<size_t,simd::float3>> originalTemplateChildTransformValue(
        const std::vector<std::string>& words,int activeMember,size_t childCount){
    const auto member=originalTemplateChildMember(words,activeMember,childCount);
    if(!member)return {};
    // Position 0x183928 and rotation 0x183d28 reuse the same stack float
    // across all axes. Both leave trailing characters in the stream unread.
    const auto values=originalConsoleReusedFloatComponents<3>(words[0],"template child transform");
    return std::pair<size_t,simd::float3>{*member,simd::float3{values[0],values[1],values[2]}};
}
inline std::optional<std::pair<size_t,simd::float3>> originalTemplateChildTransformValue(
        const std::string& argument,int activeMember,size_t childCount){
    return originalTemplateChildTransformValue(originalConsoleArguments(argument),activeMember,childCount);
}
// Track failures per field, never by the last appended sibling. A rejected
// first assignment has no recovered value. A rejected overwrite leaves an
// established value intact. Later repairs keep the original child ordinal.
struct TemplatePlacementHistory {
    using Field=std::pair<size_t,bool>;
    std::map<Field,std::string> invalid;
    std::vector<unsigned char> established;
    void remove(size_t member){
        if(member<established.size())established.erase(established.begin()+member);
        decltype(invalid) retained;
        for(auto& [key,value]:invalid)if(key.first!=member)
            retained[{key.first-(key.first>member),key.second}]=std::move(value);
        invalid.swap(retained);
    }
    bool unresolved(size_t i) const {
        return invalid.count({i,false})||invalid.count({i,true});
    }
    template<class Children>void assign(bool position,const std::vector<std::string>& words,
        int active,Children& children,const std::string& context){
        const auto index=originalTemplateChildMember(words,active,children.size());
        if(!index)return;
        const Field key{*index,position};const auto mask=position?1:2;
        if(established.size()<=*index)established.resize(*index+1);
        try{
            auto value=originalTemplateChildTransformValue(words,active,children.size());
            auto& child=children[*index];
            (position?child.position:child.rotation)=value->second;
            established[*index]|=mask;
            if(!invalid.empty())invalid.erase(key);
        }catch(const std::runtime_error& error){
            if(!(established[*index]&mask))invalid[key]=context+error.what();
            throw;
        }
    }
};
template<class Arguments,class Children>void applyTemplateChildTransform(const std::string& property,
        const Arguments& arguments,int activeMember,Children& children){
    if(auto member=originalTemplateChildTransformValue(arguments,activeMember,children.size())){
        auto& child=children[member->first];
        if(property=="setposition")child.position=member->second;
        else child.rotation=member->second;
    }
}
}
