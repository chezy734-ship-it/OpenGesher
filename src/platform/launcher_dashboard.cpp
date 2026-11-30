#include "opengesher/platform.h"
#include <windows.h>
#include <shellapi.h>

namespace og {

namespace {

struct InstalledExtension {
    std::string id;
    std::string name;
    std::string description;
    std::string launch_cmd;
    std::string dir;
};

// Discovers ONLY user-installed opt-in extensions in ./extensions/ or %LOCALAPPDATA%/ShvungUp/extensions/
// Core ShvungUp stays 100% store-free unless the user explicitly installs an optional extension!
std::vector<InstalledExtension> discover_extensions() {
    std::vector<InstalledExtension> out;
    std::vector<std::filesystem::path> search_roots;

    auto exe_dir = fs_path(ShellIntegration::current_exe_path()).parent_path();
    search_roots.push_back(exe_dir / "extensions");
    auto local_ext = fs_path(HardwareBridge::get_app_data_dir("_system")).parent_path().parent_path() / "extensions";
    search_roots.push_back(local_ext);

    auto extract_json_str = [](const std::string& json, const std::string& key) -> std::string {
        std::string needle = "\"" + key + "\"";
        auto p = json.find(needle);
        if (p == std::string::npos) return "";
        p = json.find(':', p + needle.size());
        if (p == std::string::npos) return "";
        auto q1 = json.find('"', p + 1);
        if (q1 == std::string::npos) return "";
        auto q2 = json.find('"', q1 + 1);
        if (q2 == std::string::npos) return "";
        return json.substr(q1 + 1, q2 - q1 - 1);
    };

    for (const auto& root : search_roots) {
        std::error_code ec;
        if (!std::filesystem::exists(root, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
            if (!entry.is_directory()) continue;
            auto manifest = entry.path() / "extension.json";
            if (!std::filesystem::exists(manifest, ec)) continue;
            std::ifstream f(manifest);
            if (!f) continue;
            std::ostringstream ss;
            ss << f.rdbuf();
            std::string body = ss.str();

            InstalledExtension ext;
            ext.id = extract_json_str(body, "id");
            ext.name = extract_json_str(body, "name");
            ext.description = extract_json_str(body, "description");
            ext.launch_cmd = extract_json_str(body, "entry");
            ext.dir = wide_to_utf8(entry.path().wstring());
            if (!ext.name.empty() && !ext.launch_cmd.empty()) {
                out.push_back(std::move(ext));
            }
        }
    }
    return out;
}

} // namespace

void LauncherDashboard::populate(AndroidRuntime& runtime,
                                 void* hwnd,
                                 std::function<void(const std::string&)> on_launch_apk) {
    HardwareBridge::load_settings();
    auto& st = HardwareBridge::settings();

    auto scroll = std::make_shared<ViewNode>();
    scroll->type = ViewType::ScrollView;
    scroll->lp_width = -1;
    scroll->lp_height = -1;
    scroll->bg_color = 0xFFF1F5F9;

    auto root = std::make_shared<ViewNode>();
    root->type = ViewType::LinearLayout;
    root->orientation = Orientation::Vertical;
    root->lp_width = -1;
    root->lp_height = -2;
    root->pad_l = root->pad_r = 18;
    root->pad_t = root->pad_b = 18;
    scroll->add_child(root);

    // ========================================================================
    // 1. Header Banner
    // ========================================================================
    auto header = std::make_shared<ViewNode>();
    header->type = ViewType::LinearLayout;
    header->orientation = Orientation::Vertical;
    header->lp_width = -1;
    header->bg_color = 0xFF0F172A;
    header->corner_radius = 14.0f;
    header->pad_l = header->pad_r = 18;
    header->pad_t = header->pad_b = 16;
    root->add_child(header);

    auto title = std::make_shared<ViewNode>();
    title->type = ViewType::TextView;
    title->text = "ShvungUp v" OPENGESHER_VERSION;
    title->text_size = 22.0f;
    title->text_bold = true;
    title->text_color = 0xFFFFFFFF;
    header->add_child(title);

    auto subtitle = std::make_shared<ViewNode>();
    subtitle->type = ViewType::TextView;
    subtitle->text = "Single-Process Android Runtime for Windows (No Emulator)";
    subtitle->text_size = 13.0f;
    subtitle->text_color = 0xFF94A3B8;
    subtitle->mar_t = 4;
    header->add_child(subtitle);

    // ========================================================================
    // 2. Primary APK Actions
    // ========================================================================
    auto open_btn = std::make_shared<ViewNode>();
    open_btn->type = ViewType::Button;
    open_btn->lp_width = -1;
    open_btn->text = "Open APK File... (or Drag & Drop APK Here)";
    open_btn->bg_color = 0xFF2563EB;
    open_btn->text_color = 0xFFFFFFFF;
    open_btn->corner_radius = 10.0f;
    open_btn->mar_t = 14;
    open_btn->native_on_click = [hwnd, on_launch_apk](ViewNode&) {
        std::string p = ShellIntegration::browse_for_apk_file(hwnd);
        if (!p.empty() && on_launch_apk) on_launch_apk(p);
    };
    root->add_child(open_btn);

    auto assoc_btn = std::make_shared<ViewNode>();
    assoc_btn->type = ViewType::Button;
    assoc_btn->lp_width = -1;
    bool associated = ShellIntegration::is_apk_associated();
    assoc_btn->text = associated ? ".apk Double-Click Registered (Click to Remove)"
                                 : "Register .apk Double-Click Association";
    assoc_btn->bg_color = associated ? 0xFF059669 : 0xFF475569;
    assoc_btn->text_color = 0xFFFFFFFF;
    assoc_btn->corner_radius = 10.0f;
    assoc_btn->mar_t = 8;
    assoc_btn->native_on_click = [&runtime](ViewNode& btn) {
        if (ShellIntegration::is_apk_associated()) {
            ShellIntegration::unregister_apk_association();
            btn.text = "Register .apk Double-Click Association";
            btn.bg_color = 0xFF475569;
            runtime.show_toast("Removed .apk file association");
        } else {
            ShellIntegration::register_apk_association(ShellIntegration::current_exe_path());
            btn.text = ".apk Double-Click Registered (Click to Remove)";
            btn.bg_color = 0xFF059669;
            runtime.show_toast("Registered .apk double-click!");
        }
    };
    root->add_child(assoc_btn);

    // Row: Export Logs | Install / Normative Uninstall
    auto maint_row = std::make_shared<ViewNode>();
    maint_row->type = ViewType::LinearLayout;
    maint_row->orientation = Orientation::Horizontal;
    maint_row->lp_width = -1;
    maint_row->mar_t = 8;
    root->add_child(maint_row);

    auto log_btn = std::make_shared<ViewNode>();
    log_btn->type = ViewType::Button;
    log_btn->weight = 1.0f;
    log_btn->text = "Export Logs (F12)";
    log_btn->bg_color = 0xFF0EA5E9;
    log_btn->text_color = 0xFFFFFFFF;
    log_btn->corner_radius = 10.0f;
    log_btn->mar_r = 5;
    log_btn->native_on_click = [hwnd, &runtime](ViewNode&) {
        std::string dst = ShellIntegration::save_log_file_dialog(hwnd);
        if (!dst.empty()) {
            if (ShellIntegration::export_diagnostic_logs(dst)) {
                runtime.show_toast("Logs exported successfully!");
            } else {
                runtime.show_toast("Failed to export logs");
            }
        }
    };
    maint_row->add_child(log_btn);

    auto setup_btn = std::make_shared<ViewNode>();
    setup_btn->type = ViewType::Button;
    setup_btn->weight = 1.0f;
    bool installed = ShellIntegration::is_application_installed();
    setup_btn->text = installed ? "Uninstall ShvungUp" : "Install to Windows";
    setup_btn->bg_color = installed ? 0xFFDC2626 : 0xFF7C3AED;
    setup_btn->text_color = 0xFFFFFFFF;
    setup_btn->corner_radius = 10.0f;
    setup_btn->mar_l = 5;
    setup_btn->native_on_click = [hwnd, &runtime](ViewNode& btn) {
        if (ShellIntegration::is_application_installed()) {
            if (ShellIntegration::uninstall_application(true, false)) {
                PostMessageW(static_cast<HWND>(hwnd), WM_CLOSE, 0, 0);
            }
        } else {
            if (ShellIntegration::install_application(false)) {
                btn.text = "Uninstall ShvungUp";
                btn.bg_color = 0xFFDC2626;
                runtime.show_toast("Installed to Windows Apps & Start Menu!");
            }
        }
    };
    maint_row->add_child(setup_btn);

    // ========================================================================
    // 3. Live Connectivity & Hardware Control Panel (Wi-Fi, Bluetooth, Camera, Audio, Battery)
    // ========================================================================
    auto hw_card = std::make_shared<ViewNode>();
    hw_card->type = ViewType::LinearLayout;
    hw_card->orientation = Orientation::Vertical;
    hw_card->lp_width = -1;
    hw_card->bg_color = 0xFFFFFFFF;
    hw_card->corner_radius = 12.0f;
    hw_card->pad_l = hw_card->pad_r = 16;
    hw_card->pad_t = hw_card->pad_b = 14;
    hw_card->mar_t = 14;
    root->add_child(hw_card);

    auto hw_title = std::make_shared<ViewNode>();
    hw_title->type = ViewType::TextView;
    hw_title->text = "Connectivity & Hardware Bridge";
    hw_title->text_size = 16.0f;
    hw_title->text_bold = true;
    hw_title->text_color = 0xFF0F172A;
    hw_card->add_child(hw_title);

    auto status_tv = std::make_shared<ViewNode>();
    status_tv->type = ViewType::TextView;
    status_tv->text_size = 13.0f;
    status_tv->text_color = 0xFF334155;
    status_tv->mar_t = 8;

    auto refresh_status = [status_tv]() {
        auto net = HardwareBridge::get_network_status();
        auto bat = HardwareBridge::get_battery_status();
        auto cams = HardwareBridge::enumerate_cameras();
        auto aud  = HardwareBridge::enumerate_audio_outputs();
        auto bt_r = HardwareBridge::enumerate_bluetooth_radios();
        auto bt_d = HardwareBridge::enumerate_bluetooth_devices(false);
        auto gacc = HardwareBridge::get_google_account();
        auto gloc = HardwareBridge::get_current_location();

        std::ostringstream oss;
        oss << "Wi-Fi / Network: "
            << (net.online ? ((!net.ssid.empty() ? net.ssid + " (" + std::to_string(net.wifi_signal) + "%)" : net.adapter_name) + " | IP " + net.ipv4_address)
                           : "Offline / Disabled") << "\n"
            << "Bluetooth: " << bt_r.size() << " radio(s) | " << bt_d.size() << " paired device(s)\n"
            << "Camera: " << cams.size() << " device(s) | Audio: " << aud.size() << " output(s) ("
            << HardwareBridge::get_master_volume_percent() << "%)\n"
            << "Battery: " << bat.percent << "%" << (bat.charging ? " (Charging)" : (bat.ac_online ? " (AC)" : "")) << "\n"
            << "Google / microG: " << (HardwareBridge::settings().gms_enabled ? "Enabled" : "Disabled")
            << " | Account: " << (gacc.signed_in ? gacc.email : "None (Anonymous)")
            << " | GPS: " << gloc.latitude << ", " << gloc.longitude;
        status_tv->text = oss.str();
    };
    refresh_status();
    hw_card->add_child(status_tv);

    // Interactive Hardware Switches (persisted!)
    auto add_switch = [&](const std::string& label, bool& flag) {
        auto sw = std::make_shared<ViewNode>();
        sw->type = ViewType::Switch;
        sw->lp_width = -1;
        sw->text = label;
        sw->checked = flag;
        sw->text_size = 13.5f;
        sw->mar_t = 4;
        sw->native_on_click = [&flag, &runtime, refresh_status, label](ViewNode& node) {
            flag = node.checked;
            HardwareBridge::save_settings();
            refresh_status();
            runtime.show_toast(label + (flag ? ": ON" : ": OFF"), 1600);
        };
        hw_card->add_child(sw);
    };

    add_switch("Google Services Bridge (microG: Location/FCM/Maps/Auth)", st.gms_enabled);
    add_switch("Wi-Fi & Network Bridge (WinHTTP + WLAN)", st.wifi_enabled);
    add_switch("Bluetooth Bridge (Radios & Paired Devices)", st.bluetooth_enabled);
    add_switch("Camera Bridge (Media Foundation / Camera2)", st.camera_enabled);
    add_switch("Audio & Volume Bridge (WinMM)", st.audio_enabled);
    add_switch("Location Services Bridge", st.location_enabled);

    // Live Scan Results Display Box
    auto scan_output = std::make_shared<ViewNode>();
    scan_output->type = ViewType::TextView;
    scan_output->lp_width = -1;
    scan_output->text = "Click Scan Wi-Fi or Scan Bluetooth to inspect live devices.";
    scan_output->text_size = 12.5f;
    scan_output->text_color = 0xFF475569;
    scan_output->bg_color = 0xFFF8FAFC;
    scan_output->corner_radius = 8.0f;
    scan_output->pad_l = scan_output->pad_r = 10;
    scan_output->pad_t = scan_output->pad_b = 8;
    scan_output->mar_t = 10;
    hw_card->add_child(scan_output);

    // Row 1: Scan Wi-Fi | Scan Bluetooth
    auto scan_row = std::make_shared<ViewNode>();
    scan_row->type = ViewType::LinearLayout;
    scan_row->orientation = Orientation::Horizontal;
    scan_row->lp_width = -1;
    scan_row->mar_t = 10;
    hw_card->add_child(scan_row);

    auto wifi_scan_btn = std::make_shared<ViewNode>();
    wifi_scan_btn->type = ViewType::Button;
    wifi_scan_btn->weight = 1.0f;
    wifi_scan_btn->text = "Scan Wi-Fi";
    wifi_scan_btn->bg_color = 0xFF0284C7;
    wifi_scan_btn->text_color = 0xFFFFFFFF;
    wifi_scan_btn->corner_radius = 8.0f;
    wifi_scan_btn->mar_r = 6;
    wifi_scan_btn->native_on_click = [&runtime, scan_output, refresh_status](ViewNode&) {
        auto nets = HardwareBridge::scan_wifi_networks(true);
        refresh_status();
        if (nets.empty()) {
            scan_output->text = "No Wi-Fi networks detected (Ethernet PC or Wi-Fi adapter disabled).";
        } else {
            std::ostringstream oss;
            oss << "Wi-Fi Networks (" << nets.size() << "):\n";
            for (size_t i = 0; i < nets.size() && i < 6; ++i) {
                oss << (nets[i].connected ? "* " : "- ") << nets[i].ssid
                    << "  [" << nets[i].signal_quality << "% | " << nets[i].auth_algo << "]\n";
            }
            scan_output->text = oss.str();
        }
        runtime.show_toast("Wi-Fi scan complete (" + std::to_string(nets.size()) + ")");
    };
    scan_row->add_child(wifi_scan_btn);

    auto bt_scan_btn = std::make_shared<ViewNode>();
    bt_scan_btn->type = ViewType::Button;
    bt_scan_btn->weight = 1.0f;
    bt_scan_btn->text = "Scan Bluetooth";
    bt_scan_btn->bg_color = 0xFF4F46E5;
    bt_scan_btn->text_color = 0xFFFFFFFF;
    bt_scan_btn->corner_radius = 8.0f;
    bt_scan_btn->mar_l = 6;
    bt_scan_btn->native_on_click = [&runtime, scan_output, refresh_status](ViewNode&) {
        auto devs = HardwareBridge::enumerate_bluetooth_devices(false);
        refresh_status();
        if (devs.empty()) {
            scan_output->text = "No paired Bluetooth devices found. Use Windows Bluetooth Settings to pair.";
        } else {
            std::ostringstream oss;
            oss << "Bluetooth Devices (" << devs.size() << "):\n";
            for (size_t i = 0; i < devs.size() && i < 6; ++i) {
                oss << (devs[i].connected ? "* " : "- ") << devs[i].name
                    << " (" << devs[i].address_or_id << ")"
                    << (devs[i].connected ? " [Connected]" : " [Paired]") << "\n";
            }
            scan_output->text = oss.str();
        }
        runtime.show_toast("Bluetooth check complete (" + std::to_string(devs.size()) + ")");
    };
    scan_row->add_child(bt_scan_btn);

    // Row 2: Native Windows Wi-Fi Settings | Bluetooth Settings
    auto sys_row = std::make_shared<ViewNode>();
    sys_row->type = ViewType::LinearLayout;
    sys_row->orientation = Orientation::Horizontal;
    sys_row->lp_width = -1;
    sys_row->mar_t = 8;
    hw_card->add_child(sys_row);

    auto win_wifi_btn = std::make_shared<ViewNode>();
    win_wifi_btn->type = ViewType::Button;
    win_wifi_btn->weight = 1.0f;
    win_wifi_btn->text = "Win Wi-Fi Settings";
    win_wifi_btn->bg_color = 0xFF64748B;
    win_wifi_btn->text_color = 0xFFFFFFFF;
    win_wifi_btn->corner_radius = 8.0f;
    win_wifi_btn->mar_r = 6;
    win_wifi_btn->native_on_click = [](ViewNode&) { HardwareBridge::open_windows_settings("ms-settings:network-wifi"); };
    sys_row->add_child(win_wifi_btn);

    auto win_bt_btn = std::make_shared<ViewNode>();
    win_bt_btn->type = ViewType::Button;
    win_bt_btn->weight = 1.0f;
    win_bt_btn->text = "Win Bluetooth";
    win_bt_btn->bg_color = 0xFF64748B;
    win_bt_btn->text_color = 0xFFFFFFFF;
    win_bt_btn->corner_radius = 8.0f;
    win_bt_btn->mar_l = 6;
    win_bt_btn->native_on_click = [](ViewNode&) { HardwareBridge::open_windows_settings("ms-settings:bluetooth"); };
    sys_row->add_child(win_bt_btn);

    // ========================================================================
    // 4. Optional Extensions Card (ONLY shown if user explicitly installed extensions!)
    // ========================================================================
    auto exts = discover_extensions();
    if (!exts.empty()) {
        auto ext_card = std::make_shared<ViewNode>();
        ext_card->type = ViewType::LinearLayout;
        ext_card->orientation = Orientation::Vertical;
        ext_card->lp_width = -1;
        ext_card->bg_color = 0xFFFFFFFF;
        ext_card->corner_radius = 12.0f;
        ext_card->pad_l = ext_card->pad_r = 16;
        ext_card->pad_t = ext_card->pad_b = 14;
        ext_card->mar_t = 14;
        root->add_child(ext_card);

        auto ext_title = std::make_shared<ViewNode>();
        ext_title->type = ViewType::TextView;
        ext_title->text = "Installed Optional Extensions (" + std::to_string(exts.size()) + ")";
        ext_title->text_size = 15.0f;
        ext_title->text_bold = true;
        ext_title->text_color = 0xFF0F172A;
        ext_card->add_child(ext_title);

        for (const auto& ext : exts) {
            auto eb = std::make_shared<ViewNode>();
            eb->type = ViewType::Button;
            eb->lp_width = -1;
            eb->text = ext.name;
            eb->bg_color = 0xFF059669;
            eb->text_color = 0xFFFFFFFF;
            eb->corner_radius = 8.0f;
            eb->mar_t = 8;
            eb->native_on_click = [ext, &runtime](ViewNode&) {
                std::wstring file = utf8_to_wide(ext.dir + "\\" + ext.launch_cmd);
                std::wstring dir = utf8_to_wide(ext.dir);
                ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
                runtime.show_toast("Launched extension: " + ext.name);
            };
            ext_card->add_child(eb);
        }
    }

    runtime.set_root_view(scroll);
}

} // namespace og
