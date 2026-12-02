# Changelog / 更新日志

## Unreleased / 未发布

### Screen Reader Support (TalkBack) / 屏幕阅读器（TalkBack）

- **Bare images now really have a screen reader.** The host already mirrored the Windows screen reader state (`SCREEN_READER 0/1`) but nothing on the guest ever consumed it: no spoken accessibility service and no TTS engine ship with a clean AOSP image, so the switch was a no-op.
- Rewrote `OpenWsaSysUiBridge.setScreenReader()` (`OpenWsaSystemUI/.../OpenWsaSysUiBridge.java`): always includes `com.google.android.marvin.talkback/.TalkBackService` (no longer relies on the `FEEDBACK_SPOKEN` heuristic), merges instead of overwriting `enabled_accessibility_services` (other user services survive, the WSA keyboard bridge stays excluded), enables touch exploration, and picks/maintains a real default TTS engine (`tts_default_synth`, plus ISO-3 `tts_default_lang/country/variant/locale` from the system locale). The reply line now reports `TALKBACK=`, `SERVICES=` and `TTS=` so a missing piece is visible in host logs.
- Added `A11Y_STATUS` bridge command returning an `A11Y {...}` JSON diagnostic: installed spoken services, installed TTS engines, current default engine, `accessibility_enabled` and `touch_exploration_enabled`.
- Added `guest/a11y/`: pinned-download helper for Google **TalkBack 17.1.0** (`com.google.android.marvin.talkback`, genuine Google signing cert, `x86_64` natives) and **eSpeak** TTS engine (`com.reecedunn.espeak` 1.52.0, F-Droid / GPL, offline, ships `cmn` + `yue`, `x86_64` natives); an ADB installer (`scripts/Install-OpenWsaScreenReader.ps1`) and a `system.vhdx` bundler (`guest/a11y/build_and_deploy_a11y.sh`, `/system/app` with proper SELinux label at the time; superseded by the `<product>/priv-app` + `<system_ext>/app` layout described below).
- Documented design, code map, install paths, verification commands and limits in **`docs/ACCESSIBILITY.md`** and **`guest/a11y/README.md`**.
- **Windows-voice speech bridge (WSA parity, but through Tolk).** Added `guest/a11y/OpenWsaTtsEngine` - a pure-Java Android TTS engine (`org.openwsa.tts`) that synthesizes nothing locally: every utterance Android actually asks for is broadcast to SystemUI, forwarded as `TTS_SAY <base64> [locale]` over the 58532 bridge, and spoken by `ClientSysUiBridge` through **Tolk** (`Tolk.dll` x64 next to `WsaClient.exe`, `Tolk_Output`), i.e. with the voice of the screen reader the user already runs (NVDA / JAWS / SuperNova), SAPI as fallback. `TextToSpeechService.onStop` maps to `TTS_STOP` -> `Tolk_Silence`, so speech is queued, never hijacked, and nothing is spoken unless Android really calls TTS. The engine is picked as the preferred default synth (`org.openwsa.tts` first) and can be built with `guest/a11y/build_tts_engine.sh` (aapt2 + d8 + apksigner, no native code, ~13 KB). eSpeak stays as the offline fallback.
- **TalkBack is now toggled the way WSA's SystemApp does it, not by writing settings.** `setScreenReader()` first calls `AccessibilityManager#setAccessibilityServiceEnabled(ComponentName, boolean)` (Android 14+ system API, by reflection), falls back to `IAccessibilityManager#setAccessibilityServiceEnabled(component, enabled, userId)` through `AccessibilityManager.mService`, and only then to the old `Settings.Secure` mirror; the reply line reports `FRAMEWORK=` / `BINDER=` / `RUNNING=` plus the live `getEnabledAccessibilityServiceList()` result. Both TalkBack package ids are recognised (`com.google.android.accessibility.talkback` - the AOSP/product build WSA itself shipped - and `com.google.android.marvin.talkback`).
- **Win + Ctrl + T** toggles the Android screen reader from the host (`RegisterHotKey` on a dedicated message-loop thread in `ClientSysUiBridge`), flipping `ScreenReaderEnabled` and sending `SCREEN_READER 0/1`, matching stock WSA.
- **Tolk ships with the project instead of being a manual step.** Added `guest/a11y/prepare_tolk.sh`, which pulls `tolk.zip` from this project's own rolling Tolk release (`https://github.com/boz700908/tolk/releases/latest/download/tolk.zip`) and extracts only the x64 runtime files (`.dll` / `.conf` / `.ini`, Chinese reader bridges such as byctrl / ZDSR / TTSHelper included) into `guest/a11y/tolk/x64/`, recording source URL, fetch time and file list in `SOURCE.txt`. Hash pinning is deliberately skipped: that release is rebuilt on every push, so a pinned digest would only produce false failures. `scripts/Install-OpenWsaTolk.ps1` places those files in `<WsaClient.exe folder>\Tolk\` (the loader path `ClientSysUiBridge` probes) and can undo it with `-Uninstall`; `scripts/build_release_matrix.py` now stages `WsaClient/Tolk/*` into every package through `collect_tolk_files()`, and only warns when Tolk was never fetched.
- **TalkBack preference now matches WSA**: the AOSP//product build `com.google.android.accessibility.talkback` is tried first and the Play build `com.google.android.marvin.talkback` second, both when enabling and when installing. `scripts/Install-OpenWsaScreenReader.ps1` no longer reinstalls over an existing TalkBack, and `-ProductTalkBackApk <path>` installs the product-signed APK straight from a WSA image.
- **Same signing as the rest of the tree, system permissions by default, usable before the first unlock.**
  The speech bridge and TalkBack are now privileged apps (`<system_ext>/priv-app/OpenWsaTtsBridge`,
  `<product>/priv-app/OpenWsaTalkBack`) and all three APKs are re-signed with the project's
  `openwsa_platform.jks` (alias `openwsa_platform`, pass `openwsa`, the same key `guest/overlays` and
  `tools/a15` use; the keystore is created with the identical DN if missing, and `--no-sign` copies the APKs
  untouched). A `privapp-permissions-<package>.xml` is always written: one entry
  (`WRITE_SECURE_SETTINGS`) for `org.openwsa.tts`, which it uses to make itself the default engine when none
  is configured, and a comment-only file for TalkBack because 17.1.0 requests no privileged permission.
  The bridge's manifest and service are `directBootAware` (`onCreate` self-registers as default engine);
  `setScreenReader()` already toggles through the accessibility framework before CE storage exists, now mirrors
  `Settings.Secure` best-effort and replays the last requested state on `ACTION_USER_UNLOCKED`. TalkBack and
  eSpeak were already direct-boot aware, so the screen reader and speech work before the first unlock.
- **Guest deployment now matches WSA and the existing components.** `guest/a11y/build_and_deploy_a11y.sh` patches partition images directly: TalkBack goes to `<product>/priv-app/OpenWsaTalkBack/` (stock WSA keeps it in `/product`), while the TTS bridge and eSpeak go to `<system_ext>/app/` next to the other system_ext additions. Every file is written `0644`, owned `0:0`, labelled `u:object_r:system_file:s0`; a privapp allowlist is generated only when the APK really requests signature/privileged permissions (TalkBack 17.1.0 requests none, so nothing is written). Fallbacks keep it usable with only `--system`: TalkBack drops to `system_ext/priv-app` then `system/priv-app`, speech to `system/app`. `--platform-key/-alias/-pass` re-signs the APKs the way WSA re-signed its TalkBack with the build key, and `--product-talkback-apk` installs a product-signed TalkBack straight from a WSA image.
- **Contribution-guide compliance.** `guest/a11y/` is now listed in the CONTRIBUTING repository-layout table, and a new "Accessibility & Screen Reader" section documents the guest enable path, the speech path, the fetch/install scripts, the docs that must move together, and that no WinUI strings are involved (so `--i18n-selftest` does not apply). `SOURCE_INVENTORY.md` gained a `guest/a11y` module row and the totals/language table were re-derived (266 files; see SOURCE_INVENTORY.md for the current LOC). The new host code is warning-clean for `/W4` + `/WX`: explicit `DWORD`/`size_t` and `WPARAM` casts, plus a local `#pragma warning(disable : 4191)` around the `GetProcAddress` block instead of project-wide suppression. `*.jks` joins the existing private-key patterns in `.gitignore`.
- Build hygiene: the throwaway signing key for the speech-bridge APK now lives in `guest/a11y/.keys/` inside the project (git-ignored) instead of the user profile, and fetched/built payloads (`guest/a11y/tolk/`, `guest/a11y/apks/`, `*.idsig`) are ignored.
- Documented how the retired official WSA solved the same problem (Google TalkBack in `/product`, re-signed; SystemApp toggling the service; UserApp's TTS handing text to Windows voices) with the issue references, in `docs/ACCESSIBILITY.md` and `guest/a11y/README.md`.
- Why eSpeak instead of Google TTS: the mirrored `com.google.android.tts` APK checked in this round was a repack (AOSP test key + an injected `com.ex520ample.aptoide.MainActivity`), and Google TTS voice data is fetched online. eSpeak is offline and reproducible; `tts_default_synth` can be repointed when a genuine Google TTS is available.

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
