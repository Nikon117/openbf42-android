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
// Resolve object-local declarations before discarding the declaring file.
// Prefer a literal SSC. If the original directory was relocated, keep the
// complete relative suffix and require exactly one match in its ancestry.
// Never search the volume by filename or change an SSC include's scope.
inline std::string objectSoundScriptPath(const Vfs& assets,const std::string& source,const std::string& argument){
    const auto exact=originalSoundScriptPath(source,argument);
    if(assets.contains(exact))return exact;
    const auto owner=std::filesystem::path(canonical(source)).parent_path();
    auto relative=canonical(argument);
    if(relative.size()<5||relative.substr(relative.size()-4)!=".ssc"||owner.empty())return exact;
    if(relative.find('/')==std::string::npos){
        const auto path=(owner/"sounds"/relative).generic_string();
        return assets.contains(path)?path:exact;
    }
    if(relative.rfind("../",0)!=0)return exact;
    // Both layouts occur in mounted object banks. A sibling may be
    // referenced as ../Sounds/<effect>/<script> while the same effect
    // stores its own file under ../<effect>/Sounds/<script>. Require the
    // complete directory and script name, and keep the literal file first.
    const auto requested=std::filesystem::path(exact);
    const auto folder=requested.parent_path();
    const auto bank=folder.parent_path();
    if(bank.filename()=="sounds"&&folder.filename()!=""&&bank.parent_path().parent_path()=="objects"){
        const auto sibling=(bank.parent_path()/folder.filename()/"sounds"/requested.filename()).generic_string();
        if(assets.contains(sibling))return sibling;
    }
    while(relative.rfind("../",0)==0)relative.erase(0,3);
    if(relative.empty()||relative.front()=='/'||relative.find("..")!=std::string::npos||
       relative.find(':')!=std::string::npos||relative.find("/sounds/")==std::string::npos)return exact;
    std::string found;
    for(auto dir=owner;!dir.empty()&&dir.has_relative_path();dir=dir.parent_path()){
        const auto path=(dir/relative).generic_string();
        if(!assets.contains(path))continue;
        if(!found.empty()&&found!=path)return exact;
        found=path;
    }
    return found.empty()?exact:found;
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
// Included files may be packaged flat inside the same Sounds directory.
// Only collapse a quality directory for an exact filename. A shared effect
// wrapper may also name its provider explicitly via <stem>_High.ssc.
inline std::string includedSoundScript(const Vfs& assets,const std::string& path){
    if(assets.contains(path))return path;
    const std::filesystem::path file(path);
    const auto dir=file.parent_path();
    if(file.extension()==".ssc"&&file.lexically_normal()==file){
        if(dir.filename()=="high"&&dir.parent_path().filename()=="sounds"){
            const auto flat=(dir.parent_path()/file.filename()).generic_string();
            if(assets.contains(flat))return flat;
        }
        if(dir.filename()=="sounds"&&path.rfind("objects/effects/",0)==0){
            auto stem=file.stem().string();
            const auto tag=stem.rfind("_high");
            if(tag!=std::string::npos&&tag>0&&tag+5==stem.size()){
                const auto provider="objects/effects/e_"+stem.substr(0,tag)+"/sounds/";
                const auto shared=provider+file.filename().string();
                if(assets.contains(shared)&&assets.contains(provider+stem.substr(0,tag)+".ssc"))return shared;
            }
        }
    }
    return sharedSoundScript(assets,path);
}
// Local wrappers and aliases have priority over a common script.
inline std::string localSoundScript(Vfs& assets,const std::string& path,const std::string& object={}){
    if(assets.contains(path))return path;
    const std::filesystem::path requested(path);
    const auto dir=requested.parent_path();
    if(dir.filename()!="sounds"||requested.extension()!=".ssc")return path;
    const auto high=(dir/"high"/requested.filename()).generic_string();
    if(assets.contains(high))return high;
    const auto owner=dir.parent_path();
    const auto group=owner.parent_path();
    const auto stem=requested.stem().string();
    // Some effects and variants keep the provider's exact script name
    // in a relative loadSoundScript. Only a named sibling in the same
    // family may provide it. Do not search the mod hierarchy by basename.
    if(!stem.empty()&&requested.lexically_normal()==requested){
        std::string provider;
        if(group=="objects/effects")provider=stem.rfind("e_",0)==0?stem:"e_"+stem;
        else if(group=="objects/handweapons"&&owner.filename().string().rfind(stem+"_",0)==0)provider=stem;
        if(!provider.empty()){
            const auto target=(group/provider/"sounds"/requested.filename()).generic_string();
            if(assets.contains(target))return target;
        }
    }
    if(object.empty()||object.find_first_of("/\\:")!=std::string::npos)return path;
    const auto name=canonical(object);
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
