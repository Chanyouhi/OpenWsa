# OpenWsa v2.3.0 Startup Hotfix Patch 1 / 启动问题急救补丁

GitHub: https://github.com/Chanyouhi/OpenWsa

## 适用场景 / What This Patch Fixes
如果你下载 OpenWsa v2.3.0 后遇到以下任一问题，可以解压本补丁包并运行：
1. **全新电脑安装后一直转圈 / 启动不起来（`0x80070002`，缺少 `LocalCache\userdata.vhdx` & `metadata.vhdx`）**
   - 自动将安装目录中的初始数据盘补齐到 `LocalCache`（绝不覆盖你已有的数据）。
2. **AMD 锐龙 / 部分 Intel 混合架构 CPU 或嵌套虚拟机报 `0xC0350005 (ERROR_HV_INVALID_PARAMETER)`**
   - 更新已签名（`CN=OpenWsa` + DigiCert 时间戳）的 `WsaService.exe`：默认关闭 Intel 专属的 `EnablePerfmonPmu / EnablePerfmonLbr` 硬件计数器，并在 Hyper-V 拒绝可选参数时自动回退通用兼容配置，且内置 `userdata.vhdx / metadata.vhdx` 自动补齐兜底。
3. **Hyper-V / 虚拟机平台服务（`vmcompute` / `hns`）、残留 COM 代理、MSIX 目录读取权限检查**
   - 一键自动检查修复，并给出明确的虚拟化/旧版 VMware 冲突排查提示。

---

## 使用方法 / How to Use
### 方式 A（推荐，修复 0x80070002 + 0xC0350005 全部问题）
1. 解压 `OpenWSA-v2.3.0-Hotfix-Patch1.zip` 到任意文件夹。
2. 双击 **`Run-Hotfix.cmd`**（确认管理员权限，便于更新 `WsaService.exe` 和检查系统服务）。
3. 补丁会自动定位你已安装的 `OpenWsa` 目录、保留原有数据完成修复并拉起 OpenWsa。

### 方式 B（仅修复 0x80070002，纯文本脚本、不替换任何 exe）
- 如果你只下载了单独的 `Fix-OpenWsa-Startup.ps1`（可用记事本审查每一行代码），右键「使用 PowerShell 运行」或在终端执行：
  ```powershell
  powershell -ExecutionPolicy Bypass -File .\Fix-OpenWsa-Startup.ps1
  ```

### 如果仍有问题 / Still Having Issues?
- 运行同目录的 **`Collect-OpenWsa-Diag.ps1`**，会在桌面生成不含个人隐私的 `OpenWsa_Diag_Report.txt`（CPU/GPU/驱动/Hyper-V/最近 40 行日志），欢迎贴到 GitHub Issues 帮助一起定位修复：
  https://github.com/Chanyouhi/OpenWsa/issues
