// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "game_mods.hpp"
#include "menu_font.hpp"
#include "vehicle_weapons.hpp"
#include "patch_api.hpp"
namespace bf { class JeepLiveWorld; }

namespace mobile {
using AdditionalModes=std::map<std::string,std::string>;
bf::MenuLexicon activeLexicon(const bf::GameModActivation&,bf::Vfs&,AdditionalModes&);
// The overlay only lives for one Match. Its archive is never installed into
// a mod's directory and is never part of another activation's search paths.
class ModOverlay {
    std::filesystem::path file,catalogFile;
    int fileLock=-1,catalogLock=-1;
    std::map<std::string,std::string> visualSources;
    std::map<std::string,std::string> aliases;
    std::shared_ptr<void> library;
    bf::VehicleLoadBindings bindings;
    bool traceMounts=false;
    std::map<std::string,std::string> sharedMuzzles;
    std::map<std::string,float> ranges;
    std::map<std::string,std::vector<bf::V3>> attachmentOffsets;
    std::string level;
public:
    ModOverlay()=default;
    ModOverlay(const ModOverlay&)=delete;
    ~ModOverlay();
    void mount(const bf::GameModActivation&,bf::Vfs&,const std::string& mode);
    std::unique_ptr<bf::Vfs> vehicleView(const bf::GameModActivation& active,const bf::Vfs&,
                                        const std::filesystem::path& level)const;
    const std::string& visualSource(const std::string& file,const std::string& name)const;
    void resolveSources(bf::VehicleModels& models)const;
    void bindWorld(bf::JeepLiveWorld& world)const;
    void bindAttachments(const bf::VehicleWeaponCatalog&);
    const auto& visualOffsets()const{return attachmentOffsets;}
    const auto& distantEffects()const{return ranges;}
    const auto& muzzleSources()const{return sharedMuzzles;}
    bool mountedTracers()const{return traceMounts;}
    const bf::VehicleLoadBindings& vehicleBindings()const{return bindings;}
};
}
