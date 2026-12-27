# Building on Windows

[Home](../README.md) · [Mods](mods.md) · [简体中文](zh-CN.md#在-windows-上构建)

Use a Windows PC with your own installation of Battlefield 1942. The app runs on Android 8.0 or later. Most modern phones use `arm64-v8a`. For an x86-64 Android emulator, choose `x86_64`.

[Base APK](#use-the-unsigned-base-apk) · [Game files](#where-to-put-the-game-files) · [Build tools](#build-tools) · [Build and install](#build-and-install)

## Use the unsigned base APK

Download the base APK and the matching source ZIP from [Releases](https://github.com/Nikon117/openbf42-android/releases/latest). The APK includes both Android architectures and the AI and recoil tables. You only need the `Mods` and `Movies` folders from your PC game.

1. Install Python 3.10 or later, JDK 17 or 21, Android SDK Build Tools 35.0.0 and FFmpeg. Put `python`, `java` and `keytool` on your path. If you use a custom Android SDK location, set `ANDROID_HOME`. For FFmpeg you can also run `python -m pip install imageio-ffmpeg`.
2. Extract the source ZIP and double-click [Package-APK.cmd](../tools/Package-APK.cmd) in the `tools` folder. Select the unsigned APK, then the PC game folder containing `Mods` and `Movies`.
3. The script converts media, builds the asset index and signs your personal APK. Install `build/android/OpenBF42-Android.apk`. Keep this file private because it contains your game files.

To open the same file pickers from PowerShell, run `python android/build.py --base-apk`. For unattended packaging, pass both paths.

```powershell
python android/build.py --base-apk "C:\Downloads\OpenBF42-Android-v1.0.1-base-unsigned.apk" --game "D:\Games\Battlefield 1942"
```

## Where to put the game files

Keep the PC game outside the source checkout. Select the folder that contains `Movies` and `Mods`, for example `D:\Games\Battlefield 1942`. The prebuilt APK works without `BF1942.exe`.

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

When compiling the engine from source, the build script automatically reads the AI and recoil tables from a supported `BF1942.exe`, `BF1942.org` or `BF1942_w32ded.exe` in this folder. One matching executable is required even with `--native-only`. The executable stays on your PC.

The APK uses the base game data above. You can [install expansions and mods](mods.md) separately after the first launch.

## Build tools

| Tool | What to install |
| --- | --- |
| Python | 3.10 or later |
| Java | JDK 17 or 21 with `java`, `javac` and `keytool` on your path |
| Git and MSYS2 | Git for Windows and MSYS2 with `make`, `diffutils`, `tar`, `gawk` and `sed` |
| Android SDK | SDK Platform 35, Build Tools 35.0.0, CMake 3.22.1 and NDK 27.2.12479018 |
| FFmpeg | `ffmpeg` on your path or `python -m pip install imageio-ffmpeg` for APK packaging |

Set `ANDROID_HOME` to your Android SDK directory. If MSYS2 is installed outside `C:\msys64`, set `MSYS2_ROOT` to its installation folder. Run this in the MSYS2 shell to install the required utilities.

```sh
pacman -S --needed make diffutils tar gawk sed
```

The native build downloads and verifies the FFmpeg 7.1.5 source for the in-game Bink decoders. For an offline build, set `OPENBF42_FFMPEG_SOURCE` to the path of the original `ffmpeg-7.1.5.tar.xz` archive.

## Build and install

Open PowerShell in the repository root, where [android/build.py](../android/build.py) is located. Run the following commands and paste the path to your game folder without surrounding quotes.

```powershell
$game = Read-Host "Battlefield 1942 installation folder"
python android/build.py --game "$game" --abi arm64-v8a
```

Use `--abi x86_64` for an x86-64 emulator or `--abi both` for a single APK with both architectures. Add `--native-only` to compile just the native libraries.

To build the unsigned release template, use `--unsigned-base --abi both`. The build verifies the gameplay tables on your PC and leaves only empty folders under `assets/Game/`. The output is `build/android/OpenBF42-Android-base-unsigned.apk`.

The regular build produces `build/android/OpenBF42-Android.apk`. This debug-signed APK contains your game data. Keep it for personal use.

Copy the APK to your device and open it to install. If you use USB debugging and have Android SDK Platform Tools installed, you can install it from PowerShell with one device connected.

```powershell
& "$env:ANDROID_HOME\platform-tools\adb.exe" install -r "build\android\OpenBF42-Android.apk"
```

Launch the app and wait for the base game to unpack. Select **Singleplay → Instant Battle** for [your first match](../README.md#your-first-match).
