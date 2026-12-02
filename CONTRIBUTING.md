# Contributing to OpenWsa / 参与贡献指南

Thank you for your interest in contributing to **OpenWsa**! Whether you are fixing a bug, adding a new UI language, improving graphics/windowing performance, or updating documentation, Pull Requests and Issues are warmly welcome.

感谢你关注并参与 **OpenWsa** 开源项目！无论是修复 Bug、新增界面语言、优化图形/窗口性能还是完善文档，都非常欢迎提交 Issue 或 Pull Request。

---

## 1. Repository Layout / 仓库结构

| Directory | Language / Stack | Responsibility |
| :--- | :--- | :--- |
| `src/App`, `src/UI`, `src/Backend` | C++20 / WinUI 3 (WindowsAppSDK 2.7) | `OpenWsaSettings.exe` — Settings UI, Desktop Widget, Control Center, APK Installer |
| `src/Client` | C++20 / D3D11 / DirectComposition | `WsaClient.exe` — Zero-rebuild smooth-resize DisplayHost, BootSplash, TSF IME, SystemUI Bridge |
| `src/DeviceHost` | C++20 / VirtioGPU / VirtioFS | `OpenWsaDeviceHost.exe` — Virtual display manager, gfxstream host, IPC server |
| `src/Service` | C++20 / Hyper-V HCS / WFP | `WsaService.exe` — VM lifecycle, VirtualBootloader, HCN networking & WFP isolation |
| `src/Recovery` | C++20 / D2D1 / fastbootd TCP | `OpenWsaRecovery.exe` — Pixel-style Bootloader, AOSP Recovery, GUI/CLI flasher & Rollback |
| `src/Common` | C++20 / Win32 | Shared `OpenWsaI18n` (8 languages), brand icons, IPC protocol, ROM flasher |
| `OpenWsaSystemUI/` | Java (Android 15 API 35) | `SystemUIApp.apk` — Freeform Shell WM & host bridge (`:58532`) |
| `guest/framework/` | Java (Android 15 API 35) | `openwsa-system_server.jar` — `WsaLaunchParamsModifier` desktop windowing |
| `guest/hals/`, `guest/tools/`, `guest/init/` | C / Android NDK | Hardware abstraction layers & `openwsa_mount_shared` (VirtioFS mounter) |
| `guest/a11y/` | Java (Android 15 API 35) + shell / PowerShell | Screen reader & speech: TalkBack enable path, OpenWsa TTS bridge (`org.openwsa.tts`), Tolk packaging scripts |
| `sepolicy/` | SELinux TE / CIL | Android 15 custom SELinux policies |

For detailed per-module file and line counts, see [SOURCE_INVENTORY.md](SOURCE_INVENTORY.md).

---

## 2. Building Host Binaries (Windows 11 x64) / 编译宿主机程序

### Prerequisites / 环境准备
- Visual Studio 2022 (or Build Tools 2022) with **Desktop development with C++** (`v143` toolset)
- Windows 11 SDK `10.0.26100.0`
- NuGet packages restored automatically via MSBuild (`Microsoft.WindowsAppSDK.WinUI`, `Microsoft.Windows.CppWinRT`)

### Build Commands / 编译命令
```powershell
# Example: build OpenWsaSettings, OpenWsaClient, OpenWsaService, OpenWsaDeviceHost, OpenWsaRecovery
MSBuild.exe src\App\OpenWsaSettings.vcxproj      /p:Configuration=Release /p:Platform=x64
MSBuild.exe src\Client\OpenWsaClient.vcxproj     /p:Configuration=Release /p:Platform=x64
MSBuild.exe src\Service\OpenWsaService.vcxproj   /p:Configuration=Release /p:Platform=x64
MSBuild.exe src\DeviceHost\OpenWsaDeviceHost.vcxproj /p:Configuration=Release /p:Platform=x64
MSBuild.exe src\Recovery\OpenWsaRecovery.vcxproj /p:Configuration=Release /p:Platform=x64
```

---

## 3. Adding a New UI Language / 新增界面语言（超简单！）

All Windows host UI localization lives in just **two files**:
- `src/Common/OpenWsaI18n.h`
- `src/Common/OpenWsaI18n.cpp`

Steps to add a language (e.g., `pt-BR`, `ru-RU`, `vi-VN`):
1. Add the enum value to `openwsa::i18n::Lang` in `OpenWsaI18n.h`.
2. Add the BCP-47 parser rule in `TryParseLangCode()`, `LangToCode()`, `DetectSystemLang()`, and picker entry in `GetLanguageOptions()` in `OpenWsaI18n.cpp`.
3. Add translations for all 243 entries in `kEntries[]` (save `OpenWsaI18n.cpp` as **UTF-8 with BOM**).
4. Add `<Resource Language="xx-xx" />` to `AppxManifest.xml`.
5. Run the built-in self-test to verify `0` missing translations:
   ```powershell
   OpenWsaSettings.exe --i18n-selftest --lang=xx-XX
   ```

---

## 4. Accessibility & Screen Reader / 无障碍与屏幕阅读器

The Android-side screen reader is driven from both ends; keep them in sync when touching it:

- **Guest enable path** — `OpenWsaSystemUI/.../OpenWsaSysUiBridge.java` toggles TalkBack through the
  accessibility framework (`setAccessibilityServiceEnabled`, with `IAccessibilityManager` and
  `Settings.Secure` fallbacks) and recognises both TalkBack ids:
  `com.google.android.accessibility.talkback` (AOSP//product build, what the official WSA shipped) and
  `com.google.android.marvin.talkback` (Play build). Add new ids to `A11Y_TALKBACK_PKGS`.
- **Speech path** — `guest/a11y/OpenWsaTtsEngine` is a pure-Java TTS engine that synthesizes nothing:
  an utterance becomes a broadcast, then a `TTS_SAY <base64> [locale]` bridge line, spoken by
  `src/Client/ClientSysUiBridge.cpp` through **Tolk** (`Tolk.dll` in `<WsaClient.exe folder>\Tolk\`).
  `onStop` maps to `TTS_STOP` -> `Tolk_Silence`. Never speak unless Android really called TTS.
- **Scripts** — `guest/a11y/prepare_screen_reader_apks.sh` (TalkBack + eSpeak) and
  `guest/a11y/prepare_tolk.sh` (Tolk from this project's rolling release, no hash on purpose) fetch the
  payloads; `guest/a11y/build_tts_engine.sh` builds the bridge APK; `guest/a11y/build_and_deploy_a11y.sh`
  patches the images (TalkBack into `<product>/priv-app`, speech components into `<system_ext>/app`, with
  `0644 root:root`, `u:object_r:system_file:s0` and a generated privapp allowlist). TalkBack and the speech
  bridge are privileged apps; all three APKs are re-signed with the project's `openwsa_platform.jks` (same key
  as SystemUI/SystemApp/UserApp/RRO), and every component is `directBootAware` so the screen reader and TTS work
  before the first unlock. Host-side installers live in `scripts/`
  (`Install-OpenWsaScreenReader.ps1`, `Install-OpenWsaTolk.ps1`), matching the existing
  `scripts/*.ps1` convention, while shell build/prepare scripts stay next to the component like
  `guest/hals/`. Payloads (`tolk/`, `apks/`, `.keys/`) are git-ignored — do not commit them.
- **Docs** — update [docs/ACCESSIBILITY.md](docs/ACCESSIBILITY.md) and `guest/a11y/README.md` together
  with any protocol or preference-order change.
- **No WinUI strings** are involved, so `--i18n-selftest` does not apply; Android-side strings stay in
  the guest components.

---

## 5. Pull Request Guidelines / 提交规范
- Keep PRs focused and well-tested (compile with `/W4` clean and zero warnings; `OpenWsaClient` builds with `/WX`).
- Never commit private signing keys (`.pfx`, `.key`), large binary images (`.vhdx`, `.img`, `.apk`, `.pdb`), or build caches (`bin/`, `obj/`).
- Include screenshots or logs when fixing UI, rendering, or VM lifecycle issues.
- All contributions are licensed under the **Apache License 2.0**.
