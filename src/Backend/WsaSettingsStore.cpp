#include "pch.h"
#include "WsaSettingsStore.h"

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Foundation::Collections;
using namespace winrt::Windows::Management::Core;
using namespace winrt::Windows::Storage;

namespace OpenWsaSettings::Backend
{
    bool WsaSettingsStore::Open()
    {
        if (m_container)
        {
            return true;
        }

        try
        {
            m_container = ApplicationData::Current().LocalSettings();
            if (m_container)
            {
                return true;
            }
        }
        catch (...)
        {
            // Fall back to explicit package family lookup when running unpackaged.
        }

        try
        {
            auto appData = ApplicationDataManager::CreateForPackageFamily(ActivePackageFamilyName());
            m_container = appData.LocalSettings();
        }
        catch (...)
        {
            m_container = nullptr;
        }
        return m_container != nullptr;
    }

    bool WsaSettingsStore::GetBool(hstring const& key, bool fallback) const
    {
        if (!m_container)
        {
            return fallback;
        }
        try
        {
            auto value = m_container.Values().TryLookup(key);
            if (!value)
            {
                return fallback;
            }
            auto pv = value.try_as<IPropertyValue>();
            if (!pv)
            {
                return fallback;
            }
            switch (pv.Type())
            {
            case PropertyType::Boolean:
                return pv.GetBoolean();
            case PropertyType::Int32:
                return pv.GetInt32() != 0;
            case PropertyType::UInt32:
                return pv.GetUInt32() != 0;
            case PropertyType::Int64:
                return pv.GetInt64() != 0;
            default:
                return fallback;
            }
        }
        catch (...)
        {
            return fallback;
        }
    }

    int32_t WsaSettingsStore::GetInt32(hstring const& key, int32_t fallback) const
    {
        if (!m_container)
        {
            return fallback;
        }
        try
        {
            auto value = m_container.Values().TryLookup(key);
            if (!value)
            {
                return fallback;
            }
            auto pv = value.try_as<IPropertyValue>();
            if (!pv)
            {
                return fallback;
            }
            switch (pv.Type())
            {
            case PropertyType::Int32:
                return pv.GetInt32();
            case PropertyType::UInt32:
                return static_cast<int32_t>(pv.GetUInt32());
            case PropertyType::Int64:
                return static_cast<int32_t>(pv.GetInt64());
            case PropertyType::Boolean:
                return pv.GetBoolean() ? 1 : 0;
            default:
                return fallback;
            }
        }
        catch (...)
        {
            return fallback;
        }
    }

    int64_t WsaSettingsStore::GetInt64(hstring const& key, int64_t fallback) const
    {
        if (!m_container)
        {
            return fallback;
        }
        try
        {
            auto value = m_container.Values().TryLookup(key);
            if (!value)
            {
                return fallback;
            }
            auto pv = value.try_as<IPropertyValue>();
            if (!pv)
            {
                return fallback;
            }
            switch (pv.Type())
            {
            case PropertyType::Int64:
                return pv.GetInt64();
            case PropertyType::UInt64:
                return static_cast<int64_t>(pv.GetUInt64());
            case PropertyType::Int32:
                return pv.GetInt32();
            case PropertyType::UInt32:
                return pv.GetUInt32();
            default:
                return fallback;
            }
        }
        catch (...)
        {
            return fallback;
        }
    }

    std::wstring WsaSettingsStore::GetString(hstring const& key, std::wstring const& fallback) const
    {
        if (!m_container)
        {
            return fallback;
        }
        try
        {
            auto value = m_container.Values().TryLookup(key);
            if (!value)
            {
                return fallback;
            }
            auto pv = value.try_as<IPropertyValue>();
            if (!pv || pv.Type() != PropertyType::String)
            {
                return fallback;
            }
            return std::wstring{ pv.GetString().c_str() };
        }
        catch (...)
        {
            return fallback;
        }
    }

    void WsaSettingsStore::SetBool(hstring const& key, bool value)
    {
        if (m_container)
        {
            try { m_container.Values().Insert(key, box_value(value)); } catch (...) {}
        }
    }

    void WsaSettingsStore::SetInt32(hstring const& key, int32_t value)
    {
        if (m_container)
        {
            try { m_container.Values().Insert(key, box_value(value)); } catch (...) {}
        }
    }

    void WsaSettingsStore::SetInt64(hstring const& key, int64_t value)
    {
        if (m_container)
        {
            try { m_container.Values().Insert(key, box_value(value)); } catch (...) {}
        }
    }

    void WsaSettingsStore::SetString(hstring const& key, std::wstring const& value)
    {
        if (m_container)
        {
            try { m_container.Values().Insert(key, box_value(hstring{ value })); } catch (...) {}
        }
    }

    void WsaSettingsStore::Remove(hstring const& key)
    {
        if (m_container)
        {
            try
            {
                if (m_container.Values().TryLookup(key))
                {
                    m_container.Values().Remove(key);
                }
            }
            catch (...) {}
        }
    }
}
