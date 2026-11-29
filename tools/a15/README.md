# OpenWSA Milestone M4 — Android 15 QPR2 (`BP1A.250405.005.C1`, API 35) Upgrade

## Target Baseline
- **Android Version**: Android 15 QPR2 Stable (`BP1A.250405.005.C1`, API 35, `gsi_gms_x86_64`)
- **Kernel**: `6.6.162-openwsa+` (`CONFIG_ANDROID_BINDERFS`, VirtIO-GPU/Net/VSOCK/Console/Input)
- **SELinux**: Open-source modular `openwsa-sepolicy` (`Enforcing`, 0 AVC denials)
  - `sepolicy/system_ext_wsa.cil`
  - `sepolicy/system_ext_wsa_mapping_33_0.cil` (typeattribute mappings for vendor `33.0` HALs & daemons)
- **Bootloader & Root**: OpenWSA Virtual Bootloader (`UNLOCKED` / `LOCKED` verified) + official unmodified Magisk v31.1 (`31.1:MAGISKSU`)
- **Host Client**: `OpenWsaClient` (`DisplayHost` dedicated D3D11 device, 100% `directBlit`, sub-ms present latency, RawInput + MMCSS Games boost)

## Key Engineering Bridges (Android 14 WSA -> Android 15 QPR2)
1. **Vendor `init` & SELinux Modular Mapping**:
   - Removed stale `/vendor/etc/init/init.windows_x86_64.rc.backup` (prevented duplicate `mount_all` `EBUSY` reboot at 3s).
   - Added `system_ext/etc/selinux/mapping/33.0.cil` (`gskserver_33_0`, `rcmsvc_33_0`, etc.) and `system_ext_mac_permissions.xml` (`seinfo="platform"` for WSA + OpenWSA platform certs).
2. **WSA Framework Resource Remapping (`remap_wsa_apks_a15.py`)**:
   - Deterministic `0x01xxxxxx` (`framework-res.apk`) ID remapper supporting Android 15 `FLAG_COMPACT = 0x0008` in `resources.arsc`, remapping DEX + binary XML + `resources.arsc` (`1,076` IDs in `SystemUIApp`, `110` in `UserApp`).
3. **Android 15 Framework & System Server Compatibility**:
   - `framework.jar`: A14->A15 compatibility shims for WSA `SystemUIApp` / `UserApp` (37 compat classes + `InsetsState`/`InsetsSource`/`TaskInfo`/`WindowConfiguration`/`IDisplayWindowInsetsController.setImeInputTargetRequestedVisibility` default no-op).
   - `services.jar`:
     - `WindowStateAnimator`: attaches `SurfaceControl.METADATA_TASK_ID (3)` directly to window BLAST layers so stock unmodified Android 15 `SurfaceFlinger` forwards `org.chromium.arc.V1_0.TaskId` via `setLayerGenericMetadata`.
     - `KeyguardServiceDelegate` / `KeyguardStateMonitor`: returns `isShowing() = false` for desktop windowing.
     - `AdbService.bootCompleted()` -> `WsaBridge.start()` + `PackageManagerServiceUtils` / `PermissionManagerServiceImpl` WSA hooks.
4. **Hardware Composer (`hwcomposer.windows.so`) Generic Metadata Fix**:
   - 5-byte patch at vaddr `0x19690` (`GetLayerGenericMetadataKey` hook): `jmp 0x1b580` (`android::Device::getLayerGenericMetadataKey`), enabling stock unmodified Android 15 `SurfaceFlinger` to discover `"org.chromium.arc.V1_0.TaskId"` and deliver per-task `Composition::Present` frames directly to `OpenWsaClient` `DisplayHost`.

## OTA Package
- Packed & verified with `tools/ota/openwsa_ota.py`:
  - Version: `15.0-BP1A.250405.005.C1` (`api=35`)
  - Watchdog state: `COMMITTED` (`sys.boot_completed=1 & sys.wsa.boot_completed=true`)
  - User data (`userdata.2.vhdx`, `metadata.2.vhdx`) 100% preserved.
