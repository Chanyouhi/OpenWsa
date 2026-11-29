#include "pch.h"
#include "WsaCom.h"
#include "../Common/OpenWsaPackagePaths.h"

#include <objbase.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Management.Core.h>
#include <winrt/Windows.Storage.h>

namespace OpenWsaSettings::Backend::Com
{
    namespace
    {
        constexpr wchar_t const* kWsaRegistryKey = L"Software\\Microsoft\\WSA";
        constexpr wchar_t const* kDeveloperModeValue = L"DeveloperModeEnabled";

        constexpr GUID CLSID_WsaClient =
        { 0xe04ae257, 0xe3b5, 0x4a50, { 0x83, 0x0f, 0x7c, 0xfb, 0x12, 0x4a, 0x86, 0x61 } };
        constexpr GUID IID_IWsaClient =
        { 0xbc35c837, 0x7915, 0x45de, { 0xac, 0x1b, 0x7a, 0x74, 0x3a, 0xad, 0x71, 0x88 } };

        std::wstring HResultText(HRESULT hr)
        {
            wchar_t buffer[64]{};
            swprintf_s(buffer, L"0x%08X", static_cast<unsigned>(hr));
            return buffer;
        }

        // WsaClient reads HKCU\Software\Microsoft\WSA\DeveloperModeEnabled first,
        // then falls back to the package LocalSettings value (0x1400142f0).
        bool WriteDeveloperModeRegistry(bool enabled)
        {
            DWORD value = enabled ? 1u : 0u;
            LONG rc = RegSetKeyValueW(
                HKEY_CURRENT_USER,
                kWsaRegistryKey,
                kDeveloperModeValue,
                REG_DWORD,
                &value,
                sizeof(value));
            return rc == ERROR_SUCCESS;
        }

        bool WriteDeveloperModeLocalSettings(bool enabled)
        {
            try
            {
                auto container = winrt::Windows::Storage::ApplicationData::Current().LocalSettings();
                container.Values().Insert(
                    winrt::hstring{ kDeveloperModeValue },
                    winrt::box_value(enabled));
                return true;
            }
            catch (...)
            {
                // Fall back to the WSA package container when running outside the
                // final package identity (development / probe scenarios).
                try
                {
                    auto appData = winrt::Windows::Management::Core::ApplicationDataManager::
                        CreateForPackageFamily(openwsa::common::ResolveActivePackageFamilyName());
                    appData.LocalSettings().Values().Insert(
                        winrt::hstring{ kDeveloperModeValue },
                        winrt::box_value(enabled));
                    return true;
                }
                catch (...)
                {
                    return false;
                }
            }
        }

        bool ApplyDeveloperModeToClient(std::wstring& error)
        {
            winrt::com_ptr<IUnknown> client;
            HRESULT hr = CoCreateInstance(
                CLSID_WsaClient, nullptr, CLSCTX_LOCAL_SERVER,
                IID_IWsaClient, client.put_void());
            if (FAILED(hr) || !client)
            {
                error = L"CoCreate(IWsaClient) failed " + HResultText(hr);
                return false;
            }

            using FnApply = HRESULT(STDMETHODCALLTYPE*)(void*);
            auto clientVtbl = *reinterpret_cast<void***>(client.get());
            hr = reinterpret_cast<FnApply>(clientVtbl[11])(client.get());
            if (FAILED(hr))
            {
                error = L"IWsaClient::ApplyDeveloperModeSettings failed " + HResultText(hr);
                return false;
            }
            return true;
        }
    }

    bool TrySetDeveloperMode(bool enabled, std::wstring& error)
    {
        error.clear();

        // T1 correction: IWsaSettingsBroker::vtbl[3] is SetVMLifeCycleMode,
        // not SetDeveloperMode. The persistent developer-mode switch is
        // DeveloperModeEnabled, read by WsaClient and then applied through
        // IWsaClient::ApplyDeveloperModeSettings (vtbl[11]).
        const bool registryOk = WriteDeveloperModeRegistry(enabled);
        const bool localOk = WriteDeveloperModeLocalSettings(enabled);

        if (!registryOk && !localOk)
        {
            error = L"could not persist DeveloperModeEnabled (registry and LocalSettings both failed)";
            return false;
        }
        if (!registryOk)
        {
            error = L"warning: registry DeveloperModeEnabled write failed; LocalSettings fallback used";
        }
        else if (!localOk)
        {
            error = L"warning: LocalSettings DeveloperModeEnabled write failed; registry value used";
        }

        std::wstring applyError;
        if (!ApplyDeveloperModeToClient(applyError))
        {
            error = applyError;
            return false;
        }
        return true;
    }

    bool ApplyOptionalDiagnosticData(std::wstring& error)
    {
        error.clear();
        winrt::com_ptr<IUnknown> client;
        HRESULT hr = CoCreateInstance(
            CLSID_WsaClient, nullptr, CLSCTX_LOCAL_SERVER,
            IID_IWsaClient, client.put_void());
        if (FAILED(hr) || !client)
        {
            error = L"CoCreate(IWsaClient) failed " + HResultText(hr);
            return false;
        }

        using FnApply = HRESULT(STDMETHODCALLTYPE*)(void*);
        auto clientVtbl = *reinterpret_cast<void***>(client.get());
        // IWsaClient vtbl[10] = ApplyOptionalDiagnosticDataSetting()
        hr = reinterpret_cast<FnApply>(clientVtbl[10])(client.get());
        if (FAILED(hr))
        {
            error = L"IWsaClient::ApplyOptionalDiagnosticDataSetting failed " + HResultText(hr);
            return false;
        }
        return true;
    }
}
