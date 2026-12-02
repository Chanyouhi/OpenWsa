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
| OpenWsa 语音桥（本项目自写的 TTS 引擎） | `org.openwsa.tts` | 1.0（`build_tts_engine.sh` 现场构建） | 自签（一次性密钥，装在自家客机） | 客机里不合成音频，只把 Android 真正发起的朗读经 SystemUI 桥接交给宿主，由 **Tolk** 用你正在用的阅读器语音念出来（NVDA / JAWS / SAPI），与官方 WSA「TalkBack 走 Windows 声音」同一思路 |
| eSpeak（离线兜底 TTS 引擎） | `com.reecedunn.espeak` | 1.52.0 (versionCode 22) | F-Droid 签名（GPL-3.0 开源） | 离线、10 MB、含 `x86_64` 原生库，内置 `cmn`（普通话）与 `yue`（粤语）词典；TTS 服务组件 `com.reecedunn.espeak/.TtsService` |

TalkBack APK 取自 Aptoide 的 Google 原始签名包（`apksigner verify --print-certs` 可复核）；eSpeak 直接取自 F-Droid 官方仓库。两者 SHA-256 在 `fetch_apks.sh` 里固定，下载后校验。

> 为什么不用 Google TTS：Google TTS 只随 Play 商店 / GMS 分发，镜像站上的 `com.google.android.tts` 多为重打包（本次实测拿到的那份签名是 AOSP 测试密钥、还塞了 `com.ex520ample.aptoide.MainActivity`），且它的中文音库要联网从 Google 服务器下载，在国内网络下基本不可用。eSpeak 完全离线、开源可复现，先把「能用」坐实；要更好听的中文语音，按下面「换语音引擎」一节替换即可。

## 语音怎么出声（和官方 WSA 的对应关系）

官方 WSA 的屏幕阅读器就是 Google TalkBack，但它**不用 Android 的 TTS 引擎**：TalkBack 绑的是微软 UserApp 里的语音服务，文本经 vsock 转给 Windows，用 Windows 的声音念出来（所以第三方引擎选了也没用，句间还有爆音）。

本项目的等价做法，但把"Windows 的声音"换成**你正在用的那个阅读器**：

```
TalkBack（或任何 App 调 TextToSpeech）
   └─ org.openwsa.tts（客机，纯 Java，不合成音频）
        └─ 广播 org.openwsa.tts.SAY
             └─ OpenWsaSysUiBridge 转成 "TTS_SAY <base64>" 桥接行
                  └─ WsaClient：Tolk_Output(text)  →  NVDA / JAWS / SuperNova / SAPI
```

关键点：

- **只有 Android 真的调用 TTS 时才说**：没有朗读请求就没有任何输出，不会去抢话。
- 说完一句由 TalkBack 自己发 `TTS_STOP`（对应 `onStop`），宿主 `Tolk_Silence()`；队列是"追加"而不是"打断"。
- **需要 Tolk 运行文件（x64）在 `WsaClient.exe` 旁边的 `Tolk\` 目录**（宿主也会看 `Tolk.dll`、`tools\Tolk.dll`）。找不到时只记一行日志，不影响其它功能（Android 侧还有 eSpeak 兜底）。
- `Tolk_TrySAPI(true)`：没跑阅读器时回落到 SAPI 声音，不至于彻底没声音。

### Tolk 从哪来、放哪去

Tolk 用的是**你自己的仓库 `boz700908/tolk` 的滚动发布**（`release-build`，每次构建覆盖 `tolk.zip`），所以**故意不校验哈希**，只把来源固定在：

```
https://github.com/boz700908/tolk/releases/latest/download/tolk.zip
```

```bash
cd guest/a11y
./fetch_tolk.sh          # 解出 x64/Release/* 到 guest/a11y/tolk/x64/（仓库内，已 gitignore）
./install_tolk.ps1 -WsaDir 'D:\OpenWSA'   # Windows 上执行：拷到 <WsaClient.exe 所在目录>\Tolk\
```

- 只保留运行期文件（`.dll` / `.conf` / `.ini`），丢掉 `.exp` / `.lib` 链接器产物；`byctrl`、`ZDSR`、`TTSHelper`（争渡 / 保益 / 讯飞）这些中文读屏接口的 DLL 一并保留。
- 目录形态是 `<client>\Tolk\Tolk.dll`，宿主用 `LOAD_WITH_ALTERED_SEARCH_PATH` 加载，依赖 DLL 会从这个目录解析。
- `install_tolk.ps1` 支持 `-Uninstall`；不传 `-WsaDir` 时会从已注册的 `OpenWsa.AndroidSubsystem` 包或正在运行的 `WsaClient` 推断。
- `fetch_tolk.sh` 会在 `guest/a11y/tolk/SOURCE.txt` 里记下来源 URL、抓取时间与文件清单，方便回溯（不含哈希）。
- 发布打包：`scripts/build_release_matrix.py` 会自动把 `guest/a11y/tolk/x64/*` 放进每个包的 `WsaClient\Tolk\`；没抓过 Tolk 时只打一条警告，包照样能出。

构建语音桥 APK（需要 Android SDK + JDK 17）：

```bash
cd guest/a11y && ./build_tts_engine.sh     # 产物：apks/openwsa-tts-engine.apk（自签密钥在 guest/a11y/.keys/）
```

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

## 开关：和 WSA 一样走系统 API，而不是只写设置

官方 WSA 的 Win+Ctrl+T 是交给 SystemApp 去开/关 TalkBack 的 `AccessibilityService`，不是让用户改 `Settings.Secure`。本项目对齐这一点：

1. 首选 `AccessibilityManager#setAccessibilityServiceEnabled(ComponentName, boolean)`（Android 14+ 的系统 API，反射调用；SystemUI 是系统 uid，签名权限在位）。
2. 反射不到时退回 `IAccessibilityManager#setAccessibilityServiceEnabled(component, enabled, userId)`（`AccessibilityManager.mService`）。
3. 都不可用时才退回"只写 `Settings.Secure`"的旧路径，并把结果写进日志与 `A11Y_STATUS` 的 `FRAMEWORK=` / `BINDER=` 字段。

另外认**两个** TalkBack 包名，顺序上**优先 WSA 当年那份 product 包**：

1. `com.google.android.accessibility.talkback`（AOSP/product，官方 WSA 随镜像带的这份）；
2. `com.google.android.marvin.talkback`（Play 商店版，`install_screen_reader.ps1` 的默认安装包）。

已经装过任一份就不再装商店版；要把 WSA 镜像里那份 product TalkBack 拿来用，解出 APK 后：

```powershell
.\install_screen_reader.ps1 -TalkBackApk C:\path\to\talkback-product.apk
```

组件名按安装情况自动拼（`<pkg>/<pkg>.TalkBackService`），启用的仍是先 product 后商店。

**热键**：宿主注册 `Win + Ctrl + T`（与 WSA 相同），切换 `ScreenReaderEnabled` 并给客机发 `SCREEN_READER 0/1`；被别的程序占用时只记日志。

## 键盘与指针

- `OpenWsaInputHandler` 已经把 `Tab`（VK 0x09）映射到 `KEYCODE_TAB`、方向键映射到 `KEYCODE_DPAD_*`，TalkBack 的键盘导航（Tab / 方向键移动焦点、回车激活）在 OpenWsa 里可以直接用。
- 鼠标指针走同一条输入注入通道，触摸探索打开后单击聚焦朗读、双击激活的行为与真机一致。

## 换语音引擎（可选）

任意声明 `android.intent.action.TTS_SERVICE` 的引擎装好后，把默认引擎指过去即可：

```powershell
adb -s 127.0.0.1:58526 shell settings put secure tts_default_synth com.google.android.tts
```

`OpenWsaSysUiBridge` 的引擎优先顺序是 `org.openwsa.tts`（Windows 声音，推荐）→ `com.google.android.tts` → `com.reecedunn.espeak` → 其他已装引擎；装了别的引擎后下次开关屏幕阅读器会自动按这个顺序重新挑。

## 已知限制

- **只有 Windows 阅读器在跑时才会自动启用**（沿用既有同步策略）。想强制打开：在 Windows 侧先启动 Narrator / NVDA，或手工 `adb shell settings put secure ...`。
- **eSpeak 的中文是机器人音**，能听懂但不是真人音质；换 Google TTS 需要可用网络与真实签名包。
- **应用内的自绘 UI**（游戏、Canvas）没有无障碍节点，TalkBack 只能读到窗口级别的信息，这与真机一致。
- 本目录脚本只在本仓库的镜像布局（`system.vhdx`、`/system/app`）下验证过；第三方 ROM 请按 `docs/CUSTOM_ROM_GUIDE.md` 自行调整挂载点。
