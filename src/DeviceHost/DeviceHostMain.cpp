#include "DeviceHostIpcServer.h"
#include "VirtualDisplayManager.h"
#include "../Client/AppsSyncHost.h"
#include "../Client/CameraHost.h"
#include "../Client/CliDispatch.h"
#include "../Client/HostBluetoothBridge.h"
#include "../Client/HostWifiBridge.h"
#include "../Client/HvSocketProxy.h"
#include "../Client/NotificationHost.h"
#include "../Client/RcmServer.h"
#include "../Client/VirtioGpuDevice.h"
#include "../Client/VmHostSession.h"
#include "../Common/ClientLog.h"
#include "../Common/DeviceHostIpcProtocol.h"

#include <Windows.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>

using namespace openwsa::client;
using namespace openwsa::devicehost;
using namespace openwsa::ipc;

namespace {

HANDLE g_stopEvent = nullptr;

void SignalStop() noexcept {
    if (g_stopEvent) {
        SetEvent(g_stopEvent);
    }
}

BOOL WINAPI ConsoleCtrlHandler(DWORD /*ctrlType*/) {
    SignalStop();
    return TRUE;
}

void AttachParentConsoleForCli() noexcept {
    if (GetStdHandle(STD_OUTPUT_HANDLE) == nullptr && AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* fp = nullptr;
        freopen_s(&fp, "CONOUT$", "w", stdout);
        freopen_s(&fp, "CONOUT$", "w", stderr);
    }
}

int RunSelfTest() {
    AttachParentConsoleForCli();
    std::wprintf(L"[OpenWsaDeviceHost] Running headless self-test...\n");

    const GUID adbSvc = MakeVsockServiceId(kGuestAdbVsockPort);
    const GUID expectedAdb = {0x000015B3u, 0xFACBu, 0x11E6u, {0xBD, 0x58, 0x64, 0x00, 0x6A, 0x79, 0x86, 0xD3}};
    if (!IsEqualGUID(adbSvc, expectedAdb)) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL vsock:5555 ServiceId mismatch\n");
        return 1;
    }

    HvSocketProxy proxy;
    if (!proxy.Start(expectedAdb, 58598, kGuestAdbVsockPort) ||
        !proxy.IsIpv4LoopbackActive() ||
        !proxy.IsIpv6LoopbackActive()) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL loopback listener bind on port 58598\n");
        proxy.Stop();
        return 2;
    }
    proxy.Stop();

    VirtioGpuDevice gpu;
    if (!gpu.Start(false) || !gpu.D3DDevice() || !gpu.D3DContext()) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL OpenWsaVirtioGpu init\n");
        gpu.Stop();
        return 3;
    }
    if (GetModuleHandleW(L"wsldevicehost.dll") != nullptr) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL wsldevicehost.dll was unexpectedly loaded!\n");
        gpu.Stop();
        return 3;
    }
    {
        openwsa::service::HdvDeviceHostApi hdvTest;
        openwsa::service::VirtioPciTransport tr(&hdvTest, &gpu);
        std::array<uint8_t, 256> pciCfg{};
        tr.BuildPciConfigSpaceForTest(pciCfg);
        const uint16_t vid = static_cast<uint16_t>(pciCfg[0] | (pciCfg[1] << 8));
        const uint16_t did = static_cast<uint16_t>(pciCfg[2] | (pciCfg[3] << 8));
        if (vid != 0x1AF4u || did != 0x1050u || pciCfg[0x0B] != 0x03u || pciCfg[0x0A] != 0x80u) {
            std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL OpenWsaVirtioGpu PCI config\n");
            gpu.Stop();
            return 3;
        }
    }
    if (!DeviceHostIpcServer::SelfTestProducerRing(gpu.D3DDevice(), gpu.D3DContext())) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL Producer 3-slot shared ring self-test\n");
        gpu.Stop();
        return 4;
    }
    gpu.Stop();

    if (!CameraHost::SelfTestColorConverters()) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL CameraHost self-test\n");
        return 5;
    }
    if (!AppsSyncHost::SelfTest()) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL AppsSyncHost self-test\n");
        return 6;
    }
    if (!NotificationHost::SelfTest()) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL NotificationHost self-test\n");
        return 7;
    }
    if (!RcmServer::SelfTestInputPath()) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL RcmServer input self-test\n");
        return 8;
    }
    if (!VirtualDisplayManager::SelfTest()) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL VirtualDisplayManager self-test\n");
        return 11;
    }
    std::wstring btSummary;
    if (!HostBluetoothBridge::SelfTest(&btSummary)) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL HostBluetoothBridge self-test\n");
        return 9;
    }
    std::wstring wifiSummary;
    if (!HostWifiBridge::SelfTest(&wifiSummary)) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL HostWifiBridge self-test\n");
        return 10;
    }

    std::wprintf(L"  vsock:5555 ServiceId + loopback PASSED\n");
    std::wprintf(L"  VirtioGpu + gfxstream + D3D11   PASSED\n");
    std::wprintf(L"  Producer 3-slot Shared Ring     PASSED (60/60 zero-stall headless)\n");
    std::wprintf(L"  Camera/Apps/Notify/Rcm/BT/WiFi  PASSED\n");
    std::wprintf(L"[OpenWsaDeviceHost] Self-test PASSED.\n");
    std::fflush(stdout);
    return 0;
}

int RunHeadlessSmoke(uint32_t durationSec) {
    AttachParentConsoleForCli();
    SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);

    const DWORD waitMs = (durationSec > 0 ? durationSec : 15u) * 1000u;
    std::wprintf(L"[OpenWsaDeviceHost] Starting headless VM smoke (%ums)...\n", waitMs);
    std::fflush(stdout);

    DeviceHostIpcServer ipcServer;
    VmHostSession session;
    session.SetDisplaySink(
        &ipcServer,
        [&ipcServer](ID3D11Device5* dev, ID3D11DeviceContext4* ctx, uint32_t w, uint32_t h) {
            ipcServer.AttachGpu(dev, ctx, w, h);
        },
        [&ipcServer]() {
            ipcServer.DetachGpu();
        });

    ClientVmConfig cfg = VmHostSession::LoadConfigFromEnvironment();
    cfg.showBootSplash = false;
    const HRESULT hr = session.Start(cfg, &SignalStop);
    if (FAILED(hr)) {
        std::fwprintf(stderr, L"[OpenWsaDeviceHost] FAIL Start hr=0x%08lX\n", static_cast<unsigned long>(hr));
        return 1;
    }

    WaitForSingleObject(g_stopEvent, waitMs);
    std::wprintf(L"  GPU=%ls frames=%llu sysPrep=%ls\n",
        session.IsGpuInitialized() ? L"ON" : L"OFF",
        static_cast<unsigned long long>(session.PresentedFrameCount()),
        session.IsSysPrepDone() ? L"DONE" : L"PENDING");
    session.Shutdown();
    std::wprintf(L"[OpenWsaDeviceHost] Headless smoke finished cleanly.\n");
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE /*hInstance*/, HINSTANCE /*hPrevInstance*/, PWSTR /*pCmdLine*/, int /*nCmdShow*/) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetClientLogFileName(L"OpenWsaDeviceHost.log");
    // Lift soft working-set quota ceilings so Hyper-V HdvCreateGuestMemoryAperture (VirtioGPU
    // AttachBacking) never trips ERROR_NOT_ENOUGH_QUOTA (0x80070718) during rapid app resizes.
    SetProcessWorkingSetSizeEx(
        GetCurrentProcess(),
        128ULL * 1024ULL * 1024ULL,
        2048ULL * 1024ULL * 1024ULL,
        QUOTA_LIMITS_HARDWS_MIN_DISABLE | QUOTA_LIMITS_HARDWS_MAX_DISABLE);

    WSADATA wsaData{};
    WSAStartup(MAKEWORD(2, 2), &wsaData);

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hrCom)) {
        CoInitializeSecurity(
            nullptr,
            -1,
            nullptr,
            nullptr,
            RPC_C_AUTHN_LEVEL_DEFAULT,
            RPC_C_IMP_LEVEL_IMPERSONATE,
            nullptr,
            EOAC_NONE,
            nullptr);
    }
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    const ParsedCli cli = ParseClientCommandLine(GetCommandLineW());
    int exitCode = 0;

    if (cli.action == CliAction::SelfTest) {
        exitCode = RunSelfTest();
    } else if (cli.action == CliAction::HeadlessSmoke) {
        exitCode = RunHeadlessSmoke(cli.durationSec);
    } else {
        // Single-instance headless DeviceHost per user session.
        const std::wstring mutexName = GetDeviceHostRunningMutexName();
        HANDLE instanceMutex = CreateMutexW(nullptr, FALSE, mutexName.c_str());
        if (instanceMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            LogClientMessage(L"OpenWsaDeviceHost: already running in this session; exiting cleanly");
            CloseHandle(instanceMutex);
            instanceMutex = nullptr;
        } else {
            LogClientMessage(L"OpenWsaDeviceHost: starting headless device host (pid=%lu)",
                static_cast<unsigned long>(GetCurrentProcessId()));

            DeviceHostIpcServer ipcServer;
            VmHostSession session;
            session.SetDisplaySink(
                &ipcServer,
                [&ipcServer](ID3D11Device5* dev, ID3D11DeviceContext4* ctx, uint32_t w, uint32_t h) {
                    ipcServer.AttachGpu(dev, ctx, w, h);
                },
                [&ipcServer]() {
                    ipcServer.DetachGpu();
                });

            std::mutex opMutex;
            std::thread opThread;
            auto joinPendingOp = [&]() {
                if (opThread.joinable()) {
                    opThread.join();
                }
            };

            auto onVmExited = [&ipcServer]() {
                ipcServer.NotifySessionExited();
                SignalStop();
            };

            DeviceHostSessionCallbacks scbs{};
            scbs.onStartSession = [&](bool showBootSplash, const std::wstring& launchUri) {
                std::lock_guard lock(opMutex);
                if (!launchUri.empty()) {
                    session.LaunchUri(launchUri);
                }
                if (session.IsRunning() || session.IsStarting()) {
                    return;
                }
                joinPendingOp();
                opThread = std::thread([&session, showBootSplash, onVmExited]() {
                    ClientVmConfig cfg = VmHostSession::LoadConfigFromEnvironment();
                    cfg.showBootSplash = showBootSplash;
                    const HRESULT hr = session.Start(cfg, onVmExited);
                    if (FAILED(hr)) {
                        LogClientMessage(L"OpenWsaDeviceHost: session.Start failed hr=0x%08lX", static_cast<unsigned long>(hr));
                        onVmExited();
                    }
                });
            };
            scbs.onLaunchUri = [&](const std::wstring& uri) {
                if (!uri.empty()) {
                    session.LaunchUri(uri);
                }
                if (!session.IsRunning() && !session.IsStarting()) {
                    std::lock_guard lock(opMutex);
                    if (!session.IsRunning() && !session.IsStarting()) {
                        joinPendingOp();
                        opThread = std::thread([&session, onVmExited]() {
                            ClientVmConfig cfg = VmHostSession::LoadConfigFromEnvironment();
                            const HRESULT hr = session.Start(cfg, onVmExited);
                            if (FAILED(hr)) {
                                LogClientMessage(L"OpenWsaDeviceHost: onLaunchUri Start failed hr=0x%08lX", static_cast<unsigned long>(hr));
                                onVmExited();
                            }
                        });
                    }
                }
            };
            scbs.onApplyDeveloperMode = [&](bool enabled) {
                session.ApplyDeveloperMode(enabled);
            };
            scbs.onSetFixedFocusMode = [&](bool independent) {
                session.SetFixedFocusMode(independent);
            };
            scbs.onRestartSession = [&]() {
                std::lock_guard lock(opMutex);
                joinPendingOp();
                opThread = std::thread([&session, onVmExited]() {
                    session.Shutdown();
                    ClientVmConfig cfg = VmHostSession::LoadConfigFromEnvironment();
                    const HRESULT hr = session.Start(cfg, onVmExited);
                    if (FAILED(hr)) {
                        LogClientMessage(L"OpenWsaDeviceHost: restart failed hr=0x%08lX", static_cast<unsigned long>(hr));
                        onVmExited();
                    }
                });
            };
            scbs.onShutdownSession = [&]() {
                LogClientMessage(L"OpenWsaDeviceHost: received ShutdownSession from UI shell");
                SignalStop();
            };
            scbs.onHotplugDisplay = [&](uint64_t displayId, uint32_t w, uint32_t h, uint32_t dpi, bool connected) {
                session.HotplugDisplay(displayId, w, h, dpi, connected);
            };
            scbs.isVmRunning = [&]() {
                return session.IsRunning() || session.IsStarting();
            };

            if (ipcServer.Start(std::move(scbs))) {
                WaitForSingleObject(g_stopEvent, INFINITE);
                {
                    std::lock_guard lock(opMutex);
                    joinPendingOp();
                }
                session.Shutdown();
                ipcServer.NotifySessionExited();
                ipcServer.Stop();
            } else {
                exitCode = 1;
            }

            if (instanceMutex) {
                CloseHandle(instanceMutex);
            }
            LogClientMessage(L"OpenWsaDeviceHost: exited cleanly (code=%d)", exitCode);
        }
    }

    if (g_stopEvent) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
    if (SUCCEEDED(hrCom)) {
        CoUninitialize();
    }
    WSACleanup();
    return exitCode;
}
