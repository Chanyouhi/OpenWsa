#pragma once

#include <Windows.h>
#include <cstddef>
#include <cstdint>

namespace openwsa::service {

// Binary ABI definitions for D:\WSABuilds\WSA\wslcore.dll (see docs/T5_WSLCORE_ABI.md).
// Every struct size and field offset is guarded by static_assert against disassembled offsets.

enum : uint32_t {
    kWslCoreDiskFlagReadOnly = 0x1,
    kWslCoreDiskFlagReadWrite = 0x2,
    kWslCoreDiskFlagRootFs = 0x4,
};

enum : uint32_t {
    kWslCoreNetModeDefault = 0, // mapped internally to 1
    kWslCoreNetModeNatOrCustom = 1, // mapped internally to 2
    kWslCoreNetModeWsaMirrored = 2, // mapped internally to 5 when LocalNetworkAccessEnabled
};

// {000057c5-facb-11e6-bd58-64006a7986d3}
inline constexpr GUID kGuidWsaHvSocketTemplate = {
    0x000057c5, 0xfacb, 0x11e6, {0xbd, 0x58, 0x64, 0x00, 0x6a, 0x79, 0x86, 0xd3}
};

// {5a167a26-2d39-4456-b802-61f1abe83d84}
inline constexpr GUID kGuidSharedMemDiagOff = {
    0x5a167a26, 0x2d39, 0x4456, {0xb8, 0x02, 0x61, 0xf1, 0xab, 0xe8, 0x3d, 0x84}
};

// {5a918e2f-d58a-48d9-be09-36ea1615a7f2}
inline constexpr GUID kGuidSharedMemDiagOn = {
    0x5a918e2f, 0xd58a, 0x48d9, {0xbe, 0x09, 0x36, 0xea, 0x16, 0x15, 0xa7, 0xf2}
};

// {9e288f02-ce00-4d9e-be2b-14ce463b0298}
inline constexpr GUID kGuidWsaFirewallConfig = {
    0x9e288f02, 0xce00, 0x4d9e, {0xbe, 0x2b, 0x14, 0xce, 0x46, 0x3b, 0x02, 0x98}
};

// {a6727475-2a07-4acc-9fa6-58347fdf7a37}
inline constexpr GUID kGuidWsaShareControl = {
    0xa6727475, 0x2a07, 0x4acc, {0x9f, 0xa6, 0x58, 0x34, 0x7f, 0xdf, 0x7a, 0x37}
};

// {872270e1-a899-4af6-b454-7193634435ad}
inline constexpr GUID kGuidWsaPlan9Share = {
    0x872270e1, 0xa899, 0x4af6, {0xb4, 0x54, 0x71, 0x93, 0x63, 0x44, 0x35, 0xad}
};

#pragma pack(push, 8)

struct WslCoreDiskDesc {
    const wchar_t* hostPath;        // +0x00
    const wchar_t* filesystemType;  // +0x08 (WsaService!0x140013da5 sets L"ext4" for all 6 disks)
    const wchar_t* mountOptions;    // +0x10 (L"")
    uint32_t flags;                 // +0x18 (bits 0..2 allowed; at most one disk may set bit2 RootFs)
    uint32_t reserved;              // +0x1c
};
static_assert(sizeof(WslCoreDiskDesc) == 0x20, "WslCoreDiskDesc size mismatch");

struct WslCoreEndpointDesc {
    GUID serviceTemplateGuid;  // +0x00
    const wchar_t* sddl1;      // +0x10
    const wchar_t* sddl2;      // +0x18
    uint8_t flags[8];          // +0x20
};
static_assert(sizeof(WslCoreEndpointDesc) == 0x28, "WslCoreEndpointDesc size mismatch");

struct WslCoreCustomDeviceDesc {
    GUID deviceGuid;           // +0x00
    const wchar_t* name;       // +0x10 (L"shared_mem")
    const wchar_t* tag;        // +0x18 (L"latte")
    uint64_t param;            // +0x20 (must be non-zero; WSA passes 0x800)
};
static_assert(sizeof(WslCoreCustomDeviceDesc) == 0x28, "WslCoreCustomDeviceDesc size mismatch");

struct WslCoreEnvVarDesc {
    const wchar_t* name;       // +0x00
    const wchar_t* value;      // +0x08
    uint8_t flag;              // +0x10
    uint8_t pad[7];            // +0x11
};
static_assert(sizeof(WslCoreEnvVarDesc) == 0x18, "WslCoreEnvVarDesc size mismatch");

struct WslCoreFirewallRule {
    const wchar_t* name;                      // +0x00
    const wchar_t* description;               // +0x08
    const wchar_t* protocol;                  // +0x10
    uint32_t localPortsOrIcmpTypesCount;      // +0x18
    uint32_t pad1;                            // +0x1c
    const wchar_t* const* localPortsOrTypes;  // +0x20
    uint32_t remoteAddressesCount;            // +0x28
    uint32_t pad2;                            // +0x2c
    const wchar_t* const* remoteAddresses;    // +0x30
    uint32_t ruleScope;                       // +0x38 (1 or 2)
    uint32_t pad3;                            // +0x3c
};
static_assert(sizeof(WslCoreFirewallRule) == 0x40, "WslCoreFirewallRule size mismatch");

struct WslCoreShareDesc {
    GUID shareGuid;              // +0x00
    GUID shareInstanceGuid;      // +0x10 (kGuidWsaShareControl for entry 0; active diag GUID for 9p shares)
    const wchar_t* nameOptions;  // +0x20
    const wchar_t* hostPath;     // +0x28
    uint32_t flags;              // +0x30 (0x8000 for 9p shares)
    uint32_t reserved2;          // +0x34
    uint64_t extraFlags;         // +0x38 (0x2000 for entry 0)
};
static_assert(sizeof(WslCoreShareDesc) == 0x40, "WslCoreShareDesc size mismatch");

struct WslCorePortMappingDesc {
    uint32_t value;              // +0x00
    uint32_t pad;                // +0x04
    const wchar_t* text;         // +0x08
};
static_assert(sizeof(WslCorePortMappingDesc) == 0x10, "WslCorePortMappingDesc size mismatch");

using WslCoreVmExitCallback = void(__stdcall*)(void* context);

struct WslCoreCreateVmOptions {
    const wchar_t* kernelCommandLine;        // +0x00
    const wchar_t* initPath;                 // +0x08 (L"/init")
    uint32_t diskCount;                      // +0x10
    uint32_t pad14;                          // +0x14
    const WslCoreDiskDesc* disks;            // +0x18
    const wchar_t* customKernelPath;         // +0x20
    const wchar_t* customKernelModulesPath;  // +0x28
    uint64_t memorySizeBytes;                // +0x30 (0 = 50% host RAM)
    uint32_t processorCount;                 // +0x38 (0 = all logical CPUs)
    uint8_t enableDebugConsole;              // +0x3c -> WslCoreConfig+0x4c (wsl2.debugConsole); MUST be 0 to prevent wslrelay.exe debug console popup!
    uint8_t enableFirewallAndLocalAccess;    // +0x3d -> WslCoreConfig+0x78 (WsaService!0x14000aa8f -> wslcore!0x18006c95a; LocalNetworkAccessEnabled)
    uint8_t flag3e;                          // +0x3e
    uint8_t flag3f;                          // +0x3f
    uint8_t flag40;                          // +0x40
    uint8_t flag41;                          // +0x41
    uint8_t flag42;                          // +0x42
    uint8_t telemetryEnabled;                // +0x43 (read directly by CreateVm entry)
    uint8_t enableNestedOrFeature44;         // +0x44 (WSA: 1)
    uint8_t flag45;                          // +0x45
    uint8_t flag46;                          // +0x46
    uint8_t flag47;                          // +0x47 (WSA: 1)
    uint8_t flag48;                          // +0x48
    uint8_t flag49;                          // +0x49
    uint8_t pad4a[2];                        // +0x4a
    uint32_t bootTimeoutMs;                  // +0x4c (WSA: 120000 = 0x1d4c0)
    WslCoreVmExitCallback exitCallback;      // +0x50
    void* exitCallbackContext;               // +0x58
    uint32_t endpointCount;                  // +0x60
    uint32_t pad64;                          // +0x64
    const WslCoreEndpointDesc* endpoints;    // +0x68
    uint32_t customDeviceCount;              // +0x70
    uint32_t pad74;                          // +0x74
    const WslCoreCustomDeviceDesc* devices;  // +0x78
    uint32_t envVarCount;                    // +0x80
    uint32_t pad84;                          // +0x84
    const WslCoreEnvVarDesc* envVars;        // +0x88
    const wchar_t* displayName;              // +0x90
    const wchar_t* instanceName;             // +0x98 (L"WSA")
    uint32_t extraDiskCount;                 // +0xa0
    uint32_t pada4;                          // +0xa4
    const WslCoreDiskDesc* extraDisks;       // +0xa8
    uint64_t extraDiskParam[2];              // +0xb0
    const wchar_t* defaultInterfaceName;     // +0xc0 (L"eth0")
    uint32_t dnsMode;                        // +0xc8
    uint32_t customStringCount;              // +0xcc
    const wchar_t* const* customStrings;     // +0xd0
    uint64_t telemetryCtx1;                  // +0xd8
    uint64_t telemetryCtx2;                  // +0xe0
    uint32_t networkingMode;                 // +0xe8 (0=Default, 2=WSA Mirrored)
    uint32_t padec;                          // +0xec
    const GUID* firewallConfigGuid;          // +0xf0
    uint32_t firewallRuleCount;              // +0xf8
    uint32_t padfc;                          // +0xfc
    const WslCoreFirewallRule* firewallRules;// +0x100
    uint32_t shareCount;                     // +0x108
    uint32_t pad10c;                         // +0x10c
    const WslCoreShareDesc* shares;          // +0x110
    uint32_t portMappingCount;               // +0x118
    uint32_t pad11c;                         // +0x11c
    const WslCorePortMappingDesc* ports;     // +0x120
    uint32_t firewallSubMode;                // +0x128 (WSA: 2)
    uint32_t reserved12c;                    // +0x12c
};

static_assert(offsetof(WslCoreCreateVmOptions, kernelCommandLine) == 0x00);
static_assert(offsetof(WslCoreCreateVmOptions, initPath) == 0x08);
static_assert(offsetof(WslCoreCreateVmOptions, diskCount) == 0x10);
static_assert(offsetof(WslCoreCreateVmOptions, disks) == 0x18);
static_assert(offsetof(WslCoreCreateVmOptions, customKernelPath) == 0x20);
static_assert(offsetof(WslCoreCreateVmOptions, customKernelModulesPath) == 0x28);
static_assert(offsetof(WslCoreCreateVmOptions, memorySizeBytes) == 0x30);
static_assert(offsetof(WslCoreCreateVmOptions, processorCount) == 0x38);
static_assert(offsetof(WslCoreCreateVmOptions, enableDebugConsole) == 0x3c);
static_assert(offsetof(WslCoreCreateVmOptions, enableFirewallAndLocalAccess) == 0x3d);
static_assert(offsetof(WslCoreCreateVmOptions, flag40) == 0x40);
static_assert(offsetof(WslCoreCreateVmOptions, telemetryEnabled) == 0x43);
static_assert(offsetof(WslCoreCreateVmOptions, enableNestedOrFeature44) == 0x44);
static_assert(offsetof(WslCoreCreateVmOptions, flag47) == 0x47);
static_assert(offsetof(WslCoreCreateVmOptions, bootTimeoutMs) == 0x4c);
static_assert(offsetof(WslCoreCreateVmOptions, exitCallback) == 0x50);
static_assert(offsetof(WslCoreCreateVmOptions, exitCallbackContext) == 0x58);
static_assert(offsetof(WslCoreCreateVmOptions, endpointCount) == 0x60);
static_assert(offsetof(WslCoreCreateVmOptions, endpoints) == 0x68);
static_assert(offsetof(WslCoreCreateVmOptions, customDeviceCount) == 0x70);
static_assert(offsetof(WslCoreCreateVmOptions, devices) == 0x78);
static_assert(offsetof(WslCoreCreateVmOptions, envVarCount) == 0x80);
static_assert(offsetof(WslCoreCreateVmOptions, envVars) == 0x88);
static_assert(offsetof(WslCoreCreateVmOptions, displayName) == 0x90);
static_assert(offsetof(WslCoreCreateVmOptions, instanceName) == 0x98);
static_assert(offsetof(WslCoreCreateVmOptions, extraDiskCount) == 0xa0);
static_assert(offsetof(WslCoreCreateVmOptions, extraDisks) == 0xa8);
static_assert(offsetof(WslCoreCreateVmOptions, extraDiskParam) == 0xb0);
static_assert(offsetof(WslCoreCreateVmOptions, defaultInterfaceName) == 0xc0);
static_assert(offsetof(WslCoreCreateVmOptions, dnsMode) == 0xc8);
static_assert(offsetof(WslCoreCreateVmOptions, customStringCount) == 0xcc);
static_assert(offsetof(WslCoreCreateVmOptions, customStrings) == 0xd0);
static_assert(offsetof(WslCoreCreateVmOptions, telemetryCtx1) == 0xd8);
static_assert(offsetof(WslCoreCreateVmOptions, telemetryCtx2) == 0xe0);
static_assert(offsetof(WslCoreCreateVmOptions, networkingMode) == 0xe8);
static_assert(offsetof(WslCoreCreateVmOptions, firewallConfigGuid) == 0xf0);
static_assert(offsetof(WslCoreCreateVmOptions, firewallRuleCount) == 0xf8);
static_assert(offsetof(WslCoreCreateVmOptions, firewallRules) == 0x100);
static_assert(offsetof(WslCoreCreateVmOptions, shareCount) == 0x108);
static_assert(offsetof(WslCoreCreateVmOptions, shares) == 0x110);
static_assert(offsetof(WslCoreCreateVmOptions, portMappingCount) == 0x118);
static_assert(offsetof(WslCoreCreateVmOptions, ports) == 0x120);
static_assert(offsetof(WslCoreCreateVmOptions, firewallSubMode) == 0x128);
static_assert(offsetof(WslCoreCreateVmOptions, reserved12c) == 0x12c);
static_assert(sizeof(WslCoreCreateVmOptions) == 0x130, "WslCoreCreateVmOptions size must be 0x130");

struct WslCoreNetworkInfo {
    wchar_t* guestIpAddress;   // +0x00: HeapAlloc on ProcessHeap
    wchar_t* hostIpAddress;    // +0x08: HeapAlloc on ProcessHeap
    wchar_t* dnsOrMacString;   // +0x10: HeapAlloc on ProcessHeap
    uint8_t networkModeFlag;   // +0x18
    uint8_t padding[7];        // +0x19
};
static_assert(offsetof(WslCoreNetworkInfo, guestIpAddress) == 0x00);
static_assert(offsetof(WslCoreNetworkInfo, hostIpAddress) == 0x08);
static_assert(offsetof(WslCoreNetworkInfo, dnsOrMacString) == 0x10);
static_assert(offsetof(WslCoreNetworkInfo, networkModeFlag) == 0x18);
static_assert(sizeof(WslCoreNetworkInfo) == 0x20, "WslCoreNetworkInfo size mismatch");

#pragma pack(pop)

using PfnWslCoreCreateVm = HRESULT(__stdcall*)(
    HANDLE userToken,
    HANDLE hostProcess,
    const WslCoreCreateVmOptions* options,
    GUID* outVmId,
    WslCoreNetworkInfo* outNetworkInfo);

using PfnWslCoreTerminateVm = HRESULT(__stdcall*)(const GUID* vmId);
using PfnWslCoreClientPreferredInterfaceStateUpdated = HRESULT(__stdcall*)(void);

} // namespace openwsa::service
