# OpenWsa 多显卡兼容性与渲染管线加固计划书

> **基线版本**：`v1.9.8-vulkan-keyedmutex-scoped-lock-fix`（commit `9cfb553`）  
> **创建日期**：2026-11-23  
> **当前状态**：NVIDIA（GTX 1650）已完成全链路零拷贝修复与多轮高强度压测；多厂商显卡验证与兜底路径留待后续分阶段推进。

---

## 一、已完成基线（v1.9.4 ~ v1.9.8）

以下均为标准 Vulkan / D3D11 规范与上游 `gfxstream` 缺陷修复，对 NVIDIA / AMD / Intel 跨厂商通用：

| 版本 | 问题现象 | 根因与修复 | 涉及源码 |
| :--- | :--- | :--- | :--- |
| `v1.9.4` | 缩放时 Vulkan 内存释放竞态崩溃 | `dispatchVkQueueSubmit` 与 `on_vkFreeMemory` 引入 `shared_mutex` 串行保护 | `VkDecoderGlobalState.cpp` |
| `v1.9.5` | 高度 `<512px` 矮窗口出现 16px 竖纹花屏 | `VkAndroidNativeBuffer` 补齐 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT` 匹配驱动 GOB 瓦片布局 | `VkAndroidNativeBuffer.cpp` |
| `v1.9.6` | 任意 Android 应用退出导致整个 WSA 闪退（`nvoglv64.dll` 0xC0000005） | 修复上游 `DeviceOpTracker::OnDestroyDevice()` 在销毁 `VkFence` 之后才调用的 UAF 缺陷 | `DeviceOpTracker.h/.cpp`, `VkDecoderGlobalState.cpp` |
| `v1.9.7` | Chrome 缩放后锁死 / ANR / GLES 3~8s 卡顿 | 开启 `ID3D11Multithread::SetMultithreadProtected(TRUE)`；移除 `RenderThread` 每包全量抢 Key 0；限制 `ReleaseAllGlKey0ForVulkan` 仅作用于 `g_guestVkMems` | `RenderThread.cpp`, `OpenWsaLatteOps.cpp` |
| `v1.9.8` | 连续快切窗口尺寸后 Chrome `SurfaceView` 永久黑屏 + `kmMiss` 飙高 | 追踪每个 `CommandBuffer` 实际引用的 `guestKmColorBuffer`，`vkQueueSubmit` 仅锁定本次提交用到的 1~2 个缓冲；恢复 `2000ms` 超时防 `VK_ERROR_DEVICE_LOST`；消除 `AcquireForDisplay` 竞态并自动回收孤儿 Key 1 | `OpenWsaLatteOps.h/.cpp`, `VkDecoderInternalStructs.h`, `VkDecoderGlobalState.cpp` |

---

## 二、后续分阶段实施计划

### 阶段 1：Intel 核显 / Arc 独显实机验证（优先级：高，零额外硬件成本）
- **测试条件**：直接在本机通过 Windows 图形设置（或 OpenWsa 显卡选择配置）将 `WsaClient.exe` 强制指定到 **Intel UHD 630**；有条件时补充 **Intel Iris Xe / Arc** 测试。
- **重点核查项**：
  1. `VkCommonOperations.cpp` 的 `GetD3D11AdapterLuid` 是否准确将 Vulkan 设备与 ANGLE D3D11 / `DisplayHost` D3D11 绑定到同一块 Intel GPU（无跨卡 `OpenSharedResource` 失败）。
  2. Intel Vulkan 驱动对 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT` + `VK_KHR_win32_keyed_mutex` 在奇偶尺寸（`1507x360`、`1004x360`、`883x576`、`1420x570`、`640x300`）下是否存在瓦片 stride/对齐异常或 `mImageMemoryRequirements.size > importedColorBufferMemoryInfo.size` 失败。
  3. 跑完完整 4 轮压测脚本（快切缩放 + 150+ 滚轮 + 10x 多应用强杀），检查 `kmMiss`、`EGL_emulation` 帧耗时及宿主 D3D11 实机抓图。

### 阶段 2：AMD Radeon 独显与锐龙核显适配（优先级：高）
- **测试条件**：覆盖至少一台 AMD 独显（RX 6000/7000 系列）及一台锐龙核显（Radeon 680M/780M/Vega），记录 Adrenalin 驱动版本号。
- **重点核查项**：
  1. 验证 `VkAndroidNativeBuffer.cpp`（第 259 行）在 AMD 驱动下是否存在 `dedicatedAllocation` 标志或内存大小校验严格导致的 `VK_ERROR_OUT_OF_DEVICE_MEMORY`；如有差异，按 AMD 驱动要求通过 `vkGetImageMemoryRequirements2` + `VkMemoryDedicatedRequirements` 动态决策。
  2. 验证 AMD 驱动下 `VkWin32KeyedMutexAcquireReleaseInfoKHR` 的高并发行为（是否出现 `kmMiss`、帧抖动或驱动侧 `VK_ERROR_DEVICE_LOST`）。
  3. 验证 Chrome YouTube 视频播放（软解 / 外部 AHB 纹理采样）在 AMD 上是否无绿屏、花屏或色偏。

### 阶段 3：不支持零拷贝 KeyedMutex 环境的降级兜底（优先级：中）
- **适用场景**：4~5 代老旧 Intel 核显、无硬解 Vulkan 的虚拟机、远程桌面（RDP）/ WARP 软渲染环境。
- **设计方案**：
  1. 在 `VkCommonOperations.cpp` 启动探测阶段显式检查：`VK_KHR_external_memory_win32`、`VK_KHR_win32_keyed_mutex` 及 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_KMT_BIT` 能力位。
  2. 若当前显卡/驱动缺失上述任一能力，自动降级为安全模式（例如关闭 D3D11 KMT 零拷贝共享或回退至标准宿主 Staging/GLES 合成路径），并在 `OpenWsaSettings` 设置页向用户提示当前处于“兼容渲染模式”及建议升级驱动，避免直接黑屏或启动崩溃。

### 阶段 4：运行时健壮性与公测诊断加固（优先级：中低）
- **显卡热切换与 TDR 驱动重置恢复**：
  - 监听 `DXGI_ERROR_DEVICE_REMOVED` / `DXGI_ERROR_DEVICE_RESET`（TDR）与 `VK_ERROR_DEVICE_LOST`，在 `DisplayHost` 与 `OpenWsaClient.log` 中输出明确诊断事件，并支持提示/触发优雅重建，避免静默黑屏。
- **多显卡 / 外接显示器场景**：
  - 支持在 `OpenWsaSettings` 中直观选择首选 GPU（自动 / 核显省电 / 独显高性能），并在日志首行打印三端（ANGLE D3D11 / `DisplayHost` D3D11 / Vulkan）的 Adapter Name 与 LUID 校验结果。
- **标准化一键 GPU 兼容性体检包**：
  - 将压测脚本整理进 `tools/` 目录，支持在任意测试机一键生成包含 `OpenWsaClient.log`、三端 LUID、Vulkan 扩展清单、宿主 D3D11 截图与统计摘要的诊断包，方便社区公测收集反馈。

---

## 三、统一验收标准（适用于每款新验证显卡）

每次新增显卡/驱动验证必须全部满足以下红线才算通过：
1. `WsaClient.exe --self-test` 退出码 `0`。
2. 4 轮压测（含 `1362x360 → 883x576 → 1507x360` 快切、奇偶/矮窗口缩放、150+ 鼠标滚轮爆发、5 应用 10 次强杀）：
   - `EVENTLOG_CRASHES = 0`（无 `WsaClient.exe` 崩溃）
   - `CHROME_ANR = 0`、`SURFACESYNC_TIMEOUT = 0`、`GPU_FATAL = 0`
   - `BLACK_SURFACEVIEW_DUMPS = 0`（顶部标签栏 + 网页区均非黑）
   - 宿主 D3D11 实机抓图目视核验无竖纹、无错位、无黑屏
   - `DisplayHost` `kmMiss` 接近 `0`（< 1%），`EGL_emulation` 平均帧耗时稳定在 60 FPS 水平（`< 16ms`）。
