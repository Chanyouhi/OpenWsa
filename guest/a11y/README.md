# OpenWsa 屏幕阅读器（TalkBack + Android TTS）

本目录给 OpenWsa 补上官方 Windows Subsystem for Android 早就具备的能力：**Android 侧的屏幕阅读器真的能开、能说话**。

改动分两层，缺一层功能就是空转：

1. **客机组件**（本目录）：把 Google 官方的 **TalkBack**（Android Accessibility Suite）和一个 **Android TTS 引擎**装进客机。裸 AOSP 镜像里两者都没有，所以过去的 `SCREEN_READER 1` 命令只是写了几个 `Settings.Secure` 键，没有任何服务被启动，也没有任何语音引擎可用。
2. **客机启用逻辑**（`OpenWsaSystemUI/com/android/systemui/openwsa/OpenWsaSysUiBridge.java`）：`SCREEN_READER <0|1>` 现在会真正启用/停用所有会说话的无障碍服务（TalkBack 强制包含在内，不依赖 `feedbackType` 启发式）、打开触摸探索，并把默认 TTS 引擎切到一个可用引擎、按系统语言设置 TTS 语言。另外新增 `A11Y_STATUS` 诊断命令。

宿主机侧不需要改一行代码：`WsaClient.exe` 里的 `ClientSysUiBridge` 已经在运行期检测 Windows 屏幕阅读器（Narrator / NVDA / JAWS，`SPI_GETSCREENREADER` + Narrator 注册表），状态变化时向客机发 `SCREEN_READER 0/1`。

## 组件清单

| 组件 | 包名 | 版本 | 来源 / 签名 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| Android Accessibility Suite（TalkBack） | `com.google.android.marvin.talkback` | 17.1.0.1003738110 | Google 原始签名（v3 + Source Stamp，`CN=Google Eyes-Free Project`） | 只带 `x86_64` 原生库，正好匹配 OpenWsa 客机；无障碍服务组件 `com.google.android.marvin.talkback/.TalkBackService` |
| eSpeak（Android TTS 引擎） | `com.reecedunn.espeak` | 1.52.0 (versionCode 22) | F-Droid 签名（GPL-3.0 开源） | 离线、10 MB、含 `x86_64` 原生库，内置 `cmn`（普通话）与 `yue`（粤语）词典；TTS 服务组件 `com.reecedunn.espeak/.TtsService` |

TalkBack APK 取自 Aptoide 的 Google 原始签名包（`apksigner verify --print-certs` 可复核）；eSpeak 直接取自 F-Droid 官方仓库。两者 SHA-256 在 `fetch_apks.sh` 里固定，下载后校验。

> 为什么不用 Google TTS：Google TTS 只随 Play 商店 / GMS 分发，镜像站上的 `com.google.android.tts` 多为重打包（本次实测拿到的那份签名是 AOSP 测试密钥、还塞了 `com.ex520ample.aptoide.MainActivity`），且它的中文音库要联网从 Google 服务器下载，在国内网络下基本不可用。eSpeak 完全离线、开源可复现，先把「能用」坐实；要更好听的中文语音，按下面「换语音引擎」一节替换即可。

## 安装（两条路，任选一条）

两条路都先准备 APK：

```bash
# 在任意能上网的 Linux / macOS（WSL 也行）
cd guest/a11y && ./fetch_apks.sh          # 产物在 guest/a11y/apks/
```

### 路线 A：adb 安装（不改镜像，先验证）

在 Windows 里、OpenWsa 已经启动的情况下：

```powershell
powershell -ExecutionPolicy Bypass -File .\install_screen_reader.ps1
```

脚本会：`adb connect 127.0.0.1:58526` → 安装 TalkBack 与 eSpeak → 合并写入 `enabled_accessibility_services` / `accessibility_enabled` / `touch_exploration_enabled` / `tts_default_synth` → 打印 `dumpsys accessibility` 的核对片段。

装进 `/data` 的好处：不动镜像、可随时 `adb uninstall`；坏处：换 `data` 分区或恢复出厂就没了。

### 路线 B：打进 `system.vhdx`（随发布包分发）

在 WSL（需要 root + `qemu-img` / `e2fsprogs` / `attr`）：

```bash
sudo ./bundle_into_system_vhdx.sh /mnt/d/OpenWSA/system.vhdx -o /mnt/d/OpenWSA/system.a11y.vhdx
```

脚本把两份 APK 放进 `/system/app/OpenWsaA11ySuite/` 与 `/system/app/OpenWsaTtsEspeak/`（**不**放 `/system/priv-app/`，避免 Android 9+ 的 privapp 权限白名单校验把开机卡死），写好 SELinux 标签 `u:object_r:system_file:s0`，重打包成动态 VHDX，并打印输出文件 SHA-256。用 `OpenWsaRecovery` 刷回即可。

## 验证

```powershell
adb -s 127.0.0.1:58526 shell settings get secure enabled_accessibility_services
# 期望包含 com.google.android.marvin.talkback/com.google.android.marvin.talkback.TalkBackService

adb -s 127.0.0.1:58526 shell settings get secure accessibility_enabled      # 1
adb -s 127.0.0.1:58526 shell settings get secure touch_exploration_enabled  # 1
adb -s 127.0.0.1:58526 shell settings get secure tts_default_synth          # com.reecedunn.espeak
adb -s 127.0.0.1:58526 shell dumpsys accessibility | findstr /i talkback
```

打开 Windows 屏幕阅读器（Narrator 或 NVDA）后，Android 应用窗口应能听到 TalkBack 朗读；关掉 Windows 阅读器则同步停用。

## 键盘与指针

- `OpenWsaInputHandler` 已经把 `Tab`（VK 0x09）映射到 `KEYCODE_TAB`、方向键映射到 `KEYCODE_DPAD_*`，TalkBack 的键盘导航（Tab / 方向键移动焦点、回车激活）在 OpenWsa 里可以直接用。
- 鼠标指针走同一条输入注入通道，触摸探索打开后单击聚焦朗读、双击激活的行为与真机一致。

## 换语音引擎（可选）

任意声明 `android.intent.action.TTS_SERVICE` 的引擎装好后，把默认引擎指过去即可：

```powershell
adb -s 127.0.0.1:58526 shell settings put secure tts_default_synth com.google.android.tts
```

`OpenWsaSysUiBridge` 的引擎优先顺序是 `com.google.android.tts` → `com.reecedunn.espeak` → 其他已装引擎，所以装了 Google TTS 后下次开关屏幕阅读器会自动切过去。

## 已知限制

- **只有 Windows 阅读器在跑时才会自动启用**（沿用既有同步策略）。想强制打开：在 Windows 侧先启动 Narrator / NVDA，或手工 `adb shell settings put secure ...`。
- **eSpeak 的中文是机器人音**，能听懂但不是真人音质；换 Google TTS 需要可用网络与真实签名包。
- **应用内的自绘 UI**（游戏、Canvas）没有无障碍节点，TalkBack 只能读到窗口级别的信息，这与真机一致。
- 本目录脚本只在本仓库的镜像布局（`system.vhdx`、`/system/app`）下验证过；第三方 ROM 请按 `docs/CUSTOM_ROM_GUIDE.md` 自行调整挂载点。
