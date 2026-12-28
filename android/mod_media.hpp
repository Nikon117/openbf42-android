// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game_mods.hpp"
namespace mobile {
inline std::filesystem::path checkedModMedia(const std::filesystem::path& data,const std::filesystem::path& path){
    namespace fs=std::filesystem;
    if(!path.empty()){
        std::error_code ec;
        auto allowed=fs::weakly_canonical(data/"Mods",ec);
        if(ec)return {};
        auto full=fs::weakly_canonical(path,ec);
        if(ec||!fs::is_regular_file(full,ec))return {};
        // Emulated storage accepts "mods" and "Mods" for the same inode.
        // Compare actual ancestors after resolving links, not path spelling.
        for(auto parent=full.parent_path();!parent.empty()&&parent!=parent.root_path();parent=parent.parent_path()){
            if(fs::equivalent(parent,allowed,ec))return full;
        }
    }
    return {};
}
// Resolve loose media in active mod order. Legacy configs legitimately use
// "../bf1942/...", but an imported config must not select files outside Mods.
enum class MediaUse {MenuMovie,Intro,Music};
inline std::string menuMovieStem(std::string name){
    name=bf::canonical(name);
    if(name.size()>4&&name.compare(name.size()-4,4,".bik")==0)name.resize(name.size()-4);
    if(!name.empty()&&name.find('/')==std::string::npos)name="movies/"+name;
    return name;
}
inline std::filesystem::path modMedia(const bf::GameModActivation& game,std::string name,MediaUse use){
    const bool movie=use!=MediaUse::Music;
    namespace fs=std::filesystem;
    if(name.empty())return {};
    name=bf::canonical(name);
    // LoadScreen metadata is relative to Menu/Texture, whereas a mod
    // may also name a sibling's music via ../<mod>/Music.
    if(name.rfind("../../mods/",0)==0)name.erase(0,6);
    if(name.rfind("menu/texture/",0)==0)name=bf::originalArchivePath(name);
    // VariablePicture and BfBinkNode can spell the same menu resource
    // with or without the BIK suffix. Try all local forms before touching
    // a parent mod. Only menu surfaces can use a still as an override.
    if(use==MediaUse::MenuMovie){
        name=menuMovieStem(name);
        auto resolve=[&](const fs::path& root)->fs::path{
            for(auto extension:{".bik",".dds",".tga"}){
                auto file=bf::gameModFile(root,name+extension);
                auto path=checkedModMedia(game.dataDirectory(),file);
                if(!path.empty())return path;
            }
            return {};
        };
        if(name.rfind("mods/",0)==0){
            if(auto path=resolve(game.dataDirectory());!path.empty())return path;
        }else for(const auto& root:game.searchRoots()){
            if(auto path=resolve(root);!path.empty())return path;
        }
    }
    if(!fs::path(name).has_extension())name+=".bik";
    if(fs::path(name).extension()!=".bik")return {};
    if(name.find('/')==std::string::npos)name=(movie?"movies/":"music/")+name;
    auto path=name.rfind("mods/",0)==0?bf::gameModFile(game.dataDirectory(),name):game.resolveFile(name);
    if(auto full=checkedModMedia(game.dataDirectory(),path);!full.empty())return full;
    // Base music and background were converted at packaging time.
    auto stem=fs::path(name).stem().string();
    if(movie&&stem!="background")return {};
    auto fallback=game.dataDirectory()/"Media"/(stem+(movie?".yuv":".m4a"));
    return fs::is_regular_file(fallback)?fallback:fs::path{};
}
inline std::filesystem::path modIntro(const bf::GameModActivation& game){
    const auto& mod=game.mod();
    if(bf::canonical(mod.introMovie)!="movies/intro.bik"){
        auto declared=modMedia(game,mod.introMovie,MediaUse::Intro);
        if(!declared.empty())return declared;
    }
    // Some mods supply Movies/Intro.bik but do not register the menu
    // command. Look inside this mod before using the base game movie.
    auto local=modMedia(game,"Mods/"+mod.id+"/Movies/Intro.bik",MediaUse::Intro);
    if(!local.empty())return local;
    auto base=bf::gameModFile(game.dataDirectory(),"Movies/Intro.bik");
    std::error_code ec;
    return std::filesystem::is_regular_file(base,ec)?base:std::filesystem::path{};
}
}
