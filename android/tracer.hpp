// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "vehicle_weapons.hpp"
#include "vehicle_weapon_presentation.hpp"
#include <unordered_map>
namespace mobile {
// Cosmetic only. All state is owned by one match. No simulation transforms
// or projectile definitions are edited by the Android presentation layer.
class MountedTracers {
public:
    struct Material {
        const bf::Mesh* mesh=nullptr;
        float back=0,front=0,radius=0;
        std::string texture;
        bool additive=true;
    };
    struct Draw {
        uint64_t id=0;
        const Material* material=nullptr;
        bf::M4 transform=matrix_identity_float4x4;
        bf::V3 from{},to{},muzzle{},launch{};
        bool first=false,impact=false;
        int handPlayer=-1;
    };
    void load(bf::Vfs&,const bf::VehicleWeaponCatalog&,const std::map<std::string,std::string>&);
    void alignFlashOrigins(const bf::VehicleModels&,bf::VehicleWeaponCatalog&)const;
    bool enabled()const{return !materials.empty();}
    const Material* material(const std::string& projectile)const;
    void start(uint64_t,const bf::VehicleWeaponDefinition&,const bf::VehicleWeaponShot&,const bf::M4&,const std::string& parent,int handPlayer=-1);
    void event(const bf::VehicleWeaponEvent&,uint32_t tick);
    bool contains(uint64_t id)const{return live.count(id)!=0;}
    using HandPoint=std::function<std::optional<bf::V3>(int,const std::string&,bf::V3)>;
    void collect(std::vector<Draw>&,bf::M4 camera,float tanY,int height,uint32_t tick,const HandPoint& hand={});
    size_t activeCount()const{return live.size();}
private:
    struct Flight {
        const Material* material=nullptr;
        bf::V3 muzzle{},launch{},head{},velocity{},firstHead{};
        float widthScale=1,length=0;
        bool sampled=false,impact=false;
        int handPlayer=-1;
        std::string heldItem;
        bf::V3 attachment{};
    };
    struct LastFrame {uint64_t id;Flight shot;uint32_t tick;};
    std::map<std::string,bf::Mesh> strips;
    std::unordered_map<std::string,Material> materials;
    std::unordered_map<std::string,const bf::VehicleProjectileDefinition*> definitions;
    std::map<std::string,const bf::VehicleWeaponDefinition*> anchors;
    std::unordered_map<uint64_t,Flight> live;
    std::vector<LastFrame> stopped;
};
}
