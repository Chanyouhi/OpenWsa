# Changelog / 更新日志

## v2.3.0 (2026-11-29)

### Highlights / 核心亮点

#### Silky-Smooth Zero-Rebuild Live Window Resize / 零重建丝滑实时缩放
- Fixed per-app virtual display (`EMU_display_N`) at full monitor resolution (`maxWidth x maxHeight`) once on creation and completely eliminated display hotplugs during resize (`0` hotplugs across rapid resize stress tests).
- Upgraded `DisplayHost` to monitor-ceiling DirectComposition SwapChain (`IDCompositionVisual::SetClip`) with zero `ResizeBuffers` allocation churn during drag and 40Hz live reflow.
- Updated `OpenWsaShellManager` (`SystemUIApp.apk`) and `WsaLaunchParamsModifier` (`openwsa-system_server.jar`) to launch and resize per-app tasks cleanly in Android 15 Freeform mode from Frame #0.
- Fixed cold-boot single-HWND morph bounds mismatch (eliminates any bottom black strip or crop on first launch).

#### Multi-Language Support (8 Languages + Follow Windows) / 8 国语言原生支持
- Added shared `OpenWsaI18n` engine (`243` UI strings × `8` languages = `1,944` verified translations, `0` missing) across `OpenWsaSettings.exe` and `WsaClient.exe`:
  `简体中文`, `繁體中文`, `English`, `日本語`, `한국어`, `Deutsch`, `Français`, `Español`, plus `Follow Windows (auto)`.
- Added **Display Language** picker card in **System** page with seamless relaunch back to the System tab and full global search indexing.
- Added WFP isolation allow rule for internal OpenWsaSystemUI bridge port `58532` so first-boot Windows → Android locale, Material You theme, volume, and bridge sync work out of the box even under strict firewall isolation.

#### Release Packaging, Code Signing & Clean-Install Polish / 发布矩阵、代码签名与全新安装体验
- Signed all host binaries (`WsaClient.exe`, `OpenWsaDeviceHost.exe`, `OpenWsaMediaProxy.exe`, `WsaService.exe`, `OpenWsaSettings.exe`, `OpenWsaRecovery.exe`, `gfxstream_backend.dll`, `WsaProxy.dll`) with `CN=OpenWsa` (RSA-4096 / SHA-256) + DigiCert RFC3161 timestamps, PE `FileVersion = 2.3.0.0`.
- Added 1-click **`Run-Install.cmd` / `Install.ps1`** installer: trusts `OpenWsa.cer`, cleans stale HKCU COM overrides, enables sideloading policy, registers `AppxManifest.xml`, launches OpenWsa Settings, and automatically boots Android Settings for zero-touch first-run app & icon sync.
- Built full 7-package release matrix (`Stock`, `GMS`, `Magisk v31.1`, `GMS+Magisk v31.1`, standalone `Boot-Tools`, and Recovery-flashable `MinimalGMS` / `RemoveGMS` addons) with `SHA256SUMS.txt`.
- Added automatic first-boot **Magisk Manager v31.1** user-app installer on Magisk builds (preserves Hide/Repackage and self-update support; inert on Stock/GMS builds).
- Renamed Android device model from `GMS on x86_64` to **`OpenWsa`** across `system_ext`, `product`, and `vendor`.
- Replaced all 35 UI glyphs with 100% native Windows 11 `Segoe Fluent Icons` (eliminates any MSIX `resources.pri` missing-icon issues).
- Added **GitHub Repository (Star)** & **Contribute / Feedback (Issues & PRs)** cards to the **About** page and **Start OpenWsa** action button to the empty Apps state.

#### Stability & Bug Fixes (Full QA Audit) / 稳定性与全量 Bug 修复
- Fixed `WsaService.exe` `0xc0000005` shutdown use-after-free by joining post-exit BCB scan thread and unloading `hcsHost` before `CoUninitialize()`.
- Fixed dual-window concurrent resize crash and cross-window texture bleed via deferred ring-texture retirement (`retiredRingTextures_`) and per-display client target caches.
- Fixed VirtioFS `/sdcard/Windows` shared folder mount (`openwsa_mount_shared`: properly quoted comma-containing SELinux MLS context).
- Fixed Mouse4/Mouse5 double-fire, custom titlebar right/middle-click leak, FPS raw mouse capture cleanup & 360° edge recentering, `Alt+F4`/`Alt+Space` forwarding, and `Alt+Tab` stuck keys.
- Fixed portable desktop shortcut path resolution (`GetModuleFileNameW` fallback) and removed legacy Microsoft WSA Uninstall registry fallback on fresh installs.
