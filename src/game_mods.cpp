// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_mods.hpp"
#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <string_view>
namespace bf {
std::filesystem::path gameModFile(const std::filesystem::path& root,const std::string& name) {
    auto path=root;
    const std::filesystem::path relative(canonical(name));
    if(relative.empty()||relative.is_absolute())return {};
    for(const auto& part:relative){
        if(part.empty()||part==".")continue;
        if(part==".."){path=path.parent_path();continue;}
        std::error_code error;
        if(std::filesystem::exists(path/part,error)){path/=part;continue;}
        bool found=false;
        for(const auto& entry:std::filesystem::directory_iterator(path,error))
            if(canonical(entry.path().filename().string())==part.string()){
                path=entry.path();found=true;break;
            }
        if(!found)return {};
    }
    return path.lexically_normal();
}
namespace {
const std::array<const char*,6> musicCommands={"game.setmenumusicfilename","game.setloadmusicfilename",
    "game.setwinmusicfilename","game.setlosemusicfilename","game.setcampaignlosemusicfilename","game.setdebriefingmusicfilename"};
std::optional<std::string> readText(const std::filesystem::path& path){
    if(path.empty())return {};
    std::ifstream input(path,std::ios::binary);if(!input)return {};
    return std::string(std::istreambuf_iterator<char>(input),{});
}
std::vector<std::filesystem::path> sortedDirectory(const std::filesystem::path& path){
    std::vector<std::filesystem::path> result;std::error_code error;
    if(path.empty())return result;
    for(const auto& entry:std::filesystem::directory_iterator(path,error))result.push_back(entry.path());
    std::sort(result.begin(),result.end());return result;
}
// Parallel installs may suffix the folder with the exact declared version,
// while init.con still calls the first root by its original name. Substitute
// only that self-reference, never prepend the installed mod to a dependency
// list or fall back to assets of a different version.
void resolveVersionedRoot(GameModDescriptor& mod){
    if(mod.modPaths.empty()||mod.version.empty())return;
    const auto own="Mods/"+mod.id+"/";
    const auto id=canonical(mod.id);
    const auto normalize=[](const std::string& p){
        auto path=canonical(p);
        if(!path.empty()&&path.back()!='/')path.push_back('/');
        return path;
    };
    const auto first=normalize(mod.modPaths.front());
    if(first.size()<=6||first.compare(0,5,"mods/")||first.find('/',5)!=first.size()-1)return;
    const auto stem=first.substr(5,first.size()-6);
    if(id.size()<=stem.size()+1||id.compare(0,stem.size(),stem)||
       std::string_view("_-. ").find(id[stem.size()])==std::string_view::npos)return;
    const auto version=[](std::string text){
        text=canonical(std::move(text));
        text.erase(std::remove_if(text.begin(),text.end(),[](char c){
            return c=='.'||c=='-'||c=='_'||c==' ';
        }),text.end());
        if(!text.empty()&&text.front()=='v')text.erase(0,1);
        return text;
    };
    const auto suffix=version(id.substr(stem.size()+1));
    if(suffix.find_first_of("0123456789")==std::string::npos||suffix!=version(mod.version))return;
    for(const auto& path:mod.modPaths)if(normalize(path)==canonical(own))return;
    if(gameModFile(mod.directory,"Archives/Objects.rfa").empty())return;
    mod.modPaths.front()=own;
}
std::string errorMessage(const GameModDescriptor& mod){
    std::string message="Cannot activate mod "+mod.id;
    for(const auto& diagnostic:mod.diagnostics)message+="\n"+diagnostic.source.file+":"+
        std::to_string(diagnostic.source.line)+": "+diagnostic.message;
    return message;
}
}
GameModCatalog GameModCatalog::discover(const std::filesystem::path& dataDirectory){
    GameModCatalog catalog;catalog.dataDirectory_=dataDirectory;
    std::map<std::string,std::string> introMovies;
    const auto mods=gameModFile(dataDirectory,"Mods");
    if(mods.empty())throw std::runtime_error("Mods directory not found under "+dataDirectory.string());
    for(const auto& directory:sortedDirectory(mods)){
        if(!std::filesystem::is_directory(directory))continue;
        const auto init=gameModFile(directory,"init.con");if(init.empty())continue;
        GameModDescriptor mod;mod.id=directory.filename().string();mod.directory=directory;
        AiStartupConsole console([&](const std::string& name){
            return readText(gameModFile(dataDirectory,name));
        },[&](const AiStartupCommand& command)->AiStartupCommandResult{
            mod.initCommands.push_back(command);
            const auto key=canonical(command.name);
            const auto property=CustomGameProperties::field(key);
            if(key=="menu.setintromoviepath"){
                if(command.args.size()!=2)return {AiStartupCommandStatus::Rejected,"Expected game and movie path for "+command.name};
                // Win32 Setup +0xa48 is a case-insensitive map. Insert leaves
                // an existing registration intact, including across init scripts.
                introMovies.emplace(canonical(command.args[0]),command.args[1]);
                return {AiStartupCommandStatus::Applied,{}};
            }
            // No such property is registered by the supplied Mac executable.
            // OldConsole 296754..2967e0 returns an error, executeLine reports
            // it and continues. Retain that diagnostic, not a guessed cache
            // option. Setup::loadArchives still clears its providers normally.
            if(key=="game.customgameflusharchives"){
                mod.originalConsoleWarnings.push_back({command.source,
                    "Original Mac console: Unknown object or method: "+command.name+" (no effect; continuing)"});
                return {AiStartupCommandStatus::Applied,{}};
            }
            auto music=std::find(musicCommands.begin(),musicCommands.end(),key);
            if(!property&&key!="game.addmodpath"&&music==musicCommands.end())return {};
            if(command.args.size()!=1)return {AiStartupCommandStatus::Rejected,"Expected one argument for "+command.name};
            const auto& value=command.args[0];
            if(property)mod.*property=value;
            else if(key=="game.addmodpath")mod.modPaths.push_back(value);
            else mod.music.at(size_t(music-musicCommands.begin()))=value;
            return {AiStartupCommandStatus::Applied,{}};
        });
        console.readProperty=[&](const std::string& name){return mod.readProperty(name);};
        console.sourceOpened=[&](const auto& path,const auto& bytes,bool included){
            mod.initSources.push_back({path,bytes,included});
        };
        console.run({"Mods/"+mod.id+"/init.con",{}});
        mod.diagnostics.insert(mod.diagnostics.end(),console.diagnostics.begin(),console.diagnostics.end());
        resolveVersionedRoot(mod);
        size_t pathIndex=0;
        for(const auto& command:mod.initCommands)if(canonical(command.name)=="game.addmodpath"&&command.args.size()==1){
            const auto root=gameModFile(dataDirectory,mod.modPaths.at(pathIndex++));
            if(root.empty()||!std::filesystem::is_directory(root))
                mod.diagnostics.push_back({command.source,"Declared mod search directory does not exist: "+command.args[0]});
        }
        for(const auto* ext:{"dds","tga"})if(!gameModFile(directory,std::string("serverInfo.")+ext).empty()){
            mod.icon="../../Mods/"+mod.id+"/serverInfo."+ext;break;
        }
        catalog.mods_.push_back(std::move(mod));
    }
    for(auto& mod:catalog.mods_){
        const auto movie=introMovies.find(canonical(mod.id));
        if(movie!=introMovies.end()&&!movie->second.empty())mod.introMovie=movie->second;
    }
    return catalog;
}
std::string GameModCatalog::serverInfoPicture(const Vfs& files,const std::string& id)const {
    if(id=="multiMod")return "Menu/serverInfo/menu_icon_maps_16x16.dds";
    if(id.empty()||id=="(NONE)")return {};
    const std::string unknown="Menu/serverInfo/unknown_game.tga";
    // A reported mod identifies one folder inside Mods. It is not a path.
    if(id=="."||id==".."||id.find_first_of("/\\:")!=std::string::npos||id.find('\0')!=std::string::npos)return unknown;
    const auto key=canonical(id);
    const auto installed=std::find_if(mods_.begin(),mods_.end(),[&](const auto& mod){return canonical(mod.id)==key;});
    const bool discovered=installed!=mods_.end();
    if(discovered&&installed->id==id){
        // Setup asks for this spelling before inserting the descriptor in
        // its installed-mod list. Only the descriptor clears an unknown icon.
        return installed->icon.empty()&&key!="bf1942"?unknown:installed->icon;
    }
    for(const auto* file:{"serverInfo.dds","serverInfo.tga"}){
        const auto path="Mods/"+id+"/"+file;
        if(files.contains(path))return "../../"+path;
    }
    if(key=="bf1942"||discovered)return {};
    return unknown;
}
GameModActivation GameModCatalog::activate(const std::string& id)const {
    const auto found=std::find_if(mods_.begin(),mods_.end(),[&](const auto& mod){return canonical(mod.id)==canonical(id);});
    if(found==mods_.end())throw std::runtime_error("Installed mod not found: "+id);
    if(!found->diagnostics.empty())throw std::runtime_error(errorMessage(*found));
    GameModActivation active;active.dataDirectory_=dataDirectory_;active.mod_=*found;
    for(const auto& path:active.mod_.modPaths)active.roots_.push_back(gameModFile(dataDirectory_,path));
    active.levelPaths_=active.mod_.modPaths;
    const auto training="Training/"+active.mod_.id+"/";
    if(!gameModFile(dataDirectory_,training+"Archives/Bf1942/Levels").empty())
        active.levelPaths_.push_back(training);
    // Some packs override loose tracks without repeating the filename
    // setters. Inherit only names for files actually supplied by the mod.
    // An explicit empty command still requests silence.
    for(size_t i=0;i<musicCommands.size();++i){
        auto& name=active.mod_.music[i];
        if(!name.empty()||std::any_of(found->initCommands.begin(),found->initCommands.end(),
            [&](const auto& c){return canonical(c.name)==musicCommands[i];}))continue;
        for(const auto& root:active.roots_){
            auto parent=std::find_if(mods_.begin(),mods_.end(),[&](const auto& entry){
                std::error_code ec;
                return std::filesystem::equivalent(root,entry.directory,ec);
            });
            if(parent==mods_.end()||parent==found||parent->music[i].empty())continue;
            const auto& inherited=parent->music[i];
            if(canonical(inherited).rfind("music/",0)!=0||inherited.find("..")!=std::string::npos)continue;
            if(!gameModFile(found->directory,inherited).empty()){name=inherited;break;}
        }
    }
    return active;
}
std::filesystem::path GameModActivation::resolveFile(const std::string& name)const {
    auto path=gameModFile(dataDirectory_,name);if(!path.empty())return path;
    for(const auto& root:roots_){path=gameModFile(root,name);if(!path.empty())return path;}
    return {};
}
bool GameModActivation::isTrainingLevel(const std::filesystem::path& map)const{
    if(levelPaths_.size()==mod_.modPaths.size()||
       canonical(map.stem().string()).rfind("test_",0)!=0||canonical(map.extension().string())!=".rfa")return false;
    const auto directory=gameModFile(dataDirectory_,levelPaths_.back()+"Archives/Bf1942/Levels");
    if(directory.empty())return false;
    std::error_code ec;
    return std::filesystem::equivalent(directory,map.parent_path(),ec)&&!ec;
}
std::vector<std::filesystem::path> GameModActivation::levelArchives()const {
    std::map<std::string,std::filesystem::path> selected;
    for(const auto& path:levelPaths_){
        const auto directory=gameModFile(dataDirectory_,path+"Archives/Bf1942/Levels");if(directory.empty())continue;
        for(const auto& archive:Vfs::levelArchives(directory))
            selected.emplace(canonical(archive.stem().string()),archive);
    }
    std::vector<std::filesystem::path> result;
    for(const auto& entry:selected)result.push_back(entry.second);
    return result;
}
void GameModActivation::registerLevelDirectory(Vfs& files,const std::string& modPath)const {
    const auto directory=gameModFile(dataDirectory_,modPath+"Archives/Bf1942/Levels");
    if(directory.empty())return;
    // FileSystem::findFiles inserts the relative name into a NoCaseStringCompare
    // map. FileManager::addMergeDirectory registers its entries in reverse.
    std::map<std::string,std::filesystem::path> entries;
    std::error_code error;
    for(const auto& entry:std::filesystem::recursive_directory_iterator(directory,error)){
        if(canonical(entry.path().extension().string())!=".rfa"||!entry.is_regular_file())continue;
        const auto relative=entry.path().lexically_relative(directory);
        entries.emplace(canonical(relative.generic_string()),relative);
    }
    for(auto it=entries.rbegin();it!=entries.rend();++it){
        const auto& relative=it->second;
        const auto path=directory/relative;
        auto group=canonical(std::filesystem::path(relative).replace_extension().generic_string());
        const auto underscore=group.rfind('_');
        if(underscore!=std::string::npos&&underscore+1<group.size()&&group[underscore+1]>='0'&&group[underscore+1]<='9')
            group.resize(underscore);
        auto& providers=files.deferredOriginalGroups_["bf1942/levels/"+group];
        if(std::none_of(providers.begin(),providers.end(),[&](const auto& provider){return provider.first==path;}))
            providers.emplace_back(path,"Bf1942/Levels/"+relative.generic_string());
    }
}
void GameModActivation::mountShared(Vfs& files)const {
    files=Vfs{}; // Setup::loadArchives first calls FileManager::clearArchives.
    files.levelScriptMode.mod_=mod_;
    std::vector<std::filesystem::path> loose{dataDirectory_};loose.insert(loose.end(),roots_.begin(),roots_.end());
    files.setOriginalSearchRoots(std::move(loose));
    files.lexiconFiles_.clear();
    for(const auto& path:mod_.modPaths){
        const auto file=gameModFile(dataDirectory_,path+"lexiconAll.dat");
        if(!file.empty())files.lexiconFiles_.push_back(file);
    }
    // Setup::loadArchives 0x5dfb04. Missing optional archives are ignored by
    // addArchive, but malformed installed archives report their real failure.
    static const char* archives[]={"shaders.rfa","objects.rfa","animations.rfa","font.rfa","treeMesh.rfa",
        "texture_001.rfa","texture.rfa","sound_001.rfa","sound.rfa","standardMesh_001.rfa","standardMesh.rfa",
        "ai.rfa","aiMeshes.rfa","menu_001.rfa","Bf1942/game.rfa"};
    for(const auto& modPath:mod_.modPaths)for(const auto* archive:archives){
        const auto path=gameModFile(dataDirectory_,modPath+"Archives/"+archive);
        if(!path.empty())files.mountOriginalArchive(path,archive);
    }
    // Menu base archives are registered in a second dependency pass.
    for(const auto& modPath:mod_.modPaths){
        const auto path=gameModFile(dataDirectory_,modPath+"Archives/menu.rfa");
        if(!path.empty())files.mountOriginalArchive(path,"menu.rfa");
        // Setup::loadArchives follows each menu registration with
        // addMergeDirectory for this mod. Open individual RFAs on first use.
        registerLevelDirectory(files,modPath);
    }
    for(size_t i=mod_.modPaths.size();i<levelPaths_.size();++i)
        registerLevelDirectory(files,levelPaths_[i]);
}
void GameModActivation::mountLevelFiles(Vfs& files,const std::filesystem::path& map)const {
    const auto level=canonical(map.stem().string());
    const auto known=levelArchives();
    if(std::none_of(known.begin(),known.end(),[&](const auto& path){return canonical(path.stem().string())==level;}))
        throw std::runtime_error("Level is not in the active mod search paths: "+map.string());
    const auto group="bf1942/levels/"+level;
    if(!files.deferredOriginalGroups_.count(group)&&!files.originalGroups_.count(group))
        for(const auto& modPath:levelPaths_)registerLevelDirectory(files,modPath);
    files.openDeferredOriginalGroup(group);
    files.levelPrefix_=group;
    files.levelScriptMode.mod_=mod_;
    files.soldierSources_.reset();
    // A large inspection catalogue can share one terrain and vary only the
    // placement files and level-specific models. Never expose the other
    // pages to script enumeration, nor override a normal mod map.
    if(level.rfind("test_",0)!=0||!isTrainingLevel(map))return;
    auto& entries=files.originalGroups_.at(group);
    const auto root=group+"/";
    if(!entries.count(root+"openbf42/directory.tsv"))return;
    const auto pages=root+"openbf42/pages/";
    const auto chosen=pages+std::to_string(trainingPage)+"/";
    bool manifest=!trainingPage;
    for(auto it=entries.lower_bound(pages);it!=entries.end()&&!it->first.compare(0,pages.size(),pages);){
        const auto& name=it->first;
        if(trainingPage&&name.compare(0,chosen.size(),chosen)==0){
            auto key=name.substr(chosen.size());
            if(key.empty()||key.front()=='/'||key.find("..")!=std::string::npos||
               key.rfind("openbf42/pages/",0)==0||key=="openbf42/directory.tsv")
                throw std::runtime_error("Invalid vehicle park resource");
            manifest|=key=="openbf42/vehiclepark.tsv";
            entries[root+key]=it->second;
        }
        it=entries.erase(it);
    }
    if(!manifest)throw std::runtime_error("Missing vehicle park page "+std::to_string(trainingPage));
}
void GameModActivation::mountLevel(Vfs& files,const std::filesystem::path& map)const {
    mountShared(files);mountLevelFiles(files,map);
}
}
