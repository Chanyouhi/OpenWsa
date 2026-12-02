# 屏幕阅读器与语音桥（TalkBack + OpenWsa TTS）

本目录提供 OpenWsa 的客机侧无障碍组件：让 Android 里的 **TalkBack** 真正被启用，并让它的朗读通过
宿主上的 **Tolk** 用系统正在运行的屏幕阅读器（NVDA / JAWS / SuperNova，缺省回落 SAPI）念出来。

裸 AOSP 镜像既没有会说话的无障碍服务，也没有 TTS 引擎，所以只写 `Settings.Secure` 是空的：本目录补齐
组件，`OpenWsaSystemUI/.../OpenWsaSysUiBridge.java` 补齐启用链路，`src/Client/ClientSysUiBridge.cpp`
补齐语音出口。宿主侧不需要额外的 UI 开关：`WsaClient.exe` 常驻桥接一直在跟随 Windows 屏幕阅读器状态
（`SPI_GETSCREENREADER` + Narrator 注册表），变化时向客机发 `SCREEN_READER 0/1`。

## 组件与文件

| 文件 | 作用 |
| :--- | :--- |
| `OpenWsaTtsEngine/` | 语音桥 Android TTS 引擎（包名 `org.openwsa.tts`，纯 Java，客机内不合成音频） |
| `prepare_screen_reader_apks.sh` | 下载并校验 TalkBack（Aptoide 上的 Google 原始签名包）与 eSpeak（F-Droid），产物在 `apks/` |
| `prepare_tolk.sh` | 从本项目的 Tolk 滚动发布取 `tolk.zip`，解出 x64 运行期文件到 `tolk/x64/`（不校验哈希，见下） |
| `build_tts_engine.sh` | 用 Android SDK 现场编译语音桥 APK（aapt2 + javac + d8 + zipalign + apksigner，平台密钥签名） |
| `build_and_deploy_a11y.sh` | 把三份 APK 打进镜像：TalkBack 与语音桥 → `priv-app`（系统权限），eSpeak → `app`；用平台密钥重签，写好属主/SELinux 标签与 privapp 白名单后重打包 |
| `../../scripts/Install-OpenWsaScreenReader.ps1` | Windows 侧：经 adb 安装 APK、合并无障碍设置、选默认 TTS 引擎 |
| `../../scripts/Install-OpenWsaTolk.ps1` | Windows 侧：把 Tolk 运行文件放到 `WsaClient.exe` 同级的 `Tolk\` 目录 |

`apks/`、`tolk/`、`.keys/` 都是抓取或构建产物，已在 `.gitignore` 里，不入库。

## 语音链路

```
TalkBack（或任意 App 调用 TextToSpeech）
   └─ org.openwsa.tts：TextToSpeechService.onSynthesizeText（只有真被调用才触发）
        └─ 广播 org.openwsa.tts.SAY → OpenWsaSysUiBridge
             └─ 桥接行 "TTS_SAY <base64 utf-8> [locale]"
                  └─ WsaClient：Tolk_Output() → NVDA / JAWS / SuperNova / SAPI
```

- `onStop()` → `TTS_STOP` → `Tolk_Silence()`；正常朗读按队列追加，不抢话。
- TalkBack 把一条话语视为「已说完」后继续推进队列，真正的发声时长由宿主决定。
- `Tolk.dll` 懒加载：第一次真的收到朗读才 `LoadLibrary`，找不到只记一行日志，其它功能不受影响。
- 与官方 WSA 的关系：WSA 的 TalkBack 也是绑 UserApp 的 TTS 引擎，把文本交给 Windows 的声音；
  本项目把出口换成 Tolk，因此听到的是使用者当前阅读器的语音与设置。

## 启用链路（与官方 WSA 的 SystemApp 对齐）

`OpenWsaSysUiBridge.setScreenReader()` 依次尝试：

1. `AccessibilityManager#setAccessibilityServiceEnabled(ComponentName, boolean)`（Android 14+ 系统 API，反射调用）；
2. `AccessibilityManager.mService` → `IAccessibilityManager#setAccessibilityServiceEnabled(component, enabled, userId)`；
3. 都不可用时才把状态镜像进 `Settings.Secure`。

之后用 `getEnabledAccessibilityServiceList(FEEDBACK_ALL_MASK)` 核对服务是否真的在跑，回包字段为
`TALKBACK= / FRAMEWORK= / BINDER= / RUNNING= / TTS=`；诊断命令 `A11Y_STATUS` 返回同样的信息。

TalkBack 两个包名都认，顺序上优先 WSA 随镜像带的那份 product 构建：

1. `com.google.android.accessibility.talkback`（AOSP/product）；
2. `com.google.android.marvin.talkback`（Play/GMS）。

**热键**：宿主注册 `Win + Ctrl + T`（与 WSA 相同），切换 `ScreenReaderEnabled` 并给客机发
`SCREEN_READER 0/1`；被其它程序占用时只记日志。

## 快速开始

准备客机侧载荷（Linux / macOS / WSL 均可）：

```bash
cd guest/a11y
./prepare_screen_reader_apks.sh     # TalkBack + eSpeak → apks/
./prepare_tolk.sh                   # Tolk x64 → tolk/x64/
./build_tts_engine.sh               # 语音桥 APK → apks/openwsa-tts-engine.apk（需要 Android SDK + JDK 17）
```

装进运行中的客机（Windows，OpenWsa 已启动）：

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\Install-OpenWsaTolk.ps1 -WsaDir 'D:\OpenWSA'
powershell -ExecutionPolicy Bypass -File .\scripts\Install-OpenWsaScreenReader.ps1
```

或者把组件打进镜像后整包分发（WSL，root + `qemu-img` / `e2fsprogs` / `attr`）：

```bash
sudo ./build_and_deploy_a11y.sh \
    --system     /mnt/d/OpenWSA/system.vhdx \
    --system-ext /mnt/d/OpenWSA/system_ext.vhdx \
    --product    /mnt/d/OpenWSA/product.vhdx \
    -o /mnt/d/OpenWSA/a11y_out
```

只给 `--system` 也能用（退化成全部放进 system，见下面的放置表）。签名默认就用仓库的平台密钥
（`openwsa_platform.jks` / 别名 `openwsa_platform` / 口令 `openwsa`，与 `guest/overlays`、`tools/a15` 同一套），
密钥不存在会按同一参数现场生成；需要原样拷贝不重签时加 `--no-sign`。

`Install-OpenWsaScreenReader.ps1` 支持 `-Uninstall`、`-NoEnable`、`-SkipTalkBack`、`-SkipTts`、
`-SkipTtsBridge`、`-Locale <tag>`、`-ProductTalkBackApk <path>`（直接装 WSA 镜像里那份 product TalkBack）、
`-AdbPath <adb.exe>`、`-ApkDir <目录>`；`Install-OpenWsaTolk.ps1` 支持 `-WsaDir`、`-SourceDir`、`-Uninstall`。
`Install-OpenWsaTolk.ps1` 支持 `-Uninstall`；不传 `-WsaDir` 时从已注册的 `OpenWsa.AndroidSubsystem`
包或正在运行的 `WsaClient` 推断。

## 放置与权限

`build_and_deploy_a11y.sh` 按「与官方 WSA 同位置、与仓库现有组件同权限」的规则落位：

| 组件 | 分区与目录 | 权限 / 属主 / SELinux | 说明 |
| :--- | :--- | :--- | :--- |
| TalkBack | `<product>/priv-app/OpenWsaTalkBack/TalkBack.apk` | `0644`、`0:0`、`u:object_r:system_file:s0`；需要时自动写 `etc/permissions/privapp-permissions-<pkg>.xml` | 官方 WSA 把 TalkBack 放在 `/product`；当前 17.1.0 不请求任何签名/特权权限，所以不产生白名单文件，换成别的版本也不会漏 |
| 语音桥 | `<system_ext>/app/OpenWsaTtsBridge/openwsa-tts-engine.apk` | 同上（普通 app，不在 priv-app） | TTS 引擎只需要 `android.intent.action.TTS_SERVICE`，不需要特权 |
| eSpeak | `<system_ext>/app/OpenWsaTtsEspeak/espeak.apk` | 同上 | 离线兜底引擎 |

回退顺序：没有 `--product` 时 TalkBack 进 `system_ext/priv-app`，再没有就进 `system/priv-app`；
没有 `--system-ext` 时语音组件进 `system/app`。分区根目录形态不统一时（`system/` 前缀或直接
`priv-app/`），脚本按现有目录判断，不会写错层级。

**签名**：三个 APK 默认都用平台的 `openwsa_platform.jks` 重签（v1/v2/v3，签名后立即 `apksigner verify`），
与 `SystemUIApp` / `SystemApp` / `UserApp` / RRO 的签名一致；密钥目录 `/mnt/f/OpenWsaBuild/a15/keys`、
别名与口令都可用 `OPENWSA_PLATFORM_KEY_DIR` / `OPENWSA_PLATFORM_KEYSTORE` / `OPENWSA_PLATFORM_KEY_ALIAS` /
`OPENWSA_PLATFORM_KEY_PASS` 覆盖，`--platform-key*` 也仍可临时指定。

**系统权限**：语音桥与 TalkBack 都放在 `priv-app`，脚本总会写 `etc/permissions/privapp-permissions-<包名>.xml`；
语音桥声明了 `WRITE_SECURE_SETTINGS`（用于把系统默认引擎指回自己），白名单里就是这一项；
TalkBack 17.1.0 不请求签名/特权权限，白名单文件里只有一行说明注释。

ADB 安装路线（`scripts/Install-OpenWsaScreenReader.ps1`）不改镜像，APK 落在客机 `/data`，属于普通用户应用，
没有系统特权；适合先验证，确认可用后再走镜像路线。

## 解锁前可用（第一次解锁之前）

Android 的「第一次解锁」之前只有 direct-boot aware 的组件能跑，凭据加密存储（含 `Settings.Secure`）
还不可读写。这条链路按此设计：

- **组件**：TalkBack（应用与 `TalkBackService`）、eSpeak 的 `TtsService`、以及本项目的语音桥
  （应用与 `OpenWsaTtsService`）都是 `directBootAware="true"`，可以在锁屏状态下被绑定/启动；
  语音桥不碰任何存储，只走桥接通道。
- **开关**：`OpenWsaSysUiBridge.setScreenReader()` 先调用无障碍框架（`setAccessibilityServiceEnabled`），
  这一步不依赖 CE 存储，解锁前就能生效；写 `Settings.Secure` 的那段改成了「尽力而为」，失败只记日志，
  并在 `ACTION_USER_UNLOCKED` 后自动重放一次，把持久化镜像与默认 TTS 引擎补上。
- **语音**：语音桥在 `onCreate` 里检查默认引擎，为空或指向未安装的包时把自己设为默认（有
  `WRITE_SECURE_SETTINGS` 时立即生效）；解锁前读不到该设置时，`TextToSpeech` 会回落到排名最高的引擎，
  也就是这份桥，所以 TalkBack 仍能出声。用户显式选过的引擎不会被覆盖。

以上依赖 AOSP 的 direct-boot 与 TTS 回落行为，本仓库环境下只能做到代码与清单层面，首次真机开机请按
「验证」一节的日志确认。

## 载荷来源

| 载荷 | 版本 / 包名 | 下载地址 | 校验 / 说明 |
| :--- | :--- | :--- | :--- |
| TalkBack（Android Accessibility Suite） | 17.1.0.1003738110（versionCode 60236136）`com.google.android.marvin.talkback` | <https://pool.apk.aptoide.com/appupdater/com-google-android-marvin-talkback-60236136-77236154-3ab893b1bb08e9b7ad742e2f9c64d160.apk>（Aptoide 上的官方包；上游 <https://github.com/google/talkback>） | SHA-256 `415167eff069ce70d50b10573f778b32da3eb84e0588923920fbef4f9c36fe5a`；签名者 `CN=Google Eyes-Free Project`（证书 SHA-256 `7b5ad551…beef`），只带 `x86_64` 原生库 |
| eSpeak（离线 TTS 兜底） | 1.52.0（versionCode 22）`com.reecedunn.espeak` | <https://f-droid.org/repo/com.reecedunn.espeak_22.apk>（F-Droid 官方仓库；上游 <https://github.com/espeak-ng/espeak-ng>） | SHA-256 `0a7822fec54d7f7ae759ffedc9afeaa77f809587b171fb2101998787821ec790`；F-Droid 签名，含 `x86_64` 与 `cmn` / `yue` |
| Tolk | 滚动发布 `release-build`（tag 指向 commit `88ee8acd`） | 滚动地址 <https://github.com/boz700908/tolk/releases/latest/download/tolk.zip>；当前版本固定地址 <https://github.com/boz700908/tolk/releases/download/release-build/tolk.zip>（标签页 <https://github.com/boz700908/tolk/releases/tag/release-build>）。LGPL fork：直接上游 <https://github.com/qt06/tolk>，原始上游 <https://github.com/dkager/tolk> | **不钉哈希**：该 release 每次构建覆盖，钉死只会假报警；`prepare_tolk.sh` 把 URL、抓取时间与文件清单写进 `tolk/SOURCE.txt`；只取 `x64/Release/` 下的 `.dll`/`.conf`/`.ini` |
| OpenWsa 语音桥 APK | 1.0 `org.openwsa.tts` | 本仓库源码 `guest/a11y/OpenWsaTtsEngine/`，由 `build_tts_engine.sh` 现场构建 | 用项目 `openwsa_platform.jks` 签名（aapt2 + javac + d8 + apksigner） |

Tolk 本次抓取的观察值（仅记录，不作为校验）：`tolk.zip` 27,516,973 字节，SHA-256 `c41be177662b05bf98bb18da96e702505759aecdb5e11bd49172ea60c20d5de5`，资产更新时间 `2026-10-05T05:59:38Z`。需要可复现的构建时，用上面的「当前版本固定地址」而不是 `latest`。

> Google TTS 未采用：它的中文音库需要联网从 Google 获取，而镜像站上的 `com.google.android.tts`
> 在评估时实测为重打包（AOSP 测试密钥 + 注入的 `com.ex520ample.aptoide.MainActivity`）。
> 需要 Google TTS 时，装真签名包后把 `tts_default_synth` 指过去即可：引擎优先顺序是
> `org.openwsa.tts` → `com.google.android.tts` → `com.reecedunn.espeak` → 其它已装引擎。

## 验证

```powershell
adb -s 127.0.0.1:58526 shell settings get secure enabled_accessibility_services   # 含 TalkBack 组件名
adb -s 127.0.0.1:58526 shell settings get secure accessibility_enabled            # 1
adb -s 127.0.0.1:58526 shell settings get secure touch_exploration_enabled        # 1
adb -s 127.0.0.1:58526 shell settings get secure tts_default_synth                # org.openwsa.tts
adb -s 127.0.0.1:58526 shell dumpsys accessibility | findstr /i talkback
```

宿主日志（`WsaClient`）应依次出现：`Tolk loaded from ...\Tolk\Tolk.dll`、`Tolk speaks through 'nvda'`、
`TTS_SAY chars=...`；按 `Win+Ctrl+T` 会看到 `hotkey -> Android screen reader 1`。三行里缺哪一条就能定位
是 Tolk 落位、语音识别还是桥接的问题。

## 在 Android 内换读屏（换成别的屏幕阅读器）

客机里的读屏不一定是 TalkBack：用户可能换成解说（Jieshuo）、CSR、另一份 TalkBack 构建，或自带语音引擎的读屏。
这条链路按以下规则兼容：

- **用户选的读屏优先**：`SCREEN_READER 1` 时如果已经有「不是我们开的」无障碍服务在运行，就什么都不动（不启 TalkBack、
  也不在旁边再开一个，避免两个读屏抢话），只记一行日志。
- **只启停自己那一个**：我们开启的组件记录在 `Settings.Secure` 的 `openwsa_a11y_managed_services` 里；
  `SCREEN_READER 0` 只关这些，用户自己开的读屏一律不碰。记录里已经不在运行的条目（说明用户换了读屏）会被自动剔除，
  之后再关 Windows 阅读器也不会误关新读屏。
- **不再一次开一堆**：改为「只开一个读屏」——优先 TalkBack（product 构建优先），没有 TalkBack 时取第一个已装的会说话服务。
- **语音仍然可用**：新读屏只要走 Android 的 TTS 框架，就会用到 `org.openwsa.tts` → Tolk，声音仍是宿主的读屏语音；
  如果新读屏自带引擎、不经系统 TTS，它在客机内合成后走既有音频通道（也在 Windows 出声），只是不经过 Tolk。
- **默认引擎不被抢回**：`syncDefaultTtsEngine()` 只在「当前设置为空 / 指向未安装的包」时改写，你把默认引擎换成别的不会被覆盖。
- **ADB 安装脚本的 `-Uninstall`** 现在只移除 TalkBack 组件，不会清空整个无障碍服务列表，其它读屏不受影响。
- `A11Y_STATUS` 里新增 `active`（当前真正在跑的那一个）与 `managed`（我们开的），换读屏后可用它核对状态。

## 键盘与指针

`OpenWsaInputHandler` 已把 `Tab`（VK 0x09）映射为 `KEYCODE_TAB`、方向键映射为 `KEYCODE_DPAD_*`，
TalkBack 的键盘导航（Tab / 方向键移动无障碍焦点、回车激活）可以直接用；鼠标走同一条注入通道，
触摸探索下单击聚焦朗读、双击激活的行为与真机一致。

## 已知限制

- Windows 阅读器不在跑时 `ScreenReaderEnabled` 为假，TalkBack 不会自动启用（可用 `Win+Ctrl+T` 或
  `Install-OpenWsaScreenReader.ps1` 手工打开）。
- 自绘 UI（游戏、Canvas、视频）没有无障碍节点，TalkBack 只能读到窗口级信息，与真机一致。
- Tolk 运行目录必须是 x64 且与 `WsaClient.exe` 同架构；缺 `Tolk.dll` 时语音只剩 eSpeak 兜底。
- 本目录脚本按本仓库的镜像布局（`system.vhdx` / `system_ext.vhdx` / `product.vhdx`，目录前缀自动判断）
  编写；第三方 ROM 请按 [docs/CUSTOM_ROM_GUIDE.md](../../docs/CUSTOM_ROM_GUIDE.md) 核对分区与挂载点。

## 维护须知

- 改协议（`TTS_SAY` / `TTS_STOP` / `SCREEN_READER`）或引擎优先顺序时，同步更新
  [docs/ACCESSIBILITY.md](../../docs/ACCESSIBILITY.md)、
  [CONTRIBUTING.md](../../CONTRIBUTING.md) 第 4 节，以及 `scripts/build_release_matrix.py` 的
  `collect_tolk_files()`。
- Tolk 是滚动发布，不要给它加哈希校验；需要留痕就写在 `tolk/SOURCE.txt`。
- 拉取/构建出来的 `apks/`、`tolk/`、`.keys/` 一律不入库。
