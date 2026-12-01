#include "opengesher/platform.h"
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commdlg.h>
#include <shellapi.h>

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

static bool write_reg_dword(HKEY root, const std::wstring& subkey, const std::wstring& val_name, DWORD val) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG r = RegSetValueExW(hKey, val_name.c_str(), 0, REG_DWORD,
                            reinterpret_cast<const BYTE*>(&val), sizeof(DWORD));
    RegCloseKey(hKey);
    return r == ERROR_SUCCESS;
}

static std::string get_local_programs_dir() {
    wchar_t path[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, path))) {
        return wide_to_utf8(path) + "\\Programs\\ShvungUp";
    }
    return "";
}

static std::string get_start_menu_shortcut_path() {
    wchar_t path[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, path))) {
        return wide_to_utf8(path) + "\\ShvungUp.lnk";
    }
    return "";
}

static bool create_shell_shortcut(const std::string& target_exe, const std::string& lnk_path, const std::string& desc) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellLinkW* psl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&psl)))) {
        return false;
    }
    std::wstring wexe = utf8_to_wide(target_exe);
    std::wstring wdir = fs_path(target_exe).parent_path().wstring();
    std::wstring wdesc = utf8_to_wide(desc);
    psl->SetPath(wexe.c_str());
    psl->SetWorkingDirectory(wdir.c_str());
    psl->SetDescription(wdesc.c_str());
    psl->SetIconLocation(wexe.c_str(), 0);

    IPersistFile* ppf = nullptr;
    bool ok = false;
    if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&ppf)))) {
        ok = SUCCEEDED(ppf->Save(utf8_to_wide(lnk_path).c_str(), TRUE));
        ppf->Release();
    }
    psl->Release();
    return ok;
}

// ============================================================================
// .apk File Association (Windows 10/11 OpenWith + Context Menu + ProgID)
// ============================================================================
bool ShellIntegration::register_apk_association(const std::string& exe_path) {
    std::wstring exe = utf8_to_wide(exe_path);
    std::wstring cmd = L"\"" + exe + L"\" \"%1\"";
    std::wstring app_icon = L"\"" + exe + L"\",0";
    std::wstring apk_icon = L"\"" + exe + L"\",1";

    bool ok = true;
    // 1. Primary ProgID & .apk default class (dedicated APK file icon = resource index 1)
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\.apk", L"", L"ShvungUp.APK");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\.apk\\OpenWithProgids", L"ShvungUp.APK", L"");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\ShvungUp.APK", L"", L"Android Application Package (ShvungUp)");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\ShvungUp.APK", L"FriendlyTypeName", L"Android Application Package (ShvungUp)");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\ShvungUp.APK\\DefaultIcon", L"", apk_icon);
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\ShvungUp.APK\\shell\\open", L"FriendlyAppName", L"ShvungUp (שוונג-אפ)");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\ShvungUp.APK\\shell\\open\\command", L"", cmd);

    // 2. Register in Windows 10/11 Explorer OpenWithProgids & Applications\shvungup.exe
    //    (Ensures ShvungUp appears in "Open with" even if prior tools like WSA/APK-Editor exist)
    write_reg_sz(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\.apk\\OpenWithProgids", L"ShvungUp.APK", L"");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\shvungup.exe", L"FriendlyAppName", L"ShvungUp (שוונג-אפ)");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\shvungup.exe\\DefaultIcon", L"", apk_icon);
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\shvungup.exe\\SupportedTypes", L".apk", L"");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\shvungup.exe\\shell\\open\\command", L"", cmd);

    // 3. Direct right-click context menu on all .apk files (works immediately regardless of UserChoice hash)
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\SystemFileAssociations\\.apk\\shell\\ShvungUp", L"", L"פתח באמצעות ShvungUp");
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\SystemFileAssociations\\.apk\\shell\\ShvungUp", L"Icon", app_icon);
    ok &= write_reg_sz(HKEY_CURRENT_USER, L"Software\\Classes\\SystemFileAssociations\\.apk\\shell\\ShvungUp\\command", L"", cmd);

    if (ok) {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        OG_LOGI("ShellIntegration", "Registered .apk association & context menu -> " + exe_path);
    }
    return ok;
}

bool ShellIntegration::unregister_apk_association() {
    // Cleanly remove ShvungUp ProgID, Applications entry, and SystemFileAssociations verb
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\ShvungUp.APK");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\shvungup.exe");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\SystemFileAssociations\\.apk\\shell\\ShvungUp");

    // Remove OpenWithProgids value without wiping user's other .apk tools
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\.apk\\OpenWithProgids", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, L"ShvungUp.APK");
        RegCloseKey(hKey);
    }
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\.apk\\OpenWithProgids", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, L"ShvungUp.APK");
        RegCloseKey(hKey);
    }
    if (is_apk_associated()) {
        RegDeleteValueW(HKEY_CURRENT_USER, L"Software\\Classes\\.apk");
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\.apk");
    }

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
    return r == ERROR_SUCCESS && std::wstring(val) == L"ShvungUp.APK";
}

// ============================================================================
// Normative Windows Install & Uninstall (Windows Settings -> Installed Apps!)
// ============================================================================
bool ShellIntegration::is_application_installed() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ShvungUp",
                      0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegCloseKey(hKey);
        return true;
    }
    return false;
}

bool ShellIntegration::install_application(bool silent) {
    std::string src_exe = current_exe_path();
    std::string install_dir = get_local_programs_dir();
    if (install_dir.empty()) return false;

    std::error_code ec;
    std::filesystem::create_directories(fs_path(install_dir), ec);
    std::string dst_exe = install_dir + "\\shvungup.exe";

    if (fs_path(src_exe) != fs_path(dst_exe)) {
        std::wstring wsrc = utf8_to_wide(src_exe);
        std::wstring wdst = utf8_to_wide(dst_exe);
        if (!CopyFileW(wsrc.c_str(), wdst.c_str(), FALSE)) {
            // If an existing shvungup.exe is currently running, rename it aside first (Windows permits renaming open EXEs!)
            std::wstring wold = wdst + L".old";
            DeleteFileW(wold.c_str());
            MoveFileExW(wdst.c_str(), wold.c_str(), MOVEFILE_REPLACE_EXISTING);
            CopyFileW(wsrc.c_str(), wdst.c_str(), FALSE);
        }
    }

    // Create Start Menu shortcut
    std::string lnk = get_start_menu_shortcut_path();
    if (!lnk.empty()) {
        create_shell_shortcut(dst_exe, lnk, "ShvungUp - Single-Process Android APK Runtime");
    }

    // Associate .apk files with installed binary
    register_apk_association(dst_exe);

    // Register standard Windows Uninstall entry (appears in Windows Settings -> Apps -> Installed Apps!)
    const std::wstring uninst_key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ShvungUp";
    std::wstring wdst = utf8_to_wide(dst_exe);
    std::wstring wdir = utf8_to_wide(install_dir);
    std::wstring uninst_cmd = L"\"" + wdst + L"\" --uninstall";

    write_reg_sz(HKEY_CURRENT_USER, uninst_key, L"DisplayName", L"ShvungUp (Android APK Runtime)");
    write_reg_sz(HKEY_CURRENT_USER, uninst_key, L"DisplayVersion", utf8_to_wide(OPENGESHER_VERSION));
    write_reg_sz(HKEY_CURRENT_USER, uninst_key, L"Publisher", L"ShvungUp Open Source Contributors");
    write_reg_sz(HKEY_CURRENT_USER, uninst_key, L"InstallLocation", wdir);
    write_reg_sz(HKEY_CURRENT_USER, uninst_key, L"DisplayIcon", wdst + L",0");
    write_reg_sz(HKEY_CURRENT_USER, uninst_key, L"UninstallString", uninst_cmd);
    write_reg_dword(HKEY_CURRENT_USER, uninst_key, L"NoModify", 1);
    write_reg_dword(HKEY_CURRENT_USER, uninst_key, L"NoRepair", 1);
    write_reg_dword(HKEY_CURRENT_USER, uninst_key, L"EstimatedSize", 1900); // ~1.9 MB in KB

    OG_LOGI("ShellIntegration", "Installed ShvungUp to " + install_dir + " and registered in Windows Installed Apps");
    if (!silent) {
        MessageBoxW(nullptr,
                    L"ShvungUp הותקן בהצלחה!\n\n• נוסף לתפריט התחל ולרשימת 'אפליקציות מותקנות' של Windows\n• שויכה פתיחה בלחיצה כפולה לקובצי .apk",
                    L"ShvungUp Setup", MB_OK | MB_ICONINFORMATION);
    }
    return true;
}

bool ShellIntegration::uninstall_application(bool interactive, bool purge_app_data) {
    if (interactive) {
        int r = MessageBoxW(nullptr,
                            L"האם להסיר את ShvungUp מהמחשב (כולל ביטול שיוך קובצי .apk והסרה מתפריט התחל)?",
                            L"ShvungUp Uninstall", MB_YESNO | MB_ICONQUESTION);
        if (r != IDYES) return false;

        int d = MessageBoxW(nullptr,
                            L"האם למחוק גם את כל נתוני האפליקציות והגדרות המשתמש השמורות (%LOCALAPPDATA%\\ShvungUp)?",
                            L"ShvungUp Uninstall - App Data", MB_YESNO | MB_ICONQUESTION);
        purge_app_data = (d == IDYES);
    }

    // 1. Remove .apk file association + legacy OpenGesher association if any
    unregister_apk_association();
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\OpenGesher.APK");

    // 2. Remove Windows Installed Apps registry entry
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ShvungUp");

    // 3. Remove Start Menu shortcut
    std::error_code ec;
    std::string lnk = get_start_menu_shortcut_path();
    if (!lnk.empty()) std::filesystem::remove(fs_path(lnk), ec);

    // 4. Optionally delete saved %LOCALAPPDATA%\ShvungUp data (including all profiles)
    if (purge_app_data) {
        auto data_root = fs_path(HardwareBridge::get_root_data_dir());
        if (std::filesystem::exists(data_root, ec)) {
            std::filesystem::remove_all(data_root, ec);
        }
    }

    // 5. Remove %LOCALAPPDATA%\Programs\ShvungUp (if running from inside it, schedule delayed cmd cleanup)
    std::string install_dir = get_local_programs_dir();
    if (!install_dir.empty() && std::filesystem::exists(fs_path(install_dir), ec)) {
        std::string cur = current_exe_path();
        if (fs_path(cur).parent_path() == fs_path(install_dir)) {
            // Self-delete cleanly after process exits
            std::wstring cmd = L"/C ping 127.0.0.1 -n 2 > nul & rmdir /S /Q \"" + utf8_to_wide(install_dir) + L"\"";
            ShellExecuteW(nullptr, L"open", L"cmd.exe", cmd.c_str(), nullptr, SW_HIDE);
        } else {
            std::filesystem::remove_all(fs_path(install_dir), ec);
        }
    }

    if (interactive) {
        MessageBoxW(nullptr, L"ShvungUp הוסרה מהמחשב בצורה מלאה ונקייה.", L"ShvungUp Uninstall", MB_OK | MB_ICONINFORMATION);
    }
    return true;
}

// ============================================================================
// File Dialogs & Diagnostic Log Export
// ============================================================================
std::string ShellIntegration::browse_for_apk_file(void* owner_hwnd) {
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = static_cast<HWND>(owner_hwnd);
    ofn.lpstrFilter = L"Android APK Files (*.apk)\0*.apk\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = L"Open Android APK in ShvungUp";
    if (GetOpenFileNameW(&ofn)) {
        return wide_to_utf8(file);
    }
    return "";
}

std::string ShellIntegration::save_log_file_dialog(void* owner_hwnd) {
    wchar_t file[MAX_PATH] = L"shvungup_logcat.log";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = static_cast<HWND>(owner_hwnd);
    ofn.lpstrFilter = L"Log Files (*.log;*.txt)\0*.log;*.txt\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"log";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = L"Export ShvungUp Diagnostic & Logcat Logs";
    if (GetSaveFileNameW(&ofn)) {
        return wide_to_utf8(file);
    }
    return "";
}

bool ShellIntegration::export_diagnostic_logs(const std::string& dest_path) {
    auto net = HardwareBridge::get_network_status();
    auto bat = HardwareBridge::get_battery_status();
    std::ostringstream hdr;
    hdr << "Exe: " << current_exe_path() << "\n"
        << "Network: " << (net.online ? "Online" : "Offline")
        << " | SSID=" << net.ssid << " | IP=" << net.ipv4_address << "\n"
        << "Battery: " << bat.percent << "% | GMS(microG)="
        << (HardwareBridge::settings().gms_enabled ? "ON" : "OFF");
    return Logger::instance().export_to_file(fs_path(dest_path), hdr.str());
}

} // namespace og
