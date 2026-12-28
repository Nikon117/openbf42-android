# Expansions and mods

[Home](../README.md) · [Build guide](build.md) · [简体中文](zh-CN.md#安装模组)

## Installing a mod

1. Start OpenBF42 once, wait for the game files to unpack, then close it.
2. In internal storage, open `Android/data/org.openbf42.mobile/files/OpenBF42/` and enter `Mods`. If you can't browse `Android/data`, look for the **OpenBF42** shortcut in the sidebar of Android’s system file picker. It opens `Mods` directly.
3. Copy the entire mod folder alongside `bf1942`. For Forgotten Hope, check that `init.con` is at `Android/data/org.openbf42.mobile/files/OpenBF42/Mods/FH/init.con`.
4. Restart the app, open **Custom Game**, select the mod and tap **Activate**.

## Tested games and mods

The base game and both official expansions, **The Road to Rome** (`XPack1`) and **Secret Weapons of WWII** (`XPack2`), have been tested. The community mods below were tested on selected maps. Coverage varies by map and mode. Online multiplayer is untested.

| Mod | Folder | Additional content |
| --- | --- | --- |
| Forgotten Hope 0.7 | `FH` | — |
| Forgotten Hope Secret Weapon (FHSW) 0.81 | `FHSW` | FH 0.7 and FH Fan Mappack 6 |
| Desert Combat 0.7 | `DesertCombat` | — |
| Desert Combat Final | `DC_Final` | Desert Combat 0.7 |
| DC Extended 0.9 | `DC_Extended` | Desert Combat 0.7 |
| DCFX (Joint Arsenals) 1.a | `DCFX` | Desert Combat 0.7, DC Final, DC Extended |
| DCFX (Joint Arsenals) .2a.1b | `DCFX_2a1b` | Desert Combat 0.7, DC Final, DC Extended |
| BF2 1.0 | `BF2` | — |
| Battlefield Heroes 5.3F | `bfheroes` | — |
| GCN Mario Kart v12F | `GCN_Mario_Kart` | — |
| Battlegroup42 1.8 | `battlegroup42` | — |
| Battlefield 1918 3.4b | `bf1918` | — |
| Battlefield 1917–1922 (Russian Civil War) 1.1 | `bf1919` | Battlefield 1918 |
| Fragfield Extended 2.1 | `FX` | — |
| ParallelWorld 0.62 | `ParallelWorld` | — |
| Anthology 1.0 | `1.43Collection` | Both official expansions |

## FHSW single-player support

Install **Forgotten Hope 0.7** and **FH Fan Mappack 6** before activating **FHSW 0.81**. Some FHSW levels contain only changes to an FH map and rely on the original terrain. Put the mappack level archives in `FH/Archives/bf1942/levels/`. The example below shows the folders in internal storage.

```text
Android/data/org.openbf42.mobile/files/OpenBF42/
└── Mods/
    ├── bf1942/
    ├── FH/
    │   ├── init.con
    │   └── Archives/bf1942/levels/    (FH Fan Mappack 6 .rfa files)
    └── FHSW/
        └── init.con
```

The [FHSW compatibility module](../android/compat/fhsw.cpp) loads only when FHSW is active. It resolves missing or conflicting AI references for vehicles and gun crews, matches navigation data to vehicle classes and connects map-specific kits, seats and sights to their templates.

For example, Adak Race shares its terrain with Adak Island. The engine [checks that the terrain matches](../android/compat/fhsw_adak.hpp) before reusing Adak Island’s navigation data. The race keeps its own start positions, vehicles and objectives. These changes apply to the running session and leave the original RFA archives untouched.
