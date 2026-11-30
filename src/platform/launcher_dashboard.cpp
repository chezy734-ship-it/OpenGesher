#include "opengesher/platform.h"

namespace og {

void LauncherDashboard::populate(AndroidRuntime& runtime,
                                 void* hwnd,
                                 std::function<void(const std::string&)> on_launch_apk) {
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
    root->pad_l = root->pad_r = 20;
    root->pad_t = root->pad_b = 20;
    scroll->add_child(root);

    // Header Card
    auto header = std::make_shared<ViewNode>();
    header->type = ViewType::LinearLayout;
    header->orientation = Orientation::Vertical;
    header->lp_width = -1;
    header->bg_color = 0xFF1E293B;
    header->corner_radius = 14.0f;
    header->pad_l = header->pad_r = 18;
    header->pad_t = header->pad_b = 18;
    root->add_child(header);

    auto title = std::make_shared<ViewNode>();
    title->type = ViewType::TextView;
    title->text = "OpenGesher v" OPENGESHER_VERSION;
    title->text_size = 24.0f;
    title->text_bold = true;
    title->text_color = 0xFFFFFFFF;
    header->add_child(title);

    auto subtitle = std::make_shared<ViewNode>();
    subtitle->type = ViewType::TextView;
    subtitle->text = "Single-Process Open-Source Android APK Runtime for Windows\n(No Emulator / No VM — Direct Win32 + Direct2D + Dalvik + ARM64)";
    subtitle->text_size = 13.0f;
    subtitle->text_color = 0xFF94A3B8;
    subtitle->mar_t = 6;
    header->add_child(subtitle);

    // Action Buttons
    auto open_btn = std::make_shared<ViewNode>();
    open_btn->type = ViewType::Button;
    open_btn->lp_width = -1;
    open_btn->text = "Open APK File... (or Drag & Drop APK Here)";
    open_btn->bg_color = 0xFF2563EB;
    open_btn->text_color = 0xFFFFFFFF;
    open_btn->corner_radius = 10.0f;
    open_btn->mar_t = 16;
    open_btn->native_on_click = [hwnd, on_launch_apk](ViewNode&) {
        std::string p = ShellIntegration::browse_for_apk_file(hwnd);
        if (!p.empty() && on_launch_apk) on_launch_apk(p);
    };
    root->add_child(open_btn);

    auto assoc_btn = std::make_shared<ViewNode>();
    assoc_btn->type = ViewType::Button;
    assoc_btn->lp_width = -1;
    bool associated = ShellIntegration::is_apk_associated();
    assoc_btn->text = associated ? ".apk Double-Click Associated (Click to Unregister)"
                                 : "Register .apk Double-Click Association";
    assoc_btn->bg_color = associated ? 0xFF059669 : 0xFF475569;
    assoc_btn->text_color = 0xFFFFFFFF;
    assoc_btn->corner_radius = 10.0f;
    assoc_btn->mar_t = 10;
    assoc_btn->native_on_click = [&runtime](ViewNode& btn) {
        if (ShellIntegration::is_apk_associated()) {
            ShellIntegration::unregister_apk_association();
            btn.text = "Register .apk Double-Click Association";
            btn.bg_color = 0xFF475569;
            runtime.show_toast("Removed .apk file association");
        } else {
            ShellIntegration::register_apk_association(ShellIntegration::current_exe_path());
            btn.text = ".apk Double-Click Associated (Click to Unregister)";
            btn.bg_color = 0xFF059669;
            runtime.show_toast("Registered .apk double-click!");
        }
    };
    root->add_child(assoc_btn);

    // System & Hardware Diagnostics Card
    auto card = std::make_shared<ViewNode>();
    card->type = ViewType::LinearLayout;
    card->orientation = Orientation::Vertical;
    card->lp_width = -1;
    card->bg_color = 0xFFFFFFFF;
    card->corner_radius = 12.0f;
    card->pad_l = card->pad_r = 16;
    card->pad_t = card->pad_b = 14;
    card->mar_t = 16;
    root->add_child(card);

    auto sec_title = std::make_shared<ViewNode>();
    sec_title->type = ViewType::TextView;
    sec_title->text = "Runtime Subsystems (Phases 1 - 3)";
    sec_title->text_size = 16.0f;
    sec_title->text_bold = true;
    sec_title->text_color = 0xFF0F172A;
    card->add_child(sec_title);

    auto cams = HardwareBridge::enumerate_cameras();
    auto bts  = HardwareBridge::enumerate_bluetooth_radios();
    std::ostringstream oss;
    oss << "• Phase 1: APK/AXML/ARSC + Dalvik DEX VM + Direct2D UI\n"
        << "• Phase 2: WinHTTP (Windows Root Certs), SQLite, SharedPrefs\n"
        << "• Phase 2 WebView2: " << (runtime.webview_host().is_available() ? "Detected" : "Fallback") << "\n"
        << "• Phase 2 Cameras: " << cams.size() << " | Bluetooth Radios: " << bts.size() << "\n"
        << "• Phase 3: JNI 1.6, ELF64 (x86_64 SysV + ARM64 Engine), GLES, GMS/microG";

    auto details = std::make_shared<ViewNode>();
    details->type = ViewType::TextView;
    details->text = oss.str();
    details->text_size = 13.0f;
    details->text_color = 0xFF334155;
    details->mar_t = 8;
    card->add_child(details);

    runtime.set_root_view(scroll);
}

} // namespace og
