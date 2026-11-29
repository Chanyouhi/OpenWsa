# OpenWSA Windows Bluetooth & Bidirectional Wi-Fi / LAN Bridge Plan

Status: **Host-Side `HostBluetoothBridge` (vsock:22510) & `HostWifiBridge` (vsock:22511) Implemented & Live-Hardware Verified** (`/W4 /WX` 0 warnings, 0 errors; host `以太网 4` uplink untouched).

## 1. Audited Host & Guest Baseline

- **Windows Host**:
  - Bluetooth Hardware: `Realtek Bluetooth 5.0 Adapter` (`USB\VID_2B89&PID_8761`) with Win32 `BluetoothAPIs.dll` / WinRT `Windows.Devices.Bluetooth` (GATT/BLE + RFCOMM + A2DP/AVRCP/HFP audio devices active).
  - Network/Wi-Fi APIs: `wlanapi.dll` (`WlanOpenHandle` / `WlanEnumInterfaces` / `WlanQueryInterface`) + `iphlpapi.dll` (`NotifyIpInterfaceChange` / `GetAdaptersAddresses`) + `computenetwork.dll` (HCN).
- **Android Guest (`6.6.162-openwsa+`)**:
  - Wi-Fi: `CONFIG_VIRT_WIFI=y` is **already compiled in** and `/sys/class/ieee80211/phy0` is present!
  - Bluetooth: Currently ships AOSP simulated HAL `/vendor/bin/hw/android.hardware.bluetooth@1.1-service.sim` (`CONFIG_BT` / `CONFIG_BT_VHCI` not yet enabled in kernel).

---

## 2. Windows Bluetooth Bridge Architecture (Priority Feature)

Two complementary modes behind a setting in `OpenWsaSettings` (`BluetoothMode = SharedProxy | RawHci`):

### Mode A — Shared Host Bluetooth Proxy (Default, Zero Driver Takeover)
Windows and Android **share the same Bluetooth adapter simultaneously** (your Bluetooth headphones, speakers, keyboard, and mouse stay connected on Windows while Android apps can use Bluetooth!):

```text
Android App (BluetoothManager / GATT / RFCOMM / Audio)
  └── OpenWSA Bluetooth HAL (android.hardware.bluetooth@1.1-service.openwsa / AIDL)
        │  [HvSocket VSOCK channel: port 22510, length-prefixed binary/HCI-bridge]
        ▼
Windows OpenWsaClient / OpenWsaService (HostBluetoothBridge)
  ├── WinRT Windows.Devices.Bluetooth.Advertisement (BLE Scan / Advertise)
  ├── WinRT Windows.Devices.Bluetooth.GenericAttributeProfile (BLE GATT Client/Notify/Write)
  ├── Win32 BluetoothAPIs.dll / AF_BTH Winsock (Classic RFCOMM / SPP / Gamepad / Serial)
  └── Audio Routing Integration (Windows WASAPI default endpoint = BT A2DP/HFP headset,
      plus synced device name/battery/AVRCP metadata into Android BluetoothDevice state)
```

- **Why Mode A first?**
  - Does **not** disconnect your Windows Bluetooth headphones/mouse/keyboard!
  - Works on every Windows laptop/desktop Bluetooth adapter (Intel, Realtek, Qualcomm, MediaTek) with zero custom Windows kernel drivers or Zadig/WinUSB hacks.
  - Covers 95% of Android Bluetooth use cases: BLE smart devices (watches, scales, IoT, sensors, Mi Home/WeChat BLE), RFCOMM/SPP accessories, Bluetooth audio playback/metadata, and game controllers.

### Mode B — Exclusive Raw HCI / Virtio-BT Passthrough (Optional Power-User Mode)
For users with a **second USB Bluetooth dongle** (or willing to dedicate the BT radio to Android) who need raw L2CAP/BLE advertising/proprietary HCI packets:

```text
Android Bluetooth Stack (Fluoride / Gabeldorsche)
  └── /dev/vhci or Virtio-BT (PCI 1AF4:1068 on our Stage 1C VirtioPciTransport!)
        └── OpenWsaService (WinUSB / USB-HCI Bridge -> dedicated USB BT dongle)
```

- Reuses our newly built `VirtioPciTransport` (`src/Service/VirtioPciTransport.{h,cpp}`) with `VirtioDeviceId() = 40` (`VIRTIO_ID_BT`, PCI `0x1068`) + kernel config `CONFIG_BT=y`, `CONFIG_BT_VIRTIO=y` (or `CONFIG_BT_VHCI=y`)!

---

## 3. Host Wi-Fi Mirroring + Bidirectional Internal ↔ External Network (Optional Toggle)

Designed as clean **opt-in toggles** in `OpenWsaSettings → System / Advanced Networking`, keeping loopback-only security by default:

### 3.1 Host Wi-Fi Mirroring (`MirrorHostWifiToAndroid = true/false`)
- **Host Side (`HostWifiMonitor` in `OpenWsaService` / `OpenWsaClient`)**:
  - Uses `wlanapi.dll` (`WlanRegisterNotification` + `WlanQueryInterface(wlan_intf_opcode_current_connection)`) to watch real-time host Wi-Fi state:
    - `isWifiConnected`, `SSID`, `BSSID`, `RSSI / SignalQuality (0..100)`, `LinkSpeedMbps`, `FrequencyMHz` (2.4 / 5 / 6 GHz), `SecurityType`.
  - Falls back cleanly when host is on Ethernet/USB-NCM (can optionally present as Wi-Fi `OpenWSA-WiFi` or native Ethernet per user toggle).
- **Guest Side (`WsaBridge` + `virt_wifi` `phy0`)**:
  - Receives Wi-Fi state snapshots over the existing `WsaBridge` HvSocket channel.
  - Reflects connection state, SSID, signal bars, and link speed into Android `virt_wifi` (`wlan0`) / `WifiManager` so apps checking `TRANSPORT_WIFI` (e.g. cloud backup, large downloads, LAN cast, smart-home setup) see real Wi-Fi!

### 3.2 Bidirectional Internal ↔ External Networking (Opt-In)
1. **Internal → External (Android accesses Windows host & LAN)**:
   - Default NAT (`HcnNetworkManager`): Android reaches Internet & Windows gateway (`172.x.x.1`).
   - Optional **`LocalNetworkAccess` + Host Loopback Reflection**:
     - Routes LAN subnets cleanly and forwards selected host services (e.g. local proxy/server on Windows) via HvSocket bridge (`127.0.0.1` opt-in allowlist).
     - Optional mDNS (`224.0.0.251:5353`) / SSDP (`239.255.255.250:1900`) relay so Android apps can discover LAN Cast/DLNA/printers/smart devices!
2. **External → Internal (Windows & LAN access Android services)**:
   - **Loopback Mode (Default, Safe)**: ADB (`127.0.0.1:58526`) and user-configured port rules bind strictly to `127.0.0.1` / `[::1]` and relay over HvSocket directly to Android TCP/UDP ports.
   - **LAN / Mirrored Mode (Opt-In Toggle)**:
     - User explicitly enables `ExposePortsToLan` (per-port rule list, e.g. `8080 -> Android:8080`) or `MirroredNetworkingMode` (shares host IPv4/IPv6 space via HCN mirrored endpoint + Windows Firewall allowlist rules).
     - All exposed rules are visible and revocable in `OpenWsaSettings` with one click.

---

## 4. Phased Delivery Order
1. **Stage 1C**: `HdvDeviceHostApi` + `VirtioPciTransport` + high-performance `VirtioFsEngine` + DAX (`BAR4`) — **DONE & BENCHMARKED**.
2. **Stage 1E (Host Bridges — DONE & LIVE VERIFIED)**:
   - `src/Client/HostBluetoothBridge.{h,cpp}`: Dynamically loads `bthprops.cpl` + `AF_BTH` RFCOMM, listens on HvSocket `vsock:22510` (`openwsa-bt-v1` JSON RPC: `PING`, `GET_STATUS`, `LIST_DEVICES`, `RFCOMM_CONNECT`). Verified live on `CHANYOUHI` (`0A:62:30:40:75:F6`, 4 paired devices including active `xiaodu-A1-4117`).
   - `src/Client/HostWifiBridge.{h,cpp}`: Dynamically loads `wlanapi.dll` + `iphlpapi.dll` (strictly read-only, never disables/modifies any NIC), listens on HvSocket `vsock:22511` (`openwsa-wifi-v1` JSON RPC: `PING`, `GET_STATUS`, `SCAN`, `LIST_NETWORKS`, `GET_NETWORK_MODE`). Verified live on `WLAN 2` (`Realtek RTL8188ETV`, live AP scan + UTF-8 SSIDs + RSSI dBm + `以太网 4` uplink preserved).
   - Wired into `VmHostSession` lifecycle, `OpenWsaClient.exe --self-test`, and `OpenWsaClient.exe --test-bridges`.
3. **Stage 1F (Guest-Side HAL / Daemon & Settings UI — Next)**:
   - Build Android Guest `openwsa-bt-bridge` / Bluetooth HAL client connecting to `vsock:22510` and `openwsa-wifi-bridge` syncing `vsock:22511` into `virt_wifi` (`phy0` / `wlan0`), plus Settings toggles for opt-in Bidirectional LAN/Port Forwarding.
