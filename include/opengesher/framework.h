#pragma once

#include "opengesher/common.h"
#include "opengesher/apk.h"
#include "opengesher/vm.h"

namespace og {

class NativeBridge;
class WebView2Host;
class GlesBridge;

// ============================================================================
// Android View Hierarchy
// ============================================================================
enum class ViewType {
    View,
    LinearLayout,
    FrameLayout,
    RelativeLayout,
    ScrollView,
    TextView,
    Button,
    EditText,
    ImageView,
    CheckBox,
    Switch,
    ProgressBar,
    WebView,
    GLSurfaceView
};

enum class Orientation {
    Vertical = 1,
    Horizontal = 0
};

struct RectF {
    float left = 0, top = 0, right = 0, bottom = 0;
    float width() const { return right - left; }
    float height() const { return bottom - top; }
    bool contains(float x, float y) const { return x >= left && x <= right && y >= top && y <= bottom; }
};

struct VectorPathCmd {
    std::string path_data;
    uint32_t fill_color = 0xFF334155;
};

struct ViewNode : public std::enable_shared_from_this<ViewNode> {
    ViewType type = ViewType::View;
    uint32_t id = 0;
    std::string id_name;
    std::string tag_name;

    // Layout parameters (-1 = match_parent, -2 = wrap_content, >= 0 = px)
    float lp_width = -2.0f;
    float lp_height = -2.0f;
    float weight = 0.0f;
    Orientation orientation = Orientation::Vertical;
    int gravity = 0; // 0x11 = center, 0x01 = center_horizontal, 0x10 = center_vertical, 0x05 = right

    // Container / ConstraintLayout / ViewSwitcher metadata
    bool is_constraint_layout = false;
    bool is_guideline = false;
    bool is_table_row = false;
    bool is_view_switcher = false;
    int displayed_child = 0;
    float guide_percent = -1.0f;
    uint32_t constraint_top_to_top = 0;       // 0xFFFFFFFF = parent
    uint32_t constraint_top_to_bottom = 0;
    uint32_t constraint_bottom_to_top = 0;
    uint32_t constraint_bottom_to_bottom = 0;
    uint32_t constraint_start_to_start = 0;
    uint32_t constraint_start_to_end = 0;
    uint32_t constraint_end_to_start = 0;
    uint32_t constraint_end_to_end = 0;

    float pad_l = 0, pad_t = 0, pad_r = 0, pad_b = 0;
    float mar_l = 0, mar_t = 0, mar_r = 0, mar_b = 0;

    // Visual properties
    bool visible = true;
    bool gone = false;
    bool enabled = true;
    bool checked = false;
    bool focused = false;
    bool pressed = false;
    int progress = 50;
    int max_progress = 100;

    uint32_t bg_color = 0x00000000; // ARGB (0 = transparent)
    uint32_t text_color = 0xFF1F2937;
    uint32_t tint_color = 0x00000000;
    float text_size = 16.0f;
    bool text_bold = false;
    float corner_radius = 0.0f;

    std::string text;
    std::string hint;
    std::string image_path;
    std::vector<uint8_t> image_bytes;
    float vector_vp_w = 24.0f;
    float vector_vp_h = 24.0f;
    std::vector<VectorPathCmd> vector_paths;
    std::string web_url;
    std::string web_html;

    float scroll_y = 0.0f;
    float content_height = 0.0f;

    // Computed layout bounds
    float measured_w = 0, measured_h = 0;
    RectF bounds;

    // Tree links & VM bindings
    std::weak_ptr<ViewNode> parent;
    std::vector<std::shared_ptr<ViewNode>> children;
    ObjPtr vm_object;
    ObjPtr click_listener;
    std::function<void(ViewNode&)> native_on_click;

    void add_child(std::shared_ptr<ViewNode> child) {
        child->parent = shared_from_this();
        children.push_back(std::move(child));
    }

    std::shared_ptr<ViewNode> find_by_id(uint32_t target_id);
    std::shared_ptr<ViewNode> hit_test(float x, float y);
    void measure(float avail_w, float avail_h);
    void layout(float left, float top, float right, float bottom);
};

// ============================================================================
// Layout Inflater (Binary AXML -> ViewNode tree)
// ============================================================================
class LayoutInflater {
public:
    static std::shared_ptr<ViewNode> inflate(const ApkPackage& apk,
                                             const std::shared_ptr<XmlNode>& xml,
                                             DalvikVM& vm,
                                             float density = 1.0f);
private:
    static std::shared_ptr<ViewNode> inflate_node(const ApkPackage& apk,
                                                  const std::shared_ptr<XmlNode>& xml,
                                                  DalvikVM& vm,
                                                  float density);
    static ViewType tag_to_view_type(const std::string& tag);
    static float parse_size(const ApkPackage& apk, const XmlAttribute& attr, float density);
    static uint32_t parse_color_str(const std::string& s, uint32_t fallback);
};

// ============================================================================
// Phase 2: WinHTTP Network Bridge (uses Windows Root Certificates!)
// ============================================================================
struct HttpResponse {
    int status_code = 0;
    std::string body;
    std::unordered_map<std::string, std::string> headers;
    std::string error;
};

class WinHttpBridge {
public:
    static HttpResponse request(const std::string& method,
                                const std::string& url,
                                const std::string& body = "",
                                const std::unordered_map<std::string, std::string>& headers = {});
};

// ============================================================================
// Phase 2: SharedPreferences & Embedded SQLite-Compatible Database
// ============================================================================
class SharedPrefsStore {
public:
    explicit SharedPrefsStore(const std::string& app_data_dir, const std::string& name);
    void load();
    void save();

    std::string get_string(const std::string& key, const std::string& def = "") const;
    int32_t get_int(const std::string& key, int32_t def = 0) const;
    bool get_bool(const std::string& key, bool def = false) const;

    void put_string(const std::string& key, const std::string& val);
    void put_int(const std::string& key, int32_t val);
    void put_bool(const std::string& key, bool val);
    void remove(const std::string& key);
    void clear();

private:
    std::string file_path_;
    std::unordered_map<std::string, std::string> values_;
};

struct SqlRow {
    std::vector<std::string> columns;
    std::vector<std::string> values;
};

struct SqlResult {
    bool ok = true;
    std::string error;
    std::vector<std::string> columns;
    std::vector<SqlRow> rows;
    int64_t last_insert_rowid = 0;
    int64_t rows_affected = 0;
};

class EmbeddedSqlDatabase {
public:
    bool open(const std::string& db_path);
    void close();
    SqlResult exec(const std::string& sql);
    SqlResult query(const std::string& table,
                    const std::vector<std::string>& cols = {},
                    const std::string& where_clause = "");
    int64_t insert(const std::string& table, const std::unordered_map<std::string, std::string>& kv);

private:
    struct Table {
        std::string name;
        std::vector<std::string> columns;
        std::vector<std::vector<std::string>> rows;
    };
    void persist();
    void load_from_disk();

    std::string db_path_;
    bool open_ = false;
    std::unordered_map<std::string, Table> tables_;
};

// ============================================================================
// Phase 2: Hardware & Connectivity Bridge (Wi-Fi, Bluetooth, Network, Camera, Audio, Battery)
// ============================================================================
struct HardwareDeviceInfo {
    std::string name;
    std::string address_or_id;
    bool available = false;
    bool connected = false;
    bool paired = false;
};

struct WifiNetworkInfo {
    std::string ssid;
    int signal_quality = 0; // 0..100%
    int rssi_dbm = -100;
    bool secured = false;
    bool connected = false;
    std::string auth_algo;
};

struct NetworkStatusInfo {
    bool online = false;
    bool is_wifi = false;
    bool is_ethernet = false;
    std::string adapter_name;
    std::string ssid;
    int wifi_signal = 0;
    std::string ipv4_address;
    std::string mac_address;
};

struct BatteryStatusInfo {
    int percent = 100; // 0..100
    bool charging = false;
    bool ac_online = true;
    bool has_battery = false;
};

struct GeoLocationInfo {
    double latitude = 31.7683;  // Default: Jerusalem
    double longitude = 35.2137;
    float accuracy_m = 15.0f;
    std::string provider = "fused";
};

struct GoogleAccountInfo {
    bool signed_in = false;
    std::string email;
    std::string display_name;
    std::string account_id;
};

struct HardwareBridgeSettings {
    bool wifi_enabled = true;
    bool bluetooth_enabled = true;
    bool camera_enabled = true;
    bool audio_enabled = true;
    bool location_enabled = true;
    bool clipboard_enabled = true;
    bool gms_enabled = true; // microG-compatible Google Play Services bridge toggle
    int app_zoom_percent = 100; // 50%..250% per-app DPI zoom
};

struct UserProfile {
    std::string id;
    std::string display_name;
};

class HardwareBridge {
public:
    // Cameras & Audio
    static std::vector<HardwareDeviceInfo> enumerate_cameras();
    static std::vector<HardwareDeviceInfo> enumerate_audio_outputs();
    static int get_master_volume_percent();
    static void set_master_volume_percent(int pct);

    // Bluetooth (Local Radios + Paired / Nearby Devices)
    static std::vector<HardwareDeviceInfo> enumerate_bluetooth_radios();
    static std::vector<HardwareDeviceInfo> enumerate_bluetooth_devices(bool active_inquiry = false);

    // Wi-Fi & Network (Real Windows WLAN + IPHelper APIs)
    static NetworkStatusInfo get_network_status();
    static std::vector<WifiNetworkInfo> scan_wifi_networks(bool trigger_scan = false);

    // Battery, Clipboard, System Settings Shortcuts
    static BatteryStatusInfo get_battery_status();
    static std::string get_clipboard_text();
    static void set_clipboard_text(const std::string& text);
    static void play_notification_beep();
    static void open_windows_settings(const std::string& uri); // e.g. "ms-settings:bluetooth", "ms-settings:network-wifi"

    // Location & Google Account (microG-compatible, isolated per profile)
    static GeoLocationInfo get_current_location();
    static GoogleAccountInfo get_google_account();
    static bool set_google_account(const std::string& email, const std::string& display_name);

    // Multi-Profile Account Separation (like Android Work / Personal users)
    static std::string get_root_data_dir();
    static std::vector<UserProfile> list_profiles();
    static std::string active_profile_id();
    static std::string active_profile_name();
    static bool set_active_profile(const std::string& profile_id, bool persist = true);
    static bool create_profile(const std::string& profile_id, const std::string& display_name);
    static bool delete_profile(const std::string& profile_id);

    // Persistent bridge toggle settings
    static HardwareBridgeSettings& settings();
    static void load_settings();
    static void save_settings();

    static std::string get_app_data_dir(const std::string& package_name);
};

// ============================================================================
// Phase 2: WebView2 Host Bridge (Embeds Microsoft Edge WebView2 in Win32 HWND)
// ============================================================================
class WebView2Host {
public:
    WebView2Host();
    ~WebView2Host();

    bool initialize(void* parent_hwnd);
    void set_bounds(int x, int y, int w, int h);
    void navigate(const std::string& url);
    void load_html(const std::string& html);
    void set_visible(bool visible);
    bool is_available() const { return available_; }
    const std::string& current_url() const { return current_url_; }
    const std::string& current_html() const { return current_html_; }

private:
    void* parent_hwnd_ = nullptr;
    void* child_hwnd_ = nullptr;
    bool available_ = false;
    std::string current_url_;
    std::string current_html_;
};

// ============================================================================
// Android Runtime Instance (Hosts 1 APK inside 1 Windows process)
// ============================================================================
struct ToastMessage {
    std::string text;
    std::chrono::steady_clock::time_point expires_at;
};

class AndroidRuntime {
public:
    AndroidRuntime();
    ~AndroidRuntime();

    bool load_apk(const std::string& apk_path);
    bool start_launcher_activity();
    void stop();

    // UI events from Win32 window
    void on_resize(float width, float height);
    void on_pointer_down(float x, float y);
    void on_pointer_up(float x, float y);
    void on_scroll(float delta_y);
    void on_char_input(uint32_t codepoint);
    void on_key_down(uint32_t vk_code);

    // State accessors for renderer
    const ApkPackage& apk() const { return apk_; }
    DalvikVM& vm() { return vm_; }
    NativeBridge& native_bridge() { return *native_bridge_; }
    WebView2Host& webview_host() { return *webview_host_; }
    GlesBridge& gles_bridge() { return *gles_bridge_; }

    std::shared_ptr<ViewNode> root_view() const { return root_view_; }
    void set_root_view(std::shared_ptr<ViewNode> root);
    std::shared_ptr<ViewNode> focused_view() const { return focused_view_; }
    std::string active_toast() const;
    void show_toast(const std::string& msg, int duration_ms = 2500);
    std::string app_title() const;

    void set_invalidate_callback(std::function<void()> cb) { invalidate_cb_ = std::move(cb); }
    void request_redraw();
    void attach_host_hwnd(void* hwnd);
    void set_effective_scale(float s) { effective_scale_ = s; sync_webview_overlay(); }

    std::shared_ptr<SharedPrefsStore> get_shared_prefs(const std::string& name);
    std::shared_ptr<EmbeddedSqlDatabase> open_database(const std::string& name);

    float screen_width() const { return screen_w_; }
    float screen_height() const { return screen_h_; }
    float density() const { return density_; }

private:
    void register_android_framework();
    void register_gms_stubs();
    void init_special_views(const std::shared_ptr<ViewNode>& root);
    void sync_webview_overlay();
    bool launch_activity_class(const std::string& act_desc);

    ApkPackage apk_;
    DalvikVM vm_;
    std::unique_ptr<NativeBridge> native_bridge_;
    std::unique_ptr<WebView2Host> webview_host_;
    std::unique_ptr<GlesBridge> gles_bridge_;

    ObjPtr app_obj_;
    ObjPtr current_activity_;
    std::shared_ptr<ViewNode> root_view_;
    std::shared_ptr<ViewNode> focused_view_;
    std::shared_ptr<ViewNode> pressed_view_;
    ToastMessage toast_;

    std::unordered_map<std::string, std::shared_ptr<SharedPrefsStore>> prefs_;
    std::unordered_map<std::string, std::shared_ptr<EmbeddedSqlDatabase>> dbs_;

    float screen_w_ = 420.0f;
    float screen_h_ = 780.0f;
    float density_ = 1.25f;
    float effective_scale_ = 1.0f;
    void* host_hwnd_ = nullptr;
    std::function<void()> invalidate_cb_;
};

// Registers microG / Google Play Services compatibility stubs
void register_gms_stubs_on_vm(DalvikVM& vm);

} // namespace og
