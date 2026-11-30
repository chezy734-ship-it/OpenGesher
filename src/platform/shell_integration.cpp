#include "opengesher/platform.h"
#include <windows.h>
#include <shlobj.h>
#include <commdlg.h>

namespace og {

std::string ShellIntegration::current_exe_path() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return wide_to_utf8(buf);
}

static bool write_reg_sz(HKEY root, const std::wstring& subkey, const std::wstring& val_name, const std::wstring& data) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG r = RegSetValueExW(hKey, val_name.empty() ? nullptr : val_name.c_str(), 0, REG_SZ,
                            reinterpret_cast<const BYTE*>(data.c_str()),
                            static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(hKey);
    return r == ERROR_SUCCESS;
}

bool ShellIntegration::register_apk_association(const std::string& exe_path) {
    std::wstring exe = utf8_to_wide(exe_path);
    std::wstring cmd = L"\"" + exe + L"\" \"%1\"";
    std::wstring icon = L"\"" + exe + L"\",0";

    bool ok = true;
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\.apk", L"", L"OpenGesher.APK");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\OpenGesher.APK", L"", L"Android Application Package (OpenGesher)");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\OpenGesher.APK\\DefaultIcon", L"", icon);
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\OpenGesher.APK\\shell\\open\\command", L"", cmd);

    if (ok) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        OG_LOGI("ShellIntegration", "Registered .apk double-click association -> " + exe_path);
    }
    return ok;
}

bool ShellIntegration::unregister_apk_association() {
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\.apk");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\OpenGesher.APK");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool ShellIntegration::is_apk_associated() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\.apk", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t val[128]{};
    DWORD sz = sizeof(val);
    LONG r = RegQueryValueExW(hKey, nullptr, nullptr, nullptr, reinterpret_cast<BYTE*>(val), &sz);
    RegCloseKey(hKey);
    return r == ERROR_SUCCESS && std::wstring(val) == L"OpenGesher.APK";
}

std::string ShellIntegration::browse_for_apk_file(void* owner_hwnd) {
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = static_cast<HWND>(owner_hwnd);
    ofn.lpstrFilter = L"Android APK Files (*.apk)\0*.apk\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = L"Open Android APK in OpenGesher";
    if (GetOpenFileNameW(&ofn)) {
        return wide_to_utf8(file);
    }
    return "";
}

} // namespace og
