#include "WsaClientComServer.h"

#include <new>

namespace openwsa::client {

namespace {

bool ReadDeveloperModeSetting() noexcept {
    DWORD val = 1;
    DWORD size = sizeof(val);
    DWORD type = 0;
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\WSA",
            L"DeveloperModeEnabled",
            RRF_RT_REG_DWORD,
            &type,
            &val,
            &size) == ERROR_SUCCESS) {
        return val != 0;
    }
    return true;
}

class OpenWsaClientImpl final : public IWsaClient {
public:
    explicit OpenWsaClientImpl(ClientComServer* server) noexcept : server_(server) {
        if (server_) server_->NotifyServerAddRef();
    }
    ~OpenWsaClientImpl() {
        if (server_) server_->NotifyServerRelease();
    }

    HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, kIidIWsaClient)) {
            *ppv = static_cast<IWsaClient*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG __stdcall AddRef() override { return refCount_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG __stdcall Release() override {
        const ULONG n = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }

    HRESULT __stdcall LaunchApplication(BSTR uri) override {
        if (!server_ || !server_->Session()) return E_UNEXPECTED;
        if (uri && *uri) {
            server_->Session()->LaunchUri(uri);
        }
        if (server_->Session()->IsRunning()) {
            return S_OK;
        }
        return server_->Session()->StartSessionFromEnv(true, server_->StopCallback());
    }

    HRESULT __stdcall StartVM() override {
        if (!server_ || !server_->Session()) return E_UNEXPECTED;
        if (server_->Session()->IsRunning()) {
            return S_OK;
        }
        return server_->Session()->StartSessionFromEnv(true, server_->StopCallback());
    }

    HRESULT __stdcall GetVMName(BSTR* name) override {
        if (!name) return E_POINTER;
        *name = SysAllocString(L"WSA");
        return *name ? S_OK : E_OUTOFMEMORY;
    }

    HRESULT __stdcall TerminateVM() override {
        if (!server_ || !server_->Session()) return E_UNEXPECTED;
        const HRESULT hr = server_->Session()->Shutdown();
        server_->RequestStop();
        return hr;
    }

    HRESULT __stdcall Restart() override {
        if (!server_ || !server_->Session()) return E_UNEXPECTED;
        return server_->Session()->RestartSessionFromEnv(server_->StopCallback());
    }

    HRESULT __stdcall ApplySaveOptionalDiagnosticDataSetting() override { return S_OK; }
    HRESULT __stdcall GetSession() override { return E_NOTIMPL; }
    HRESULT __stdcall ApplyOptionalDiagnosticDataSetting() override { return S_OK; }

    HRESULT __stdcall ApplyDeveloperModeSettings() override {
        if (!server_ || !server_->Session()) return E_UNEXPECTED;
        return server_->Session()->ApplyDeveloperMode(ReadDeveloperModeSetting()) ? S_OK : E_FAIL;
    }

    HRESULT __stdcall SetFocusedWindow(BSTR /*windowName*/) override { return S_OK; }
    HRESULT __stdcall ClearFocusedWindow() override { return S_OK; }

private:
    std::atomic<ULONG> refCount_{1};
    ClientComServer* server_ = nullptr;
};

class OpenWsaSessionImpl final : public IWsaSession {
public:
    explicit OpenWsaSessionImpl(ClientComServer* server) noexcept : server_(server) {
        if (server_) server_->NotifyServerAddRef();
    }
    ~OpenWsaSessionImpl() {
        if (server_) server_->NotifyServerRelease();
    }

    HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, kIidIWsaSession)) {
            *ppv = static_cast<IWsaSession*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG __stdcall AddRef() override { return refCount_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG __stdcall Release() override {
        const ULONG n = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }

    HRESULT __stdcall GetState(int32_t* state) override {
        if (!state) return E_POINTER;
        *state = (server_ && server_->Session() && server_->Session()->IsRunning()) ? 1 : 0;
        return S_OK;
    }

    HRESULT __stdcall GetVmId(LONG* id) override {
        if (!id) return E_POINTER;
        *id = (server_ && server_->Session() && server_->Session()->IsRunning()) ? 1 : 0;
        return S_OK;
    }

    HRESULT __stdcall SetAdbPort(LONG /*port*/) override { return S_OK; }
    HRESULT __stdcall OpenDeveloperSettings() override { return S_OK; }

    HRESULT __stdcall GetDeveloperModeEnabled(LONG* enabled) override {
        if (!enabled) return E_POINTER;
        *enabled = ReadDeveloperModeSetting() ? 1 : 0;
        return S_OK;
    }

    HRESULT __stdcall RegisterSessionCallbacks(IWsaSessionCallbacks* /*cb*/) override { return S_OK; }
    HRESULT __stdcall LaunchApp(BSTR /*app*/, LONG /*a*/, LONG /*b*/, LONG /*c*/, LONG /*d*/) override { return E_NOTIMPL; }
    HRESULT __stdcall OpenUrl(BSTR /*uri*/) override { return E_NOTIMPL; }
    HRESULT __stdcall SetStayAwakeEnabled(LONG /*enabled*/) override { return S_OK; }
    HRESULT __stdcall SetFixedFocusMode(int32_t mode) override {
        if (server_ && server_->Session()) {
            server_->Session()->SetFixedFocusMode(mode != 0);
        }
        return S_OK;
    }
    HRESULT __stdcall SetVMLifeCycleMode(int32_t mode) override {
        if (server_) {
            server_->NotifyLifeCycleMode(mode);
        }
        return S_OK;
    }

    HRESULT __stdcall Close() override {
        if (server_ && server_->Session()) {
            server_->Session()->Shutdown();
            server_->RequestStop();
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> refCount_{1};
    ClientComServer* server_ = nullptr;
};

class OpenWsaTestHooksImpl final : public IWsaTestHooks {
public:
    explicit OpenWsaTestHooksImpl(ClientComServer* server) noexcept : server_(server) {
        if (server_) server_->NotifyServerAddRef();
    }
    ~OpenWsaTestHooksImpl() {
        if (server_) server_->NotifyServerRelease();
    }

    HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, kIidIWsaTestHooks)) {
            *ppv = static_cast<IWsaTestHooks*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG __stdcall AddRef() override { return refCount_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG __stdcall Release() override {
        const ULONG n = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }

    HRESULT __stdcall RunTestHook() override { return S_OK; }

private:
    std::atomic<ULONG> refCount_{1};
    ClientComServer* server_ = nullptr;
};

enum class FactoryKind {
    WsaClient,
    WsaSession,
    WsaTestHooks,
};

class ClientClassFactory final : public IClassFactory {
public:
    ClientClassFactory(ClientComServer* server, FactoryKind kind) noexcept
        : server_(server), kind_(kind) {}

    HRESULT __stdcall QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG __stdcall AddRef() override { return refCount_.fetch_add(1, std::memory_order_relaxed) + 1; }
    ULONG __stdcall Release() override {
        const ULONG n = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (n == 0) delete this;
        return n;
    }

    HRESULT __stdcall CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (pUnkOuter) return CLASS_E_NOAGGREGATION;

        IUnknown* obj = nullptr;
        switch (kind_) {
        case FactoryKind::WsaClient:
            obj = new (std::nothrow) OpenWsaClientImpl(server_);
            break;
        case FactoryKind::WsaSession:
            obj = new (std::nothrow) OpenWsaSessionImpl(server_);
            break;
        case FactoryKind::WsaTestHooks:
            obj = new (std::nothrow) OpenWsaTestHooksImpl(server_);
            break;
        }
        if (!obj) return E_OUTOFMEMORY;

        const HRESULT hr = obj->QueryInterface(riid, ppv);
        obj->Release();
        return hr;
    }

    HRESULT __stdcall LockServer(BOOL fLock) override {
        if (server_) {
            if (fLock) server_->NotifyServerAddRef();
            else server_->NotifyServerRelease();
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> refCount_{1};
    ClientComServer* server_ = nullptr;
    FactoryKind kind_;
};

} // namespace

ClientComServer::ClientComServer(IVmSessionControl* session, void (*stopCallback)()) noexcept
    : session_(session), stopCallback_(stopCallback) {}

ClientComServer::~ClientComServer() {
    RevokeAll();
}

void ClientComServer::NotifyServerAddRef() noexcept {
    CoAddRefServerProcess();
}

void ClientComServer::NotifyServerRelease() noexcept {
    CoReleaseServerProcess();
}

void ClientComServer::RequestStop() noexcept {
    if (stopCallback_) {
        stopCallback_();
    }
}

HRESULT ClientComServer::RegisterAll() noexcept {
    if (!serverLockHeld_) {
        // Hold one process-lifetime COM server reference so transient clients
        // (/launch forwarding, OpenWsaSettings toggles) NEVER drop the count to 0
        // and trigger COM's automatic CoSuspendClassObjects().
        CoAddRefServerProcess();
        serverLockHeld_ = true;
    }

    struct Entry {
        CLSID clsid;
        FactoryKind kind;
    };
    const Entry entries[] = {
        {kClsidWsaClient, FactoryKind::WsaClient},
        {kClsidWsaClientBindOnly, FactoryKind::WsaClient},
        {kClsidWsaSession, FactoryKind::WsaSession},
        {kClsidWsaTestHooks, FactoryKind::WsaTestHooks},
    };

    for (const auto& e : entries) {
        auto* factory = new (std::nothrow) ClientClassFactory(this, e.kind);
        if (!factory) {
            RevokeAll();
            return E_OUTOFMEMORY;
        }
        DWORD cookie = 0;
        const HRESULT hr = CoRegisterClassObject(
            e.clsid,
            factory,
            CLSCTX_LOCAL_SERVER,
            REGCLS_MULTIPLEUSE | REGCLS_SUSPENDED,
            &cookie);
        factory->Release();
        if (FAILED(hr)) {
            RevokeAll();
            return hr;
        }
        cookies_.push_back(cookie);
    }
    return CoResumeClassObjects();
}

void ClientComServer::RevokeAll() noexcept {
    for (DWORD cookie : cookies_) {
        if (cookie != 0) {
            CoRevokeClassObject(cookie);
        }
    }
    cookies_.clear();
    if (serverLockHeld_) {
        serverLockHeld_ = false;
        CoReleaseServerProcess();
    }
}

} // namespace openwsa::client
