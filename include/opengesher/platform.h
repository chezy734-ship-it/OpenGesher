#pragma once

#include "opengesher/common.h"
#include "opengesher/framework.h"

namespace og {

class D2DRenderer {
public:
    D2DRenderer();
    ~D2DRenderer();

    bool initialize(void* hwnd);
    void resize(uint32_t width, uint32_t height);
    void render(const AndroidRuntime& runtime);
    bool render_to_png(const AndroidRuntime& runtime, const std::string& png_path, uint32_t width = 440, uint32_t height = 840);
    void set_zoom_scale(float zoom);
    float zoom_scale() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class Win32AppWindow {
public:
    Win32AppWindow();
    ~Win32AppWindow();

    bool create(const std::string& title, int width = 440, int height = 840);
    int run_loop(AndroidRuntime& runtime);
    void* hwnd() const { return hwnd_; }
    void set_title(const std::string& title);

    void set_on_drop_apk(std::function<void(const std::string&)> cb) { on_drop_apk_ = std::move(cb); }
    void apply_zoom(float new_zoom, bool show_toast_msg = true);

private:
    static intptr_t __stdcall wnd_proc(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp);
    intptr_t handle_message(uint32_t msg, uintptr_t wp, intptr_t lp);

    void* hwnd_ = nullptr;
    float dpi_scale_ = 1.0f;
    float zoom_scale_ = 1.0f;
    AndroidRuntime* runtime_ = nullptr;
    std::unique_ptr<D2DRenderer> renderer_;
    std::function<void(const std::string&)> on_drop_apk_;
};

class ShellIntegration {
public:
    // Registers .apk double-click association in HKCU (no admin privileges required)
    static bool register_apk_association(const std::string& exe_path);
    static bool unregister_apk_association();
    static bool is_apk_associated();

    // Normative Windows per-user installation & uninstallation (Settings -> Installed Apps + Start Menu)
    static bool install_application(bool silent = false);
    static bool uninstall_application(bool interactive = true, bool purge_app_data = false);
    static bool is_application_installed();

    // File dialogs & Log export
    static std::string current_exe_path();
    static std::string browse_for_apk_file(void* owner_hwnd);
    static std::string save_log_file_dialog(void* owner_hwnd);
    static bool export_diagnostic_logs(const std::string& dest_path);
};

class LauncherDashboard {
public:
    // Builds an interactive Material-style Android ViewNode tree for the ShvungUp Dashboard
    static void populate(AndroidRuntime& runtime,
                         void* hwnd,
                         std::function<void(const std::string&)> on_launch_apk,
                         std::function<void(float)> on_set_zoom = nullptr);
};

} // namespace og
