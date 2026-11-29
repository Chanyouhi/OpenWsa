#pragma once

#include <string>

namespace OpenWsaSettings::Backend::Com
{
    // Verified COM contract (see docs/T1_COM_PROTOCOL.md and T2_SERVICE_VM.md):
    //
    //   CLSID_WsaClient          {E04AE257-E3B5-4A50-830F-7CFB124A8661}
    //   IID_IWsaClient           {BC35C837-7915-45DE-AC1B-7A743AAD7188}
    //   IWsaClient vtbl[10]      = HRESULT ApplyOptionalDiagnosticDataSetting()
    //   IWsaClient vtbl[11]      = HRESULT ApplyDeveloperModeSettings()
    //
    // Developer mode is *not* set through IWsaSettingsBroker. Its vtbl[3] is
    // SetVMLifeCycleMode(int). WsaClient reads the persistent switch from
    // HKCU\Software\Microsoft\WSA\DeveloperModeEnabled (LocalSettings fallback).
    //
    // Both WsaClient and the broker are out-of-proc ExeServers
    // (CoCreateInstance CLSCTX_LOCAL_SERVER).
    bool TrySetDeveloperMode(bool enabled, std::wstring& error);

    // Applies the already-written OptionalDiagnosticDataEnabled LocalSettings
    // value through IWsaClient vtbl[10].
    bool ApplyOptionalDiagnosticData(std::wstring& error);
}
