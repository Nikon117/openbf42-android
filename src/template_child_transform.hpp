// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "console_arguments.hpp"
#include "console_reused_float.hpp"
#include <simd/simd.h>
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
