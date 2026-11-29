#pragma once

#include <Windows.h>
#include <computenetwork.h>
#include <cstdint>
#include <string>

namespace openwsa::service {

struct HcnEndpointInfo {
    GUID networkId{};
    GUID endpointId{};
    std::wstring networkName;
    std::wstring guestIpAddress;
    std::wstring hostGatewayIp;
    std::wstring macAddress;
    std::wstring dnsServer;
    uint8_t prefixLength = 20;
    bool firewallIsolated = false;
};

class HcnNetworkManager final {
public:
    HcnNetworkManager() = default;
    ~HcnNetworkManager();

    HcnNetworkManager(const HcnNetworkManager&) = delete;
    HcnNetworkManager& operator=(const HcnNetworkManager&) = delete;

    HRESULT Initialize(std::wstring* errorDetail = nullptr);
    void Unload() noexcept;

    bool IsLoaded() const noexcept { return module_ != nullptr; }
    uint32_t ResolvedExportCount() const noexcept { return resolvedCount_; }

    HRESULT EnsureNatNetwork(
        GUID* outNetworkId,
        std::wstring* outNetworkName = nullptr,
        std::wstring* errorDetail = nullptr) const;

    HRESULT CreateVmEndpoint(
        const GUID& vmId,
        HcnEndpointInfo& outInfo,
        std::wstring* errorDetail = nullptr,
        bool allowLocalNetwork = true) const;

    HRESULT DeleteVmEndpoint(const GUID& endpointId) const noexcept;

    // Dynamic Windows Filtering Platform (WFP) session that enforces kernel-level LAN/host
    // isolation for a specific guest IPv4 when LocalNetworkAccessEnabled == 0.
    // All filters automatically disappear when CloseGuestIsolationFirewall() is called or the
    // service process exits (FWPM_SESSION_FLAG_DYNAMIC).
    static HANDLE OpenGuestIsolationFirewall(
        const std::wstring& guestIp,
        const std::wstring& gatewayIp,
        std::wstring* errorDetail = nullptr) noexcept;
    static void CloseGuestIsolationFirewall(HANDLE& engineHandle) noexcept;

private:
    struct ApiTable {
        decltype(&HcnEnumerateNetworks) EnumerateNetworks = nullptr;
        decltype(&HcnCreateNetwork) CreateNetwork = nullptr;
        decltype(&HcnOpenNetwork) OpenNetwork = nullptr;
        decltype(&HcnQueryNetworkProperties) QueryNetworkProperties = nullptr;
        decltype(&HcnCloseNetwork) CloseNetwork = nullptr;
        decltype(&HcnCreateEndpoint) CreateEndpoint = nullptr;
        decltype(&HcnOpenEndpoint) OpenEndpoint = nullptr;
        decltype(&HcnQueryEndpointProperties) QueryEndpointProperties = nullptr;
        decltype(&HcnDeleteEndpoint) DeleteEndpoint = nullptr;
        decltype(&HcnCloseEndpoint) CloseEndpoint = nullptr;
    };

    HMODULE module_ = nullptr;
    ApiTable api_{};
    uint32_t resolvedCount_ = 0;
};

} // namespace openwsa::service
