# OpenWSA 第三方定制镜像（Custom ROM）制作与刷机指南

OpenWSA 具备完整的 **Bootloader（AVB 2.0）+ Android Recovery + Userspace fastbootd** 体系，并内置纯原生 C++ 动态 VHDX 封装器与一键无损回滚机制。任何社区开发者都可以按本规范制作自己的精简版、GApps 版、Magisk/KernelSU 版、LineageOS/AOSP GSI 适配版镜像并直接刷入。

---

## 1. 支持的刷机格式（全原生支持，无需 WSL / Python）

OpenWSA Recovery 与 `fastbootd` 原生支持以下 **3 种格式**：
1. **标准 OpenWSA ROM 刷机包（`.zip`）**：推荐社区发布使用，可一次刷入任意组合的多个分区（`boot`、`system`、`product`、`system_ext`、`vendor`），带 `manifest.json` SHA-256 完整性校验。
2. **单分区动态/固定 `.vhdx`**：例如 `system.vhdx`、`vendor.vhdx`、`product.vhdx`、`system_ext.vhdx`、`boot.vhdx`。
3. **AOSP 编译直出的 `.img`**：
   - `boot.img`：标准 Android Boot Image v3 / v4（`ANDROID!` 头）。
   - `system.img` / `vendor.img` / `product.img` / `system_ext.img`：**同时支持 Android Sparse Image（`0xED26FF3A`）与 Raw ext4/erofs 镜像**，Recovery 会自动在本地原生封装为动态扩展（Dynamic Expanding）MS-VHDX，自动跳过全零块，不浪费磁盘空间！

---

## 2. 第三方镜像的兼容性硬性要求

制作可正常启动的 OpenWSA 镜像时，请确保满足：
- **CPU 架构**：`x86_64`（可选含 Houdini / libndk_translation 支持 ARM/ARM64 APK）。
- **内核与驱动兼容**：OpenWSA 宿主机运行在 Hyper-V 轻量 VM（Linux 6.6 LTS）上，依赖：
  - `virtio-gpu` + `gfxstream`（OpenGL ES / Vulkan 硬件加速）
  - `virtiofs`（共享目录与宿主桥接）
  - `vsock`（`WsaBridge` / ADB / 剪贴板 / 主题同步 / 多窗口通信）
  - 如果你替换自定义内核，请基于 OpenWSA / WSA Linux 6.6 defconfig 构建并打包为标准 Android `boot.img` v3/v4。
- **分区建议**：只修改需要改动的分区（例如仅改 `system` 和 `product` 时无需动 `vendor` 和 `boot`，可最大程度保持图形加速与宿主桥接完整可用）。

---

## 3. 标准刷机包 `manifest.json` 规范（`openwsa-rom-v1`）

```json
{
  "schema": "openwsa-rom-v1",
  "name": "My Custom OpenWSA ROM",
  "version": "1.0.0",
  "android_api": 35,
  "wipe_data": false,
  "partitions": {
    "system": {
      "file": "system.vhdx",
      "sha256": "64位大写SHA256"
    },
    "product": {
      "file": "product.img",
      "sha256": "64位大写SHA256"
    },
    "boot": {
      "file": "boot.img",
      "sha256": "64位大写SHA256"
    }
  }
}
```

> 提示：使用仓库自带的一键打包脚本 [`tools/New-OpenWsaRomZip.ps1`](../tools/New-OpenWsaRomZip.ps1) 可自动计算所有文件 SHA-256 并生成标准 `.zip`：
> ```powershell
> .\tools\New-OpenWsaRomZip.ps1 -OutZip .\MyCustomROM.zip -Version "1.0.0" -System .\system.img -Product .\product.vhdx -Boot .\boot.img
> ```

---

## 4. 如何进入 Recovery / Bootloader 并刷机

1. **进入方式**（与真机完全一致）：
   - 进入 Recovery：`adb -s 127.0.0.1:58526 reboot recovery`
   - 进入 Bootloader / Fastboot：`adb -s 127.0.0.1:58526 reboot bootloader`
2. **首次刷第三方镜像前解锁 Bootloader**：
   - 在 Bootloader 界面进入 `Enter fastbootd` → 选择 `Unlock bootloader`（或命令行 `fastboot -s tcp:127.0.0.1:5554 flashing unlock`）。
   - 按 Android CDD 规范，解锁/上锁 Bootloader 会自动清除 `/data`。
3. **三种刷机途径任选**：
   - **图形界面**：
     - Recovery：`Apply update from local file (.zip / .vhdx / .img)`
     - fastbootd：`Flash ROM package (.zip)` 或单独刷写 `boot` / `system` / `vendor` / `product` / `system_ext`
   - **官方 `adb sideload`（Recovery 模式下）**：
     ```powershell
     adb connect 127.0.0.1:58526
     adb -s 127.0.0.1:58526 sideload .\MyCustomROM.zip
     ```
   - **官方 `fastboot`（Bootloader / fastbootd 模式下）**：
     ```powershell
     fastboot -s tcp:127.0.0.1:5554 getvar all
     fastboot -s tcp:127.0.0.1:5554 flash system .\system.img
     fastboot -s tcp:127.0.0.1:5554 flash boot .\boot.img
     fastboot -s tcp:127.0.0.1:5554 reboot
     ```

---

## 5. 自动备份与一键救砖（防变砖保证）

- 每次刷写任意分区或 `.zip` 包之前，Recovery 会自动把当前原分区无损备份到 `C:\ProgramData\OpenWsaService\rollback\latest\` 并记录 SHA-256。
- 如果第三方镜像开机异常，随时进入 Recovery 或 fastbootd 选择 **`Rollback last update`** 即可一键无损还原到刷机前状态；或选择 `Restore stock boot.vhdx` 恢复原厂引导。
