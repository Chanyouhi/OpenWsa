<div align="center">

<img src="docs/assets/openwsa-logo.png" width="128" height="128" alt="OpenWsa Logo" />

# OpenWsa

**Independent Open-Source Android 15 Subsystem for Windows**  
**面向 Windows 的独立开源 Android 15 子系统**

[![License](https://img.shields.io/badge/License-Apache--2.0-blue.svg)](LICENSE)
[![Release](https://img.shields.io/badge/Release-v2.3.0-2ea44f.svg)](https://github.com/Chanyouhi/OpenWsa/releases)
[![Android](https://img.shields.io/badge/Android-15%20QPR2%20(API%2035)-3DDC84.svg)](#)
[![Kernel](https://img.shields.io/badge/Linux-6.6%20LTS-FCC624.svg)](#)
[![Platform](https://img.shields.io/badge/Windows-11%20x64%20(WinUI%203)-0078D4.svg)](#)
[![Languages](https://img.shields.io/badge/UI%20Languages-8%20%2B%20Auto-8A2BE2.svg)](#)
[![Built With](https://img.shields.io/badge/Built%20with-Google%20Antigravity-4285F4.svg)](#)

**[English](#english) · [简体中文](#简体中文) · [繁體中文](#繁體中文) · [日本語](#日本語) · [한국어](#한국어)**

*If you find OpenWsa useful, please consider giving this repository a **Star**! Contributors and PRs are warmly welcome.*

</div>

---

<a name="english"></a>
## English

**OpenWsa** is an independent, clean-room open-source **Android 15 QPR2 (`API 35` / `x86_64` + Intel Houdini `arm64-v8a` & `armeabi-v7a`)** subsystem for Windows 11. It features a ground-up **C++20 / WinUI 3** host stack, direct **Hyper-V HCS** VM management, **Linux 6.6 LTS** kernel, zero-copy multi-GPU rendering, and deep native Windows 11 integrations.

### Key Features
- **Zero-Rebuild Silky-Smooth Live Resize**: Monitor-ceiling DirectComposition SwapChain + `IDCompositionVisual::SetClip` + native Android Freeform live reflow (`0` display hotplugs during drag, `<1ms` frame presentation).
- **True Multi-GPU Selection**: Switch between **High Performance (dGPU)**, **Power Saving (iGPU)**, or any **Specific GPU** with universal WDDM 2.0+ NT Handle 3-way zero-copy (`D3D11 <-> ANGLE <-> Vulkan`).
- **Real VM Lifecycle Modes**: **As needed** (idle auto-shutdown), **Partially running** (HCS Pause at 0% CPU with instant resume), and **Continuous**.
- **Multi-Language Native UI (8 Languages + Follow Windows)**: `English`, `简体中文`, `繁體中文`, `日本語`, `한국어`, `Deutsch`, `Français`, `Español` — automatically matches your Windows UI language (and syncs into Android on first boot), with an in-app switcher.
- **Built-in Pixel-Style Bootloader, AOSP Recovery & `fastbootd`**: `OpenWsaRecovery.exe` supports GUI flashing (`boot.img` / Magisk / Minimal GMS addons), `fastboot -s tcp:127.0.0.1:5554`, and 1-click Rollback.
- **Deep Windows 11 Bridges**:
  - **Desktop Widget** (App Box / Floating Edge Orb with APK drag-to-install & desktop shortcut drag-out)
  - **VirtioFS Shared User Folder** (`/sdcard/Windows` <-> Windows user folder)
  - **Windows Hello Biometrics** (Fingerprint / Face / PIN bridge)
  - **System Media Controls (SMTC)**, **1:1 Taskbar Volume Sync**, **Two-Way Airplane Mode Sync**, **Material You Accent & Dark/Light Theme Sync**, **Live Privacy Monitor**, and **Native Windows TSF IME** (`OpenWsaImeService`)
  - **Strict WFP Firewall Isolation** (blocks LAN/host access by default while keeping internet and internal bridges active; toggleable in Advanced Settings)
  - **Screen Reader (TalkBack)**: sandboxed Google TalkBack plus an offline Android TTS engine (eSpeak, Chinese included) - automatically enabled and disabled together with the Windows screen reader (Narrator / NVDA / JAWS)

### Release Packages (`v2.3.0`)

| Package | Description |
| :--- | :--- |
| `OpenWSA-v2.3.0-Stock-x64.zip` | Pure No-GMS + Stock Boot (cleanest AOSP experience) |
| `OpenWSA-v2.3.0-GMS-x64.zip` | Minimal GMS (Play Store / Play Services / GSF, zero bloat) + Stock Boot |
| `OpenWSA-v2.3.0-Magisk-x64.zip` | No-GMS + Pre-patched **Magisk v31.1** (auto-installs Magisk Manager on first boot) |
| `OpenWSA-v2.3.0-GMS-Magisk-x64.zip` | Minimal GMS + Pre-patched **Magisk v31.1** (full-featured power-user build) |
| `OpenWSA-v2.3.0-Boot-Tools-x64.zip` | Standalone `stock_boot.img` + `magisk_v31.1_patched_boot.img` + VHDX + Linux 6.6 kernel |
| `OpenWSA-v2.3.0-Addon-MinimalGMS-x64.zip` | Recovery-flashable addon to add Minimal GMS to a Stock install |
| `OpenWSA-v2.3.0-Addon-RemoveGMS-x64.zip` | Recovery-flashable addon to restore a clean No-GMS state |

### System Requirements & Verified Test Hardware

#### Minimum vs. Recommended Configuration

| Component | Minimum | Recommended |
| :--- | :--- | :--- |
| **OS** | Windows 11 64-bit (`x64`, Build 22000 / 22H2+) | Windows 11 23H2 / 24H2 / 26H2 (`x64`) |
| **CPU** | 64-bit `x86_64` with Intel VT-x or AMD-V | 4+ cores / 8+ threads with hardware virtualization |
| **Virtualization** | Virtual Machine Platform / Hyper-V enabled | Virtual Machine Platform + Hyper-V enabled in BIOS & Windows |
| **RAM** | 8 GB (set OpenWsa memory to `2–4 GB`) | 16 GB+ (runs smoothly on 12 GB with `4–6 GB` allocation) |
| **GPU** | Any Direct3D 11 / WDDM 2.0+ GPU | Dedicated GPU (NVIDIA / AMD) or modern Intel iGPU with latest drivers |
| **Storage** | 6 GB free space (SSD strongly recommended) | 15 GB+ free space on NVMe / SATA SSD |

#### Verified Build & Test Machine (Author's Environment)
All v2.3.0 host binaries, guest components, multi-GPU switching, and live resize benchmarks were compiled and end-to-end verified on:
- **CPU**: `Intel Core i3-10100 @ 3.60 GHz` (4C / 8T)
- **RAM**: `12 GB` (`11.8 GB` usable)
- **GPU**: `Intel UHD Graphics 630` (Power Saving iGPU) + `NVIDIA GeForce GTX 1650` (High Performance dGPU)
- **OS**: `Windows 11 Pro 26H2` (`Build 26320.10022`)
- **Build Toolchain**: Visual Studio 2022 Build Tools (`MSVC v143`), Windows SDK `10.0.26100.0`, Windows App SDK `2.7`, Android 15 (`API 35`) / NDK Clang `x86_64`, WSL2 (`qemu-img` / `e2fsck`)

### Compatibility Notes & Potential Issues
Please read before installing so you know what to expect:
- **x64 Only (No ARM64 Windows yet)**: Currently supports `x86_64` Windows 11 only. ARM Android apps (`arm64-v8a` / `armeabi-v7a`) run via Intel Houdini binary translation; apps/games with strict anti-cheat, anti-emulator, or kernel-level ARM checks may not work.
- **GPU Driver Coverage (AMD / Intel Arc)**: Multi-GPU zero-copy rendering (`D3D11 <-> ANGLE <-> Vulkan`) is verified on Intel UHD + NVIDIA GeForce GTX. AMD Radeon, Intel Arc, and older WDDM drivers have not yet been broadly tested across hardware — if you see Vulkan rendering glitches, go to **Advanced settings → Bridging & sharing → Vulkan driver → None** (switches cleanly to OpenGL ES) and open an Issue with your GPU model and logs!
- **RAM & WSL2 Coexistence**: On 8–12 GB PCs, avoid running heavy WSL2 workloads simultaneously with OpenWsa, as both share Hyper-V host memory.
- **Play Integrity / Banking Apps / Widevine L1**: Minimal GMS provides Play Store & Play Services, but hardware-backed Strong Play Integrity and Widevine L1 DRM are not guaranteed inside a VM.
- **Self-Signed Certificate & SmartScreen**: Binaries are signed with our self-signed `CN=OpenWsa` certificate (with DigiCert RFC3161 timestamp). `Run-Install.cmd` imports `OpenWsa.cer` so Windows verifies all signatures as `Valid`, though browsers/SmartScreen may show an initial download warning on fresh machines.
- **Fixed Install Directory**: Do not move or rename the extracted `OpenWSA` folder after running `Run-Install.cmd` (or re-run `Run-Install.cmd` from the new path). Third-party antivirus tools may occasionally flag unsigned/self-signed local VM binaries — add an exclusion if needed.

### Looking for Contributors / Join Development!
OpenWsa is currently maintained by an individual developer with **Google Antigravity**, and **we warmly welcome developers, testers, and translators to join us!** High-impact ways to help right now:
- **Hardware & GPU Compatibility Testing**: Testing & fixing edge cases on AMD Radeon, Intel Arc, AMD Ryzen (SVM), and multi-monitor mixed-DPI setups.
- **More Languages**: Adding new UI languages to `src/Common/OpenWsaI18n.cpp` (only 2 files to edit!).
- **Features & Core Stack**: Gamepad/keymapping, Bluetooth/Camera HAL improvements, ARM64 Windows support, Android 16 rebase, and automated GitHub Actions CI/MSIX builds.

See **[CONTRIBUTING.md](CONTRIBUTING.md)** to get started, or open a Discussion / Issue / PR!

### Quick Installation (1-Click)
1. Download your desired package from **[Releases](https://github.com/Chanyouhi/OpenWsa/releases)** and verify its SHA-256 against `SHA256SUMS.txt`.
2. Extract the `OpenWSA` folder to a **permanent location** (e.g. `D:\OpenWSA` — do not move or delete after installation).
3. Double-click **`Run-Install.cmd`** (accept the UAC prompt). It automatically:
   - Imports `OpenWsa.cer` (`CN=OpenWsa`, RSA-4096 / SHA-256) into Trusted Root & Trusted People
   - Enables Windows sideloading policy & registers `AppxManifest.xml`
   - Launches **OpenWsa Settings** and automatically boots **Android Settings** so all apps (including Magisk v31.1 on Magisk builds) & HD icons sync automatically!

### FAQ
- **Why does Google Play's `Sign in` screen appear in English before signing in?**  
  Normal! Minimal GMS ships the lightweight base Play Store APK; Android Settings & Files follow your Windows language immediately, and Google Play downloads/applies your full language split once signed in online.
- **Why does Magisk show `Zygisk: No (Disabled)` on first launch?**  
  Normal! Official Magisk ships with Zygisk disabled by default. To enable it, open **Magisk → Settings → enable Zygisk**, then restart OpenWsa.
- **Warning for Magisk builds**: Never re-lock the Bootloader in `OpenWsaRecovery` while a Magisk-patched boot image is flashed.

### Architecture, Build & Release Scripts
- Full source statistics & module breakdown: **[SOURCE_INVENTORY.md](SOURCE_INVENTORY.md)** (258 files · 103,818 LOC)
- Build instructions & adding new languages: **[CONTRIBUTING.md](CONTRIBUTING.md)**
- Bootloader / Recovery / `fastbootd` flashing & rollback guide: **[docs/FLASHING_AND_RECOVERY.md](docs/FLASHING_AND_RECOVERY.md)**
- Accessibility / screen reader (TalkBack + TTS) design & install: **[docs/ACCESSIBILITY.md](docs/ACCESSIBILITY.md)** · **[guest/a11y](guest/a11y/README.md)**
- Automated 7-package release matrix builder: **[scripts/build_release_matrix.py](scripts/build_release_matrix.py)**
- **Development Workflow**: Designed, built, and verified by **[Chanyouhi](https://github.com/Chanyouhi)** with **Google Antigravity**.

---

<a name="简体中文"></a>
## 简体中文

**OpenWsa** 是面向 Windows 11 的独立开源 **Android 15 QPR2（API 35 / x86_64 + Intel Houdini arm64/arm32）** 子系统。宿主机全部采用 **C++20 / WinUI 3** 独立自研，直接对接 **Hyper-V HCS** 虚拟化与 **Linux 6.6 LTS** 内核，提供桌面级多窗口丝滑体验与深度 Windows 11 原生桥接。

### 核心特性
- **零重建丝滑实时缩放**：显示器分辨率上限常驻 DirectComposition SwapChain + `SetClip` 裁剪 + Android 原生 Freeform 自由窗口实时重排（拖拽全程 `0` 次显示热插拔、`<1ms` 帧呈现）。
- **真·多显卡自由切换**：支持 **高性能独显** / **节能核显** / **指定特定 GPU**，基于 WDDM 2.0+ NT Handle 实现 `D3D11 <-> ANGLE <-> Vulkan` 三端零拷贝。
- **完整虚拟机生命周期**：支持 **按需要**（空闲自动关机）、**部分运行中**（HCS 挂起 0% CPU 秒唤醒）、**始终分配** 三种模式。
- **8 国语言原生界面 + 自动跟随 Windows**：内置 `简体中文`、`繁體中文`、`English`、`日本語`、`한국어`、`Deutsch`、`Français`、`Español`，首次开机自动按 Windows 系统语言同步至 Android 内部，并支持在「系统 → 显示语言」中独立切换。
- **内置 Pixel 风格 Bootloader / AOSP Recovery / `fastbootd`**：自带 `OpenWsaRecovery.exe`，支持图形化线刷 `boot.img` / Magisk / 极简 GMS 刷机包、`fastboot -s tcp:127.0.0.1:5554` 命令行线刷及一键安全回滚。
- **Windows 11 深度原生桥接**：
  - **桌面小组件**：支持桌面应用框与侧边悬浮球切换、直接拖入 APK 静默安装、拖出图标创建桌面快捷方式
  - **VirtioFS 共享目录**：Windows 用户目录实时映射至 Android `/sdcard/Windows`
  - **Windows Hello 生物识别**：Android 指纹/生物验证弹窗自动桥接本机指纹 / 人脸 / PIN
  - **SMTC 系统媒体控制**、**任务栏 1:1 双向音量联动**、**飞行模式双向同步**、**Material You 主题色与深浅色跟随**、**麦克风/摄像头/定位隐私实时监测**、**Windows 原生 TSF 输入法**
  - **默认 WFP 防火墙隔离**：默认保留公网访问并阻断局域网/宿主机互访（可在高级设置中一键开关）
  - **屏幕阅读器（TalkBack）**：内置 Google 官方 TalkBack 与离线 Android TTS 引擎（eSpeak，含中文），Windows 阅读器（Narrator / NVDA / JAWS）开关即自动启用 / 停用并朗读 Android 界面

### 发布包组合（`v2.3.0`）

| 发布包 | 说明 |
| :--- | :--- |
| `OpenWSA-v2.3.0-Stock-x64.zip` | 无 GMS + 无 Magisk（最纯净原版） |
| `OpenWSA-v2.3.0-GMS-x64.zip` | 极简 GMS（Play 商店/服务/GSF，零多余全家桶）+ 原版 Boot |
| `OpenWSA-v2.3.0-Magisk-x64.zip` | 无 GMS + 预刷 **Magisk v31.1**（首次开机自动安装 Magisk App） |
| `OpenWSA-v2.3.0-GMS-Magisk-x64.zip` | 极简 GMS + 预刷 **Magisk v31.1**（全功能玩机版） |
| `OpenWSA-v2.3.0-Boot-Tools-x64.zip` | 独立 Boot 套装（`stock_boot.img` + `magisk_v31.1_patched_boot.img` + VHDX + 内核） |
| `OpenWSA-v2.3.0-Addon-MinimalGMS-x64.zip` | Recovery 独立刷机包：纯净版一键加装极简 GMS |
| `OpenWSA-v2.3.0-Addon-RemoveGMS-x64.zip` | Recovery 独立刷机包：一键卸回纯净无 GMS |

### 配置要求与实测硬件说明

#### 最低配置 vs. 推荐配置

| 项目 | 最低配置 | 推荐配置 |
| :--- | :--- | :--- |
| **操作系统** | Windows 11 64 位（`x64`，Build 22000 / 22H2 及以上） | Windows 11 23H2 / 24H2 / 26H2（`x64`） |
| **处理器 (CPU)** | 支持 Intel VT-x 或 AMD-V 虚拟化的 64 位处理器 | 4 核 8 线程及以上，BIOS 已开启硬件虚拟化 |
| **系统功能** | 已开启「虚拟机平台 / Hyper-V」 | 已开启「虚拟机平台」+「Hyper-V」 |
| **内存 (RAM)** | 8 GB（建议在高级设置中分配 `2–4 GB`） | **16 GB 及以上**（12 GB 内存分配 `4–6 GB` 亦可流畅运行） |
| **显卡 (GPU)** | 任意支持 Direct3D 11 / WDDM 2.0+ 的核显或独显 | 独立显卡（NVIDIA / AMD）或较新 Intel 核显，驱动保持最新 |
| **硬盘空间** | 至少 6 GB 可用空间（强烈建议 SSD） | 15 GB 以上可用空间（NVMe / SATA 固态硬盘） |

#### 编译与全量实测环境（作者本机配置）
本版本（`v2.3.0`）全部宿主机程序、Android 客机组件、双显卡零拷贝切换与丝滑实时缩放均在以下实机完成编译与全量端到端测试：
- **CPU**：`Intel Core i3-10100 @ 3.60 GHz`（4 核 8 线程）
- **内存**：`12 GB`（实际可用 `11.8 GB`）
- **显卡**：`Intel UHD Graphics 630`（核显/节能模式）+ `NVIDIA GeForce GTX 1650`（独显/高性能模式）
- **系统**：`Windows 11 Pro 26H2`（`Build 26320.10022`）
- **编译工具链**：Visual Studio 2022 Build Tools（`MSVC v143`）、Windows SDK `10.0.26100.0`、Windows App SDK `2.7`、Android 15（`API 35`）+ NDK Clang `x86_64`、WSL2（`qemu-img` / `e2fsck`）

### 兼容性说明与可能遇到的问题（请提前了解）
由于目前仅在作者单台 Intel + NVIDIA 设备上完成了全量实测，在更广泛的硬件组合上可能遇到以下兼容性差异，欢迎通过 Issue 反馈日志帮助完善：
- **仅支持 x64 架构（暂不支持 ARM64 Windows）**：ARM 安卓应用（`arm64-v8a` / `armeabi-v7a`）通过 Intel Houdini 转译运行；带有强反作弊、强反模拟器检测或内核级 ARM 校验的部分大型游戏/金融类 App 可能无法运行。
- **AMD 显卡 / Intel Arc 独显 / 旧驱动兼容性**：目前已在 Intel UHD 630 + NVIDIA GTX 1650 双显卡上完成零拷贝渲染实测，**AMD Radeon、Intel Arc 及 AMD 处理器（AMD-V）暂未经过大范围实机验证**。如遇画面异常或花屏，可在 **高级设置 → 桥接与共享 → Vulkan 驱动程序** 中切换为 **「无」**（自动回退至 OpenGL ES 渲染），并欢迎提 Issue 附上显卡型号与日志！
- **小内存机器与 WSL2 共存**：8–12 GB 内存设备上，请尽量避免与重负载 WSL2 同时运行（二者共用 Hyper-V 宿主机内存，易导致内存吃紧）。
- **Play Integrity / 银行类 App / Widevine L1**：极简 GMS 可正常登录 Play 商店与使用 Google 服务，但虚拟机环境下无法保证硬件级 Strong Play Integrity 认证或流媒体 Widevine L1 高清版权保护。
- **自签证书与 Windows SmartScreen 提示**：所有宿主机程序均使用自签 `CN=OpenWsa` 证书（RSA-4096 / SHA-256 + DigiCert 权威时间戳）签名，运行 `Run-Install.cmd` 会自动导入信任证书并验证为 `Valid`；但在新电脑首次从浏览器下载或双击时，Windows SmartScreen 仍可能弹出「未知发布者」蓝色提示（点「更多信息 → 仍要运行」即可）。
- **安装目录与杀毒软件**：解压安装后**切勿随意移动或重命名 `OpenWSA` 目录**（若需移动，请在新目录重新运行 `Run-Install.cmd`）；如第三方安全软件误报拦截 `WsaClient.exe` / `OpenWsaDeviceHost.exe`，请添加信任白名单。

### 诚邀开发者一起共建 OpenWsa！
OpenWsa 目前由个人开发者借助 **Google Antigravity** 发起并维护，一个人能覆盖的硬件与场景有限——**我们非常期待并欢迎更多开发者、测试者与多语言译者加入一起把 OpenWsa 做得更好！** 特别欢迎以下方向的贡献：
- **多硬件实测与适配**：AMD CPU / AMD Radeon / Intel Arc 显卡兼容测试、多显示器不同 DPI 缩放适配；
- **新增更多界面语言**：只需修改 `src/Common/OpenWsaI18n.cpp` 与 `OpenWsaI18n.h` 两个文件即可扩展新语言；
- **功能演进**：手柄与键盘映射、摄像头/蓝牙/音频 HAL 增强、ARM64 Windows 移植、Android 新版本适配与自动化 CI 构建。

无论你是提交一行文档修正、反馈一份设备兼容性报告，还是提交核心 C++/Java PR，都非常欢迎！详情请看 **[CONTRIBUTING.md](CONTRIBUTING.md)**。

### 一键安装步骤
1. 前往 **[Releases](https://github.com/Chanyouhi/OpenWsa/releases)** 下载所需版本，并用 `SHA256SUMS.txt` 核对校验值。
2. 将压缩包内的 `OpenWSA` 文件夹完整解压到**固定目录**（如 `D:\OpenWSA`，安装后请勿随意移动或删除）。
3. 双击运行 **`Run-Install.cmd`**（在弹出的管理员确认框点击「是」）：
   - 自动导入 `OpenWsa.cer` 代码签名证书（`CN=OpenWsa`，RSA-4096 / SHA-256 + DigiCert 时间戳）
   - 自动开启旁加载注册策略并完成 MSIX 注册
   - 自动打开 **OpenWsa 设置** 并拉起 **Android「设置」**，首次开机自动同步全部应用（含 Magisk v31.1）与高清图标，零手动折腾！

### 常见问题（FAQ）
- **为什么 Google Play 未登录前 `Sign in` 界面显示英文？**  
  正常现象。极简 GMS 仅内置轻量基础版 Play 商店 APK；Android 系统设置与文件会立即跟随 Windows 显示中文，Google Play 在联网登录账号后会自动更新/匹配中文语言资源。
- **为什么刚装好打开 Magisk 时 Zygisk 显示「否 / 禁用」？**  
  正常现象。Magisk 官方默认关闭 Zygisk。如需使用 LSPosed 等模块，前往 **Magisk → 右上角设置 → 开启 Zygisk**，再在 OpenWsa 里关闭重启一次即可生效。
- **Magisk 版注意事项**：刷入 Magisk 启动镜像期间，切勿在 `OpenWsaRecovery` 中重新上锁 Bootloader。

### 制作方案、源码结构与参与开发
- **制作方案**：本项目由 **[Chanyouhi](https://github.com/Chanyouhi)** 借助 **Google Antigravity** 协同设计、开发、调试与全量实测完成；完整发布打包脚本见 **[scripts/build_release_matrix.py](scripts/build_release_matrix.py)**
- 完整模块与代码统计见 **[SOURCE_INVENTORY.md](SOURCE_INVENTORY.md)**（258 个核心源码文件 · 103,818 行代码）
- 构建方式、新增多语言翻译与 PR 规范见 **[CONTRIBUTING.md](CONTRIBUTING.md)**
- Bootloader / Recovery / `fastbootd` 线刷与回滚教程见 **[docs/FLASHING_AND_RECOVERY.md](docs/FLASHING_AND_RECOVERY.md)**
- 安全与签名验签说明见 **[SECURITY.md](SECURITY.md)**，更新日志见 **[CHANGELOG.md](CHANGELOG.md)**

喜欢 OpenWsa 吗？欢迎点亮右上角 **Star** 支持项目发展，也热忱欢迎提交 Issue 与 Pull Request 一起共建！

---

<a name="繁體中文"></a>
## 繁體中文

**OpenWsa** 是面向 Windows 11 的獨立開源 **Android 15 QPR2 (API 35)** 子系統，具備零重建絲滑視窗縮放、多顯示卡自由切換、8 國語言支援（含繁體中文）、桌面小工具、Windows Hello 生物辨識橋接、內建 Pixel 風格 Bootloader / Recovery / `fastbootd`，以及 Stock / 極簡 GMS / Magisk v31.1 完整發佈組合。

- **快速安裝**：下載發佈包並解壓縮至固定資料夾（如 `D:\OpenWSA`）→ 雙擊 **`Run-Install.cmd`** 即可自動信任憑證、完成註冊並自動啟動 Android 設定與同步全部應用程式。
- 歡迎點亮 **Star** 或參與開發：[github.com/Chanyouhi/OpenWsa](https://github.com/Chanyouhi/OpenWsa)

---

<a name="日本語"></a>
## 日本語

**OpenWsa** は Windows 11 向けの独立オープンソース **Android 15 QPR2 (API 35)** サブシステムです。ゼロ再構築の滑らかなリアルタイム リサイズ、マルチ GPU 切替、8 言語 UI（日本語対応）、デスクトップ ウィジェット、Windows Hello 生体認証ブリッジ、内蔵 Bootloader / Recovery / `fastbootd`、および Stock / Minimal GMS / Magisk v31.1 パッケージを提供します。

- **インストール**：パッケージを固定フォルダー（例: `D:\OpenWSA`）に展開し、**`Run-Install.cmd`** を実行するだけで証明書登録・インストール・初回起動とアプリ同期が自動完了します。
- Star・Issue・PR でのご参加をお待ちしています：[github.com/Chanyouhi/OpenWsa](https://github.com/Chanyouhi/OpenWsa)

---

<a name="한국어"></a>
## 한국어

**OpenWsa**는 Windows 11용 독립 오픈 소스 **Android 15 QPR2 (API 35)** 하위 시스템입니다. 부드러운 실시간 창 크기 조절, 다중 GPU 선택, 8개 언어 UI(한국어 지원), 바탕 화면 위젯, Windows Hello 생체 인식 브리지, 내장 Bootloader / Recovery / `fastbootd` 및 Stock / Minimal GMS / Magisk v31.1 릴리스 패키지를 제공합니다.

- **설치 방법**: 압축 파일을 고정 폴더(예: `D:\OpenWSA`)에 해제한 뒤 **`Run-Install.cmd`**를 실행하면 인증서 등록, 설치, 첫 부팅 및 앱 동기화가 자동으로 완료됩니다.
- GitHub에서 **Star**와 Issue / PR 기여를 환영합니다: [github.com/Chanyouhi/OpenWsa](https://github.com/Chanyouhi/OpenWsa)

---

## Acknowledgements & Disclaimer / 致谢与免责声明

- **Built with**: **Google Antigravity** (by **[Chanyouhi](https://github.com/Chanyouhi)**)
- **Upstream Open-Source Projects**: Android Open Source Project (AOSP), Linux Kernel, Magisk (topjohnwu), gfxstream / ANGLE, Microsoft Windows App SDK (WinUI 3).
- **Disclaimer**: OpenWsa is an independent open-source project and is **not** affiliated with, endorsed by, or sponsored by Microsoft Corporation, Google LLC, or Intel Corporation. `Windows`, `Android`, and `Google Play` are trademarks of their respective owners. See [NOTICE](NOTICE) and [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md) for full license and copyright notices.

## License

Copyright © 2026 [Chanyouhi](https://github.com/Chanyouhi) & OpenWsa Contributors. Original source code in this repository is licensed under the **[Apache License 2.0](LICENSE)**. Third-party open-source components (including Linux 6.6 LTS under GPL-2.0 and Magisk under GPL-3.0) and optional proprietary binaries in Release bundles remain governed by their respective licenses — see **[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md)**.
