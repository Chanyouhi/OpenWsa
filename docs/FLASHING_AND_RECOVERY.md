# Bootloader, Recovery & `fastbootd` Flashing Guide / 线刷与回滚指南

OpenWsa includes a built-in Pixel-style Bootloader, AOSP Recovery, and TCP `fastbootd` (`OpenWsaRecovery.exe`), allowing safe flashing of `boot.img`, Magisk, and Minimal GMS addons with 1-click rollback.

OpenWsa 内置 Pixel 风格 Bootloader、AOSP Recovery 与 TCP `fastbootd`（`OpenWsaRecovery.exe`），支持像真机一样安全线刷 `boot.img`、Magisk 与极简 GMS 刷机包，并支持一键回滚。

---

## 1. Entering Bootloader / Recovery / 进入刷机模式
- **Method A (Boot Menu)**: Hold `Shift` or press keys during the OpenWsa cold-boot splash screen to open the 4-card Boot Menu (`Start` / `Bootloader` / `Recovery` / `Power off`).
- **Method B (CLI / ADB)**:
  ```powershell
  .\OpenWsaRecovery.exe --mode bootloader
  .\OpenWsaRecovery.exe --mode recovery
  .\OpenWsaRecovery.exe --mode fastbootd
  # Or via ADB:
  adb reboot bootloader
  adb reboot recovery
  adb reboot fastboot
  ```

## 2. Flashing `boot.img` (Magisk or Custom Boot) / 线刷 Boot 镜像
1. Enter `Bootloader` / `fastbootd` and make sure Bootloader is **UNLOCKED**.
2. Flash via GUI (`Flash boot.img`) **OR** via standard `fastboot` CLI:
   ```powershell
   fastboot -s tcp:127.0.0.1:5554 flash boot magisk_v31.1_patched_boot.img
   fastboot -s tcp:127.0.0.1:5554 reboot
   ```
3. To restore stock boot anytime:
   ```powershell
   fastboot -s tcp:127.0.0.1:5554 flash boot stock_boot.img
   ```
> **WARNING / 警告**: Never re-lock the Bootloader while a Magisk-patched or custom `boot.img` is flashed!

## 3. Flashing Minimal GMS / Removing GMS / 加装或卸载极简 GMS
1. Download `OpenWSA-v2.3.0-Addon-MinimalGMS-x64.zip` or `OpenWSA-v2.3.0-Addon-RemoveGMS-x64.zip`.
2. Open `OpenWsaRecovery.exe --mode recovery`, choose **Apply update**, select the zip, and wait for completion + reboot.
3. Every flash automatically snapshots rollback backups — if anything goes wrong, use **1-Click Rollback** in Recovery.

## 4. Clean Uninstall / 彻底卸载
```powershell
Get-AppxPackage OpenWsa.AndroidSubsystem | Remove-AppxPackage
Remove-Item "HKCU:\Software\Microsoft\WSA" -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$env:LOCALAPPDATA\OpenWSA" -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\OpenWsaApps" -Recurse -Force -ErrorAction SilentlyContinue
# Then delete your extracted OpenWSA folder.
```
