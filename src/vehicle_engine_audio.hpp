// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "gameplay_audio.hpp"
namespace bf {
class JeepLiveWorld;
// One binding per authored Engine sound performance. No vehicle or map names
// participate in discovery; repeated instances share scripts and PCM samples.
struct VehicleEngineSoundBinding {
    size_t model,node;
    std::string performance;
    bool attachToListener=false;
    std::shared_ptr<const VehicleSoundScript> script;
};
struct VehicleEngineSounds {
    std::vector<VehicleEngineSoundBinding> bindings;
    std::vector<std::string> issues;
    std::vector<std::string> notes; // Original rejected SSC commands, with source/line.
    static VehicleEngineSounds load(Vfs&,const VehicleModels&,GameplaySoundBank&);
    static std::string resolveScript(Vfs&,GameplaySoundBank&,const std::string& path,const std::string& node);
    void preload(Vfs&,const VehicleModels&,GameplaySoundBank&);
    void bindLive(const JeepLiveWorld&);
    std::vector<std::shared_ptr<const VehicleSoundScript>> definitions() const;
    std::vector<EngineSoundInput> inputs(const JeepLiveWorld&) const;
    void inputs(const JeepLiveWorld&,std::vector<EngineSoundInput>&)const;
private:
    // A directly declared script is shared by all instances. Only a missing
    // declaration may resolve to a complete indexed set for repeated mounts.
    struct Program {
        std::string path;
        std::shared_ptr<const VehicleSoundScript> script;
    };
    using Programs=std::vector<Program>;
    std::map<std::pair<std::string,std::string>,Programs> prepared;
    void bindModel(const VehicleModel&,size_t);
    size_t inspected=0;
};
}
