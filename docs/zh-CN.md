<p align="center"><img src="../resources/OpenBF42.png" width="56" alt=""></p>

<h1 align="center">OpenBF42 Android</h1>

<p align="center">用自己的《战地 1942》电脑版游戏文件，在安卓设备上与 Bot 离线对战。</p>

<p align="center">
  <a href="#使用基础-apk"><strong>使用基础 APK</strong></a> ·
  <a href="#安装模组">模组</a> ·
  <a href="https://github.com/Nikon117/openbf42-android/releases/tag/v1.0.3">v1.0.3</a> ·
  <a href="../README.md">English</a>
</p>

![中途岛盟军航母甲板上的两架飞机，画面两侧是安卓触控按键](images/midway.png)

<p align="center"><em>中途岛 · 盟军航母甲板 · 安卓模拟器截图</em></p>

## 开始对局

安装 [Debug 签名版 APK](https://github.com/Nikon117/openbf42-android/releases/download/v1.0.3/OpenBF42-Android-v1.0.3-base-debug-signed.apk)，打开一次后关闭游戏。把电脑版的 `Mods` 和 `Movies` 文件夹复制到 `Android/data/org.openbf42.mobile/files/OpenBF42/`，再打开游戏。选择 **Singleplay → Instant Battle**，即可开始人机对战。[BFNav](../src/bfnav) 负责步兵、车辆、舰船和飞机的寻路。

对局中点 **Setup** 或长按屏幕左上角，打开手机设置。**Edit layout** 可以分别调整步兵、地面载具、固定武器、飞机和舰船的按键位置、大小与透明度。使用体感飞行时，横握手机，保持舒适的角度，点 **Flight → Set neutral**，校准完成后点 **Save**。

![英文手机设置界面，左侧为摇杆、陀螺仪和辅助瞄准，右侧为分场景灵敏度和开火振动](images/controls.png)

## 使用基础 APK

从 [GitHub Releases](https://github.com/Nikon117/openbf42-android/releases/latest) 下载同一版本的未签名基础 APK 和源码 ZIP，按以下步骤打包自己的电脑版游戏文件。

1. 在 Windows 上安装 Python 3.10 或更高版本、JDK 17 或 21、Android SDK Build Tools 35.0.0 和 FFmpeg。确保命令行能运行 `python` 和 `java`。首次签名时，脚本会自动在 JDK 中查找 `keytool`。如果没有 FFmpeg，可运行 `python -m pip install imageio-ffmpeg`。如果 Android SDK 安装在自定义位置，请设置 `ANDROID_HOME`。
2. 解压源码 ZIP，双击其中的 `tools\Package-APK.cmd`。先选基础 APK，再选包含 `Mods` 和 `Movies` 的[电脑版游戏目录](build.md#where-to-put-the-game-files)。
3. 脚本会转换影音、打包并在本机签名。将生成的 `build\android\OpenBF42-Android.apk` 安装到手机，首次启动时等待解压完成。

基础 APK 已包含 AI 和后坐力参数，无需处理游戏可执行文件。生成的个人安装包包含游戏资源，请仅供自用。

## 在 Windows 上构建

手机需运行 Android 8.0 或更高版本。请先按[构建指南](build.md)准备 Python、JDK、MSYS2 和 Android 工具链。保留电脑版游戏的[原始目录结构](build.md#where-to-put-the-game-files)，把游戏文件放在源码目录之外。

从源码制作个人安装包也只需电脑版的 `Movies` 和 `Mods` 两个文件夹。AI 和后坐力参数由构建脚本按公式生成并校验，无需提供游戏程序。

在源码根目录打开 PowerShell，运行下面的命令，选择包含这两个文件夹的上级目录。如果它们与源码文件夹同级，脚本会自动使用它们。

```powershell
python android/build.py --abi arm64-v8a
```

也可在命令末尾加上 `--game "D:\Games\Battlefield 1942"` 指定目录。使用 x86-64 模拟器时，将 `arm64-v8a` 改成 `x86_64`。生成的 `build/android/OpenBF42-Android.apk` 包含游戏资源，请仅供自用。

只编译引擎可加 `--native-only`。制作支持两种架构的未签名基础包，可运行 `python android/build.py --unsigned-base`。这两种方式都无需游戏文件。

## 安装模组

1. 确认原版游戏能正常启动后退出。
2. 在手机内部存储中打开游戏根目录 `Android/data/org.openbf42.mobile/files/OpenBF42/`，再进入 `Mods`。如果系统“文件”应用的侧栏有 **OpenBF42** 快捷入口，点开就会直接进入 `Mods`。
3. 把整个模组文件夹复制到与 `bf1942` 同级的位置。以 Forgotten Hope 为例，复制后应能找到 `Android/data/org.openbf42.mobile/files/OpenBF42/Mods/FH/init.con`。
4. 重启游戏，在 **Custom Game** 中选中模组并点 **Activate**。

已在部分地图上测试两部官方资料片和[社区模组](mods.md#tested-games-and-mods)。[FHSW 0.81 单人兼容模块](../android/compat/fhsw.cpp) 仅在启用 FHSW 时加载，处理载具、炮组的 AI 引用及寻路数据，保留原有 RFA 文件。请先安装 FH 0.7 和 FH Fan Mappack 6，详见[模组前置要求](mods.md#fhsw-single-player-support)。

**联机尚未测试。** 当前安卓应用用于本地对战，不申请联网权限。

遇到问题请在 [GitHub Issues](https://github.com/Nikon117/openbf42-android/issues) 提交反馈。

---

本项目独立移植自 Toresu45 的 [OpenBF42 Client](https://github.com/Toresu45/openbf42-client/tree/64ef32c953b2c663564dc93999b3a2bd2d751e31) · [GPL-3.0-or-later](../LICENSE) · [第三方声明](../THIRD_PARTY.md)

《战地 1942》和各模组的游戏内容归各自权利人所有。
