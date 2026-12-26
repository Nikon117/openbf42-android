# Building on Windows

[Home](../README.md) · [Mods](mods.md) · [简体中文](zh-CN.md#在-windows-上构建)

Use a Windows PC with your own installation of Battlefield 1942. The app runs on Android 8.0 or later. Most modern phones use `arm64-v8a`. For an x86-64 Android emulator, choose `x86_64`.

[Game files](#where-to-put-the-game-files) · [Build tools](#build-tools) · [Build and install](#build-and-install)

## Where to put the game files

Keep your PC game outside the source checkout. The `--game` argument points to the folder containing the executable, `Movies` and `Mods`. For example, if the executable is `D:\Games\Battlefield 1942\BF1942.exe`, enter `D:\Games\Battlefield 1942` when prompted.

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

The build reads gameplay tables from a supported `BF1942.exe`, `BF1942.org` or `BF1942_w32ded.exe` in this folder. One matching executable is required even with `--native-only`. The executable stays on your PC.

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

The build produces `build/android/OpenBF42-Android.apk`. This debug-signed APK contains your game data. Keep it for personal use.

Copy the APK to your device and open it to install. If you use USB debugging and have Android SDK Platform Tools installed, you can install it from PowerShell with one device connected.

```powershell
& "$env:ANDROID_HOME\platform-tools\adb.exe" install -r "build\android\OpenBF42-Android.apk"
```

Launch the app and wait for the base game to unpack. Select **Singleplay → Instant Battle** for [your first match](../README.md#your-first-match).
