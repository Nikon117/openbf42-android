// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game_mods.hpp"
namespace mobile {
// Resolve loose media in active mod order. Legacy configs legitimately use
// "../bf1942/...", but an imported config must not select files outside Mods.
inline std::filesystem::path modMedia(const bf::GameModActivation& game,std::string name,bool movie){
    namespace fs=std::filesystem;
    if(name.empty())return {};
    name=bf::canonical(name);
    if(!fs::path(name).has_extension())name+=".bik";
    if(fs::path(name).extension()!=".bik")return {};
    if(name.find('/')==std::string::npos)name=(movie?"movies/":"music/")+name;
    auto path=game.resolveFile(name);
    if(!path.empty()){
        std::error_code ec;
        auto allowed=fs::weakly_canonical(game.dataDirectory()/"Mods",ec);
        if(ec)return {};
        auto full=fs::weakly_canonical(path,ec);
        if(ec||!fs::is_regular_file(full,ec))return {};
        // Emulated storage accepts "mods" and "Mods" for the same inode.
        // Compare actual ancestors after resolving links, not path spelling.
        for(auto parent=full.parent_path();!parent.empty()&&parent!=parent.root_path();parent=parent.parent_path()){
            if(fs::equivalent(parent,allowed,ec))return full;
        }
    }
    // Base music and background were converted at packaging time.
    auto stem=fs::path(name).stem().string();
    if(movie&&stem!="background")return {};
    auto fallback=game.dataDirectory()/"Media"/(stem+(movie?".yuv":".m4a"));
    return fs::is_regular_file(fallback)?fallback:fs::path{};
}
}
