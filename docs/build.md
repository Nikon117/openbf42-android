# Building on Windows

[Home](../README.md) · [Mods](mods.md) · [简体中文](zh-CN.md#在-windows-上构建)

Both Windows build methods use only `Movies` and `Mods` from your Battlefield 1942 installation. The app runs on Android 8.0 or later. Most modern phones use `arm64-v8a`. For an x86-64 Android emulator, choose `x86_64`.

[Base APK](#use-the-unsigned-base-apk) · [Game files](#where-to-put-the-game-files) · [Build tools](#build-tools) · [Build and install](#build-and-install)

## Use the unsigned base APK

Download the unsigned base APK and the matching source ZIP from [Releases](https://github.com/Nikon117/openbf42-android/releases/latest). The APK includes the engine for both Android architectures.

1. Install Python 3.10 or later, JDK 17 or 21, Android SDK Build Tools 35.0.0 and FFmpeg. Put `python` and `java` on your path. The script locates `keytool` in the JDK when it needs to create a signing key. If you use a custom Android SDK location, set `ANDROID_HOME`. For FFmpeg you can also run `python -m pip install imageio-ffmpeg`.
2. Extract the source ZIP and double-click [Package-APK.cmd](../tools/Package-APK.cmd) in the `tools` folder. Select the unsigned APK, then the PC game folder containing `Mods` and `Movies`.
3. The script converts media, builds the asset index and signs your personal APK. Install `build/android/OpenBF42-Android.apk`. Keep this file private because it contains your game files.

To open the same file pickers from PowerShell, run `python android/build.py --base-apk`. For unattended packaging, pass both paths.

```powershell
python android/build.py --base-apk "C:\Downloads\OpenBF42-Android-v1.0.3-base-unsigned.apk" --game "D:\Games\Battlefield 1942"
```

## Where to put the game files

Select the parent folder of `Movies` and `Mods`, for example `D:\Games\Battlefield 1942`. You can copy just these two folders anywhere outside the source checkout. Keep their contents in the original directory structure.

```text
<game-root>/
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

The Android build generates and verifies the AI and recoil tables from formulas in [build.py](../android/build.py). Both packaging methods work without the PC game executable.

The APK uses the base game data above. You can [install expansions and mods](mods.md) separately after the first launch.

## Build tools

| Tool | What to install |
| --- | --- |
| Python | 3.10 or later |
| Java | JDK 17 or 21 with `java` and `javac` on your path |
| Git and MSYS2 | Git for Windows and MSYS2 with `make`, `diffutils`, `tar`, `gawk` and `sed` |
| Android SDK | SDK Platform 35, Build Tools 35.0.0, CMake 3.22.1 and NDK 27.2.12479018 |
| FFmpeg | `ffmpeg` on your path or `python -m pip install imageio-ffmpeg` for APK packaging |

Set `ANDROID_HOME` to your Android SDK directory. If MSYS2 is installed outside `C:\msys64`, set `MSYS2_ROOT` to its installation folder. Run this in the MSYS2 shell to install the required utilities.

```sh
pacman -S --needed make diffutils tar gawk sed
```

The native build downloads and verifies the FFmpeg 7.1.5 source for the in-game Bink decoders. For an offline build, set `OPENBF42_FFMPEG_SOURCE` to the path of the original `ffmpeg-7.1.5.tar.xz` archive.

## Build and install

Open PowerShell in the source folder. Run the command below and select the folder containing `Movies` and `Mods`. If both folders are already next to the source folder, the script uses them automatically.

```powershell
python android/build.py --abi arm64-v8a
```

You can also pass the path directly with `--game "D:\Games\Battlefield 1942"`. Use `--abi x86_64` for an emulator or `--abi both` for both architectures.

To compile the native libraries alone, add `--native-only`. To build an unsigned base APK for both architectures, run `python android/build.py --unsigned-base`. Neither option requires game files. The base APK is written to `build/android/OpenBF42-Android-base-unsigned.apk` with empty folders under `assets/Game/`.

The regular build produces `build/android/OpenBF42-Android.apk`. This debug-signed APK contains your game data. Keep it for personal use.

Copy the APK to your device and open it to install. If you use USB debugging and have Android SDK Platform Tools installed, you can install it from PowerShell with one device connected.

```powershell
& "$env:ANDROID_HOME\platform-tools\adb.exe" install -r "build\android\OpenBF42-Android.apk"
```

Launch the app and wait for the base game to unpack. Select **Singleplay → Instant Battle** for [your first match](../README.md#your-first-match).
