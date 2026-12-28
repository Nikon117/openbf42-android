// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai_object_declarations.hpp"
#include "binary.hpp"
#include "level_object_scripts.hpp"
namespace bf {
std::vector<AiStartupDiagnostic> loadAiObjectDeclarations(Vfs& assets,AiTemplateRegistry& objects,AiWeaponTemplateRegistry* weapons,
        const std::vector<AiStartupCommand>& roundTemplates){
    std::vector<AiObjectConEntry> files;
    for(const auto& path:assets.names()){
        if(path.rfind("objects/",0)==0&&path.find("/ai/")!=std::string::npos)files.push_back({path,true});
    }
    struct PendingPlugin {std::string owner,name;AiDeclarationSource source;};
    std::vector<PendingPlugin> deferred;
    auto apply=[&](const AiStartupCommand& command)->AiStartupCommandResult{
        const auto name=canonical(command.name);
        AiDeclarationSource source{command.source.file,command.source.line};
        AiCommandResult result;
        if(name.rfind("aitemplate",0)==0)result=objects.command(command.name,command.args,source);
        else if(weapons&&name.rfind("weapontemplate.",0)==0)result=weapons->command(command.name,command.args,source);
        else return {AiStartupCommandStatus::Applied,{}};
        if(result.status==AiCommandStatus::Applied)return {AiStartupCommandStatus::Applied,{}};
        if(name=="aitemplate.addplugin"&&command.args.size()==1&&objects.activeTemplate()&&
           !objects.plugin(command.args[0])){
            deferred.push_back({objects.activeTemplate()->name,command.args[0],source});
            return {AiStartupCommandStatus::Applied,{}};
        }
        return {AiStartupCommandStatus::Rejected,result.diagnostic};
    };
    AiStartupConsole console([&](const std::string& file)->std::optional<std::string>{
        if(!assets.contains(file))return {};
        return assets.text(file);
    },apply);
    console.projectCommand=[](const std::string& key){return key.rfind("aitemplate",0)==0||key.rfind("weapontemplate.",0)==0;};
    console.relativePaths=true;console.constant=originalAiStartupConstant;
    console.readProperty=[&](const std::string& key){return assets.levelScriptMode.readProperty(key);};
    runLevelObjectScripts(assets,assets.levelPrefix(),console);
    for(const auto& file:originalAiObjectConOrder("",files,true))
        demand(console.run({file}),("Cannot read AI declarations in "+file).c_str());
    runLevelStaticObjects(assets,assets.levelPrefix(),console);
    // Run the mode's overrides after all base templates have been declared.
    // Never scan inactive modes or execute gameplay scripts a second time.
    for(const auto& command:roundTemplates){
        auto result=apply(command);
        if(result.status!=AiStartupCommandStatus::Applied)
            console.diagnostics.push_back({command.source,std::move(result.diagnostic),true});
    }
    // A package can reference a plugin declared in a later vehicle file.
    // Fill unresolved slots only. Retain explicit overrides and the active
    // template for any caller that continues executing the startup console.
    auto last=objects.activeTemplate();
    for(const auto& item:deferred){
        auto* owner=objects.definition(item.owner);
        auto* plugin=objects.plugin(item.name);
        if(!owner||!plugin||plugin->retired){
            console.diagnostics.push_back({{item.source.file,item.source.line},"TemplatePlugIn does not exist: "+item.name,true});
            continue;
        }
        if(owner->plugins[plugin->slot])continue;
        objects.command("aiTemplate.active",{item.owner},item.source);
        objects.command("aiTemplate.addPlugIn",{item.name},item.source);
    }
    if(!deferred.empty())objects.command("aiTemplate.active",{last?last->name:std::string{}});
    return std::move(console.diagnostics);
}
}
