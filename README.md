<p align="center"><img src="resources/OpenBF42.png" width="56" alt=""></p>

<h1 align="center">OpenBF42 Android</h1>

<p align="center">Play <strong>Battlefield 1942</strong> offline with bots on Android using your own PC game files.</p>

<p align="center">
  <a href="docs/build.md"><strong>Build</strong></a> ·
  <a href="docs/mods.md">Mods</a> ·
  <a href="https://github.com/Nikon117/openbf42-android/releases/tag/v1.0.3">v1.0.3</a> ·
  <a href="docs/zh-CN.md">简体中文</a>
</p>

![First-person view of two aircraft on the Allied carrier at Midway, with the Android touch controls visible](docs/images/midway.png)

<p align="center"><em>Midway · Allied carrier deck · Android emulator</em></p>

## Your first match

You only need the [`Movies` and `Mods` folders](docs/build.md#where-to-put-the-game-files) from your PC game.

1. Install the [debug-signed APK](https://github.com/Nikon117/openbf42-android/releases/download/v1.0.3/OpenBF42-Android-v1.0.3-base-debug-signed.apk). Open it once, close it, then copy both folders into `Android/data/org.openbf42.mobile/files/OpenBF42/`.
2. Reopen the game, choose **Singleplay → Instant Battle** in the original menu and pick a map.
3. Tap **Setup** in a match or hold the top-left corner to open **Mobile Settings**.

Use **Edit layout** to customize the controls for infantry, ground vehicles, fixed guns, aircraft and ships. For gyro flight, hold your phone sideways at a comfortable angle, tap **Flight → Set neutral** and wait for calibration to finish before tapping **Save**.

![Mobile Settings showing a floating joystick and separate gyro sensitivity sliders for infantry, vehicles, fixed guns and aircraft](docs/images/controls.png)

## Maps, mods and bots

Both official expansions and [community mods](docs/mods.md#tested-games-and-mods) have been tested on selected maps. [FHSW 0.81](docs/mods.md#fhsw-single-player-support) has dedicated single-player support for vehicle crews, weapons and navigation.

To [install a mod](docs/mods.md), copy its folder next to `bf1942` in `Android/data/org.openbf42.mobile/files/OpenBF42/Mods/`. Restart the game and select **Custom Game → Activate**.

[BFNav](src/bfnav) guides bots on land, at sea and in the air. You can play local co-op with bots. **Online multiplayer is untested.** The app does not request internet access.

If you run into a problem, please [open an issue](https://github.com/Nikon117/openbf42-android/issues).

---

An independent port of [OpenBF42 Client by Toresu45](https://github.com/Toresu45/openbf42-client/tree/64ef32c953b2c663564dc93999b3a2bd2d751e31) · [GPL-3.0-or-later](LICENSE) · [Third-party notices](THIRD_PARTY.md)

Battlefield 1942 and community mod content belong to their respective owners.
