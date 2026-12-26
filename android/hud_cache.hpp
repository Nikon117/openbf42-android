// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "hud_profile.hpp"
#include <algorithm>
#include <tuple>

namespace mobile {
// Match-local caches of pure menu graph results. Clock advancement, hits,
// targeting, controls and icon positions are still sampled on every frame.
// Store actual input values rather than a hash or a simulation tick number.
struct HudCache {
    static bool sameWeapon(const bf::VehicleWeaponHudSample& x,const bf::VehicleWeaponHudSample& y){
        auto key=[](const auto& w){
            return std::tie(w.templateName,w.currentAmmo,w.totalAmmo,w.maximumAmmo,w.magazinesRemaining,
                w.unlimited,w.reloadRemaining,w.fireRemaining,w.reloadTime,w.firePeriod,
                w.heat,w.deviation,w.available,w.hasFiringTimers);
        };
        return key(x)==key(y);
    }
    static bool sameSeat(const bf::VehicleHudSeat& x,const bf::VehicleHudSeat& y){
        auto key=[](const auto& s){
            return std::tie(s.id,s.x,s.y,s.occupied,s.hasPlayer,s.localPlayer,s.sameTeam,s.playerName,s.playerId);
        };
        return key(x)==key(y);
    }
    static bool sameEquipment(const bf::HudView& x,const bf::HudView& y){
        auto actor=[](const auto& v){
            return std::tie(v.alive,v.occupied,v.spawnMenu,v.spawnPanelReady,v.team,v.kit,v.pose,v.heldKit,
                v.soldierHitPoints,v.soldierMaxHitPoints,v.nearHealing,v.nearAmmunition,v.nearRepair,
                v.nearCapturableFlag,v.recovery.kind,v.recovery.fraction,v.selectingWeapon,
                v.highlightedWeapon,v.activeWeapon,v.weaponIcons);
        };
        auto vehicle=[](const auto& v){
            const auto& d=v.vehicle;
            return std::tie(v.vehicleHitPoints,v.vehicleMaxHitPoints,v.vehicleCriticalDamage,v.vehicleIcon,
                v.vehiclePlayersVisible,v.turret.visible,v.turret.rotation,d.icon,d.primaryAmmoIcon,
                d.secondaryAmmoIcon,d.positionX,d.positionY,d.weaponIcons,d.primaryAmmoBar,
                d.secondaryAmmoBar,d.hasTurretIcon);
        };
        auto equipment=[](const auto& v){
            const auto& d=v.soldierWeapon;
            return std::tie(v.hasSoldierWeapon,d.type,d.barSize,d.x,d.y,d.textX,d.textY,d.hasMag,d.bar,d.fill,d.icon);
        };
        // The reticle and the scope are live passes outside paint(...,false).
        return actor(x)==actor(y)&&vehicle(x)==vehicle(y)&&equipment(x)==equipment(y)&&
            sameWeapon(x.soldierAmmo,y.soldierAmmo)&&
            std::equal(x.weapons.begin(),x.weapons.end(),y.weapons.begin(),y.weapons.end(),sameWeapon)&&
            std::equal(x.seats.begin(),x.seats.end(),y.seats.begin(),y.seats.end(),sameSeat);
    }
    static bool sameDeployment(const bf::SpawnMenuView& x,const bf::SpawnMenuView& y){
        return x.lists.empty()&&y.lists.empty()&&x.shown==y.shown&&x.alive==y.alive&&x.team==y.team&&
            x.includeKitPanel==y.includeKitPanel&&x.includeScoreboard==y.includeScoreboard&&
            x.includeTeamSelection==y.includeTeamSelection&&x.mouseX==y.mouseX&&x.mouseY==y.mouseY&&
            x.numbers==y.numbers&&x.strings==y.strings;
    }
    std::optional<bf::SpawnMenuView> deployment;
    std::optional<bf::HudView> previous;
    bf::SpawnMenuFrame equipment;
    float gutter=0;
    const bf::SpawnMenuFrame& panel(const bf::HudProfile& hud,const bf::KitMenuProfile& kits,
                                   bf::HudView&& view,float edge){
        if(!previous||gutter!=edge||!sameEquipment(*previous,view)){
            auto next=hud.paint(view,kits,false,edge);
            previous=std::move(view);
            equipment=std::move(next);
            gutter=edge;
        }
        return equipment;
    }
};
}
