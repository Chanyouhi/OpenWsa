# 无障碍与屏幕阅读器（TalkBack）

本文记录 OpenWsa 如何提供与官方 Windows Subsystem for Android 等价的「Android 侧屏幕阅读器」能力：**Windows 屏幕阅读器一开，Android 里的 TalkBack 就起来说话；一关，Android 侧同步静音并停用。**

## 1. 审计：改造前的状态

仓库里原本只有「状态同步」，没有阅读器本身：

| 位置 | 原行为 |
| :--- | :--- |
| `src/Client/ClientSysUiBridge.cpp`（`QueryWindowsScreenReader`、`WatcherLoop`） | 用 `SystemParametersInfoW(SPI_GETSCREENREADER)` + `Software\Microsoft\Narrator\NoRoam` 注册表检测 Windows 阅读器，状态变化向客机发 `SCREEN_READER 0/1` |
| `src/Backend/SystemUiHostBridge.cpp` | 设置界面的同类实现（另有 Narrator 注册表变更通知） |
| `OpenWsaSystemUI/.../OpenWsaSysUiBridge.java`（`setScreenReader`） | 只写 `Settings.Secure.ACCESSIBILITY_ENABLED` / `ENABLED_ACCESSIBILITY_SERVICES` / `TOUCH_EXPLORATION_ENABLED`，且只收录 `getInstalledAccessibilityServiceList()` 里 `FEEDBACK_SPOKEN` 的已装服务 |

问题在于：**裸 AOSP 镜像里既没有无障碍服务，也没有 TTS 引擎**。于是 `ENABLED_ACCESSIBILITY_SERVICES` 永远是空串，`ACCESSIBILITY_ENABLED=1` 只是个没有消费者的开关，TalkBack 无从谈起。官方 WSA 之所以「早就有」，是因为它带 GMS 分发渠道，用户能从 Play 商店装 Android Accessibility Suite 与 Google 语音服务。

## 2. 方案

三个层次，缺一层就退化成空转：

```
Windows 阅读器状态            WsaClient.exe (宿主)                 客机 SystemUI                     客机运行时
Narrator / NVDA / JAWS  ──►  ClientSysUiBridge            ──►  OpenWsaSysUiBridge      ──►  TalkBack + TTS 引擎
 SPI_GETSCREENREADER           WatcherLoop 每秒轮询           setScreenReader(true)         从 Settings.Secure
 注册表 KeyNotify               发 "SCREEN_READER 1"            写 Secure 设置 + 选引擎        读取启用状态
```

1. **宿主同步（已有，未改）**：`ClientSysUiBridge` 是常驻进程，跟 `OpenWsaSettings.exe` 是否打开无关，所以阅读器状态在整个会话内持续有效。
2. **客机启用逻辑（本次修改）**：`OpenWsaSysUiBridge.setScreenReader` 重写为「真正让阅读器跑起来」。
3. **客机组件（本次新增，见 `guest/a11y/`）**：Google 官方 TalkBack（`com.google.android.marvin.talkback` 17.1.0，x86_64）+ eSpeak TTS 引擎（`com.reecedunn.espeak` 1.52.0，含 `cmn`/`yue`，离线）。

### 2.1 `setScreenReader` 的改动

- **强制收录 TalkBack**：`com.google.android.marvin.talkback/com.google.android.marvin.talkback.TalkBackService`。只看 `FEEDBACK_SPOKEN` 不够——服务信息在部分机型/版本上不带该标志，会导致「装了但开不了」。
- **保留既有服务**：先读当前 `enabled_accessibility_services`，做并集（启用）或差集（停用），不覆盖用户自己开的服务（例如 WSA 遗留的 `InputAccessibilityService` 仍然显式排除）。
- **补上 TTS 引擎**：`syncDefaultTtsEngine()` 先看当前默认引擎是否仍然安装；否则按 `com.google.android.tts` → `com.reecedunn.espeak` → 其它已装引擎的顺序选一个，并写 `tts_default_synth`；同时按系统 locale 写 `tts_default_lang/country/variant/locale`（ISO-3 形式），保证 TalkBack 一说话就是当前语言。
- **返回值可诊断**：`OK SCREEN_READER=1 TALKBACK=1 SERVICES=1 TTS=com.reecedunn.espeak`，宿主日志里能直接看出是哪一环缺了。
- **新命令 `A11Y_STATUS`**：回一行 `A11Y {...}` JSON，包含 `talkback`、已装会说话服务列表、已装 TTS 引擎、当前默认引擎、`accessibility_enabled` 与 `touch_exploration_enabled`。方便 `adb` 之外的通道（宿主桥）随时体检。

对应代码：`OpenWsaSystemUI/com/android/systemui/openwsa/OpenWsaSysUiBridge.java`
（`A11Y_TALKBACK_PKGS`、`OPENWSA_TTS_*`、`querySpokenAccessibilityServices`、`queryInstalledTtsEngines`、`syncDefaultTtsEngine`、`talkBackComponents`、`setServiceEnabledViaFramework`、`setServiceEnabledViaBinder`、`enabledAccessibilityServices`、`setScreenReader`、`buildA11yStatusLine`、`registerTtsRelay`、`relayTtsSay`，以及命令分发里的 `A11Y_STATUS` 分支）。
宿主侧：`src/Client/ClientSysUiBridge.cpp`（`EnsureTolkLoaded` / `SpeakWithTolk` / `SilenceTolk` / `HandleTtsSay` / `HotkeyLoop`，以及 `HandleIncomingLine` 里的 `TTS_SAY`、`TTS_STOP`）。
脚本侧：`guest/a11y/prepare_tolk.sh`（下载滚动发布）、`scripts/Install-OpenWsaTolk.ps1`（落位到 `Tolk\`）、`scripts/build_release_matrix.py`（`collect_tolk_files()` 打进发布包）。

### 2.2 为什么宿主不用改

宿主本来就是权威方（Windows 阅读器是否在跑），协议也是现成的单行文本。新增的 `A11Y` 行宿主不解析也不会出错（`HandleIncomingLine` 按前缀分发，未知前缀直接忽略）。如果以后想在 OpenWsa 设置里做「Android 朗读」独立开关，只需要在 `ClientSysUiBridge` 里加一个 LocalSettings 键作为 `lastSr = winSr || forced` 的旁路，仍不必改协议。

## 2.3 官方 WSA 是怎么做的（研究结论，作为本方案的对照）

WSA 已停止支持，但它当年的实现有据可查：

- **屏幕阅读器就是 Google TalkBack**：包名 `com.google.android.accessibility.talkback`（AOSP/product 那份，与 Play 商店的 `marvin.talkback` 不同），放在 `/product`，用 WSA 构建密钥重新签名。参见 `wesmar/wsa-next` README「WSA's screen reader」段。
- **开关由 SystemApp 做**：`Win + Ctrl + T` 不是写设置，而是让特权应用 SystemApp 直接开/关 TalkBack 的 `AccessibilityService`。
- **语音交给 Windows**：TalkBack 绑的是 UserApp（`com.microsoft.windows.userapp`）自带的 TTS 引擎，该引擎把文本经 vsock/protobuf 转给宿主，用 Windows 的声音（OneCore：Microsoft Richard/David 等）念。证据：`microsoft/WSA` #508（Android 的 TTS 设置里能选 Windows 语音）、#505（句间爆音）、`MustardChef/WSABuilds` #784（换成第三方引擎无效，日志显示又绑回 UserApp）。
- **Windows 侧只做宿主 UI 的无障碍**：release notes 只有「WSA 设置应用无障碍改进」「Amazon Appstore 屏幕阅读器支持」；没有 UIA 桥，Narrator 读不到 Android 应用内容。

本项目据此对齐三点，差异只有语音出口：

| 能力 | 官方 WSA | OpenWsa（本分支） |
| :--- | :--- | :--- |
| 屏幕阅读器 | Google TalkBack（product 版，重签名） | Google TalkBack（商店签名版），两个包名都认 |
| 开关 | SystemApp 调无障碍服务开关 + Win+Ctrl+T | SystemUI 反射 `AccessibilityManager#setAccessibilityServiceEnabled`（失败退 Binder / 设置），宿主注册 Win+Ctrl+T |
| 语音 | UserApp TTS → Windows 声音 | `org.openwsa.tts` 语音桥 → **Tolk**（NVDA / JAWS / SuperNova / SAPI），只在该朗读真被调用时出声 |
| 落位与签名 | TalkBack 在 `/product`，用构建密钥重签 | TalkBack 在 `<product>/priv-app/OpenWsaTalkBack`，语音桥在 `<system_ext>/priv-app/OpenWsaTtsBridge`，eSpeak 在 `<system_ext>/app`；三者都用 `openwsa_platform.jks` 重签（与 SystemUI/SystemApp/RRO 同一套密钥） |
| 离线兜底 | 无 | eSpeak（客机本地合成，走既有 48 kHz vsock 音频通道） |

Tolk 运行文件来自 **`boz700908/tolk` 的滚动发布**（`release-build` 每次覆盖 `tolk.zip`），因此 `guest/a11y/fetch_tolk.sh` **不做哈希校验**，只固定来源 URL，并把抓取时间与文件清单写进 `guest/a11y/tolk/SOURCE.txt`；`guest/a11y/install_tolk.ps1` 把它放到 `<WsaClient.exe 目录>\Tolk\`，`scripts/build_release_matrix.py` 出包时自动带上 `WsaClient\Tolk\*`。

语音桥的链路：`TextToSpeechService.onSynthesizeText` → 广播 `org.openwsa.tts.SAY` → `OpenWsaSysUiBridge` 转 `TTS_SAY <base64> [locale]` → `ClientSysUiBridge::HandleTtsSay` → `Tolk_Output`。`onStop` 对应 `TTS_STOP` → `Tolk_Silence`。宿主懒加载 `Tolk.dll`（放在 `WsaClient.exe` 旁边，x64），找不到只记日志。

## 2.5 第一次解锁前可用

- 三个组件都是 `directBootAware="true"`（TalkBack 的应用与 `TalkBackService`、eSpeak 的 `TtsService`、
  语音桥的应用与 `OpenWsaTtsService`），可以在凭据加密存储解锁之前启动/绑定。
- `setScreenReader()` 优先走无障碍框架的服务开关，不依赖 `Settings.Secure`；镜像写入改为「尽力而为」，
  并在 `ACTION_USER_UNLOCKED` 后重放一次，补齐持久化状态与默认引擎。
- 语音桥在 `onCreate` 里按需把自己设为默认 TTS 引擎（仅在设置为空或指向未安装的包时），并声明
  `WRITE_SECURE_SETTINGS` 以获得该能力；解锁前设置不可读时，`TextToSpeech` 会回落到排名最高的引擎即本桥。
- 仍属推测、需真机确认的部分：框架在锁定状态下对无障碍服务的恢复顺序，以及 `TextToSpeech` 的引擎回落
  是否在所有 OEM 改动下一致。验收看 `WsaClient` 的三行日志与 `dumpsys accessibility`。

## 3. 键盘与指针

- `OpenWsaInputHandler` 已把 VK `0x09`（Tab）映射为 `KEYCODE_TAB`，方向键映射为 `KEYCODE_DPAD_LEFT/UP/RIGHT/DOWN`，因此 TalkBack 的键盘导航（Tab/方向键移动无障碍焦点、Enter 激活）无需额外改动即成立。
- 鼠标指针沿同一条注入通道进入 Android；开启触摸探索后「单击聚焦朗读、双击激活」与真机一致。

## 4. 安装与验证

见 `guest/a11y/README.md`（`prepare_screen_reader_apks.sh` → `scripts/Install-OpenWsaScreenReader.ps1`，或 `build_and_deploy_a11y.sh`）。核心验证命令：

```powershell
adb -s 127.0.0.1:58526 shell settings get secure enabled_accessibility_services
adb -s 127.0.0.1:58526 shell settings get secure tts_default_synth
adb -s 127.0.0.1:58526 shell dumpsys accessibility | findstr /i talkback
```

## 5. 边界与风险

- **priv-app 与白名单**：`build_and_deploy_a11y.sh` 把 TalkBack 放进 `<product>/priv-app/OpenWsaTalkBack/`（与官方 WSA 的 `/product` 一致）。Android 9+ 会校验 privapp 权限白名单，`aapt2 dump permissions` 与 AOSP 签名/特权权限集合取交集后非空时脚本才写 `etc/permissions/privapp-permissions-<pkg>.xml`；TalkBack 17.1.0 一个都不请求，所以不产生该文件，换成别的构建也不会漏。
- **SELinux**：所有新增 APK（`product`/`system_ext`/`system` 分区下的 `app`、`priv-app` 与 `etc/permissions`）都必须打 `u:object_r:system_file:s0` 标签，否则 enforcing 下系统读不到。
- **签名来源**：TalkBack 必须是 Google 原始签名（`CN=Google Eyes-Free Project`，SHA-256 `7b5ad551…beef`）。评估时实测，镜像站上的 `com.google.android.tts` 是重打包（AOSP 测试密钥 + 植入 `com.ex520ample.aptoide.MainActivity`），因此没有采用 Google TTS，改用开源可复现的 eSpeak。
- **eSpeak 音质**：机器人音，能听懂但不是真人音质。镜像里出现可用网络与真实签名的 Google TTS 时，把 `tts_default_synth` 指过去即可（`setScreenReader` 会自动优先选它）。
- **自绘 UI**：游戏、Canvas、视频等没有无障碍节点，TalkBack 只能读到窗口级别信息，与真机一致。
- **未在真机验证**：本仓库的 C++ 宿主改动与 Java 客机改动均无 Windows/AOSP 构建环境，本分支的验证范围是：APK 签名与清单（`apksigner` / `aapt2`）、清单里的组件名、Java 语法级编译（`javac` + `android.jar`，仅隐藏 API 符号报错，与文件既有代码同源）、脚本 `bash -n` / PowerShell 语法解析。端到端听感需要一次真机开机确认。
