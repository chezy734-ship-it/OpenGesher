#include "opengesher/framework.h"
#include <windows.h>
#include <shlobj.h>
#include <mfapi.h>
#include <mfidl.h>
#include <bluetoothapis.h>

namespace og {

std::vector<HardwareDeviceInfo> HardwareBridge::enumerate_cameras() {
    std::vector<HardwareDeviceInfo> out;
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

std::vector<HardwareDeviceInfo> HardwareBridge::enumerate_bluetooth_radios() {
    std::vector<HardwareDeviceInfo> out;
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
                out.push_back(std::move(d));
            }
            CloseHandle(hRadio);
        } while (BluetoothFindNextRadio(hFind, &hRadio));
        BluetoothFindRadioClose(hFind);
    }
    return out;
}

std::string HardwareBridge::get_clipboard_text() {
    std::string out;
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
    MessageBeep(MB_OK);
}

std::string HardwareBridge::get_app_data_dir(const std::string& package_name) {
    wchar_t path[MAX_PATH]{};
    std::string base = "./opengesher_data";
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path))) {
        base = wide_to_utf8(path) + "\\OpenGesher";
    }
    std::string safe_pkg = package_name.empty() ? "default.app" : package_name;
    for (char& c : safe_pkg) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"') c = '_';
    }
    std::string dir = base + "\\apps\\" + safe_pkg;
    std::filesystem::create_directories(fs_path(dir));
    return dir;
}

} // namespace og
