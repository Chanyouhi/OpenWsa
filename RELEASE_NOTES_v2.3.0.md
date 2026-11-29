# OpenWsa v2.3.0 — Official Release

**Android 15 QPR2 (API 35 / `x86_64` + Intel Houdini `arm64-v8a` / `armeabi-v7a`) · Linux 6.6 LTS · C++20 / WinUI 3 · 8 Languages · Signed**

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
