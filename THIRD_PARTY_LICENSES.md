# Third-Party Licenses & Compliance Notice / 第三方开源许可与版权声明

## 1. Scope of Apache-2.0 / Apache-2.0 适用范围

The **Apache License, Version 2.0** ([LICENSE](LICENSE)) applies to **all original source code, build scripts, documentation, and configurations authored in this repository** (`src/`, `guest/`, `OpenWsaSystemUI/`, `android/`, `sepolicy/`, `kernel/openwsa_x86_64.fragment`, `packaging/`, `scripts/`, `tools/`, `docs/`).

本仓库中的 **Apache-2.0 协议** 仅适用于 OpenWsa 原创自研的源码、构建脚本、配置文件与文档。预构建 Release 发布包中包含的第三方开源组件与可选预装组件各自遵循其原始许可证或版权归属，**不会被重新授权为 Apache-2.0**。

---

## 2. Permissive Open-Source Components (Release Bundles) / 宽松开源协议组件

Full license texts for host graphics/runtime dependencies are also bundled inside the `Licenses/` directory of every Release archive.

| Component / 组件 | License / 许可证 | Upstream Source / 上游源码 |
| :--- | :--- | :--- |
| **Android Open Source Project (AOSP 15 QPR2)** | Apache-2.0 (with BSD/MIT/GPL submodules) | https://source.android.com/ |
| **gfxstream / vulkan-cereal** | Apache-2.0 | https://android.googlesource.com/platform/hardware/google/gfxstream |
| **ANGLE (Almost Native Graphics Layer Engine)** | BSD-3-Clause | https://chromium.googlesource.com/angle/angle |
| **Vulkan-Loader / Vulkan-Headers** | Apache-2.0 | https://github.com/KhronosGroup/Vulkan-Loader |
| **Windows App SDK / WinUI 3 / C++/WinRT** | MIT | https://github.com/microsoft/WindowsAppSDK |
| **Android Platform Tools (`adb` / `fastboot`)** | Apache-2.0 | https://developer.android.com/tools/releases/platform-tools |
| **Abseil / Protobuf / LZ4 / zlib / libpng / libjpeg-turbo / RapidJSON / jsoncpp / astc-encoder / stb** | Apache-2.0 / BSD / MIT / Zlib | See `Licenses/` inside Release archives |
| **Android Accessibility Suite (TalkBack 17.1.0, `com.google.android.marvin.talkback`)** — guest-only, installed by `guest/a11y/build_and_deploy_a11y.sh` or the ADB installer | Apache-2.0 | https://github.com/google/talkback |

---

## 3. Copyleft (GPL) Components Shipped in Release Bundles / GPL 开源组件说明

The following independent open-source components are distributed in prebuilt Release archives as separate guest kernel/partition binaries isolated across VM/process boundaries. They remain licensed strictly under their respective **GPL** licenses (not Apache-2.0):

| Component / 组件 | License / 许可证 | Exact Upstream Source / 上游源码获取 |
| :--- | :--- | :--- |
| **Linux 6.6 LTS Kernel** (`Tools/kernel`, built with [`kernel/openwsa_x86_64.fragment`](kernel/openwsa_x86_64.fragment)) | **GPL-2.0-only** | https://www.kernel.org/ & https://android.googlesource.com/kernel/common |
| **Magisk v31.1** (included ONLY in `Magisk`, `GMS-Magisk`, and `Boot-Tools` archives) | **GPL-3.0-only** | https://github.com/topjohnwu/Magisk |
| **eSpeak NG Android** (`com.reecedunn.espeak` 1.52.0, offline TTS fallback; guest-only, APK unmodified from F-Droid) | **GPL-3.0-only** | https://github.com/espeak-ng/espeak-ng |
| **Tolk** (`Tolk.dll` + reader bridges, loaded at runtime by `WsaClient` for Android speech output) | **LGPL-3.0-only** | https://github.com/boz700908/tolk (fork of https://github.com/qt06/tolk, which forks https://github.com/dkager/tolk; release tag https://github.com/boz700908/tolk/releases/tag/release-build) |

- **Source Availability / 源码获取**: Our kernel configuration fragment is published directly in [`kernel/openwsa_x86_64.fragment`](kernel/openwsa_x86_64.fragment). Magisk v31.1 is used unmodified from official upstream releases (`topjohnwu/Magisk`).
- **No Relicensing / 不改变原协议**: Nothing in this repository restricts any rights granted to you under GPLv2 or GPLv3 for those components.
- **Tolk is loaded, not linked / Tolk 只动态加载**: `src/Client/ClientSysUiBridge.cpp` resolves `Tolk_*` with `LoadLibraryW` + `GetProcAddress` at runtime, so the Tolk binaries stay replaceable by the user (LGPL relinking requirement) and no GPL/LGPL code is linked into OpenWsa binaries. Remove `Tolk\` next to `WsaClient.exe` and speech falls back to the in-guest eSpeak engine.
- **Guest app boundary / 客机应用边界**: TalkBack and eSpeak are separate Android applications inside the guest image, driven through the public TTS/accessibility APIs; they are not derived from or linked against OpenWsa code.

---

## 4. Optional Proprietary / Non-Open-Source Binaries & Trademarks / 可选第三方专有组件与商标声明

- **Zero Proprietary Blobs in Git Source**: This Git source repository contains **0 proprietary binaries** (no Google Play/GMS APKs, no Intel Houdini libraries, no Microsoft WSA closed-source binaries).
- **Optional Third-Party Binaries in Specific Release Archives**:
  - **Minimal GMS / Google Play Services** (present ONLY in `GMS`, `GMS-Magisk`, and `Addon-MinimalGMS` archives) are proprietary software owned by **Google LLC**.
  - **Intel Houdini** (ARM-to-x86_64 binary translation libraries inside guest images) is proprietary software owned by **Intel Corporation**.
- **Educational & Interoperability Use / 版权与下架配合**: These optional components are provided strictly for personal educational, testing, and interoperability research without warranty or endorsement. All trademarks (**Android**, **Google Play**, **Windows**, **WinUI 3**, **Linux**, **Intel**, **Magisk**) belong to their respective owners. If any rights holder objects to the inclusion of a proprietary binary in a Release archive, please open an Issue or contact the repository maintainer and the affected archive will be removed promptly.
