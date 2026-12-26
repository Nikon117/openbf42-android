// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <unordered_map>

namespace bf {
// Fold separators only. Numbers, path boundaries and detail suffixes are
// significant. Different declarations with one spelling remain ambiguous.
inline std::string compactAssetId(const std::string& text){
    std::string out;out.reserve(text.size());
    for(char c:text)if(c!='_'&&c!='-'&&c!=' ')out+=c;
    return out;
}
struct SpellingIndex {
    std::unordered_map<std::string,std::string> unique;
    void record(const std::string& spelling,const std::string& id){
        auto [it,added]=unique.try_emplace(compactAssetId(spelling),id);
        if(!added&&it->second!=id)it->second.clear();
    }
    std::string find(const std::string& id)const{
        const auto found=unique.find(compactAssetId(id));
        return found==unique.end()?std::string{}:found->second;
    }
};
}
