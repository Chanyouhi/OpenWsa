# OpenWsa v2.3.0 完整源码清单与统计报告 (Source Code Inventory)

- **GitHub 开源仓库**：https://github.com/Chanyouhi/OpenWsa (`Apache-2.0`)
- **统计范围**：`D:\WSABuilds\OpenWsaSettings\`（宿主机 C++20/WinUI 3 + Android Guest 源码，已剔除 `bin`/`obj`/`third_party`/`local_nuget`/`backups`）与 `D:\WSABuilds\OpenWsaSystemUI\`
- **自研核心源码总计**：**266 个源码文件** · **105,178 行代码 (LOC)** · **4.28 MB 纯文本源码**（含无障碍分支新增的 8 文件 / 1,360 行）

---

## 一、按模块统计 (Module Breakdown)

| 模块 | 文件数 | 代码行数 (LOC) | 核心职责 | 代表性核心文件 |
| :--- | ---: | ---: | :--- | :--- |
| Host · App (`src/App`) | 16 | 4,825 | OpenWsaSettings.exe 入口、Chrome 风格多标签栏、托盘、单实例、重启接力与诊断探针 | `App.cpp` (4125) |
| Host · UI (`src/UI`) | 10 | 7,323 | WinUI 3 设置页面（主页/应用/小组件/系统/高级/关于）、桌面应用框/悬浮球与控制中心 | `DesktopWidgetWindow.cpp` (3863), `UiTheme.h` (748), `AdvancedPage.cpp` (622) |
| Host · Backend (`src/Backend`) | 15 | 6,002 | 配置读写、应用列表同步、APK 静默安装、SystemUI 宿主机桥接与 COM 通信 | `CompatWsaBackend.cpp` (1657), `SystemUiHostBridge.cpp` (1345), `WsaAppsStore.cpp` (1157) |
| Host · Client (`src/Client`) | 42 | 34,052 | WsaClient.exe：D3D11/DComp 零重建丝滑缩放渲染、开机动画与启动菜单、TSF 输入法、蓝牙/Wi-Fi/SystemUI 桥接 | `DisplayHost.cpp` (9523), `RcmServer.cpp` (4750), `BootSplashWindow.cpp` (4402) |
| Host · DeviceHost (`src/DeviceHost`) | 7 | 3,660 | OpenWsaDeviceHost.exe：虚拟多显示管理、gfxstream 渲染桥接、VirtioInput/Audio/Camera/Clipboard 服务端 | `VirtualDisplayManager.cpp` (1400), `DeviceHostIpcServer.cpp` (1320), `DeviceHostMain.cpp` (353) |
| Host · Service (`src/Service`) | 28 | 10,976 | WsaService.exe：Hyper-V HCS 虚拟机全生命周期、VirtualBootloader、BCB、挂起/恢复控制 | `VirtioFsEngine.cpp` (2027), `HcsVmHost.cpp` (1670), `VirtioPciTransport.cpp` (1275) |
| Host · Recovery (`src/Recovery`) | 5 | 2,700 | OpenWsaRecovery.exe：Pixel 风格 Bootloader、AOSP Recovery、fastbootd TCP 线刷与一键回滚 | `RecoveryMain.cpp` (1940), `RecoveryNetServer.cpp` (566) |
| Host · MediaProxy (`src/MediaProxy`) | 2 | 614 | OpenWsaMediaProxy.exe：宿主机媒体编解码代理 | `OpenWsaMediaProxy.cpp` (531) |
| Host · Proxy (`src/Proxy`) | 3 | 158 | WsaProxy.dll：COM 接口代理存根 | - |
| Host · Common (`src/Common`) | 18 | 5,109 | OpenWsaI18n (8 国语言引擎)、动态品牌图标、路径解析、IPC 协议与时区同步 | `RomFlasher.cpp` (1259), `BootloaderState.cpp` (1075), `OpenWsaBrandIcon.cpp` (953) |
| Host · GuestInit & T8Shim (`src/GuestInit`, `src/T8Shim`) | 8 | 1,347 | 宿主机辅助初始化与兼容垫片 | `openwsa_init.c` (724), `WsaProxyShim.cpp` (194), `WSACodecsShim.cpp` (192) |
| Guest · OpenWsaSystemUI (`OpenWsaSystemUI`) | 21 | 6,748 | SystemUIApp.apk：Freeform 多窗口壳层管理、主题/语言/音量/SMTC/生物识别/隐私实时桥接 | `OpenWsaSysUiBridge.java` (1426), `OpenWsaKeyguardActivity.java` (1249), `OpenWsaCoreChannels.java` (653) |
| Guest · SystemServer (`guest/framework`) | 12 | 921 | openwsa-system_server.jar：WsaLaunchParamsModifier 窗口启动尺寸与自由窗口模式接管 | `WsaLaunchParamsModifier.java` (268), `IWsaNotifications.java` (175) |
| Guest · HALs (`guest/hals`) | 16 | 10,585 | Android 15 定制硬件抽象层 | `openwsa_camera_hal.c` (2372), `openwsa_hwc2.c` (1693), `openwsa_composer3_service.c` (1292) |
| Guest · Init & Overlays (`guest/init`, `guest/overlays`) | 7 | 1,857 | Android 启动脚本与系统资源覆盖层 | `openwsa_init.c` (660), `openwsa_ramdisk_init.c` (333), `openwsa_bridge_relay.c` (194) |
| Guest · Tools (`guest/tools`) | 4 | 233 | openwsa_mount_shared (VirtioFS /sdcard/Windows 挂载工具) 等 Android 原生工具 | - |
| Guest · Android Apps (`android`) | 1 | 1,784 | OpenWsaImeService 等 Android 端定制组件源码 | `WsaBridge.java` (1784) |
| Guest · SELinux Policy (`sepolicy`) | 10 | 2,216 | Android 15 定制 SELinux 策略规则 | - |
| Guest · Accessibility & Speech（`guest/a11y` + `scripts/Install-OpenWsa*.ps1`） | 8 | 1,360 | 屏幕阅读器启用链路、OpenWsa 语音桥 TTS 引擎（`org.openwsa.tts`）、TalkBack/eSpeak/Tolk 获取与落位 | `OpenWsaTtsService.java` (233), `Install-OpenWsaScreenReader.ps1` (323), `build_and_deploy_a11y.sh` (368) |
| Kernel & Packaging (`kernel`, `packaging`, `scripts`, `tools`) | 33 | 2,708 | Linux 6.6 内核配置、MSIX 打包配置、构建/部署与运维脚本 | - |
| **总计 (Total)** | **266** | **105,178** | **OpenWsa 完整宿主机 + Android 15 客机栈** | — |

> 新增于无障碍分支：8 个源码文件 / 1,360 行 = `guest/a11y` 6 个（Java 233、Shell 642、XML 清单 37）
> 加 `scripts/` 下 2 个 PowerShell 安装脚本（448 行）。已计入上表与总计；`guest/a11y/README.md`、
> 抓取下来的 Tolk/APK 与自签密钥均不计入（后两者也不入库）。

---

## 二、按编程语言统计 (Language Breakdown)

| 语言 / 文件类型 | 文件数 | 代码行数 (LOC) | 占比 |
| :--- | ---: | ---: | ---: |
| C++ | 64 | 66,845 | 64.4% |
| C | 20 | 11,733 | 11.3% |
| Java | 35 | 9,686 | 9.2% |
| C/C++ Header | 67 | 8,221 | 7.9% |
| SELinux Policy | 8 | 2,032 | 2.0% |
| Python | 12 | 1,661 | 1.6% |
| Shell | 25 | 1,966 | 1.9% |
| PowerShell | 9 | 1,398 | 1.3% |
| MSBuild | 6 | 742 | 0.7% |
| XML / XAML | 7 | 523 | 0.5% |
| Win32 / Android RC | 5 | 151 | 0.1% |
| IDL | 3 | 142 | 0.1% |
| Markdown | 2 | 66 | 0.1% |
| Win32 DEF | 3 | 12 | 0.0% |

---

## 三、主要构建目标与已签名产物清单 (Build Targets & Signed Outputs)

| 产物名称 | 所属源码目录 | 构建工具 | 签名状态 (`CN=OpenWsa`, RSA-4096 / SHA-256) |
| :--- | :--- | :--- | :--- |
| `OpenWsaSettings.exe` | `src/App`, `src/UI`, `src/Backend`, `src/Common` | MSBuild v143 / WinUI 3 (WindowsAppSDK 2.7) | 已签名 + DigiCert RFC3161 时间戳 |
| `WsaClient.exe` | `src/Client`, `src/Common` | MSBuild v143 / C++20 / D3D11 + DComp | 已签名 + DigiCert RFC3161 时间戳 |
| `OpenWsaDeviceHost.exe` | `src/DeviceHost`, `src/Common` | MSBuild v143 / C++20 | 已签名 + DigiCert RFC3161 时间戳 |
| `WsaService.exe` | `src/Service`, `src/Common` | MSBuild v143 / C++20 / HCS API | 已签名 + DigiCert RFC3161 时间戳 |
| `OpenWsaRecovery.exe` | `src/Recovery`, `src/Common` | MSBuild v143 / C++20 / D2D1 + fastbootd | 已签名 + DigiCert RFC3161 时间戳 |
| `OpenWsaMediaProxy.exe` | `src/MediaProxy` | MSBuild v143 / C++20 | 已签名 + DigiCert RFC3161 时间戳 |
| `gfxstream_backend.dll` | `third_party/gfxstream` + 定制补丁 | CMake / MSVC x64 | 已签名 + DigiCert RFC3161 时间戳 |
| `WsaProxy.dll` | `src/Proxy` | MSBuild v143 / MIDL | 已签名 + DigiCert RFC3161 时间戳 |
| `SystemUIApp.apk` | `D:\WSABuilds\OpenWsaSystemUI\` | javac / d8 / aapt2 / apksigner | Android 15 平台签名，部署于 `system_ext.vhdx` |
| `openwsa-system_server.jar` | `guest/framework/openwsa_system_server/` | javac / d8 | 部署于 `system.vhdx` (`/system/framework/`) |
| `openwsa_mount_shared` | `guest/tools/openwsa_mount_shared.c` | Android NDK / Clang x86_64 | 部署于 `system_ext.vhdx` (`/bin/`) |

---

## 四、推送到 GitHub 的建议仓库结构（`.gitignore` 排除超大二进制）

推送源码到 https://github.com/Chanyouhi/OpenWsa 时：
- **推送到 Git 仓库**：上述全部 **258 个纯源码文件**（仅 **4.28 MB**，不含 `.vhdx`、`.img`、`.pfx`、`.pdb`、`bin/`、`obj/`、`local_nuget/`）。
- **上传到 GitHub Releases (`v2.3.0`)**：`F:\OpenWSA_Release_v2.3.0\` 中的 7 个发布压缩包 + `SHA256SUMS.txt` + `OpenWsa.cer`。
- **绝对保密（本地留存，永不上传）**：自签名代码签名私钥（`*.pfx`）及私钥说明文件已加入 `.gitignore`，严禁提交至 Git 仓库或公开发布。
