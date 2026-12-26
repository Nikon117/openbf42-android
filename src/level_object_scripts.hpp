// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vfs.hpp"
#include "ai_startup.hpp"
#include <stdexcept>
namespace bf {
// Preserve single arguments containing spaces when adapting evaluated console
// words for the legacy typed declarations. An empty quoted argument is significant.
inline std::string levelCommandArguments(const std::vector<std::string>& words){
    std::string args;
    for(const auto& word:words){
        if(!args.empty())args+=' ';
        const bool keepQuotes=word.empty()||word.find_first_of(" \t")!=std::string::npos;
        if(keepQuotes)args+='"';
        args+=word;
        if(keepQuotes)args+='"';
    }
    return args;
}
// Projectors use separate consoles. Each one needs the same session
// variables, with the actual role and ruleset already set by the host.
// Local declarations in a run still shadow the parent exactly as usual.
inline void loadLevelScriptDefaults(const Vfs& assets,AiStartupConsole& console){
    if(!assets.levelScriptDefaults.empty()&&!console.include({assets.levelScriptDefaults}))
        throw std::runtime_error("Cannot read level script defaults: "+assets.levelScriptDefaults);
}
// Game::load begins with Init.con. Run and include share the console's
// normal relative-path, scope, selection and game-mode handling.
inline void runLevelObjectScripts(Vfs& assets,const std::string& prefix,AiStartupConsole& console){
    if(prefix.empty())return;
    loadLevelScriptDefaults(assets,console);
    const auto path=originalArchivePath(prefix+"/Init.con");
    if(assets.contains(path))console.run({path});
}
}
