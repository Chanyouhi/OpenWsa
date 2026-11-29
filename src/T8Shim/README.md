# T8 Shim Experiments (do not deploy)

本目录是 T8 持久化的两个失败尝试，保留作为负面证据。

## `WsaProxyShim.cpp`

- 目标：代理 `WsaProxy.dll`，转发 `DllGetClassObject`/`DllCanUnloadNow`，在 DllMain 线程 patch `Windows.Networking!bind` IAT
- 结果：`WsaClient.exe 0xc0000409`、`WsaService.exe combase.dll 0xc0000005`
- 原因：`WsaProxy.dll` 是 MIDL proxy/stub，`DllGetClassObject` 依赖 NDR 模块身份和注册上下文，不能简单转发到 `WsaProxy_real.dll`
- 状态：已回滚，原版 `WsaProxy.dll` 恢复

## `WSACodecsShim.cpp`

- 目标：代理 `WSACodecs.dll`，转发两个 codec 导出 + patch `bind` IAT
- 结果：替换后 `Add-AppxPackage` 报 `0x80073CF6 / 0x80070020`
- 原因：`WsaService` 未完全停止（`STOP_PENDING`），已加载的代理 DLL 被文件锁住，包注册无法完成
- 恢复：把锁住的 `WSACodecs.dll.proxy` 移出包目录，恢复 `WSACodecs.dll.bak_orig`，删除 `WSACodecs_real.dll`，重新注册
- 状态：已回滚，原版 `WSACodecs.dll` 恢复

## 结论

不要重复这两个方案。T8 的当前可用持久化是：

```text
tools/t8/t8_watchdog.py
tools/t8/install_watchdog.ps1
tools/t8/uninstall_watchdog.ps1
```

生产级方案应走 T9 自研 `HvSocketProxy`（双 loopback listener）。

详见：

- `docs/T8_LOOPBACK.md`
- `docs/T7_OPEN_ITEMS.md`
