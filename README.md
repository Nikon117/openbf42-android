# OpenBF42 Android

An independent Android port of [OpenBF42 Client](https://github.com/Toresu45/openbf42-client) for playing **Battlefield 1942** with bots. It uses the original game's menus, maps and mod files. The Android controls support touch, motion aiming, flight calibration and separate layouts for infantry, ground vehicles, fixed guns, aircraft and ships. [BFNav](src/bfnav) handles bot navigation on land, at sea and in the air.

**Online multiplayer has not been tested.** This Android build is designed for offline matches, including local co-op games with bots. It does not request internet access.

## Getting started

You need your own installed copy of Battlefield 1942. This repository contains the engine source. It does not include game files, mod archives, CD keys or a ready-to-play APK.

After building and installing the app, open **Singleplay → Instant Battle**. Hold the top left corner to open **Mobile Settings**, or tap **Setup** in the touch controls. Use **Flight → Set neutral** to calibrate the phone for flying, then tap **Save**.

To add a mod, open **OpenBF42** in the Android Files app. This location already shows the `Mods` directory. Place the mod folder next to `bf1942`. Each mod must have its own `init.con` directly inside its folder. For example, the Files app should show `OpenBF42/FH/init.con`. Restart the app and select the mod under **Custom Game → Activate**.

On first launch the app extracts the base game from your locally built APK. The usual on-device directory is `Android/data/org.openbf42.mobile/files/OpenBF42/Mods/` under internal shared storage. If Android restricts direct access, use the **OpenBF42** entry in Files. It opens the same mod directory.

## Tested games and mods

The base game and both official expansions, **The Road to Rome** (`XPack1`) and **Secret Weapons of WWII** (`XPack2`), have been tested. The nine community mods below were tested on selected maps. Coverage varies by map and mode.

| Mod | Folder | Additional content |
| --- | --- | --- |
| Forgotten Hope 0.7 | `FH` | — |
| Forgotten Hope Secret Weapon (FHSW) 0.81 | `FHSW` | FH 0.7 and FH Fan Mappack 6 |
| Desert Combat 0.7 | `DesertCombat` | — |
| Battlegroup42 1.8 | `battlegroup42` | — |
| Battlefield 1918 3.4b | `bf1918` | — |
| Battlefield 1917–1922 (Russian Civil War) 1.1 | `bf1919` | Battlefield 1918 |
| Fragfield Extended 2.1 | `FX` | — |
| ParallelWorld 0.62 | `ParallelWorld` | — |
| Anthology 1.0 | `1.43Collection` | Both official expansions |

### FHSW single-player support

FHSW uses custom AI definitions and map-specific vehicle and weapon variants. A separate [engine compatibility module](android/compat/fhsw.cpp) loads only when FHSW is active. It resolves missing or conflicting AI references for vehicles and gun crews, matches pathfinding data to the correct vehicle class and connects map-specific kits, seats and sights to their templates.

For example, Adak Race uses the terrain from Adak Island. The module [checks that the terrain matches](android/compat/fhsw_adak.hpp) before reusing navigation data. The race keeps its own start positions, vehicles and objectives. The corrections apply to the active session and leave the original RFA archives untouched.

Place the FH Fan Mappack 6 level archives in `Mods/FH/Archives/bf1942/levels/`. Some FHSW levels contain just the changes to an FH map and need the underlying terrain from FH.

## Building on Windows

- Use Python 3.10 or later, JDK 17 or 21, Git for Windows and MSYS2 with `make`, `diffutils`, `tar`, `gawk` and `sed`. Set `MSYS2_ROOT` if MSYS2 is installed outside its default location.
- Set `ANDROID_HOME` to the Android SDK directory. Install SDK Platform 35, Build Tools 35.0.0, CMake 3.22.1 and NDK 27.2.12479018.
- For APK packaging, put `ffmpeg` on the system path or install `imageio-ffmpeg`. The native build downloads and checks the FFmpeg 7.1.5 source separately. Set `OPENBF42_FFMPEG_SOURCE` to the original `ffmpeg-7.1.5.tar.xz` archive for an offline build.

### Where to put the game files

**Supply your own Windows installation of Battlefield 1942.** Keep it outside the source checkout. The game can be on any drive. Pass the directory that contains the executable, `Movies` and `Mods` to `--game`. For example, if the executable is `D:\Games\Battlefield 1942\BF1942.exe`, the value of `--game` is `D:\Games\Battlefield 1942`.

Keep the original folder hierarchy. The build uses these files from the installation.

```text
<game-root>/
├── BF1942.exe
├── Movies/
│   └── Intro.bik
└── Mods/
    └── bf1942/
        ├── init.con
        ├── lexiconAll.dat
        ├── Archives/            (all .rfa files, including subfolders)
        ├── Movies/
        │   └── background.bik
        ├── Music/               (original .bik tracks)
        └── Settings/
            ├── Default/         (original .con files)
            ├── Profiles/
            │   └── Default/     (original .con files)
            ├── Default.con
            ├── GeneralOptions.con
            ├── ServerSettings.con
            ├── Sound.con
            └── VideoDefault.con
```

The build reads gameplay tables from a supported `BF1942.exe`, `BF1942.org` or `BF1942_w32ded.exe` in the game root. You need one matching executable for every build, including `--native-only`. The executable stays on your PC. A full APK build also needs the game data shown above. Expansions and community mods are optional and are installed separately on Android.

### Build the app

Open PowerShell in the source checkout, where `android/build.py` is located. At the prompt, paste the full path to your game root without surrounding quotes.

```powershell
$game = Read-Host "Battlefield 1942 installation folder"
python android/build.py --game "$game" --abi arm64-v8a
```

Use `--abi x86_64` for an x86-64 emulator or `--abi both` for both architectures. Add `--native-only` to build the native libraries without packaging game data.

The local build writes a debug-signed APK to `build/android/OpenBF42-Android.apk`. It contains files from your game installation. Keep it for personal use and share the engine source separately.

## License and credits

Based on [OpenBF42 Client by Toresu45](https://github.com/Toresu45/openbf42-client/tree/64ef32c953b2c663564dc93999b3a2bd2d751e31). The project is distributed under [GPL-3.0-or-later](LICENSE). See [third-party notices](THIRD_PARTY.md) for library and artwork credits. Game content and mods remain the property of their respective owners.
