# OpenWsa v2.3.0 — Official Release

**Android 15 QPR2 (API 35 / `x86_64` + Intel Houdini `arm64-v8a` / `armeabi-v7a`) · Linux 6.6 LTS · C++20 / WinUI 3 · 8 Languages · Signed**

> [!IMPORTANT]
> ### 🛠️ v2.3.0 启动问题补充急救补丁（Hotfix Patch 1 · 仅 186 KB） / Startup Hotfix Patch 1
>
> **已知初版问题说明 / Known Issues in Initial v2.3.0 Archives:**
> 感谢社区实测反馈，v2.3.0 原始压缩包在部分全新电脑上发现了两个典型启动问题：
> 1. **一直转圈 / 启动不起来（`0x80070002`）**：初版 `Install.ps1` 漏了把初始 `userdata.vhdx` / `metadata.vhdx` 复制到 `LocalCache`，导致全新电脑首次启动找不到数据盘。
> 2. **AMD 锐龙 / 部分 Intel 电脑报 `0xC0350005 (ERROR_HV_INVALID_PARAMETER)`**：初版 `WsaService.exe` 默认启用了 Intel 专属的 `EnablePerfmonPmu / EnablePerfmonLbr` 参数，部分 CPU 或虚拟化环境的 Hyper-V 会拒绝创建虚拟机。
> 3. **旧版 VMware 冲突**：若出现小窗一闪而过，请确认已开启 Windows「虚拟机平台」并将 VMware 升级至支持 Hyper-V 共存的新版。
>
> **为什么采用轻量补丁包？ / Why a Lightweight Hotfix?**
> 由于作者本地上行网速较慢、重传 6.4 GB 全部大包耗时极长，且后续规划直接推进下一个大版本，因此先在下方附件提供 **186 KB 轻量补丁包**（对应源码已同步提交至 `main` 分支）：
> - **`OpenWSA-v2.3.0-Hotfix-Patch1.zip`**（完整补丁，含纯文本 PowerShell 修复脚本 + 已签名 `WsaService.exe` + 诊断脚本 · SHA-256: `2C8D9E8A61B5375767390E25CCAB35C5F6A8E7B5D67993587FE154FE51C0365A`）：安装完原版 v2.3.0 后如果打不开，解压并双击 **`Run-Hotfix.cmd`** 即可尝试修复（绝不覆盖已有数据）。
> - **`Fix-OpenWsa-Startup.ps1`**（纯文本脚本 · SHA-256: `7CD999BF003624054E297D3A233E671DF5C00824A242B521874573B95A05F8CC`）：仅修 `0x80070002` 及环境检查，不替换任何 exe。
>
> **免责与诚实提示 / Note**：由于不同电脑的 CPU、显卡驱动、Windows 版本和虚拟化环境千差万别，**本补丁可供遇到启动问题的朋友尝试，但不保证能解决所有机型上的全部问题**。如果打完补丁仍然无法启动或出现闪屏，欢迎运行包内的 `Collect-OpenWsa-Diag.ps1` 并将报告发到 [Issues](https://github.com/Chanyouhi/OpenWsa/issues)！

---

## What's New in v2.3.0 / 更新亮点

- **Silky-Smooth Zero-Rebuild Live Window Resize** — Monitor-ceiling DirectComposition SwapChain + `SetClip` + native Android Freeform live reflow (`0` hotplugs during drag, `<1ms` frame present, zero cold-boot black bar).
- **8-Language Native UI + Follow Windows** — `简体中文`, `繁體中文`, `English`, `日本語`, `한국어`, `Deutsch`, `Français`, `Español`, plus automatic Windows → Android first-boot locale sync (works even under default WFP firewall isolation).
- **1-Click Zero-Touch Installer (`Run-Install.cmd`)** — Automatically trusts `OpenWsa.cer`, registers MSIX, opens OpenWsa Settings, and boots Android Settings so all apps & HD icons sync automatically.
- **Full Code Signing (`CN=OpenWsa`)** — All host executables & DLLs signed with RSA-4096 / SHA-256 + DigiCert RFC3161 Timestamp (Thumbprint: `BA9CDD33F937F4DC41C05C72512557AAD21499E6`).
- **4 Full Variants + Standalone Boot Tools + Recovery Addons** — Magisk builds auto-install **Magisk Manager v31.1** as a normal updatable/hideable user app on first boot!
- **All-Round Stability Fixes** — Zero `WsaService` shutdown crashes, fixed VirtioFS `/sdcard/Windows` mount, fixed dual-window resize bleed, fixed Mouse4/5 & titlebar input handling, and 100% native Windows 11 `Segoe Fluent Icons`.

---

## Download Guide / 下载选型指南

| File | Size | Which one should I choose? / 怎么选？ |
| :--- | ---: | :--- |
| **`OpenWSA-v2.3.0-Stock-x64.zip`** | 1304.6 MB | Cleanest AOSP — No GMS, No Magisk（最纯净无谷歌无 Root） |
| **`OpenWSA-v2.3.0-GMS-x64.zip`** | 1304.7 MB | Minimal Google Play Store + Services, No Magisk（日常推荐：极简谷歌版） |
| **`OpenWSA-v2.3.0-Magisk-x64.zip`** | 1304.8 MB | No GMS + Pre-patched **Magisk v31.1**（无谷歌 + Root 玩机版） |
| **`OpenWSA-v2.3.0-GMS-Magisk-x64.zip`** | 1304.9 MB | Minimal GMS + Pre-patched **Magisk v31.1**（全功能：极简谷歌 + Root） |
| **`OpenWSA-v2.3.0-Boot-Tools-x64.zip`** | 100.9 MB | Standalone `stock_boot.img` + `magisk_v31.1_patched_boot.img` + VHDX + kernel（独立 Boot 线刷包） |
| **`OpenWSA-v2.3.0-Addon-MinimalGMS-x64.zip`** | 529.2 MB | Recovery-flashable Minimal GMS addon（Recovery 一键加装极简 GMS） |
| **`OpenWSA-v2.3.0-Addon-RemoveGMS-x64.zip`** | 529.2 MB | Recovery-flashable No-GMS restore addon（Recovery 一键卸回无 GMS） |

Verify integrity using **`SHA256SUMS.txt`**.

### Quick Install / 快速安装
1. Extract the zip to a permanent folder (e.g. `D:\OpenWSA`).
2. Double-click **`Run-Install.cmd`** and confirm UAC.
3. Wait ~20s for Android Settings to open and sync all apps automatically — done!

> **Magisk Note**: Never re-lock the Bootloader while using a Magisk-patched boot image. Zygisk is disabled by default per official Magisk behavior (enable it in Magisk → Settings → Zygisk, then restart OpenWsa).

---

Like OpenWsa? Give us a **Star** at [github.com/Chanyouhi/OpenWsa](https://github.com/Chanyouhi/OpenWsa)!
