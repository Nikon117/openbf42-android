// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vfs.hpp"
namespace bf {
// SimpleSoundTemplate::loadSoundScript0x19c7c8..19c7d4 concatenates the
// console's working directory and argument as strings. A leading slash in
// the argument therefore does not replace the directory. SSC include uses
// the same concatenation (directory + "/" + argument) at0x3d5bf4..3d5c10.
inline std::string originalSoundScriptPath(const std::string& source,const std::string& argument){
    const auto file=canonical(source),name=canonical(argument);
    const auto slash=file.rfind('/');
    const auto directory=slash==std::string::npos?std::string{}:file.substr(0,slash+1);
    // SSC paths live in a mounted game volume. Extra ".." components
    // stop at the volume root, including in relocated mod templates.
    // Keep the full path inside the volume and never search by basename.
    const auto rooted=std::filesystem::path("/"+directory+name).lexically_normal();
    return rooted.relative_path().generic_string();
}
// An object copied to another nesting depth may keep its old ../ count.
// Only consider Common/Sounds in its own ancestry, with the exact filename.
// Multiple providers at different scopes are ambiguous. Never look inside
// another weapon or vehicle, and leave unresolved paths available to diagnostics.
inline std::string sharedSoundScript(const Vfs& assets,const std::string& path){
    if(assets.contains(path))return path;
    const std::filesystem::path file(path);
    const auto dir=file.parent_path();
    if(dir.filename()!="sounds"||file.extension()!=".ssc")return path;
    if(dir=="common/sounds"){
        const auto candidate="objects/"+path;
        return assets.contains(candidate)?candidate:path;
    }
    if(path.rfind("objects/",0)!=0||file.lexically_normal()!=file)return path;
    std::string found;
    for(auto owner=dir.parent_path();!owner.empty();owner=owner.parent_path()){
        const auto candidate=(owner/"common/sounds"/file.filename()).generic_string();
        if(candidate==path||!assets.contains(candidate))continue;
        if(!found.empty())return path;
        found=candidate;
    }
    return found.empty()?path:found;
}
// Local wrappers and aliases have priority over a common script.
inline std::string localSoundScript(Vfs& assets,const std::string& path,const std::string& object={}){
    if(assets.contains(path))return path;
    const std::filesystem::path requested(path);
    const auto dir=requested.parent_path();
    if(dir.filename()!="sounds"||requested.extension()!=".ssc")return path;
    const auto high=(dir/"high"/requested.filename()).generic_string();
    if(assets.contains(high))return high;
    if(object.empty()||object.find_first_of("/\\:")!=std::string::npos)return path;
    const auto name=canonical(object),stem=requested.stem().string();
    const auto folder=dir.parent_path().filename().string();
    const auto marker=folder.find('_');
    bool matches=path.rfind("objects/effects/",0)==0&&name=="e_"+stem;
    if(marker!=std::string::npos&&marker>0&&stem.rfind(folder.substr(0,marker),0)==0)
        matches|=name==folder+stem.substr(marker);
    if(!matches)return path;
    const auto own=(dir/(name+".ssc")).generic_string();
    return assets.contains(own)?own:path;
}
}
