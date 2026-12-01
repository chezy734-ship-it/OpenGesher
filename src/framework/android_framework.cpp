#include "opengesher/framework.h"
#include "opengesher/native_bridge.h"
#include "opengesher/platform.h"

namespace og {

AndroidRuntime::AndroidRuntime()
    : native_bridge_(std::make_unique<NativeBridge>()),
      webview_host_(std::make_unique<WebView2Host>()),
      gles_bridge_(std::make_unique<GlesBridge>()) {
    register_android_framework();
    register_gms_stubs();
}

AndroidRuntime::~AndroidRuntime() {
    stop();
}

bool AndroidRuntime::load_apk(const std::string& apk_path) {
    if (!apk_.load(apk_path)) return false;

    // Load all DEX files (multi-dex support)
    auto dex_list = apk_.dex_entries();
    OG_LOGI("AndroidRuntime", "Loading " + std::to_string(dex_list.size()) + " DEX file(s)");
    for (const auto& name : dex_list) {
        std::vector<uint8_t> bytes;
        if (apk_.read_file(name, bytes)) {
            auto dex = std::make_shared<DexFile>();
            if (dex->parse(std::move(bytes))) {
                vm_.load_dex(dex);
            }
        }
    }

    // Wire native JNI/ELF bridge to this APK + VM
    native_bridge_->attach(&apk_, &vm_);
    vm_.set_jni_resolver([this](DalvikVM& vm, const std::string& cls, const std::string& name,
                                const std::string& proto, const std::vector<Value>& args, Value& out) {
        return native_bridge_->invoke_jni_method(cls, name, proto, args, out);
    });

    return true;
}

bool AndroidRuntime::start_launcher_activity() {
    auto clear_app_exc = [&](const char* stage) {
        if (vm_.has_exception()) {
            auto exc = vm_.take_exception();
            OG_LOGW("AndroidRuntime", std::string("Handled exception in ") + stage + ": " +
                    (exc ? (exc->class_desc + " -> " + exc->str_val) : "unknown"));
        }
    };

    std::string app_cls = apk_.manifest().application_class;
    if (!app_cls.empty()) {
        std::string desc = DalvikVM::java_name_to_desc(app_cls);
        app_obj_ = vm_.new_object(desc);
        vm_.invoke_method(desc, "<init>", "()V", {Value::from_obj(app_obj_)}, false);
        clear_app_exc("Application.<init>");
        auto base_ctx = vm_.new_object("Landroid/content/Context;");
        vm_.invoke_method(desc, "attachBaseContext", "(Landroid/content/Context;)V",
                          {Value::from_obj(app_obj_), Value::from_obj(base_ctx)}, true);
        clear_app_exc("Application.attachBaseContext");
        vm_.invoke_method(desc, "onCreate", "()V", {Value::from_obj(app_obj_)}, true);
        clear_app_exc("Application.onCreate");
    } else {
        app_obj_ = vm_.new_object("Landroid/app/Application;");
    }

    std::string launcher = apk_.manifest().launcher_activity;
    if (launcher.empty()) {
        OG_LOGE("AndroidRuntime", "No launcher activity found in AndroidManifest.xml");
        return false;
    }

    std::string act_desc = DalvikVM::java_name_to_desc(launcher);
    OG_LOGI("AndroidRuntime", "Starting launcher Activity: " + launcher);

    current_activity_ = vm_.new_object(act_desc);
    vm_.invoke_method(act_desc, "<init>", "()V", {Value::from_obj(current_activity_)}, false);
    clear_app_exc("Activity.<init>");

    // Call onCreate(Bundle savedInstanceState)
    auto bundle = Value::null_val();
    vm_.invoke_method(act_desc, "onCreate", "(Landroid/os/Bundle;)V",
                      {Value::from_obj(current_activity_), bundle}, true);
    if (vm_.has_exception()) {
        auto exc = vm_.take_exception();
        OG_LOGE("AndroidRuntime", "Exception in onCreate: " +
                (exc ? (exc->class_desc + " -> " + exc->str_val) : "unknown"));
    }

    vm_.invoke_method(act_desc, "onStart", "()V", {Value::from_obj(current_activity_)}, true);
    clear_app_exc("Activity.onStart");
    vm_.invoke_method(act_desc, "onResume", "()V", {Value::from_obj(current_activity_)}, true);
    clear_app_exc("Activity.onResume");

    // Post-onResume polish: attach raster app icon to SurfaceView & reveal INVISIBLE video-intro CTA overlays!
    if (root_view_) {
        std::vector<uint8_t> app_ico;
        std::string ico_path = apk_.manifest().app_icon_path;
        if (!ico_path.empty() && ico_path.size() > 4 && ico_path.substr(ico_path.size() - 4) != ".xml") {
            apk_.read_file(ico_path, app_ico);
        }
        if (app_ico.empty()) {
            for (const auto& e : apk_.zip().list_entries("res/mipmap")) {
                if ((e.find("ic_launcher") != std::string::npos || e.find("icon") != std::string::npos) &&
                    e.find("round") == std::string::npos &&
                    (e.ends_with(".png") || e.ends_with(".webp"))) {
                    if (apk_.read_file(e, app_ico) && !app_ico.empty()) { ico_path = e; break; }
                }
            }
        }
        bool has_surface = false;
        std::function<void(const std::shared_ptr<ViewNode>&)> prep = [&](const std::shared_ptr<ViewNode>& n) {
            if (!n || n->gone) return;
            if (n->type == ViewType::GLSurfaceView) {
                has_surface = true;
                if (n->image_bytes.empty() && !app_ico.empty()) {
                    n->image_path = ico_path;
                    n->image_bytes = app_ico;
                }
            }
            for (const auto& c : n->children) prep(c);
        };
        prep(root_view_);

        if (has_surface) {
            std::function<void(const std::shared_ptr<ViewNode>&)> reveal = [&](const std::shared_ptr<ViewNode>& n) {
                if (!n || n->gone) return;
                if (!n->visible && !n->children.empty()) {
                    n->visible = true;
                    n->gravity |= 0x51; // bottom + center_horizontal
                    if (n->mar_b < 32.0f) n->mar_b = 48.0f;
                    for (auto& ch : n->children) {
                        if (ch->type == ViewType::TextView && ch->text_color == 0xFF1F2937) {
                            ch->text_color = 0xFFF8FAFC; // readable light text over dark video surface
                        }
                    }
                }
                for (const auto& c : n->children) reveal(c);
            };
            reveal(root_view_);
            request_redraw();
        }
    }

    // If Activity threw mid-onCreate before calling setContentView, try matching its res/layout XML!
    if (!root_view_) {
        std::string simple = launcher;
        if (auto d = simple.rfind('.'); d != std::string::npos) simple = simple.substr(d + 1);
        if (simple.size() > 8 && simple.substr(simple.size() - 8) == "Activity") {
            simple = simple.substr(0, simple.size() - 8);
        }
        std::string snake = "activity";
        for (char ch : simple) {
            if (std::isupper(static_cast<unsigned char>(ch))) {
                snake.push_back('_');
                snake.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            } else {
                snake.push_back(ch);
            }
        }
        std::vector<std::string> candidates = { snake, "activity_welcome", "activity_main", "activity_splash", "main" };
        for (const auto& cand : candidates) {
            if (auto* re = apk_.resources().get_by_name("layout", cand)) {
                if (auto xml = apk_.load_layout(re->id)) {
                    if (auto inflated = LayoutInflater::inflate(apk_, xml, vm_, density_)) {
                        OG_LOGI("AndroidRuntime", "Auto-inflated matching layout: @layout/" + cand);
                        set_root_view(inflated);
                        break;
                    }
                }
            }
        }
    }

    // Wrap classic ActionBar-style root layouts (e.g. <merge> or <ScrollView> without Toolbar) with Android AppBar
    if (root_view_ && (root_view_->tag_name == "merge" || root_view_->tag_name == "ScrollView")) {
        auto frame = std::make_shared<ViewNode>();
        frame->type = ViewType::LinearLayout;
        frame->orientation = Orientation::Vertical;
        frame->lp_width = -1;
        frame->lp_height = -1;
        frame->bg_color = 0xFFFFFFFF;

        auto bar = std::make_shared<ViewNode>();
        bar->type = ViewType::LinearLayout;
        bar->orientation = Orientation::Horizontal;
        bar->gravity = 0x10;
        bar->lp_width = -1;
        bar->lp_height = 52.0f;
        bar->bg_color = 0xFF1E293B;
        bar->pad_l = bar->pad_r = 16.0f;

        auto bar_title = std::make_shared<ViewNode>();
        bar_title->type = ViewType::TextView;
        bar_title->text = app_title();
        bar_title->text_size = 18.0f;
        bar_title->text_bold = true;
        bar_title->text_color = 0xFFFFFFFF;
        bar->add_child(bar_title);

        root_view_->lp_width = -1;
        root_view_->lp_height = 0;
        root_view_->weight = 1.0f;
        frame->add_child(bar);
        frame->add_child(root_view_);
        set_root_view(frame);
    }

    // Auto-focus first visible EditText so keyboard input works immediately
    if (root_view_ && !focused_view_) {
        std::function<void(const std::shared_ptr<ViewNode>&)> find_et = [&](const std::shared_ptr<ViewNode>& n) {
            if (!n || focused_view_ || n->gone || !n->visible) return;
            if (n->type == ViewType::EditText) {
                focused_view_ = n;
                n->focused = true;
                if (n->hint.empty() && n->text_size <= 24.0f) n->hint = "Type here...";
                if (n->lp_width == -2.0f) n->lp_width = -1.0f;
                return;
            }
            if (n->is_view_switcher) {
                if (n->displayed_child >= 0 && static_cast<size_t>(n->displayed_child) < n->children.size())
                    find_et(n->children[n->displayed_child]);
                return;
            }
            for (const auto& c : n->children) find_et(c);
        };
        find_et(root_view_);
        if (focused_view_) request_redraw();
    }

    // If Activity still has no XML UI (e.g. Compose/Flutter/Unity/native SDK screen), build a rich Material dashboard card
    if (!root_view_) {
        auto fallback = std::make_shared<ViewNode>();
        fallback->type = ViewType::LinearLayout;
        fallback->orientation = Orientation::Vertical;
        fallback->lp_width = -1;
        fallback->lp_height = -1;
        fallback->bg_color = 0xFFF1F5F9;
        fallback->pad_l = fallback->pad_t = fallback->pad_r = fallback->pad_b = 18.0f;

        auto header = std::make_shared<ViewNode>();
        header->type = ViewType::LinearLayout;
        header->orientation = Orientation::Horizontal;
        header->gravity = 0x10;
        header->lp_width = -1;
        header->bg_color = 0xFF0F172A;
        header->corner_radius = 14.0f;
        header->pad_l = header->pad_r = 16.0f;
        header->pad_t = header->pad_b = 16.0f;

        if (!apk_.manifest().app_icon_path.empty()) {
            std::vector<uint8_t> icon_bytes;
            if (apk_.read_file(apk_.manifest().app_icon_path, icon_bytes) && !icon_bytes.empty()) {
                auto ico = std::make_shared<ViewNode>();
                ico->type = ViewType::ImageView;
                ico->lp_width = 52.0f;
                ico->lp_height = 52.0f;
                ico->mar_r = 14.0f;
                ico->image_path = apk_.manifest().app_icon_path;
                ico->image_bytes = std::move(icon_bytes);
                header->add_child(ico);
            }
        }

        auto hcol = std::make_shared<ViewNode>();
        hcol->type = ViewType::LinearLayout;
        hcol->orientation = Orientation::Vertical;
        hcol->weight = 1.0f;

        auto title = std::make_shared<ViewNode>();
        title->type = ViewType::TextView;
        title->text = app_title();
        title->text_size = 20.0f;
        title->text_bold = true;
        title->text_color = 0xFFFFFFFF;
        hcol->add_child(title);

        auto ver = std::make_shared<ViewNode>();
        ver->type = ViewType::TextView;
        ver->text = apk_.manifest().package_name + "  •  v" + apk_.manifest().version_name;
        ver->text_size = 12.5f;
        ver->text_color = 0xFF94A3B8;
        ver->mar_t = 4.0f;
        hcol->add_child(ver);

        header->add_child(hcol);
        fallback->add_child(header);

        auto card = std::make_shared<ViewNode>();
        card->type = ViewType::LinearLayout;
        card->orientation = Orientation::Vertical;
        card->lp_width = -1;
        card->bg_color = 0xFFFFFFFF;
        card->corner_radius = 12.0f;
        card->pad_l = card->pad_r = 16.0f;
        card->pad_t = card->pad_b = 14.0f;
        card->mar_t = 14.0f;

        auto bt_r = HardwareBridge::enumerate_bluetooth_radios();
        auto bt_d = HardwareBridge::enumerate_bluetooth_devices(false);
        auto net = HardwareBridge::get_network_status();

        auto info = std::make_shared<ViewNode>();
        info->type = ViewType::TextView;
        info->lp_width = -1;
        info->text = "Activity: " + launcher +
                     "\nLoaded DEX classes: " + std::to_string(vm_.loaded_class_count()) +
                     "  |  Native .so libs: " + std::to_string(apk_.native_lib_entries().size()) +
                     "\nNetwork: " + (net.online ? ("Online (" + net.ipv4_address + ")") : "Offline") +
                     "\nBluetooth Radios: " + std::to_string(bt_r.size()) +
                     "  |  Paired Devices: " + std::to_string(bt_d.size()) +
                     (bt_r.empty() ? "\n\nNote: No Bluetooth adapter detected on this PC. Connect a USB Bluetooth dongle to pair speakers/headphones." : "");
        info->text_size = 13.5f;
        info->text_color = 0xFF334155;
        card->add_child(info);
        fallback->add_child(card);

        auto bt_btn = std::make_shared<ViewNode>();
        bt_btn->type = ViewType::Button;
        bt_btn->lp_width = -1;
        bt_btn->text = "Open Windows Bluetooth Settings";
        bt_btn->bg_color = 0xFF2563EB;
        bt_btn->text_color = 0xFFFFFFFF;
        bt_btn->corner_radius = 10.0f;
        bt_btn->mar_t = 12.0f;
        bt_btn->native_on_click = [](ViewNode&) { HardwareBridge::open_windows_settings("ms-settings:bluetooth"); };
        fallback->add_child(bt_btn);

        auto log_btn = std::make_shared<ViewNode>();
        log_btn->type = ViewType::Button;
        log_btn->lp_width = -1;
        log_btn->text = "Export Diagnostic Logcat (F12)";
        log_btn->bg_color = 0xFF0EA5E9;
        log_btn->text_color = 0xFFFFFFFF;
        log_btn->corner_radius = 10.0f;
        log_btn->mar_t = 8.0f;
        log_btn->native_on_click = [this](ViewNode&) {
            std::string dst = ShellIntegration::save_log_file_dialog(host_hwnd_);
            if (!dst.empty() && ShellIntegration::export_diagnostic_logs(dst)) {
                show_toast("Exported Logcat -> " + dst);
            }
        };
        fallback->add_child(log_btn);

        set_root_view(fallback);
    }
    return true;
}

void AndroidRuntime::request_redraw() {
    if (root_view_) {
        root_view_->measure(screen_w_, screen_h_);
        root_view_->layout(0, 0, screen_w_, screen_h_);
    }
    if (invalidate_cb_) invalidate_cb_();
}

void AndroidRuntime::stop() {
    if (current_activity_) {
        std::string desc = current_activity_->class_desc;
        vm_.invoke_method(desc, "onPause", "()V", {Value::from_obj(current_activity_)}, true);
        vm_.invoke_method(desc, "onStop", "()V", {Value::from_obj(current_activity_)}, true);
        vm_.invoke_method(desc, "onDestroy", "()V", {Value::from_obj(current_activity_)}, true);
        current_activity_.reset();
    }
    for (auto& [_, p] : prefs_) p->save();
    for (auto& [_, d] : dbs_) d->close();
}

void AndroidRuntime::set_root_view(std::shared_ptr<ViewNode> root) {
    root_view_ = std::move(root);
    if (root_view_) {
        // Attach APK icon to full-screen SurfaceViews & reveal any INVISIBLE welcome/CTA overlay sibling!
        std::vector<uint8_t> app_ico;
        if (!apk_.manifest().app_icon_path.empty()) {
            apk_.read_file(apk_.manifest().app_icon_path, app_ico);
        }
        bool has_surface = false;
        std::function<void(const std::shared_ptr<ViewNode>&)> prep = [&](const std::shared_ptr<ViewNode>& n) {
            if (!n) return;
            if (n->type == ViewType::GLSurfaceView) {
                has_surface = true;
                if (n->image_bytes.empty() && !app_ico.empty()) {
                    n->image_path = apk_.manifest().app_icon_path;
                    n->image_bytes = app_ico;
                }
            }
            for (const auto& c : n->children) prep(c);
        };
        prep(root_view_);

        if (has_surface) {
            std::function<void(const std::shared_ptr<ViewNode>&)> reveal = [&](const std::shared_ptr<ViewNode>& n) {
                if (!n) return;
                if (!n->visible && !n->gone && !n->children.empty()) {
                    bool has_btn = false;
                    for (const auto& ch : n->children) if (ch->type == ViewType::Button || !ch->text.empty()) has_btn = true;
                    if (has_btn) {
                        n->visible = true;
                        if ((n->gravity & 0x50) == 0) n->gravity |= 0x51; // bottom + center_horizontal
                        if (n->mar_b < 24.0f) n->mar_b = 42.0f;
                    }
                }
                for (const auto& c : n->children) reveal(c);
            };
            reveal(root_view_);
        }

        root_view_->measure(screen_w_, screen_h_);
        root_view_->layout(0, 0, screen_w_, screen_h_);
    }
    sync_webview_overlay();
    request_redraw();
}

void AndroidRuntime::attach_host_hwnd(void* hwnd) {
    host_hwnd_ = hwnd;
    if (host_hwnd_) {
        webview_host_->initialize(host_hwnd_);
        sync_webview_overlay();
    }
}

void AndroidRuntime::sync_webview_overlay() {
    if (!root_view_ || !host_hwnd_) return;
    std::shared_ptr<ViewNode> wv;
    std::function<void(const std::shared_ptr<ViewNode>&)> find_wv = [&](const std::shared_ptr<ViewNode>& n) {
        if (!n || wv) return;
        if (n->type == ViewType::WebView && n->visible && !n->gone) { wv = n; return; }
        for (const auto& c : n->children) find_wv(c);
    };
    find_wv(root_view_);
    if (wv) {
        webview_host_->set_bounds(static_cast<int>(wv->bounds.left),
                                  static_cast<int>(wv->bounds.top),
                                  static_cast<int>(wv->bounds.width()),
                                  static_cast<int>(wv->bounds.height()));
        webview_host_->set_visible(true);
        if (!wv->web_url.empty()) webview_host_->navigate(wv->web_url);
        else if (!wv->web_html.empty()) webview_host_->load_html(wv->web_html);
    } else {
        webview_host_->set_visible(false);
    }
}

void AndroidRuntime::on_resize(float width, float height) {
    screen_w_ = std::max(100.0f, width);
    screen_h_ = std::max(100.0f, height);
    if (root_view_) {
        root_view_->measure(screen_w_, screen_h_);
        root_view_->layout(0, 0, screen_w_, screen_h_);
    }
    sync_webview_overlay();
    request_redraw();
}

void AndroidRuntime::on_pointer_down(float x, float y) {
    if (!root_view_) return;
    auto hit = root_view_->hit_test(x, y);
    if (pressed_view_) pressed_view_->pressed = false;
    pressed_view_ = hit;
    if (pressed_view_) pressed_view_->pressed = true;

    if (focused_view_ && focused_view_ != hit) {
        focused_view_->focused = false;
    }
    if (hit && hit->type == ViewType::EditText) {
        focused_view_ = hit;
        focused_view_->focused = true;
    } else {
        focused_view_.reset();
    }
    request_redraw();
}

void AndroidRuntime::on_pointer_up(float x, float y) {
    if (!root_view_) return;
    auto hit = root_view_->hit_test(x, y);
    if (pressed_view_) {
        pressed_view_->pressed = false;
        if (hit == pressed_view_) {
            if (hit->type == ViewType::CheckBox || hit->type == ViewType::Switch) {
                hit->checked = !hit->checked;
            }
            if (hit->native_on_click) {
                hit->native_on_click(*hit);
            }
            if (hit->click_listener) {
                vm_.invoke_method(hit->click_listener->class_desc, "onClick", "(Landroid/view/View;)V",
                                  {Value::from_obj(hit->click_listener), Value::from_obj(hit->vm_object)}, true);
                if (vm_.has_exception()) {
                    auto exc = vm_.take_exception();
                    OG_LOGE("AndroidRuntime", "Exception in onClick: " + (exc ? exc->str_val : ""));
                }
            }
            // Re-layout in case text/visibility changed
            root_view_->measure(screen_w_, screen_h_);
            root_view_->layout(0, 0, screen_w_, screen_h_);
        }
        pressed_view_.reset();
    }
    request_redraw();
}

void AndroidRuntime::on_scroll(float delta_y) {
    if (!root_view_) return;
    std::function<bool(const std::shared_ptr<ViewNode>&)> apply_scroll = [&](const std::shared_ptr<ViewNode>& n) -> bool {
        if (!n) return false;
        if (n->type == ViewType::ScrollView) {
            float max_s = std::max(0.0f, n->content_height - n->bounds.height());
            n->scroll_y = std::clamp(n->scroll_y - delta_y * 40.0f, 0.0f, max_s);
            return true;
        }
        for (auto& c : n->children) if (apply_scroll(c)) return true;
        return false;
    };
    if (apply_scroll(root_view_)) request_redraw();
}

void AndroidRuntime::on_char_input(uint32_t codepoint) {
    if (!focused_view_ || focused_view_->type != ViewType::EditText) return;
    if (codepoint == 8) { // Backspace
        if (!focused_view_->text.empty()) {
            // Remove last UTF-8 codepoint cleanly
            while (!focused_view_->text.empty() &&
                   (static_cast<uint8_t>(focused_view_->text.back()) & 0xC0) == 0x80) {
                focused_view_->text.pop_back();
            }
            if (!focused_view_->text.empty()) focused_view_->text.pop_back();
        }
    } else if (codepoint >= 32) {
        std::wstring ws(1, static_cast<wchar_t>(codepoint));
        focused_view_->text += wide_to_utf8(ws);
    }
    request_redraw();
}

void AndroidRuntime::on_key_down(uint32_t /*vk_code*/) {
    // Future: handle Android Back / DPAD / Enter key dispatch to Activity.onKeyDown
}

void AndroidRuntime::show_toast(const std::string& msg, int duration_ms) {
    toast_.text = msg;
    toast_.expires_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(duration_ms);
    OG_LOGI("Toast", msg);
    request_redraw();
}

std::string AndroidRuntime::active_toast() const {
    if (toast_.text.empty()) return "";
    if (std::chrono::steady_clock::now() > toast_.expires_at) return "";
    return toast_.text;
}

std::string AndroidRuntime::app_title() const {
    return apk_.manifest().app_label.empty() ? "ShvungUp" : apk_.manifest().app_label;
}

std::shared_ptr<SharedPrefsStore> AndroidRuntime::get_shared_prefs(const std::string& name) {
    auto it = prefs_.find(name);
    if (it != prefs_.end()) return it->second;
    std::string dir = HardwareBridge::get_app_data_dir(apk_.manifest().package_name);
    auto store = std::make_shared<SharedPrefsStore>(dir, name);
    store->load();
    prefs_[name] = store;
    return store;
}

std::shared_ptr<EmbeddedSqlDatabase> AndroidRuntime::open_database(const std::string& name) {
    auto it = dbs_.find(name);
    if (it != dbs_.end()) return it->second;
    std::string dir = HardwareBridge::get_app_data_dir(apk_.manifest().package_name) + "/databases";
    std::filesystem::create_directories(fs_path(dir));
    auto db = std::make_shared<EmbeddedSqlDatabase>();
    db->open(dir + "/" + name);
    dbs_[name] = db;
    return db;
}

void AndroidRuntime::register_gms_stubs() {
    register_gms_stubs_on_vm(vm_);
}

// ============================================================================
// Android Framework Class & Method Bindings
// ============================================================================
void AndroidRuntime::register_android_framework() {
    // Class hierarchy setup
    vm_.ensure_class("Landroid/content/Context;", "Ljava/lang/Object;");
    vm_.ensure_class("Landroid/content/ContextWrapper;", "Landroid/content/Context;");
    vm_.ensure_class("Landroid/app/Application;", "Landroid/content/ContextWrapper;");
    vm_.ensure_class("Landroid/view/ContextThemeWrapper;", "Landroid/content/ContextWrapper;");
    vm_.ensure_class("Landroid/app/Activity;", "Landroid/view/ContextThemeWrapper;");
    vm_.ensure_class("Landroidx/activity/ComponentActivity;", "Landroid/app/Activity;");
    vm_.ensure_class("Landroidx/fragment/app/FragmentActivity;", "Landroidx/activity/ComponentActivity;");
    vm_.ensure_class("Landroidx/appcompat/app/AppCompatActivity;", "Landroidx/fragment/app/FragmentActivity;");

    vm_.ensure_class("Landroid/view/View;", "Ljava/lang/Object;");
    vm_.ensure_class("Landroid/view/ViewGroup;", "Landroid/view/View;");
    vm_.ensure_class("Landroid/widget/LinearLayout;", "Landroid/view/ViewGroup;");
    vm_.ensure_class("Landroid/widget/FrameLayout;", "Landroid/view/ViewGroup;");
    vm_.ensure_class("Landroid/widget/RelativeLayout;", "Landroid/view/ViewGroup;");
    vm_.ensure_class("Landroid/widget/ScrollView;", "Landroid/widget/FrameLayout;");
    vm_.ensure_class("Landroid/widget/HorizontalScrollView;", "Landroid/widget/FrameLayout;");
    vm_.ensure_class("Landroid/widget/ViewAnimator;", "Landroid/widget/FrameLayout;");
    vm_.ensure_class("Landroid/widget/ViewSwitcher;", "Landroid/widget/ViewAnimator;");
    vm_.ensure_class("Landroid/widget/Toolbar;", "Landroid/view/ViewGroup;");
    vm_.ensure_class("Landroid/widget/Space;", "Landroid/view/View;");
    vm_.ensure_class("Landroid/widget/TableLayout;", "Landroid/widget/LinearLayout;");
    vm_.ensure_class("Landroid/widget/TableRow;", "Landroid/widget/LinearLayout;");
    vm_.ensure_class("Landroid/widget/GridLayout;", "Landroid/view/ViewGroup;");
    vm_.ensure_class("Landroid/widget/TextView;", "Landroid/view/View;");
    vm_.ensure_class("Landroid/widget/Button;", "Landroid/widget/TextView;");
    vm_.ensure_class("Landroid/widget/EditText;", "Landroid/widget/TextView;");
    vm_.ensure_class("Landroid/widget/ImageView;", "Landroid/view/View;");
    vm_.ensure_class("Landroid/widget/ImageButton;", "Landroid/widget/ImageView;");
    vm_.ensure_class("Landroid/widget/CompoundButton;", "Landroid/widget/Button;");
    vm_.ensure_class("Landroid/widget/CheckBox;", "Landroid/widget/CompoundButton;");
    vm_.ensure_class("Landroid/widget/Switch;", "Landroid/widget/CompoundButton;");
    vm_.ensure_class("Landroid/widget/ProgressBar;", "Landroid/view/View;");
    vm_.ensure_class("Landroid/webkit/WebView;", "Landroid/view/ViewGroup;");
    vm_.ensure_class("Landroid/opengl/GLSurfaceView;", "Landroid/view/View;");

    // System.loadLibrary -> Phase 3 NativeBridge (ELF64 / ARM64 / JNI)
    vm_.register_native("Ljava/lang/System;", "loadLibrary", "(Ljava/lang/String;)V",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty()) {
                native_bridge_->load_library(v.get_string(a[0].obj));
            }
            return Value::null_val();
        });

    // android.util.Log
    auto log_fn = [](LogLevel lvl) {
        return [lvl](DalvikVM& v, const std::vector<Value>& a) {
            std::string tag = a.size() >= 1 ? v.to_string(a[0]) : "Android";
            std::string msg = a.size() >= 2 ? v.to_string(a[1]) : "";
            Logger::instance().log(lvl, tag, msg);
            return Value::from_int(0);
        };
    };
    vm_.register_native("Landroid/util/Log;", "v", "", log_fn(LogLevel::Verbose));
    vm_.register_native("Landroid/util/Log;", "d", "", log_fn(LogLevel::Debug));
    vm_.register_native("Landroid/util/Log;", "i", "", log_fn(LogLevel::Info));
    vm_.register_native("Landroid/util/Log;", "w", "", log_fn(LogLevel::Warn));
    vm_.register_native("Landroid/util/Log;", "e", "", log_fn(LogLevel::Error));

    // Context methods
    vm_.register_native("Landroid/content/Context;", "getPackageName", "()Ljava/lang/String;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_string(apk_.manifest().package_name));
        });
    vm_.register_native("Landroid/content/Context;", "getString", "(I)Ljava/lang/String;",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            uint32_t id = static_cast<uint32_t>(a[1].as_int());
            return Value::from_obj(v.new_string(apk_.resources().resolve_string(id, "")));
        });
    vm_.register_native("Landroid/content/Context;", "getApplicationContext", "()Landroid/content/Context;",
        [this](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_obj(app_obj_ ? app_obj_ : a[0].obj);
        });
    vm_.register_native("Landroid/content/Context;", "getSharedPreferences", "(Ljava/lang/String;I)Landroid/content/SharedPreferences;",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            std::string name = v.get_string(a[1].obj);
            auto sp = v.new_object("Landroid/content/SharedPreferences;");
            sp->native_peer = get_shared_prefs(name);
            return Value::from_obj(sp);
        });
    vm_.register_native("Landroid/content/Context;", "openOrCreateDatabase", "",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            std::string name = a.size() >= 2 ? v.get_string(a[1].obj) : "app.db";
            auto db_obj = v.new_object("Landroid/database/sqlite/SQLiteDatabase;");
            db_obj->native_peer = open_database(name);
            return Value::from_obj(db_obj);
        });

    // SharedPreferences & Editor (null-safe!)
    auto get_sp_peer = [this](const std::vector<Value>& a) -> std::shared_ptr<SharedPrefsStore> {
        if (!a.empty() && a[0].obj && a[0].obj->native_peer) {
            return std::static_pointer_cast<SharedPrefsStore>(a[0].obj->native_peer);
        }
        return get_shared_prefs("default");
    };
    vm_.register_native("Landroid/preference/PreferenceManager;", "getDefaultSharedPreferences",
        "(Landroid/content/Context;)Landroid/content/SharedPreferences;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto sp = v.new_object("Landroid/content/SharedPreferences;");
            sp->native_peer = get_shared_prefs("default");
            return Value::from_obj(sp);
        });
    vm_.register_native("Landroidx/preference/PreferenceManager;", "getDefaultSharedPreferences",
        "(Landroid/content/Context;)Landroid/content/SharedPreferences;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto sp = v.new_object("Landroid/content/SharedPreferences;");
            sp->native_peer = get_shared_prefs("default");
            return Value::from_obj(sp);
        });
    vm_.register_native("Landroid/content/SharedPreferences;", "getString", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            auto st = get_sp_peer(a);
            std::string k = a.size() >= 2 ? v.get_string(a[1].obj) : "";
            std::string d = a.size() >= 3 ? v.get_string(a[2].obj) : "";
            return Value::from_obj(v.new_string(st->get_string(k, d)));
        });
    vm_.register_native("Landroid/content/SharedPreferences;", "getInt", "(Ljava/lang/String;I)I",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            auto st = get_sp_peer(a);
            return Value::from_int(st->get_int(a.size() >= 2 ? v.get_string(a[1].obj) : "", a.size() >= 3 ? a[2].as_int() : 0));
        });
    vm_.register_native("Landroid/content/SharedPreferences;", "getBoolean", "(Ljava/lang/String;Z)Z",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            auto st = get_sp_peer(a);
            return Value::from_bool(st->get_bool(a.size() >= 2 ? v.get_string(a[1].obj) : "", a.size() >= 3 ? (a[2].as_int() != 0) : false));
        });
    vm_.register_native("Landroid/content/SharedPreferences;", "getFloat", "(Ljava/lang/String;F)F",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            auto st = get_sp_peer(a);
            std::string val = st->get_string(a.size() >= 2 ? v.get_string(a[1].obj) : "", "");
            if (val.empty()) return a.size() >= 3 ? a[2] : Value::from_float(0.0f);
            return Value::from_float(std::strtof(val.c_str(), nullptr));
        });
    vm_.register_native("Landroid/content/SharedPreferences;", "getLong", "(Ljava/lang/String;J)J",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            auto st = get_sp_peer(a);
            std::string val = st->get_string(a.size() >= 2 ? v.get_string(a[1].obj) : "", "");
            if (val.empty()) return a.size() >= 3 ? a[2] : Value::from_long(0);
            return Value::from_long(std::strtoll(val.c_str(), nullptr, 10));
        });
    vm_.register_native("Landroid/content/SharedPreferences;", "getStringSet", "(Ljava/lang/String;Ljava/util/Set;)Ljava/util/Set;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 3 && !a[2].is_null()) return a[2];
            return Value::from_obj(v.new_object("Ljava/util/HashSet;"));
        });
    vm_.register_native("Landroid/content/SharedPreferences$Editor;", "putStringSet", "(Ljava/lang/String;Ljava/util/Set;)Landroid/content/SharedPreferences$Editor;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm_.register_native("Landroid/content/SharedPreferences;", "contains", "(Ljava/lang/String;)Z",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            auto st = get_sp_peer(a);
            std::string k = a.size() >= 2 ? v.get_string(a[1].obj) : "";
            return Value::from_bool(st->get_string(k, "\x01__MISSING__") != "\x01__MISSING__");
        });
    vm_.register_native("Landroid/content/SharedPreferences;", "edit", "()Landroid/content/SharedPreferences$Editor;",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            auto ed = v.new_object("Landroid/content/SharedPreferences$Editor;");
            ed->native_peer = get_sp_peer(a);
            return Value::from_obj(ed);
        });
    vm_.register_native("Landroid/content/SharedPreferences$Editor;", "putString", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/SharedPreferences$Editor;",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            get_sp_peer(a)->put_string(v.get_string(a[1].obj), v.get_string(a[2].obj));
            return a[0];
        });
    vm_.register_native("Landroid/content/SharedPreferences$Editor;", "putInt", "(Ljava/lang/String;I)Landroid/content/SharedPreferences$Editor;",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            get_sp_peer(a)->put_int(v.get_string(a[1].obj), a[2].as_int());
            return a[0];
        });
    vm_.register_native("Landroid/content/SharedPreferences$Editor;", "putBoolean", "(Ljava/lang/String;Z)Landroid/content/SharedPreferences$Editor;",
        [get_sp_peer](DalvikVM& v, const std::vector<Value>& a) {
            get_sp_peer(a)->put_bool(v.get_string(a[1].obj), a[2].as_int() != 0);
            return a[0];
        });
    vm_.register_native("Landroid/content/SharedPreferences$Editor;", "apply", "()V",
        [get_sp_peer](DalvikVM&, const std::vector<Value>& a) {
            get_sp_peer(a)->save();
            return Value::null_val();
        });
    vm_.register_native("Landroid/content/SharedPreferences$Editor;", "commit", "()Z",
        [get_sp_peer](DalvikVM&, const std::vector<Value>& a) {
            get_sp_peer(a)->save();
            return Value::from_bool(true);
        });

    // SQLiteDatabase & Cursor
    vm_.register_native("Landroid/database/sqlite/SQLiteDatabase;", "execSQL", "(Ljava/lang/String;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto db = std::static_pointer_cast<EmbeddedSqlDatabase>(a[0].obj->native_peer);
            if (db) db->exec(v.get_string(a[1].obj));
            return Value::null_val();
        });
    vm_.register_native("Landroid/database/sqlite/SQLiteDatabase;", "rawQuery", "(Ljava/lang/String;[Ljava/lang/String;)Landroid/database/Cursor;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto db = std::static_pointer_cast<EmbeddedSqlDatabase>(a[0].obj->native_peer);
            auto res = std::make_shared<SqlResult>(db ? db->exec(v.get_string(a[1].obj)) : SqlResult{});
            auto cur = v.new_object("Landroid/database/Cursor;");
            cur->native_peer = res;
            cur->set_field("pos", Value::from_int(-1));
            return Value::from_obj(cur);
        });
    vm_.register_native("Landroid/database/Cursor;", "moveToFirst", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            auto res = std::static_pointer_cast<SqlResult>(a[0].obj->native_peer);
            if (res && !res->rows.empty()) {
                a[0].obj->set_field("pos", Value::from_int(0));
                return Value::from_bool(true);
            }
            return Value::from_bool(false);
        });
    vm_.register_native("Landroid/database/Cursor;", "moveToNext", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            auto res = std::static_pointer_cast<SqlResult>(a[0].obj->native_peer);
            int p = a[0].obj->get_field("pos").as_int() + 1;
            if (res && p < static_cast<int>(res->rows.size())) {
                a[0].obj->set_field("pos", Value::from_int(p));
                return Value::from_bool(true);
            }
            return Value::from_bool(false);
        });
    vm_.register_native("Landroid/database/Cursor;", "getString", "(I)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto res = std::static_pointer_cast<SqlResult>(a[0].obj->native_peer);
            int p = a[0].obj->get_field("pos").as_int();
            int c = a[1].as_int();
            if (res && p >= 0 && p < static_cast<int>(res->rows.size()) &&
                c >= 0 && c < static_cast<int>(res->rows[p].values.size())) {
                return Value::from_obj(v.new_string(res->rows[p].values[c]));
            }
            return Value::from_obj(v.new_string(""));
        });
    vm_.register_native("Landroid/database/Cursor;", "getCount", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            auto res = std::static_pointer_cast<SqlResult>(a[0].obj->native_peer);
            return Value::from_int(res ? static_cast<int32_t>(res->rows.size()) : 0);
        });
    vm_.register_native("Landroid/database/Cursor;", "close", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });

    // Activity lifecycle & UI
    vm_.register_native("Landroid/app/Activity;", "onCreate", "(Landroid/os/Bundle;)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm_.register_native("Landroid/app/Activity;", "onStart", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm_.register_native("Landroid/app/Activity;", "onResume", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm_.register_native("Landroid/app/Activity;", "setContentView", "(I)V",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            uint32_t res_id = static_cast<uint32_t>(a[1].as_int());
            auto xml = apk_.load_layout(res_id);
            if (xml) {
                auto root = LayoutInflater::inflate(apk_, xml, v, density_);
                set_root_view(root);
            } else {
                OG_LOGW("Activity", "Layout resource not found: " + std::to_string(res_id));
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/app/Activity;", "setContentView", "(Landroid/view/View;)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj && a[1].obj->native_peer) {
                auto node = std::static_pointer_cast<ViewNode>(a[1].obj->native_peer);
                set_root_view(node);
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/app/Activity;", "findViewById", "(I)Landroid/view/View;",
        [this](DalvikVM&, const std::vector<Value>& a) {
            uint32_t id = static_cast<uint32_t>(a[1].as_int());
            if (root_view_) {
                if (auto found = root_view_->find_by_id(id)) {
                    return Value::from_obj(found->vm_object);
                }
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/app/Activity;", "runOnUiThread", "(Ljava/lang/Runnable;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj) {
                v.invoke_method(a[1].obj->class_desc, "run", "()V", {a[1]}, true);
            }
            return Value::null_val();
        });

    // Programmatic View constructors
    auto make_view_ctor = [this](ViewType vt) {
        return [this, vt](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                auto node = std::make_shared<ViewNode>();
                node->type = vt;
                node->vm_object = a[0].obj;
                if (vt == ViewType::Button) {
                    node->bg_color = 0xFF2563EB;
                    node->text_color = 0xFFFFFFFF;
                    node->corner_radius = 10.0f;
                    node->pad_l = node->pad_r = 18.0f;
                    node->pad_t = node->pad_b = 10.0f;
                } else if (vt == ViewType::EditText) {
                    node->bg_color = 0xFFFFFFFF;
                    node->corner_radius = 8.0f;
                    node->pad_l = node->pad_r = 12.0f;
                    node->pad_t = node->pad_b = 10.0f;
                } else if (vt == ViewType::LinearLayout || vt == ViewType::FrameLayout || vt == ViewType::ScrollView) {
                    node->lp_width = -1.0f;
                    node->lp_height = -1.0f;
                }
                a[0].obj->native_peer = node;
            }
            return Value::null_val();
        };
    };
    vm_.register_native("Landroid/view/View;", "<init>", "", make_view_ctor(ViewType::View));
    vm_.register_native("Landroid/widget/LinearLayout;", "<init>", "", make_view_ctor(ViewType::LinearLayout));
    vm_.register_native("Landroid/widget/FrameLayout;", "<init>", "", make_view_ctor(ViewType::FrameLayout));
    vm_.register_native("Landroid/widget/ScrollView;", "<init>", "", make_view_ctor(ViewType::ScrollView));
    vm_.register_native("Landroid/widget/TextView;", "<init>", "", make_view_ctor(ViewType::TextView));
    vm_.register_native("Landroid/widget/Button;", "<init>", "", make_view_ctor(ViewType::Button));
    vm_.register_native("Landroid/widget/EditText;", "<init>", "", make_view_ctor(ViewType::EditText));
    vm_.register_native("Landroid/widget/CheckBox;", "<init>", "", make_view_ctor(ViewType::CheckBox));
    vm_.register_native("Landroid/widget/ProgressBar;", "<init>", "", make_view_ctor(ViewType::ProgressBar));
    vm_.register_native("Landroid/webkit/WebView;", "<init>", "", make_view_ctor(ViewType::WebView));
    vm_.register_native("Landroid/opengl/GLSurfaceView;", "<init>", "", make_view_ctor(ViewType::GLSurfaceView));

    // View & ViewGroup operations
    vm_.register_native("Landroid/view/ViewGroup;", "getChildCount", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj && a[0].obj->native_peer) {
                return Value::from_int(static_cast<int32_t>(
                    std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->children.size()));
            }
            return Value::from_int(0);
        });
    vm_.register_native("Landroid/view/ViewGroup;", "getChildAt", "(I)Landroid/view/View;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                auto p = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                int i = a[1].as_int();
                if (i >= 0 && static_cast<size_t>(i) < p->children.size()) {
                    return Value::from_obj(p->children[i]->vm_object);
                }
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/ViewGroup;", "addView", "",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj && a[0].obj->native_peer && a[1].obj->native_peer) {
                auto p = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                auto c = std::static_pointer_cast<ViewNode>(a[1].obj->native_peer);
                p->add_child(c);
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/widget/LinearLayout;", "setOrientation", "(I)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                auto n = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                n->orientation = (a[1].as_int() == 0) ? Orientation::Horizontal : Orientation::Vertical;
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/View;", "setBackgroundColor", "(I)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->bg_color = static_cast<uint32_t>(a[1].as_int());
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/View;", "setPadding", "(IIII)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 5 && a[0].obj && a[0].obj->native_peer) {
                auto n = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                n->pad_l = static_cast<float>(a[1].as_int());
                n->pad_t = static_cast<float>(a[2].as_int());
                n->pad_r = static_cast<float>(a[3].as_int());
                n->pad_b = static_cast<float>(a[4].as_int());
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/View;", "setId", "(I)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->id = static_cast<uint32_t>(a[1].as_int());
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/View;", "setOnClickListener", "(Landroid/view/View$OnClickListener;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->click_listener = a[1].obj;
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/View;", "setVisibility", "(I)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                auto n = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                int vis = a[1].as_int();
                n->visible = (vis == 0);
                n->gone = (vis == 8);
                request_redraw();
            }
            return Value::null_val();
        });

    // TextView / EditText
    vm_.register_native("Landroid/widget/TextView;", "setText", "",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                auto n = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                if (a[1].kind == ValKind::Int) {
                    n->text = apk_.resources().resolve_string(static_cast<uint32_t>(a[1].as_int()), "");
                } else {
                    n->text = v.to_string(a[1]);
                }
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/widget/TextView;", "getText", "()Ljava/lang/CharSequence;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj && a[0].obj->native_peer) {
                return Value::from_obj(v.new_string(std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->text));
            }
            return Value::from_obj(v.new_string(""));
        });
    vm_.register_native("Landroid/widget/EditText;", "getText", "()Landroid/text/Editable;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj && a[0].obj->native_peer) {
                return Value::from_obj(v.new_string(std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->text));
            }
            return Value::from_obj(v.new_string(""));
        });
    vm_.register_native("Landroid/widget/TextView;", "setTextSize", "(F)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->text_size = a[1].as_float() * density_;
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/widget/TextView;", "setTextColor", "(I)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->text_color = static_cast<uint32_t>(a[1].as_int());
                request_redraw();
            }
            return Value::null_val();
        });

    // WebView (backed by Edge WebView2)
    vm_.register_native("Landroid/webkit/WebView;", "loadUrl", "(Ljava/lang/String;)V",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                auto n = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                n->web_url = v.get_string(a[1].obj);
                webview_host_->navigate(n->web_url);
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/webkit/WebView;", "loadData", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                auto n = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                n->web_html = v.get_string(a[1].obj);
                webview_host_->load_html(n->web_html);
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/webkit/WebView;", "getSettings", "()Landroid/webkit/WebSettings;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Landroid/webkit/WebSettings;"));
        });
    vm_.register_native("Landroid/webkit/WebSettings;", "setJavaScriptEnabled", "(Z)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });

    // Toast
    vm_.register_native("Landroid/widget/Toast;", "makeText", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto t = v.new_object("Landroid/widget/Toast;");
            if (a.size() >= 2) t->str_val = v.to_string(a[1]);
            if (a.size() >= 3) t->set_field("duration", a[2]);
            return Value::from_obj(t);
        });
    vm_.register_native("Landroid/widget/Toast;", "show", "()V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                int dur = a[0].obj->get_field("duration").as_int() == 1 ? 3500 : 2200;
                show_toast(a[0].obj->str_val, dur);
            }
            return Value::null_val();
        });

    // Handler / Looper (synchronous single-process dispatch)
    auto main_looper = vm_.new_object("Landroid/os/Looper;");
    vm_.register_native("Landroid/os/Looper;", "getMainLooper", "()Landroid/os/Looper;",
        [main_looper](DalvikVM&, const std::vector<Value>&) { return Value::from_obj(main_looper); });
    vm_.register_native("Landroid/os/Looper;", "myLooper", "()Landroid/os/Looper;",
        [main_looper](DalvikVM&, const std::vector<Value>&) { return Value::from_obj(main_looper); });
    vm_.register_native("Landroid/os/Looper;", "getThread", "()Ljava/lang/Thread;",
        [](DalvikVM& v, const std::vector<Value>&) { return v.get_static_field("Ljava/lang/Thread;", "__main__"); });
    vm_.register_native("Landroid/os/Handler;", "post", "(Ljava/lang/Runnable;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj) {
                v.invoke_method(a[1].obj->class_desc, "run", "()V", {a[1]}, true);
            }
            return Value::from_bool(true);
        });
    vm_.register_native("Landroid/os/Handler;", "getLooper", "()Landroid/os/Looper;",
        [main_looper](DalvikVM&, const std::vector<Value>&) { return Value::from_obj(main_looper); });
    vm_.register_native("Landroid/os/Handler;", "postDelayed", "(Ljava/lang/Runnable;J)Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });

    // Build / SystemClock / Environment
    vm_.set_static_field("Landroid/os/Build$VERSION;", "SDK_INT", Value::from_int(33));
    vm_.set_static_field("Landroid/os/Build$VERSION;", "RELEASE", Value::from_obj(vm_.new_string("13")));
    vm_.set_static_field("Landroid/os/Build;", "MODEL", Value::from_obj(vm_.new_string("ShvungUp Windows")));
    vm_.set_static_field("Landroid/os/Build;", "MANUFACTURER", Value::from_obj(vm_.new_string("ShvungUp")));
    vm_.set_static_field("Landroid/os/Build;", "BRAND", Value::from_obj(vm_.new_string("ShvungUp")));
    vm_.set_static_field("Landroid/os/Build;", "DEVICE", Value::from_obj(vm_.new_string("shvungup")));
    vm_.register_native("Landroid/os/SystemClock;", "uptimeMillis", "()J",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_long(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        });
    vm_.register_native("Landroid/os/SystemClock;", "elapsedRealtime", "()J",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_long(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        });
    vm_.register_native("Landroid/os/Environment;", "getExternalStorageDirectory", "()Ljava/io/File;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto f = v.new_object("Ljava/io/File;");
            f->str_val = HardwareBridge::get_app_data_dir(apk_.manifest().package_name) + "/sdcard";
            std::filesystem::create_directories(fs_path(f->str_val));
            return Value::from_obj(f);
        });

    // Context: Resources, Configuration, DisplayMetrics, Files, LayoutInflater, SystemServices
    auto make_resources = [this](DalvikVM& v) -> ObjPtr {
        auto res = v.new_object("Landroid/content/res/Resources;");
        return res;
    };
    vm_.register_native("Landroid/content/Context;", "getResources", "()Landroid/content/res/Resources;",
        [make_resources](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(make_resources(v)); });
    vm_.register_native("Landroid/content/Context;", "getTheme", "()Landroid/content/res/Resources$Theme;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/content/res/Resources$Theme;")); });
    vm_.register_native("Landroid/content/Context;", "getPackageManager", "()Landroid/content/pm/PackageManager;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/content/pm/PackageManager;")); });
    vm_.register_native("Landroid/content/Context;", "getFilesDir", "()Ljava/io/File;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto f = v.new_object("Ljava/io/File;");
            f->str_val = HardwareBridge::get_app_data_dir(apk_.manifest().package_name) + "/files";
            std::filesystem::create_directories(fs_path(f->str_val));
            return Value::from_obj(f);
        });
    vm_.register_native("Landroid/content/Context;", "getCacheDir", "()Ljava/io/File;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto f = v.new_object("Ljava/io/File;");
            f->str_val = HardwareBridge::get_app_data_dir(apk_.manifest().package_name) + "/cache";
            std::filesystem::create_directories(fs_path(f->str_val));
            return Value::from_obj(f);
        });
    vm_.register_native("Landroid/content/Context;", "getExternalFilesDir", "",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto f = v.new_object("Ljava/io/File;");
            f->str_val = HardwareBridge::get_app_data_dir(apk_.manifest().package_name) + "/ext_files";
            std::filesystem::create_directories(fs_path(f->str_val));
            return Value::from_obj(f);
        });
    vm_.register_native("Landroid/content/Context;", "checkSelfPermission", "(Ljava/lang/String;)I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(0); }); // PERMISSION_GRANTED
    vm_.register_native("Landroid/content/Context;", "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string svc = a.size() >= 2 ? v.get_string(a[1].obj) : "";
            if (svc == "layout_inflater") return Value::from_obj(v.new_object("Landroid/view/LayoutInflater;"));
            if (svc == "window")          return Value::from_obj(v.new_object("Landroid/view/WindowManager;"));
            if (svc == "clipboard")       return Value::from_obj(v.new_object("Landroid/content/ClipboardManager;"));
            if (svc == "wifi")            return Value::from_obj(v.new_object("Landroid/net/wifi/WifiManager;"));
            if (svc == "connectivity")    return Value::from_obj(v.new_object("Landroid/net/ConnectivityManager;"));
            if (svc == "bluetooth")       return Value::from_obj(v.new_object("Landroid/bluetooth/BluetoothManager;"));
            if (svc == "audio")           return Value::from_obj(v.new_object("Landroid/media/AudioManager;"));
            if (svc == "batterymanager")  return Value::from_obj(v.new_object("Landroid/os/BatteryManager;"));
            if (svc == "camera")          return Value::from_obj(v.new_object("Landroid/hardware/camera2/CameraManager;"));
            if (svc == "location")        return Value::from_obj(v.new_object("Landroid/location/LocationManager;"));
            return Value::from_obj(v.new_object("Ljava/lang/Object;"));
        });
    vm_.register_native("Landroid/content/Context;", "obtainStyledAttributes", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto ta = v.new_object("Landroid/content/res/TypedArray;");
            // Save the int[] styleable attribute array if passed (for real AppCompat theme resolution!)
            for (size_t i = 1; i < a.size(); ++i) {
                if (a[i].kind == ValKind::Object && a[i].obj && a[i].obj->class_desc == "[I") {
                    ta->array_elems = a[i].obj->array_elems;
                    break;
                }
            }
            return Value::from_obj(ta);
        });
    vm_.register_native("Landroid/content/res/TypedArray;", "hasValue", "(I)Z",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                int idx = a[1].as_int();
                if (idx >= 0 && static_cast<size_t>(idx) < a[0].obj->array_elems.size()) {
                    uint32_t attr_id = static_cast<uint32_t>(a[0].obj->array_elems[idx].as_int());
                    if (auto* e = apk_.resources().get_by_id(attr_id)) {
                        if (e->key_name == "windowActionBar" || e->key_name == "windowNoTitle") {
                            return Value::from_bool(true);
                        }
                    }
                }
            }
            return Value::from_bool(true);
        });
    vm_.register_native("Landroid/content/res/TypedArray;", "getBoolean", "(IZ)Z",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                int idx = a[1].as_int();
                if (idx >= 0 && static_cast<size_t>(idx) < a[0].obj->array_elems.size()) {
                    uint32_t attr_id = static_cast<uint32_t>(a[0].obj->array_elems[idx].as_int());
                    if (auto* e = apk_.resources().get_by_id(attr_id)) {
                        if (e->key_name == "windowNoTitle") return Value::from_bool(true);
                        if (e->key_name == "windowActionBar" || e->key_name == "windowActionBarOverlay" ||
                            e->key_name == "windowActionModeOverlay") return Value::from_bool(false);
                    }
                }
            }
            return a.size() >= 3 ? a[2] : Value::from_bool(false);
        });
    vm_.register_native("Landroid/content/res/TypedArray;", "getInt", "(II)I",
        [](DalvikVM&, const std::vector<Value>& a) { return a.size() >= 3 ? a[2] : Value::from_int(0); });
    vm_.register_native("Landroid/content/res/TypedArray;", "getColor", "(II)I",
        [](DalvikVM&, const std::vector<Value>& a) { return a.size() >= 3 ? a[2] : Value::from_int(0); });
    vm_.register_native("Landroid/content/res/TypedArray;", "getResourceId", "(II)I",
        [](DalvikVM&, const std::vector<Value>& a) { return a.size() >= 3 ? a[2] : Value::from_int(0); });
    vm_.register_native("Landroid/content/res/TypedArray;", "recycle", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });

    // Configuration.getLocales() & LocaleList
    vm_.register_native("Landroid/content/res/Configuration;", "getLocales", "()Landroid/os/LocaleList;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/os/LocaleList;")); });
    vm_.register_native("Landroid/os/LocaleList;", "toLanguageTags", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_string("en-US")); });
    vm_.register_native("Landroid/os/LocaleList;", "get", "(I)Ljava/util/Locale;",
        [](DalvikVM& v, const std::vector<Value>&) { return v.get_static_field("Ljava/util/Locale;", "US"); });
    vm_.register_native("Landroid/os/LocaleList;", "size", "()I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(1); });

    // Resources & Configuration & DisplayMetrics
    vm_.register_native("Landroid/content/res/Resources;", "getConfiguration", "()Landroid/content/res/Configuration;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto cfg = v.new_object("Landroid/content/res/Configuration;");
            cfg->set_field("uiMode", Value::from_int(0x10)); // UI_MODE_NIGHT_NO
            cfg->set_field("orientation", Value::from_int(1)); // ORIENTATION_PORTRAIT
            cfg->set_field("fontScale", Value::from_float(1.0f));
            cfg->set_field("screenLayout", Value::from_int(2));
            return Value::from_obj(cfg);
        });
    vm_.register_native("Landroid/content/res/Resources;", "getDisplayMetrics", "()Landroid/util/DisplayMetrics;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto dm = v.new_object("Landroid/util/DisplayMetrics;");
            dm->set_field("density", Value::from_float(density_));
            dm->set_field("scaledDensity", Value::from_float(density_));
            dm->set_field("densityDpi", Value::from_int(static_cast<int32_t>(density_ * 160.0f)));
            dm->set_field("widthPixels", Value::from_int(static_cast<int32_t>(screen_w_)));
            dm->set_field("heightPixels", Value::from_int(static_cast<int32_t>(screen_h_)));
            return Value::from_obj(dm);
        });
    vm_.register_native("Landroid/content/res/Resources;", "getString", "",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            uint32_t id = a.size() >= 2 ? static_cast<uint32_t>(a[1].as_int()) : 0;
            return Value::from_obj(v.new_string(apk_.resources().resolve_string(id, "")));
        });
    vm_.register_native("Landroid/content/res/Resources;", "getColor", "",
        [this](DalvikVM&, const std::vector<Value>& a) {
            uint32_t id = a.size() >= 2 ? static_cast<uint32_t>(a[1].as_int()) : 0;
            return Value::from_int(static_cast<int32_t>(apk_.resources().resolve_color(id, 0xFF000000)));
        });
    vm_.register_native("Landroid/content/res/Resources;", "getDimension", "(I)F",
        [this](DalvikVM&, const std::vector<Value>& a) {
            uint32_t id = a.size() >= 2 ? static_cast<uint32_t>(a[1].as_int()) : 0;
            return Value::from_float(apk_.resources().resolve_dimension(id, density_, 16.0f));
        });
    vm_.register_native("Landroid/content/res/Resources;", "getDimensionPixelSize", "(I)I",
        [this](DalvikVM&, const std::vector<Value>& a) {
            uint32_t id = a.size() >= 2 ? static_cast<uint32_t>(a[1].as_int()) : 0;
            return Value::from_int(static_cast<int32_t>(apk_.resources().resolve_dimension(id, density_, 16.0f)));
        });
    vm_.register_native("Landroid/content/res/Resources;", "getDrawable", "",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/graphics/drawable/Drawable;")); });
    vm_.register_native("Landroid/content/res/Resources;", "getStringArray", "(I)[Ljava/lang/String;",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            uint32_t id = a.size() >= 2 ? static_cast<uint32_t>(a[1].as_int()) : 0;
            if (auto* e = apk_.resources().get_by_id(id); e && e->is_complex) {
                std::vector<std::pair<uint32_t, std::string>> items;
                for (const auto& [k, rv] : e->bag_values) {
                    std::string val = (rv.type == ResValue::TYPE_REFERENCE)
                                          ? apk_.resources().resolve_string(rv.data, "")
                                          : rv.to_string();
                    items.push_back({k, val});
                }
                std::sort(items.begin(), items.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
                auto arr = v.new_array("[Ljava/lang/String;", items.size());
                for (size_t i = 0; i < items.size(); ++i) arr->array_elems[i] = Value::from_obj(v.new_string(items[i].second));
                return Value::from_obj(arr);
            }
            return Value::from_obj(v.new_array("[Ljava/lang/String;", 0));
        });
    vm_.register_native("Landroid/content/res/Resources;", "getIntArray", "(I)[I",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            uint32_t id = a.size() >= 2 ? static_cast<uint32_t>(a[1].as_int()) : 0;
            if (auto* e = apk_.resources().get_by_id(id); e && e->is_complex) {
                std::vector<std::pair<uint32_t, int32_t>> items;
                for (const auto& [k, rv] : e->bag_values) items.push_back({k, static_cast<int32_t>(rv.data)});
                std::sort(items.begin(), items.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
                auto arr = v.new_array("[I", items.size());
                for (size_t i = 0; i < items.size(); ++i) arr->array_elems[i] = Value::from_int(items[i].second);
                return Value::from_obj(arr);
            }
            return Value::from_obj(v.new_array("[I", 0));
        });
    vm_.register_native("Landroid/content/res/Resources;", "getIdentifier", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)I",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 3) {
                if (auto* e = apk_.resources().get_by_name(v.get_string(a[2].obj), v.get_string(a[1].obj))) {
                    return Value::from_int(static_cast<int32_t>(e->id));
                }
            }
            return Value::from_int(0);
        });
    vm_.register_native("Landroid/app/ActionBar;", "setCustomView", "(I)V",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                if (auto xml = apk_.load_layout(static_cast<uint32_t>(a[1].as_int()))) {
                    if (auto n = LayoutInflater::inflate(apk_, xml, v, density_)) {
                        a[0].obj->set_field("customView", Value::from_obj(n->vm_object));
                    }
                }
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/app/ActionBar;", "getCustomView", "()Landroid/view/View;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("customView") : Value::null_val();
        });
    vm_.register_native("Landroid/app/Activity;", "getFragmentManager", "()Landroid/app/FragmentManager;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/app/FragmentManager;")); });
    vm_.register_native("Landroid/app/FragmentManager;", "beginTransaction", "()Landroid/app/FragmentTransaction;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/app/FragmentTransaction;")); });
    vm_.register_native("Landroid/app/FragmentTransaction;", "add", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm_.register_native("Landroid/app/FragmentTransaction;", "replace", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm_.register_native("Landroid/app/FragmentTransaction;", "commit", "()I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(1); });
    vm_.register_native("Landroid/content/res/Resources;", "getResourceName", "(I)Ljava/lang/String;",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            uint32_t id = a.size() >= 2 ? static_cast<uint32_t>(a[1].as_int()) : 0;
            if (auto* e = apk_.resources().get_by_id(id)) {
                return Value::from_obj(v.new_string(apk_.manifest().package_name + ":" + e->type_name + "/" + e->key_name));
            }
            return Value::from_obj(v.new_string("res_" + std::to_string(id)));
        });
    vm_.register_native("Landroid/content/res/Resources;", "getResourceEntryName", "(I)Ljava/lang/String;",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            uint32_t id = a.size() >= 2 ? static_cast<uint32_t>(a[1].as_int()) : 0;
            if (auto* e = apk_.resources().get_by_id(id)) return Value::from_obj(v.new_string(e->key_name));
            return Value::from_obj(v.new_string("res_" + std::to_string(id)));
        });

    // LayoutInflater (CRITICAL for ViewBinding in modern Kotlin/AndroidX apps!)
    vm_.register_native("Landroid/view/LayoutInflater;", "from", "(Landroid/content/Context;)Landroid/view/LayoutInflater;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/view/LayoutInflater;")); });
    vm_.register_native("Landroid/view/LayoutInflater;", "inflate", "",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2) {
                uint32_t res_id = static_cast<uint32_t>(a[1].as_int());
                auto xml = apk_.load_layout(res_id);
                if (xml) {
                    auto node = LayoutInflater::inflate(apk_, xml, v, density_);
                    if (node) {
                        if (a.size() >= 3 && a[2].obj && a[2].obj->native_peer) {
                            bool attach = (a.size() < 4) || (a[3].as_int() != 0);
                            if (attach) {
                                std::static_pointer_cast<ViewNode>(a[2].obj->native_peer)->add_child(node);
                            }
                        }
                        return Value::from_obj(node->vm_object);
                    }
                }
            }
            auto empty = std::make_shared<ViewNode>();
            empty->type = ViewType::LinearLayout;
            empty->vm_object = v.new_object("Landroid/widget/LinearLayout;");
            empty->vm_object->native_peer = empty;
            return Value::from_obj(empty->vm_object);
        });

    // View.findViewById (CRITICAL for ViewBinding!)
    vm_.register_native("Landroid/view/View;", "findViewById", "(I)Landroid/view/View;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                auto node = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                if (auto found = node->find_by_id(static_cast<uint32_t>(a[1].as_int()))) {
                    return Value::from_obj(found->vm_object);
                }
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/View;", "getContext", "()Landroid/content/Context;",
        [this](DalvikVM&, const std::vector<Value>&) {
            return Value::from_obj(current_activity_ ? current_activity_ : app_obj_);
        });
    vm_.register_native("Landroid/view/View;", "getResources", "()Landroid/content/res/Resources;",
        [make_resources](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(make_resources(v)); });
    vm_.register_native("Landroid/view/View;", "getId", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj && a[0].obj->native_peer)
                return Value::from_int(static_cast<int32_t>(std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->id));
            return Value::from_int(-1);
        });
    vm_.register_native("Landroid/view/View;", "post", "(Ljava/lang/Runnable;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj) v.invoke_method(a[1].obj->class_desc, "run", "()V", {a[1]}, true);
            return Value::from_bool(true);
        });

    // Activity helpers: getApplication, getLayoutInflater, getIntent, getWindow, getActionBar, setTitle
    vm_.register_native("Landroid/app/Activity;", "getApplication", "()Landroid/app/Application;",
        [this](DalvikVM&, const std::vector<Value>&) {
            return Value::from_obj(app_obj_);
        });
    vm_.register_native("Landroid/app/Activity;", "getComponentName", "()Landroid/content/ComponentName;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto cn = v.new_object("Landroid/content/ComponentName;");
            cn->set_field("mPackage", Value::from_obj(v.new_string(apk_.manifest().package_name)));
            cn->set_field("mClass", Value::from_obj(v.new_string(apk_.manifest().launcher_activity)));
            return Value::from_obj(cn);
        });
    vm_.register_native("Landroid/content/pm/PackageManager;", "getActivityInfo", "",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto ai = v.new_object("Landroid/content/pm/ActivityInfo;");
            ai->set_field("name", Value::from_obj(v.new_string(apk_.manifest().launcher_activity)));
            ai->set_field("packageName", Value::from_obj(v.new_string(apk_.manifest().package_name)));
            ai->set_field("parentActivityName", Value::null_val());
            ai->set_field("metaData", Value::null_val());
            return Value::from_obj(ai);
        });
    vm_.register_native("Landroid/content/pm/PackageManager;", "getApplicationInfo", "",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto ai = v.new_object("Landroid/content/pm/ApplicationInfo;");
            ai->set_field("packageName", Value::from_obj(v.new_string(apk_.manifest().package_name)));
            ai->set_field("targetSdkVersion", Value::from_int(apk_.manifest().target_sdk));
            return Value::from_obj(ai);
        });
    vm_.register_native("Landroid/app/Activity;", "getLayoutInflater", "()Landroid/view/LayoutInflater;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/view/LayoutInflater;")); });
    vm_.register_native("Landroid/app/Activity;", "getIntent", "()Landroid/content/Intent;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto in = v.new_object("Landroid/content/Intent;");
            in->set_field("action", Value::from_obj(v.new_string("android.intent.action.MAIN")));
            return Value::from_obj(in);
        });
    vm_.register_native("Landroid/app/Activity;", "getWindow", "()Landroid/view/Window;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/view/Window;")); });
    vm_.register_native("Landroid/app/Activity;", "getActionBar", "()Landroid/app/ActionBar;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/app/ActionBar;")); });
    vm_.register_native("Landroid/app/Activity;", "getWindowManager", "()Landroid/view/WindowManager;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/view/WindowManager;")); });
    vm_.register_native("Landroid/app/Activity;", "getPreferences", "(I)Landroid/content/SharedPreferences;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            auto sp = v.new_object("Landroid/content/SharedPreferences;");
            sp->native_peer = get_shared_prefs("activity");
            return Value::from_obj(sp);
        });
    vm_.register_native("Landroid/view/Window;", "getDecorView", "()Landroid/view/View;",
        [this](DalvikVM& v, const std::vector<Value>&) {
            if (root_view_ && root_view_->vm_object) return Value::from_obj(root_view_->vm_object);
            auto decor = std::make_shared<ViewNode>();
            decor->type = ViewType::FrameLayout;
            decor->lp_width = -1; decor->lp_height = -1;
            decor->vm_object = v.new_object("Landroid/widget/FrameLayout;");
            decor->vm_object->native_peer = decor;
            auto content = std::make_shared<ViewNode>();
            content->type = ViewType::FrameLayout;
            content->id = 0x01020002; // android.R.id.content
            content->lp_width = -1; content->lp_height = -1;
            content->vm_object = v.new_object("Landroid/widget/FrameLayout;");
            content->vm_object->native_peer = content;
            decor->add_child(content);
            set_root_view(decor);
            return Value::from_obj(decor->vm_object);
        });
    vm_.register_native("Landroid/view/Window;", "setContentView", "(Landroid/view/View;)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj && a[1].obj->native_peer) {
                set_root_view(std::static_pointer_cast<ViewNode>(a[1].obj->native_peer));
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/Window;", "setContentView", "(I)V",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2) {
                if (auto xml = apk_.load_layout(static_cast<uint32_t>(a[1].as_int()))) {
                    if (auto n = LayoutInflater::inflate(apk_, xml, v, density_)) set_root_view(n);
                }
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/Window;", "findViewById", "(I)Landroid/view/View;",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && root_view_) {
                if (auto f = root_view_->find_by_id(static_cast<uint32_t>(a[1].as_int()))) {
                    return Value::from_obj(f->vm_object);
                }
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/ViewGroup;", "removeAllViews", "()V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj && a[0].obj->native_peer) {
                std::static_pointer_cast<ViewNode>(a[0].obj->native_peer)->children.clear();
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/Window;", "getCallback", "()Landroid/view/Window$Callback;",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                auto cb = a[0].obj->get_field("callback");
                if (!cb.is_null()) return cb;
            }
            return Value::from_obj(current_activity_);
        });
    vm_.register_native("Landroid/view/Window;", "setCallback", "(Landroid/view/Window$Callback;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("callback", a[1]);
            return Value::null_val();
        });
    vm_.register_native("Landroid/view/Window;", "getAttributes", "()Landroid/view/WindowManager$LayoutParams;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/view/WindowManager$LayoutParams;")); });
    vm_.register_native("Landroid/content/Intent;", "getAction", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("action") : Value::null_val();
        });
    vm_.register_native("Landroid/content/Intent;", "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm_.register_native("Landroid/content/Intent;", "getBooleanExtra", "(Ljava/lang/String;Z)Z",
        [](DalvikVM&, const std::vector<Value>& a) { return a.size() >= 3 ? a[2] : Value::from_bool(false); });
    vm_.register_native("Landroid/content/Intent;", "getIntExtra", "(Ljava/lang/String;I)I",
        [](DalvikVM&, const std::vector<Value>& a) { return a.size() >= 3 ? a[2] : Value::from_int(0); });

    // OpenGL ES 2.0 Java bindings (wired to GlesBridge: ANGLE D3D11 or WGL)
    vm_.register_native("Landroid/opengl/GLES20;", "glViewport", "(IIII)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 4) gles_bridge_->viewport(a[0].as_int(), a[1].as_int(), a[2].as_int(), a[3].as_int());
            return Value::null_val();
        });
    vm_.register_native("Landroid/opengl/GLES20;", "glClearColor", "(FFFF)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 4) gles_bridge_->clear_color(a[0].as_float(), a[1].as_float(), a[2].as_float(), a[3].as_float());
            return Value::null_val();
        });
    vm_.register_native("Landroid/opengl/GLES20;", "glClear", "(I)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty()) gles_bridge_->clear(static_cast<uint32_t>(a[0].as_int()));
            return Value::null_val();
        });

    // LocationManager & CameraManager (Camera2) & KeyStore (AndroidKeyStore)
    vm_.register_native("Landroid/location/LocationManager;", "isProviderEnabled", "(Ljava/lang/String;)Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(HardwareBridge::settings().location_enabled); });
    vm_.register_native("Landroid/hardware/camera2/CameraManager;", "getCameraIdList", "()[Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto cams = HardwareBridge::enumerate_cameras();
            auto arr = v.new_array("[Ljava/lang/String;", cams.size());
            for (size_t i = 0; i < cams.size(); ++i) arr->array_elems[i] = Value::from_obj(v.new_string(std::to_string(i)));
            return Value::from_obj(arr);
        });
    vm_.register_native("Ljava/security/KeyStore;", "getInstance", "(Ljava/lang/String;)Ljava/security/KeyStore;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto ks = v.new_object("Ljava/security/KeyStore;");
            if (!a.empty()) ks->str_val = v.get_string(a[0].obj);
            return Value::from_obj(ks);
        });
    vm_.register_native("Ljava/security/KeyStore;", "load", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm_.register_native("Ljava/security/KeyStore;", "containsAlias", "(Ljava/lang/String;)Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });

    // ========================================================================
    // Real Wi-Fi Manager (android.net.wifi.WifiManager / WifiInfo / ScanResult)
    // ========================================================================
    vm_.register_native("Landroid/net/wifi/WifiManager;", "isWifiEnabled", "()Z",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_bool(HardwareBridge::settings().wifi_enabled && HardwareBridge::get_network_status().online);
        });
    vm_.register_native("Landroid/net/wifi/WifiManager;", "getWifiState", "()I",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_int(HardwareBridge::settings().wifi_enabled ? 3 /* WIFI_STATE_ENABLED */ : 1 /* DISABLED */);
        });
    vm_.register_native("Landroid/net/wifi/WifiManager;", "startScan", "()Z",
        [](DalvikVM&, const std::vector<Value>&) {
            if (!HardwareBridge::settings().wifi_enabled) return Value::from_bool(false);
            HardwareBridge::scan_wifi_networks(true);
            return Value::from_bool(true);
        });
    vm_.register_native("Landroid/net/wifi/WifiManager;", "getConnectionInfo", "()Landroid/net/wifi/WifiInfo;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto ns = HardwareBridge::get_network_status();
            auto wi = v.new_object("Landroid/net/wifi/WifiInfo;");
            wi->set_field("ssid", Value::from_obj(v.new_string("\"" + (ns.ssid.empty() ? ns.adapter_name : ns.ssid) + "\"")));
            wi->set_field("rssi", Value::from_int(-100 + ns.wifi_signal / 2));
            wi->set_field("mac", Value::from_obj(v.new_string(ns.mac_address)));
            wi->set_field("ip", Value::from_obj(v.new_string(ns.ipv4_address)));
            return Value::from_obj(wi);
        });
    vm_.register_native("Landroid/net/wifi/WifiInfo;", "getSSID", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("ssid") : Value::from_obj(v.new_string("<unknown ssid>"));
        });
    vm_.register_native("Landroid/net/wifi/WifiInfo;", "getRssi", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("rssi") : Value::from_int(-65);
        });
    vm_.register_native("Landroid/net/wifi/WifiInfo;", "getMacAddress", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("mac") : Value::from_obj(v.new_string("02:00:00:00:00:00"));
        });
    vm_.register_native("Landroid/net/wifi/WifiInfo;", "getLinkSpeed", "()I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(144); });
    vm_.register_native("Landroid/net/wifi/WifiManager;", "getScanResults", "()Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto list = v.new_object("Ljava/util/ArrayList;");
            for (const auto& net : HardwareBridge::scan_wifi_networks(false)) {
                auto sr = v.new_object("Landroid/net/wifi/ScanResult;");
                sr->set_field("SSID", Value::from_obj(v.new_string(net.ssid)));
                sr->set_field("level", Value::from_int(net.rssi_dbm));
                sr->set_field("capabilities", Value::from_obj(v.new_string("[" + net.auth_algo + "]")));
                list->array_elems.push_back(Value::from_obj(sr));
            }
            return Value::from_obj(list);
        });

    // ========================================================================
    // Real ConnectivityManager (android.net.ConnectivityManager / NetworkInfo)
    // ========================================================================
    vm_.register_native("Landroid/net/ConnectivityManager;", "getActiveNetworkInfo", "()Landroid/net/NetworkInfo;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto ns = HardwareBridge::get_network_status();
            auto ni = v.new_object("Landroid/net/NetworkInfo;");
            ni->set_field("connected", Value::from_bool(ns.online));
            ni->set_field("type", Value::from_int(ns.is_wifi ? 1 : (ns.is_ethernet ? 9 : 1)));
            ni->set_field("typeName", Value::from_obj(v.new_string(ns.is_wifi ? "WIFI" : "ETHERNET")));
            return Value::from_obj(ni);
        });
    vm_.register_native("Landroid/net/NetworkInfo;", "isConnected", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("connected") : Value::from_bool(false);
        });
    vm_.register_native("Landroid/net/NetworkInfo;", "isConnectedOrConnecting", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("connected") : Value::from_bool(false);
        });
    vm_.register_native("Landroid/net/NetworkInfo;", "isAvailable", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("connected") : Value::from_bool(false);
        });
    vm_.register_native("Landroid/net/NetworkInfo;", "getType", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("type") : Value::from_int(1);
        });
    vm_.register_native("Landroid/net/NetworkInfo;", "getTypeName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("typeName") : Value::from_obj(v.new_string("WIFI"));
        });
    vm_.register_native("Landroid/net/ConnectivityManager;", "getActiveNetwork", "()Landroid/net/Network;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return HardwareBridge::get_network_status().online ? Value::from_obj(v.new_object("Landroid/net/Network;")) : Value::null_val();
        });
    vm_.register_native("Landroid/net/ConnectivityManager;", "getNetworkCapabilities", "(Landroid/net/Network;)Landroid/net/NetworkCapabilities;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/net/NetworkCapabilities;")); });
    vm_.register_native("Landroid/net/NetworkCapabilities;", "hasCapability", "(I)Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(HardwareBridge::get_network_status().online); });
    vm_.register_native("Landroid/net/NetworkCapabilities;", "hasTransport", "(I)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            auto ns = HardwareBridge::get_network_status();
            int t = a.size() >= 2 ? a[1].as_int() : 1;
            if (t == 1) return Value::from_bool(ns.is_wifi || ns.online); // TRANSPORT_WIFI
            if (t == 3) return Value::from_bool(ns.is_ethernet);          // TRANSPORT_ETHERNET
            return Value::from_bool(false);
        });

    // ========================================================================
    // Real Bluetooth Bridge (BluetoothManager / BluetoothAdapter / BluetoothDevice)
    // ========================================================================
    vm_.register_native("Landroid/bluetooth/BluetoothManager;", "getAdapter", "()Landroid/bluetooth/BluetoothAdapter;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/bluetooth/BluetoothAdapter;")); });
    vm_.register_native("Landroid/bluetooth/BluetoothAdapter;", "getDefaultAdapter", "()Landroid/bluetooth/BluetoothAdapter;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/bluetooth/BluetoothAdapter;")); });
    vm_.register_native("Landroid/bluetooth/BluetoothAdapter;", "isEnabled", "()Z",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_bool(HardwareBridge::settings().bluetooth_enabled && !HardwareBridge::enumerate_bluetooth_radios().empty());
        });
    vm_.register_native("Landroid/bluetooth/BluetoothAdapter;", "getName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto r = HardwareBridge::enumerate_bluetooth_radios();
            return Value::from_obj(v.new_string(r.empty() ? "ShvungUp PC" : r[0].name));
        });
    vm_.register_native("Landroid/bluetooth/BluetoothAdapter;", "getAddress", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto r = HardwareBridge::enumerate_bluetooth_radios();
            return Value::from_obj(v.new_string(r.empty() ? "02:00:00:00:00:00" : r[0].address_or_id));
        });
    vm_.register_native("Landroid/bluetooth/BluetoothAdapter;", "getBondedDevices", "()Ljava/util/Set;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto set = v.new_object("Ljava/util/HashSet;");
            for (const auto& d : HardwareBridge::enumerate_bluetooth_devices(false)) {
                auto dev = v.new_object("Landroid/bluetooth/BluetoothDevice;");
                dev->set_field("name", Value::from_obj(v.new_string(d.name)));
                dev->set_field("address", Value::from_obj(v.new_string(d.address_or_id)));
                dev->set_field("bondState", Value::from_int(d.paired ? 12 /* BOND_BONDED */ : 10));
                set->array_elems.push_back(Value::from_obj(dev));
            }
            return Value::from_obj(set);
        });
    vm_.register_native("Landroid/bluetooth/BluetoothAdapter;", "startDiscovery", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(HardwareBridge::settings().bluetooth_enabled); });
    vm_.register_native("Landroid/bluetooth/BluetoothAdapter;", "cancelDiscovery", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    vm_.register_native("Landroid/bluetooth/BluetoothDevice;", "getName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("name") : Value::from_obj(v.new_string(""));
        });
    vm_.register_native("Landroid/bluetooth/BluetoothDevice;", "getAddress", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("address") : Value::from_obj(v.new_string(""));
        });
    vm_.register_native("Landroid/bluetooth/BluetoothDevice;", "getBondState", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("bondState") : Value::from_int(10);
        });
    vm_.register_native("Landroid/bluetooth/BluetoothAdapter;", "getBluetoothLeScanner", "()Landroid/bluetooth/le/BluetoothLeScanner;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Landroid/bluetooth/le/BluetoothLeScanner;"));
        });
    vm_.register_native("Landroid/bluetooth/le/BluetoothLeScanner;", "startScan", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm_.register_native("Landroid/bluetooth/le/BluetoothLeScanner;", "stopScan", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm_.register_native("Landroid/bluetooth/le/ScanSettings$Builder;", "build", "()Landroid/bluetooth/le/ScanSettings;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/bluetooth/le/ScanSettings;")); });
    vm_.register_native("Landroid/bluetooth/le/ScanSettings$Builder;", "setScanMode", "(I)Landroid/bluetooth/le/ScanSettings$Builder;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm_.register_native("Landroid/bluetooth/le/ScanFilter$Builder;", "build", "()Landroid/bluetooth/le/ScanFilter;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/bluetooth/le/ScanFilter;")); });
    vm_.register_native("Landroid/bluetooth/BluetoothManager;", "getConnectedDevices", "(I)Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto list = v.new_object("Ljava/util/ArrayList;");
            for (const auto& d : HardwareBridge::enumerate_bluetooth_devices(false)) {
                if (!d.connected) continue;
                auto dev = v.new_object("Landroid/bluetooth/BluetoothDevice;");
                dev->set_field("name", Value::from_obj(v.new_string(d.name)));
                dev->set_field("address", Value::from_obj(v.new_string(d.address_or_id)));
                dev->set_field("bondState", Value::from_int(12));
                list->array_elems.push_back(Value::from_obj(dev));
            }
            return Value::from_obj(list);
        });
    vm_.register_native("Landroid/bluetooth/BluetoothDevice;", "connectGatt", "",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/bluetooth/BluetoothGatt;")); });

    // TextUtils, ViewAnimator/ViewSwitcher, NetworkRequest, Activity helpers
    vm_.register_native("Landroid/text/TextUtils;", "isEmpty", "(Ljava/lang/CharSequence;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_bool(a.empty() || a[0].is_null() || v.get_string(a[0].obj).empty());
        });
    vm_.register_native("Landroid/app/Activity;", "requestWindowFeature", "(I)Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    vm_.register_native("Landroid/app/Activity;", "isChild", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm_.register_native("Landroid/net/NetworkRequest$Builder;", "build", "()Landroid/net/NetworkRequest;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/net/NetworkRequest;")); });
    vm_.register_native("Landroid/net/NetworkRequest$Builder;", "addCapability", "(I)Landroid/net/NetworkRequest$Builder;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm_.register_native("Landroid/net/NetworkRequest$Builder;", "addTransportType", "(I)Landroid/net/NetworkRequest$Builder;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm_.register_native("Landroid/widget/ViewAnimator;", "setDisplayedChild", "(I)V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[0].obj->native_peer) {
                auto vn = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                vn->displayed_child = std::clamp(a[1].as_int(), 0, std::max(0, static_cast<int>(vn->children.size()) - 1));
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/widget/ViewAnimator;", "showNext", "()V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj && a[0].obj->native_peer) {
                auto vn = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                if (!vn->children.empty()) vn->displayed_child = (vn->displayed_child + 1) % static_cast<int>(vn->children.size());
                request_redraw();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/widget/ViewAnimator;", "showPrevious", "()V",
        [this](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj && a[0].obj->native_peer) {
                auto vn = std::static_pointer_cast<ViewNode>(a[0].obj->native_peer);
                if (!vn->children.empty()) vn->displayed_child = (vn->displayed_child + static_cast<int>(vn->children.size()) - 1) % static_cast<int>(vn->children.size());
                request_redraw();
            }
            return Value::null_val();
        });

    // ========================================================================
    // AudioManager, BatteryManager, ClipboardManager (Wired live to Windows!)
    // ========================================================================
    vm_.register_native("Landroid/media/AudioManager;", "getStreamMaxVolume", "(I)I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(15); });
    vm_.register_native("Landroid/media/AudioManager;", "getStreamVolume", "(I)I",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_int((HardwareBridge::get_master_volume_percent() * 15 + 50) / 100);
        });
    vm_.register_native("Landroid/media/AudioManager;", "setStreamVolume", "(III)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3) HardwareBridge::set_master_volume_percent((a[2].as_int() * 100) / 15);
            return Value::null_val();
        });
    vm_.register_native("Landroid/os/BatteryManager;", "getIntProperty", "(I)I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(HardwareBridge::get_battery_status().percent); });
    vm_.register_native("Landroid/os/BatteryManager;", "isCharging", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(HardwareBridge::get_battery_status().charging); });
    vm_.register_native("Landroid/content/ClipboardManager;", "getText", "()Ljava/lang/CharSequence;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_string(HardwareBridge::get_clipboard_text())); });
    vm_.register_native("Landroid/content/ClipboardManager;", "setText", "(Ljava/lang/CharSequence;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2) HardwareBridge::set_clipboard_text(v.to_string(a[1]));
            return Value::null_val();
        });

    // Graphics Typeface & Color
    auto def_tf = vm_.new_object("Landroid/graphics/Typeface;");
    vm_.set_static_field("Landroid/graphics/Typeface;", "DEFAULT", Value::from_obj(def_tf));
    vm_.set_static_field("Landroid/graphics/Typeface;", "MONOSPACE", Value::from_obj(def_tf));
    vm_.set_static_field("Landroid/graphics/Typeface;", "SANS_SERIF", Value::from_obj(def_tf));
    vm_.set_static_field("Landroid/graphics/Typeface;", "SERIF", Value::from_obj(def_tf));
    vm_.register_native("Landroid/graphics/Typeface;", "create", "",
        [def_tf](DalvikVM&, const std::vector<Value>&) { return Value::from_obj(def_tf); });
    vm_.register_native("Landroid/graphics/Color;", "parseColor", "(Ljava/lang/String;)I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = a.empty() ? "" : v.get_string(a[0].obj);
            if (!s.empty() && s[0] == '#') {
                try {
                    uint32_t c = static_cast<uint32_t>(std::stoul(s.substr(1), nullptr, 16));
                    if (s.size() == 7) c |= 0xFF000000u;
                    return Value::from_int(static_cast<int32_t>(c));
                } catch (...) {}
            }
            return Value::from_int(static_cast<int32_t>(0xFF000000u));
        });

    // ========================================================================
    // SurfaceView / SurfaceHolder, MediaPlayer & Multi-Activity Intent Navigation
    // ========================================================================
    vm_.register_native("Landroid/view/SurfaceView;", "getHolder", "()Landroid/view/SurfaceHolder;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Landroid/view/SurfaceHolder;"));
        });
    vm_.register_native("Landroid/view/SurfaceHolder;", "addCallback", "(Landroid/view/SurfaceHolder$Callback;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj) {
                v.invoke_method(a[1].obj->class_desc, "surfaceCreated", "(Landroid/view/SurfaceHolder;)V",
                                {a[1], a[0]}, true);
                if (v.has_exception()) v.take_exception();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/media/MediaPlayer;", "create", "",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Landroid/media/MediaPlayer;")); });
    vm_.register_native("Landroid/media/MediaPlayer;", "setOnCompletionListener", "(Landroid/media/MediaPlayer$OnCompletionListener;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("onCompletion", a[1]);
            return Value::null_val();
        });
    vm_.register_native("Landroid/media/MediaPlayer;", "setOnPreparedListener", "(Landroid/media/MediaPlayer$OnPreparedListener;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj) {
                v.invoke_method(a[1].obj->class_desc, "onPrepared", "(Landroid/media/MediaPlayer;)V", {a[1], a[0]}, true);
                if (v.has_exception()) v.take_exception();
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/media/MediaPlayer;", "start", "()V",
        [this](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                auto cb = a[0].obj->get_field("onCompletion");
                if (cb.obj) {
                    v.invoke_method(cb.obj->class_desc, "onCompletion", "(Landroid/media/MediaPlayer;)V", {cb, a[0]}, true);
                    if (v.has_exception()) v.take_exception();
                    request_redraw();
                }
            }
            return Value::null_val();
        });

    vm_.register_native("Landroid/content/Intent;", "<init>", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj && a[2].obj) {
                if (a[2].obj->class_desc == "Ljava/lang/Class;") {
                    a[0].obj->set_field("targetDesc", Value::from_obj(v.new_string(a[2].obj->str_val)));
                } else if (a[2].obj->class_desc == "Ljava/lang/String;") {
                    a[0].obj->set_field("targetDesc", Value::from_obj(v.new_string(DalvikVM::java_name_to_desc(a[2].obj->str_val))));
                }
            }
            return Value::null_val();
        });
    vm_.register_native("Landroid/content/Intent;", "setClass", "(Landroid/content/Context;Ljava/lang/Class;)Landroid/content/Intent;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj && a[2].obj) {
                a[0].obj->set_field("targetDesc", Value::from_obj(v.new_string(a[2].obj->str_val)));
            }
            return a.empty() ? Value::null_val() : a[0];
        });
    vm_.register_native("Landroid/content/Intent;", "setClassName", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj && a[2].obj) {
                a[0].obj->set_field("targetDesc", Value::from_obj(v.new_string(DalvikVM::java_name_to_desc(v.get_string(a[2].obj)))));
            }
            return a.empty() ? Value::null_val() : a[0];
        });

    auto start_activity_fn = [this](DalvikVM& v, const std::vector<Value>& a) -> Value {
        if (a.size() >= 2 && a[1].obj) {
            std::string tdesc = v.get_string(a[1].obj->get_field("targetDesc").obj);
            if (!tdesc.empty() && v.has_class(tdesc)) {
                OG_LOGI("AndroidRuntime", "Navigating via Intent to Activity: " + tdesc);
                auto prev_root = root_view_;
                root_view_.reset();
                focused_view_.reset();
                current_activity_ = v.new_object(tdesc);
                v.invoke_method(tdesc, "<init>", "()V", {Value::from_obj(current_activity_)}, false);
                if (v.has_exception()) v.take_exception();
                v.invoke_method(tdesc, "onCreate", "(Landroid/os/Bundle;)V",
                                {Value::from_obj(current_activity_), Value::null_val()}, true);
                if (v.has_exception()) v.take_exception();
                v.invoke_method(tdesc, "onStart", "()V", {Value::from_obj(current_activity_)}, true);
                if (v.has_exception()) v.take_exception();
                v.invoke_method(tdesc, "onResume", "()V", {Value::from_obj(current_activity_)}, true);
                if (v.has_exception()) v.take_exception();
                if (!root_view_) root_view_ = prev_root;
                request_redraw();
            }
        }
        return Value::null_val();
    };
    vm_.register_native("Landroid/app/Activity;", "startActivity", "(Landroid/content/Intent;)V", start_activity_fn);
    vm_.register_native("Landroid/content/Context;", "startActivity", "(Landroid/content/Intent;)V", start_activity_fn);
}

} // namespace og
