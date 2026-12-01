#include "opengesher/framework.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <wlanapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <mmsystem.h>
#include <mfapi.h>
#include <mfidl.h>
#include <bluetoothapis.h>

namespace og {

namespace {
HardwareBridgeSettings g_hw_settings;
bool g_hw_settings_loaded = false;

std::string g_active_profile_id = "personal";
std::vector<UserProfile> g_profiles;
bool g_profiles_loaded = false;

std::string sanitize_id(const std::string& raw, const std::string& fallback) {
    std::string out;
    out.reserve(raw.size());
    for (char c : raw) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '.' || c == '_' || c == '-') out.push_back(c);
    }
    return out.empty() ? fallback : out;
}

std::string root_data_dir_internal() {
    wchar_t path[MAX_PATH]{};
    std::string base = "./shvungup_data";
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path))) {
        base = wide_to_utf8(path) + "\\ShvungUp";
    }
    std::error_code ec;
    std::filesystem::create_directories(fs_path(base), ec);
    return base;
}

std::string settings_file_path() {
    std::string dir = root_data_dir_internal() + "\\_global";
    std::error_code ec;
    std::filesystem::create_directories(fs_path(dir), ec);
    return dir + "\\hardware_bridge.ini";
}

std::string legacy_settings_file_path() {
    return root_data_dir_internal() + "\\apps\\_system\\hardware_bridge.ini";
}

std::string profiles_file_path() {
    return root_data_dir_internal() + "\\profiles.ini";
}

void save_profiles_unlocked() {
    std::ofstream f(fs_path(profiles_file_path()), std::ios::trunc);
    if (!f) return;
    f << "active=" << g_active_profile_id << "\n";
    for (const auto& p : g_profiles) {
        f << "profile." << p.id << "=" << p.display_name << "\n";
    }
}

void ensure_profiles_loaded() {
    if (g_profiles_loaded) return;
    g_profiles_loaded = true;
    g_profiles.clear();
    g_active_profile_id = "personal";

    std::ifstream f(fs_path(profiles_file_path()));
    bool file_existed = static_cast<bool>(f);
    if (f) {
        std::string line;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            if (k == "active") {
                g_active_profile_id = sanitize_id(v, "personal");
            } else if (k.rfind("profile.", 0) == 0) {
                std::string pid = sanitize_id(k.substr(8), "");
                if (!pid.empty() && !v.empty()) {
                    bool dup = false;
                    for (const auto& ex : g_profiles) if (ex.id == pid) dup = true;
                    if (!dup) g_profiles.push_back({pid, v});
                }
            }
        }
    }

    auto has_id = [](const std::string& id) {
        for (const auto& p : g_profiles) if (p.id == id) return true;
        return false;
    };
    if (!has_id("personal")) {
        g_profiles.insert(g_profiles.begin(), {"personal", "Personal (אישי)"});
    }
    if (!file_existed && !has_id("work")) {
        g_profiles.push_back({"work", "Work (עבודה)"});
    }
    if (!has_id(g_active_profile_id)) {
        g_active_profile_id = "personal";
    }
    if (!file_existed) {
        save_profiles_unlocked();
    }
}

std::string format_mac_bytes(const uint8_t* b, size_t len) {
    if (!b || len < 6) return "00:00:00:00:00:00";
    char mac[32];
    std::snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                  b[0], b[1], b[2], b[3], b[4], b[5]);
    return mac;
}
} // namespace

HardwareBridgeSettings& HardwareBridge::settings() {
    if (!g_hw_settings_loaded) load_settings();
    return g_hw_settings;
}

void HardwareBridge::load_settings() {
    g_hw_settings_loaded = true;
    std::ifstream f(fs_path(settings_file_path()));
    if (!f) f.open(fs_path(legacy_settings_file_path()));
    if (!f) return;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string raw = line.substr(eq + 1);
        if (k == "zoom") {
            try { g_hw_settings.app_zoom_percent = std::clamp(std::stoi(raw), 50, 250); }
            catch (...) {}
            continue;
        }
        bool val = (raw != "0");
        if (k == "wifi") g_hw_settings.wifi_enabled = val;
        else if (k == "bluetooth") g_hw_settings.bluetooth_enabled = val;
        else if (k == "camera") g_hw_settings.camera_enabled = val;
        else if (k == "audio") g_hw_settings.audio_enabled = val;
        else if (k == "location") g_hw_settings.location_enabled = val;
        else if (k == "clipboard") g_hw_settings.clipboard_enabled = val;
        else if (k == "gms") g_hw_settings.gms_enabled = val;
    }
}

void HardwareBridge::save_settings() {
    std::ofstream f(fs_path(settings_file_path()), std::ios::trunc);
    if (!f) return;
    g_hw_settings.app_zoom_percent = std::clamp(g_hw_settings.app_zoom_percent, 50, 250);
    f << "wifi=" << (g_hw_settings.wifi_enabled ? 1 : 0) << "\n"
      << "bluetooth=" << (g_hw_settings.bluetooth_enabled ? 1 : 0) << "\n"
      << "camera=" << (g_hw_settings.camera_enabled ? 1 : 0) << "\n"
      << "audio=" << (g_hw_settings.audio_enabled ? 1 : 0) << "\n"
      << "location=" << (g_hw_settings.location_enabled ? 1 : 0) << "\n"
      << "clipboard=" << (g_hw_settings.clipboard_enabled ? 1 : 0) << "\n"
      << "gms=" << (g_hw_settings.gms_enabled ? 1 : 0) << "\n"
      << "zoom=" << g_hw_settings.app_zoom_percent << "\n";
}

std::string HardwareBridge::get_root_data_dir() {
    return root_data_dir_internal();
}

std::vector<UserProfile> HardwareBridge::list_profiles() {
    ensure_profiles_loaded();
    return g_profiles;
}

std::string HardwareBridge::active_profile_id() {
    ensure_profiles_loaded();
    return g_active_profile_id;
}

std::string HardwareBridge::active_profile_name() {
    ensure_profiles_loaded();
    for (const auto& p : g_profiles) {
        if (p.id == g_active_profile_id) return p.display_name;
    }
    return g_active_profile_id;
}

bool HardwareBridge::set_active_profile(const std::string& profile_id, bool persist) {
    ensure_profiles_loaded();
    std::string pid = sanitize_id(profile_id, "personal");
    bool exists = false;
    for (const auto& p : g_profiles) if (p.id == pid) exists = true;
    if (!exists) return false;
    g_active_profile_id = pid;
    if (persist) save_profiles_unlocked();
    return true;
}

bool HardwareBridge::create_profile(const std::string& profile_id, const std::string& display_name) {
    ensure_profiles_loaded();
    std::string pid = sanitize_id(profile_id, "");
    if (pid.empty()) return false;
    std::string dname = display_name.empty() ? pid : display_name;
    bool updated = false;
    for (auto& p : g_profiles) {
        if (p.id == pid) {
            p.display_name = dname;
            updated = true;
            break;
        }
    }
    if (!updated) g_profiles.push_back({pid, dname});
    std::error_code ec;
    if (pid != "personal") {
        std::filesystem::create_directories(fs_path(root_data_dir_internal() + "\\profiles\\" + pid + "\\apps"), ec);
    }
    save_profiles_unlocked();
    return true;
}

bool HardwareBridge::delete_profile(const std::string& profile_id) {
    ensure_profiles_loaded();
    std::string pid = sanitize_id(profile_id, "");
    if (pid.empty() || pid == "personal") return false;
    auto it = std::remove_if(g_profiles.begin(), g_profiles.end(),
                             [&](const UserProfile& p) { return p.id == pid; });
    if (it == g_profiles.end()) return false;
    g_profiles.erase(it, g_profiles.end());
    std::error_code ec;
    std::filesystem::remove_all(fs_path(root_data_dir_internal() + "\\profiles\\" + pid), ec);
    if (g_active_profile_id == pid) g_active_profile_id = "personal";
    save_profiles_unlocked();
    return true;
}

bool HardwareBridge::set_google_account(const std::string& email, const std::string& display_name) {
    std::string cfg = get_app_data_dir("_system") + "\\google_account.ini";
    if (email.empty()) {
        std::error_code ec;
        std::filesystem::remove(fs_path(cfg), ec);
        return true;
    }
    std::ofstream f(fs_path(cfg), std::ios::trunc);
    if (!f) return false;
    std::string dname = display_name.empty() ? email : display_name;
    f << "email=" << email << "\n"
      << "name=" << dname << "\n"
      << "id=" << sanitize_id(email, "user") << "\n";
    return true;
}

GeoLocationInfo HardwareBridge::get_current_location() {
    GeoLocationInfo loc;
    std::string cfg = get_app_data_dir("_system") + "\\location.ini";
    std::ifstream f(fs_path(cfg));
    if (f) {
        std::string line;
        while (std::getline(f, line)) {
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq), v = line.substr(eq + 1);
            try {
                if (k == "lat") loc.latitude = std::stod(v);
                else if (k == "lon") loc.longitude = std::stod(v);
                else if (k == "acc") loc.accuracy_m = std::stof(v);
            } catch (...) {}
        }
    }
    return loc;
}

GoogleAccountInfo HardwareBridge::get_google_account() {
    GoogleAccountInfo acc;
    if (!settings().gms_enabled) return acc;
    std::string cfg = get_app_data_dir("_system") + "\\google_account.ini";
    std::ifstream f(fs_path(cfg));
    if (f) {
        std::string line;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq), v = line.substr(eq + 1);
            if (k == "email") acc.email = v;
            else if (k == "name") acc.display_name = v;
            else if (k == "id") acc.account_id = v;
        }
        acc.signed_in = !acc.email.empty();
    }
    return acc;
}

// ============================================================================
// Cameras (Windows Media Foundation)
// ============================================================================
std::vector<HardwareDeviceInfo> HardwareBridge::enumerate_cameras() {
    std::vector<HardwareDeviceInfo> out;
    if (!settings().camera_enabled) return out;
    if (FAILED(MFStartup(MF_VERSION))) return out;

    IMFAttributes* attrs = nullptr;
    if (SUCCEEDED(MFCreateAttributes(&attrs, 1))) {
        attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        IMFActivate** devices = nullptr;
        UINT32 count = 0;
        if (SUCCEEDED(MFEnumDeviceSources(attrs, &devices, &count))) {
            for (UINT32 i = 0; i < count; ++i) {
                WCHAR* name = nullptr;
                UINT32 name_len = 0;
                HardwareDeviceInfo info;
                if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &name_len))) {
                    info.name = wide_to_utf8(name);
                    CoTaskMemFree(name);
                } else {
                    info.name = "Camera #" + std::to_string(i);
                }
                info.address_or_id = "video:" + std::to_string(i);
                info.available = true;
                info.connected = true;
                out.push_back(std::move(info));
                devices[i]->Release();
            }
            CoTaskMemFree(devices);
        }
        attrs->Release();
    }
    MFShutdown();
    return out;
}

// ============================================================================
// Audio Outputs & Volume (WinMM)
// ============================================================================
std::vector<HardwareDeviceInfo> HardwareBridge::enumerate_audio_outputs() {
    std::vector<HardwareDeviceInfo> out;
    if (!settings().audio_enabled) return out;
    UINT count = waveOutGetNumDevs();
    for (UINT i = 0; i < count; ++i) {
        WAVEOUTCAPSW caps{};
        if (waveOutGetDevCapsW(i, &caps, sizeof(caps)) == MMSYSERR_NOERROR) {
            HardwareDeviceInfo d;
            d.name = wide_to_utf8(caps.szPname);
            d.address_or_id = "audio_out:" + std::to_string(i);
            d.available = true;
            d.connected = true;
            out.push_back(std::move(d));
        }
    }
    return out;
}

int HardwareBridge::get_master_volume_percent() {
    DWORD vol = 0;
    if (waveOutGetVolume(nullptr, &vol) == MMSYSERR_NOERROR) {
        uint16_t left = static_cast<uint16_t>(vol & 0xFFFFu);
        return static_cast<int>((static_cast<uint32_t>(left) * 100u + 32767u) / 65535u);
    }
    return 75;
}

void HardwareBridge::set_master_volume_percent(int pct) {
    pct = std::clamp(pct, 0, 100);
    uint16_t v = static_cast<uint16_t>((static_cast<uint32_t>(pct) * 65535u) / 100u);
    DWORD stereo = static_cast<DWORD>(v) | (static_cast<DWORD>(v) << 16);
    waveOutSetVolume(nullptr, stereo);
}

// ============================================================================
// Bluetooth Radios & Paired / Discovered Devices (Windows Bluetooth API)
// ============================================================================
std::vector<HardwareDeviceInfo> HardwareBridge::enumerate_bluetooth_radios() {
    std::vector<HardwareDeviceInfo> out;
    if (!settings().bluetooth_enabled) return out;
    BLUETOOTH_FIND_RADIO_PARAMS params{};
    params.dwSize = sizeof(params);
    HANDLE hRadio = nullptr;
    HBLUETOOTH_RADIO_FIND hFind = BluetoothFindFirstRadio(&params, &hRadio);
    if (hFind) {
        do {
            BLUETOOTH_RADIO_INFO info{};
            info.dwSize = sizeof(info);
            if (BluetoothGetRadioInfo(hRadio, &info) == ERROR_SUCCESS) {
                HardwareDeviceInfo d;
                d.name = wide_to_utf8(info.szName);
                char mac[32];
                const auto& b = info.address.rgBytes;
                std::snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                              b[5], b[4], b[3], b[2], b[1], b[0]);
                d.address_or_id = mac;
                d.available = true;
                d.connected = true;
                out.push_back(std::move(d));
            }
            CloseHandle(hRadio);
        } while (BluetoothFindNextRadio(hFind, &hRadio));
        BluetoothFindRadioClose(hFind);
    }
    return out;
}

std::vector<HardwareDeviceInfo> HardwareBridge::enumerate_bluetooth_devices(bool active_inquiry) {
    std::vector<HardwareDeviceInfo> out;
    if (!settings().bluetooth_enabled) return out;

    BLUETOOTH_DEVICE_SEARCH_PARAMS sp{};
    sp.dwSize = sizeof(sp);
    sp.fReturnAuthenticated = TRUE;
    sp.fReturnRemembered = TRUE;
    sp.fReturnConnected = TRUE;
    sp.fReturnUnknown = active_inquiry ? TRUE : FALSE;
    sp.fIssueInquiry = active_inquiry ? TRUE : FALSE;
    sp.cTimeoutMultiplier = active_inquiry ? 2 : 0; // ~2.5s quick scan if requested
    sp.hRadio = nullptr;

    BLUETOOTH_DEVICE_INFO di{};
    di.dwSize = sizeof(di);
    HBLUETOOTH_DEVICE_FIND hFind = BluetoothFindFirstDevice(&sp, &di);
    if (hFind) {
        do {
            HardwareDeviceInfo d;
            d.name = wide_to_utf8(di.szName);
            if (d.name.empty()) d.name = "Bluetooth Device";
            char mac[32];
            const auto& b = di.Address.rgBytes;
            std::snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X",
                          b[5], b[4], b[3], b[2], b[1], b[0]);
            d.address_or_id = mac;
            d.available = true;
            d.paired = (di.fAuthenticated || di.fRemembered);
            d.connected = (di.fConnected != FALSE);
            out.push_back(std::move(d));
        } while (BluetoothFindNextDevice(hFind, &di));
        BluetoothFindDeviceClose(hFind);
    }
    return out;
}

// ============================================================================
// Real Wi-Fi & Network Status (Windows WLAN API + IPHelper API)
// ============================================================================
NetworkStatusInfo HardwareBridge::get_network_status() {
    NetworkStatusInfo ns;
    if (!settings().wifi_enabled) return ns;

    // 1. Query IPv4 & active adapters via GetAdaptersAddresses
    ULONG buf_len = 16384;
    std::vector<uint8_t> buf(buf_len);
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    ULONG ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                     nullptr, addrs, &buf_len);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buf.resize(buf_len);
        addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        ret = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   nullptr, addrs, &buf_len);
    }
    if (ret == NO_ERROR) {
        for (auto* cur = addrs; cur != nullptr; cur = cur->Next) {
            if (cur->OperStatus != IfOperStatusUp) continue;
            if (cur->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;

            std::string ipv4;
            for (auto* ua = cur->FirstUnicastAddress; ua != nullptr; ua = ua->Next) {
                if (ua->Address.lpSockaddr && ua->Address.lpSockaddr->sa_family == AF_INET) {
                    char ipbuf[64]{};
                    auto* sin = reinterpret_cast<sockaddr_in*>(ua->Address.lpSockaddr);
                    inet_ntop(AF_INET, &sin->sin_addr, ipbuf, sizeof(ipbuf));
                    ipv4 = ipbuf;
                    break;
                }
            }
            if (ipv4.empty() || ipv4.rfind("169.254.", 0) == 0) continue;

            bool wifi = (cur->IfType == IF_TYPE_IEEE80211);
            bool eth  = (cur->IfType == IF_TYPE_ETHERNET_CSMACD);
            if (!ns.online || (wifi && !ns.is_wifi)) {
                ns.online = true;
                ns.is_wifi = wifi;
                ns.is_ethernet = eth;
                ns.adapter_name = cur->FriendlyName ? wide_to_utf8(cur->FriendlyName) : "Network";
                ns.ipv4_address = ipv4;
                ns.mac_address = format_mac_bytes(cur->PhysicalAddress, cur->PhysicalAddressLength);
            }
        }
    }

    // 2. Query active Wi-Fi SSID & signal strength via Windows Native Wi-Fi (wlanapi)
    DWORD neg_ver = 0;
    HANDLE hClient = nullptr;
    if (WlanOpenHandle(2, nullptr, &neg_ver, &hClient) == ERROR_SUCCESS) {
        PWLAN_INTERFACE_INFO_LIST if_list = nullptr;
        if (WlanEnumInterfaces(hClient, nullptr, &if_list) == ERROR_SUCCESS && if_list) {
            for (DWORD i = 0; i < if_list->dwNumberOfItems; ++i) {
                const auto& iface = if_list->InterfaceInfo[i];
                if (iface.isState == wlan_interface_state_connected) {
                    DWORD data_sz = 0;
                    PWLAN_CONNECTION_ATTRIBUTES conn = nullptr;
                    if (WlanQueryInterface(hClient, &iface.InterfaceGuid, wlan_intf_opcode_current_connection,
                                           nullptr, &data_sz, reinterpret_cast<PVOID*>(&conn), nullptr) == ERROR_SUCCESS && conn) {
                        const auto& dot = conn->wlanAssociationAttributes.dot11Ssid;
                        ns.ssid.assign(reinterpret_cast<const char*>(dot.ucSSID), dot.uSSIDLength);
                        ns.wifi_signal = static_cast<int>(conn->wlanAssociationAttributes.wlanSignalQuality);
                        ns.is_wifi = true;
                        ns.online = true;
                        WlanFreeMemory(conn);
                        break;
                    }
                }
            }
            WlanFreeMemory(if_list);
        }
        WlanCloseHandle(hClient, nullptr);
    }

    return ns;
}

std::vector<WifiNetworkInfo> HardwareBridge::scan_wifi_networks(bool trigger_scan) {
    std::vector<WifiNetworkInfo> out;
    if (!settings().wifi_enabled) return out;

    DWORD neg_ver = 0;
    HANDLE hClient = nullptr;
    if (WlanOpenHandle(2, nullptr, &neg_ver, &hClient) != ERROR_SUCCESS) return out;

    PWLAN_INTERFACE_INFO_LIST if_list = nullptr;
    if (WlanEnumInterfaces(hClient, nullptr, &if_list) == ERROR_SUCCESS && if_list) {
        for (DWORD i = 0; i < if_list->dwNumberOfItems; ++i) {
            const auto& iface = if_list->InterfaceInfo[i];
            if (trigger_scan) {
                WlanScan(hClient, &iface.InterfaceGuid, nullptr, nullptr, nullptr);
            }
            PWLAN_AVAILABLE_NETWORK_LIST net_list = nullptr;
            if (WlanGetAvailableNetworkList(hClient, &iface.InterfaceGuid, 0, nullptr, &net_list) == ERROR_SUCCESS && net_list) {
                std::unordered_map<std::string, size_t> seen;
                for (DWORD n = 0; n < net_list->dwNumberOfItems; ++n) {
                    const auto& net = net_list->Network[n];
                    std::string ssid(reinterpret_cast<const char*>(net.dot11Ssid.ucSSID), net.dot11Ssid.uSSIDLength);
                    if (ssid.empty()) continue;

                    WifiNetworkInfo wi;
                    wi.ssid = ssid;
                    wi.signal_quality = static_cast<int>(net.wlanSignalQuality);
                    wi.rssi_dbm = -100 + (wi.signal_quality / 2);
                    wi.secured = (net.bSecurityEnabled != FALSE);
#ifndef WLAN_AVAILABLE_NETWORK_CONNECTED
#define WLAN_AVAILABLE_NETWORK_CONNECTED 0x00000001u
#endif
                    wi.connected = (net.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
                    switch (net.dot11DefaultAuthAlgorithm) {
                        case DOT11_AUTH_ALGO_80211_OPEN: wi.auth_algo = "OPEN"; break;
                        case DOT11_AUTH_ALGO_RSNA_PSK:   wi.auth_algo = "WPA2-PSK"; break;
                        case DOT11_AUTH_ALGO_WPA_PSK:    wi.auth_algo = "WPA-PSK"; break;
                        default:                         wi.auth_algo = wi.secured ? "WPA2/WPA3" : "OPEN"; break;
                    }

                    auto it = seen.find(ssid);
                    if (it == seen.end()) {
                        seen[ssid] = out.size();
                        out.push_back(std::move(wi));
                    } else if (wi.connected || wi.signal_quality > out[it->second].signal_quality) {
                        out[it->second] = std::move(wi);
                    }
                }
                WlanFreeMemory(net_list);
            }
        }
        WlanFreeMemory(if_list);
    }
    WlanCloseHandle(hClient, nullptr);

    std::sort(out.begin(), out.end(), [](const WifiNetworkInfo& a, const WifiNetworkInfo& b) {
        if (a.connected != b.connected) return a.connected > b.connected;
        return a.signal_quality > b.signal_quality;
    });
    return out;
}

// ============================================================================
// Battery, Clipboard & Windows Settings Shortcuts
// ============================================================================
BatteryStatusInfo HardwareBridge::get_battery_status() {
    BatteryStatusInfo bi;
    SYSTEM_POWER_STATUS sps{};
    if (GetSystemPowerStatus(&sps)) {
        bi.ac_online = (sps.ACLineStatus == 1);
        bi.has_battery = (sps.BatteryFlag != 128 && sps.BatteryFlag != 255);
        bi.charging = ((sps.BatteryFlag & 8) != 0) || (bi.ac_online && bi.has_battery && sps.BatteryLifePercent < 100);
        bi.percent = (sps.BatteryLifePercent <= 100) ? static_cast<int>(sps.BatteryLifePercent) : 100;
    }
    return bi;
}

std::string HardwareBridge::get_clipboard_text() {
    std::string out;
    if (!settings().clipboard_enabled) return out;
    if (!OpenClipboard(nullptr)) return out;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        if (auto* psz = static_cast<const wchar_t*>(GlobalLock(hData))) {
            out = wide_to_utf8(psz);
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return out;
}

void HardwareBridge::set_clipboard_text(const std::string& text) {
    if (!settings().clipboard_enabled) return;
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    std::wstring w = utf8_to_wide(text);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    if (hMem) {
        if (auto* dst = static_cast<wchar_t*>(GlobalLock(hMem))) {
            std::memcpy(dst, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(hMem);
            SetClipboardData(CF_UNICODETEXT, hMem);
        } else {
            GlobalFree(hMem);
        }
    }
    CloseClipboard();
}

void HardwareBridge::play_notification_beep() {
    if (settings().audio_enabled) MessageBeep(MB_OK);
}

void HardwareBridge::open_windows_settings(const std::string& uri) {
    std::wstring wuri = utf8_to_wide(uri);
    ShellExecuteW(nullptr, L"open", wuri.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::string HardwareBridge::get_app_data_dir(const std::string& package_name) {
    std::string root = root_data_dir_internal();
    std::string safe_pkg = sanitize_id(package_name, "default.app");
    std::string pid = active_profile_id();
    std::string dir = (pid == "personal")
                          ? (root + "\\apps\\" + safe_pkg)
                          : (root + "\\profiles\\" + pid + "\\apps\\" + safe_pkg);
    std::error_code ec;
    std::filesystem::create_directories(fs_path(dir), ec);
    return dir;
}

} // namespace og
