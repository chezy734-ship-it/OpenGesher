#include "opengesher/common.h"
#include "opengesher/apk.h"
#include "opengesher/dex.h"
#include "opengesher/vm.h"
#include "opengesher/framework.h"
#include "opengesher/native_bridge.h"
#include "opengesher/platform.h"

#include <iostream>
#include <algorithm>
#include <cstdlib>
#include <cassert>
#include <windows.h>
#include <shellapi.h>
#include <psapi.h>

namespace {

double current_ram_mb() {
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    }
    return 0.0;
}

// ============================================================================
// Self-Test Helpers: Minimal Valid ELF64 Builder (x86_64 & AArch64)
// ============================================================================
std::vector<uint8_t> build_test_elf64(uint16_t machine,
                                      const std::string& sym_name,
                                      const std::vector<uint8_t>& code_bytes) {
    // Layout:
    // 0x0000: ELF64 Ehdr (64B)
    // 0x0040: 1 Phdr PT_LOAD (56B)
    // 0x0100: .text code_bytes
    // 0x0200: .strtab ("\0" + sym_name + "\0")
    // 0x0280: .symtab (2 * 24B: null + exported symbol)
    // 0x0300: 3 Shdr (null, .symtab, .strtab)
    std::vector<uint8_t> buf(0x400, 0);
    auto w16 = [&](size_t off, uint16_t v) { std::memcpy(&buf[off], &v, 2); };
    auto w32 = [&](size_t off, uint32_t v) { std::memcpy(&buf[off], &v, 4); };
    auto w64 = [&](size_t off, uint64_t v) { std::memcpy(&buf[off], &v, 8); };

    // ELF Header
    buf[0] = 0x7F; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    buf[4] = 2; // ELFCLASS64
    buf[5] = 1; // ELFDATA2LSB
    buf[6] = 1; // EV_CURRENT
    w16(16, 3);       // ET_DYN
    w16(18, machine); // EM_X86_64 or EM_AARCH64
    w32(20, 1);       // EV_CURRENT
    w64(32, 0x40);    // e_phoff
    w64(40, 0x300);   // e_shoff
    w16(52, 64);      // e_ehsize
    w16(54, 56);      // e_phentsize
    w16(56, 1);       // e_phnum
    w16(58, 64);      // e_shentsize
    w16(60, 3);       // e_shnum
    w16(62, 2);       // e_shstrndx

    // PT_LOAD covering [0x0, 0x400)
    w32(0x40 + 0, 1);     // PT_LOAD
    w32(0x40 + 4, 7);     // PF_R | PF_W | PF_X
    w64(0x40 + 8, 0);     // p_offset
    w64(0x40 + 16, 0);    // p_vaddr
    w64(0x40 + 24, 0);    // p_paddr
    w64(0x40 + 32, 0x400);// p_filesz
    w64(0x40 + 40, 0x400);// p_memsz
    w64(0x40 + 48, 0x1000);

    // Code at 0x100
    std::memcpy(&buf[0x100], code_bytes.data(), code_bytes.size());

    // .strtab at 0x200
    buf[0x200] = 0;
    std::memcpy(&buf[0x201], sym_name.c_str(), sym_name.size() + 1);

    // .symtab at 0x280 (entry 1 at 0x280 + 24)
    w32(0x280 + 24 + 0, 1);     // st_name = 1
    buf[0x280 + 24 + 4] = 0x12; // STB_GLOBAL | STT_FUNC
    w16(0x280 + 24 + 6, 1);     // st_shndx = 1
    w64(0x280 + 24 + 8, 0x100); // st_value = 0x100
    w64(0x280 + 24 + 16, code_bytes.size());

    // Shdr[1]: .symtab
    size_t s1 = 0x300 + 64;
    w32(s1 + 4, 11);      // SHT_DYNSYM
    w64(s1 + 24, 0x280);  // sh_offset
    w64(s1 + 32, 48);     // sh_size
    w32(s1 + 40, 2);      // sh_link -> section 2 (.strtab)
    w64(s1 + 56, 24);     // sh_entsize

    // Shdr[2]: .strtab
    size_t s2 = 0x300 + 128;
    w32(s2 + 4, 3);       // SHT_STRTAB
    w64(s2 + 24, 0x200);  // sh_offset
    w64(s2 + 32, 0x80);   // sh_size

    return buf;
}

int run_self_tests() {
    using namespace og;
    int passed = 0;
    auto check = [&](bool cond, const char* name) {
        if (!cond) {
            std::cerr << "[FAIL] " << name << "\n";
            std::exit(1);
        }
        std::cout << "[PASS] " << name << "\n";
        ++passed;
    };

    std::cout << "=== ShvungUp Full 3-Phase Self-Test Suite ===\n";

    // --- Phase 1: Dalvik VM + Java Stdlib ---
    {
        DalvikVM vm;
        auto sb = vm.new_object("Ljava/lang/StringBuilder;");
        vm.invoke_method("Ljava/lang/StringBuilder;", "<init>", "()V", {Value::from_obj(sb)}, false);
        vm.invoke_method("Ljava/lang/StringBuilder;", "append", "(Ljava/lang/String;)Ljava/lang/StringBuilder;",
                         {Value::from_obj(sb), Value::from_obj(vm.new_string("Shalom "))}, true);
        vm.invoke_method("Ljava/lang/StringBuilder;", "append", "(I)Ljava/lang/StringBuilder;",
                         {Value::from_obj(sb), Value::from_int(2026)}, true);
        auto res = vm.invoke_method("Ljava/lang/StringBuilder;", "toString", "()Ljava/lang/String;",
                                    {Value::from_obj(sb)}, true);
        check(vm.get_string(res.obj) == "Shalom 2026", "Phase 1: Dalvik VM StringBuilder + Java stdlib");
    }

    // --- Phase 1: View Layout Engine ---
    {
        auto root = std::make_shared<ViewNode>();
        root->type = ViewType::LinearLayout;
        root->lp_width = -1; root->lp_height = -1;
        auto btn = std::make_shared<ViewNode>();
        btn->type = ViewType::Button;
        btn->id = 0x7f080001;
        btn->text = "Click Me";
        root->add_child(btn);
        root->measure(400, 800);
        root->layout(0, 0, 400, 800);
        check(root->find_by_id(0x7f080001) == btn, "Phase 1: ViewNode findViewById");
        check(root->hit_test(20, 20) == btn, "Phase 1: ViewNode measure/layout/hit_test");
    }

    // --- Phase 2: Embedded SQLite + SharedPreferences ---
    {
        std::string tmp_dir = HardwareBridge::get_app_data_dir("org.shvungup.selftest");
        SharedPrefsStore sp(tmp_dir, "prefs");
        sp.put_string("user", "Israel");
        sp.put_int("visits", 42);
        sp.save();

        SharedPrefsStore sp2(tmp_dir, "prefs");
        sp2.load();
        check(sp2.get_string("user") == "Israel" && sp2.get_int("visits") == 42,
              "Phase 2: SharedPreferences disk persistence");

        EmbeddedSqlDatabase db;
        db.open(tmp_dir + "/test.db");
        db.exec("DROP TABLE IF EXISTS notes");
        db.exec("CREATE TABLE notes (id INT, title TEXT)");
        db.exec("INSERT INTO notes (id, title) VALUES (1, 'ShvungUp Works')");
        auto r = db.exec("SELECT title FROM notes WHERE id = 1");
        check(r.ok && r.rows.size() == 1 && r.rows[0].values[0] == "ShvungUp Works",
              "Phase 2: Embedded SQLite CREATE/INSERT/SELECT/WHERE");
        db.close();
    }

    // --- Phase 2: Real Connectivity & Hardware Android APIs (Wi-Fi, BT, Net, Audio, Battery) ---
    {
        auto net = HardwareBridge::get_network_status();
        auto bat = HardwareBridge::get_battery_status();
        auto aud = HardwareBridge::enumerate_audio_outputs();
        auto bts = HardwareBridge::enumerate_bluetooth_radios();
        auto cams = HardwareBridge::enumerate_cameras();
        std::cout << "  [INFO] Net online=" << net.online << " ip=" << net.ipv4_address
                  << " | cams=" << cams.size() << " audio=" << aud.size()
                  << " bt_radios=" << bts.size() << " battery=" << bat.percent << "%\n";

        AndroidRuntime rt;
        auto wifi_mgr = rt.vm().invoke_method("Landroid/content/Context;", "getSystemService",
            "(Ljava/lang/String;)Ljava/lang/Object;",
            {Value::null_val(), Value::from_obj(rt.vm().new_string("wifi"))}, false);
        auto wifi_st = rt.vm().invoke_method("Landroid/net/wifi/WifiManager;", "getWifiState", "()I", {wifi_mgr}, true);
        auto bt_adp = rt.vm().invoke_method("Landroid/bluetooth/BluetoothAdapter;", "getDefaultAdapter",
            "()Landroid/bluetooth/BluetoothAdapter;", {}, false);
        auto bt_devs = rt.vm().invoke_method("Landroid/bluetooth/BluetoothAdapter;", "getBondedDevices",
            "()Ljava/util/Set;", {bt_adp}, true);
        auto bat_mgr = rt.vm().invoke_method("Landroid/content/Context;", "getSystemService",
            "(Ljava/lang/String;)Ljava/lang/Object;",
            {Value::null_val(), Value::from_obj(rt.vm().new_string("batterymanager"))}, false);
        auto bat_cap = rt.vm().invoke_method("Landroid/os/BatteryManager;", "getIntProperty", "(I)I",
            {bat_mgr, Value::from_int(4)}, true);
        check(wifi_st.as_int() == 3 && !bt_devs.is_null() && bat_cap.as_int() >= 0 && bat_cap.as_int() <= 100,
              "Phase 2: WifiManager, BluetoothAdapter & BatteryManager Windows bridges");

        auto gms = rt.vm().invoke_method("Lcom/google/android/gms/common/GoogleApiAvailability;",
                                         "getInstance", "()Lcom/google/android/gms/common/GoogleApiAvailability;", {}, false);
        auto avail = rt.vm().invoke_method("Lcom/google/android/gms/common/GoogleApiAvailability;",
                                           "isGooglePlayServicesAvailable", "(Landroid/content/Context;)I",
                                           {gms, Value::null_val()}, true);
        // Test expanded microG Location, FCM & Google Maps SDK bridges
        auto fused = rt.vm().invoke_method("Lcom/google/android/gms/location/LocationServices;",
            "getFusedLocationProviderClient", "(Landroid/content/Context;)Lcom/google/android/gms/location/FusedLocationProviderClient;",
            {Value::null_val()}, false);
        auto loc_task = rt.vm().invoke_method("Lcom/google/android/gms/location/FusedLocationProviderClient;",
            "getLastLocation", "()Lcom/google/android/gms/tasks/Task;", {fused}, true);
        auto loc_obj = rt.vm().invoke_method("Lcom/google/android/gms/tasks/Task;",
            "getResult", "()Ljava/lang/Object;", {loc_task}, true);
        auto lat = rt.vm().invoke_method("Landroid/location/Location;", "getLatitude", "()D", {loc_obj}, true);

        auto fcm = rt.vm().invoke_method("Lcom/google/firebase/messaging/FirebaseMessaging;",
            "getInstance", "()Lcom/google/firebase/messaging/FirebaseMessaging;", {}, false);
        auto tok_task = rt.vm().invoke_method("Lcom/google/firebase/messaging/FirebaseMessaging;",
            "getToken", "()Lcom/google/android/gms/tasks/Task;", {fcm}, true);
        auto tok_obj = rt.vm().invoke_method("Lcom/google/android/gms/tasks/Task;",
            "getResult", "()Ljava/lang/Object;", {tok_task}, true);
        check(!loc_obj.is_null() && lat.as_double() > 29.0 && !rt.vm().get_string(tok_obj.obj).empty(),
              "Phase 2: microG FusedLocationProviderClient, Tasks & FirebaseMessaging (FCM)");

        // Test Logcat diagnostic file export
        std::string test_log = HardwareBridge::get_app_data_dir("org.shvungup.selftest") + "/test_export.log";
        check(ShellIntegration::export_diagnostic_logs(test_log) && std::filesystem::exists(fs_path(test_log)),
              "Phase 2: Diagnostic & Logcat file export");
    }

    // --- Phase 3: ELF64 x86_64 Native Execution via SysV ABI Trampoline ---
    {
        // Linux SysV x86_64 machine code for:
        // int Java_com_demo_Native_add(JNIEnv* rdi, jobject rsi, int edx, int ecx) { return edx + ecx; }
        // lea eax, [rdx + rcx] ; 8d 04 0a
        // ret                  ; c3
        std::vector<uint8_t> x64_code = { 0x8D, 0x04, 0x0A, 0xC3 };
        auto elf_bytes = build_test_elf64(62 /* EM_X86_64 */, "Java_com_demo_Native_add", x64_code);

        DalvikVM vm;
        NativeBridge nb;
        nb.attach(nullptr, &vm);
        check(nb.load_library_bytes("demo_x64", elf_bytes), "Phase 3: ELF64 x86_64 load_library_bytes");

        Value ret;
        bool invoked = nb.invoke_jni_method("Lcom/demo/Native;", "add", "(II)I",
                                            {Value::from_int(17), Value::from_int(25)}, ret);
        check(invoked && ret.as_int() == 42, "Phase 3: ELF64 x86_64 JNI SysV trampoline call (17 + 25 = 42)");
    }

    // --- Phase 3: ELF64 ARM64 (aarch64) Execution via Built-In Arm64Engine ---
    {
        // AArch64 machine code for:
        // int Java_com_demo_Arm_mulAdd(JNIEnv* x0, jobject x1, int w2, int w3) { return w2 * w3 + 10; }
        // mul w0, w2, w3  -> madd w0, w2, w3, wzr = 0x1B037C40
        // add w0, w0, #10 -> 0x11002800
        // ret             -> 0xD65F03C0
        uint32_t insns[3] = { 0x1B037C40u, 0x11002800u, 0xD65F03C0u };
        std::vector<uint8_t> arm_code(sizeof(insns));
        std::memcpy(arm_code.data(), insns, sizeof(insns));
        auto elf_bytes = build_test_elf64(183 /* EM_AARCH64 */, "Java_com_demo_Arm_mulAdd", arm_code);

        DalvikVM vm;
        NativeBridge nb;
        nb.attach(nullptr, &vm);
        check(nb.load_library_bytes("demo_arm64", elf_bytes), "Phase 3: ELF64 ARM64 load_library_bytes");

        Value ret;
        bool invoked = nb.invoke_jni_method("Lcom/demo/Arm;", "mulAdd", "(II)I",
                                            {Value::from_int(6), Value::from_int(7)}, ret);
        check(invoked && ret.as_int() == 52, "Phase 3: ELF64 ARM64 JNI call via Arm64Engine (6 * 7 + 10 = 52)");
    }

    // --- Phase 3: Bionic POSIX Shims (mmap, clock_gettime, TLS, api_level) ---
    {
        check(BionicShims::resolve_symbol("__android_log_print") != nullptr &&
              BionicShims::resolve_symbol("mmap") != nullptr &&
              BionicShims::resolve_symbol("clock_gettime") != nullptr &&
              BionicShims::resolve_symbol("pthread_key_create") != nullptr &&
              BionicShims::resolve_symbol("android_get_device_api_level") != nullptr,
              "Phase 3: Bionic libc / POSIX-to-Win32 NDK symbol resolution");
    }

    // --- Phase 3: ARM64 CSEL & SDIV Engine Test ---
    {
        // AArch64: sdiv w0, w2, w3 (0x1AC30C40); ret (0xD65F03C0) -> 84 / 4 = 21
        uint32_t insns[2] = { 0x1AC30C40u, 0xD65F03C0u };
        std::vector<uint8_t> arm_code(sizeof(insns));
        std::memcpy(arm_code.data(), insns, sizeof(insns));
        auto elf_bytes = build_test_elf64(183, "Java_com_demo_Arm_div", arm_code);
        DalvikVM vm; NativeBridge nb; nb.attach(nullptr, &vm);
        nb.load_library_bytes("demo_div", elf_bytes);
        Value ret;
        bool ok = nb.invoke_jni_method("Lcom/demo/Arm;", "div", "(II)I", {Value::from_int(84), Value::from_int(4)}, ret);
        check(ok && ret.as_int() == 21, "Phase 3: ARM64 SDIV instruction execution (84 / 4 = 21)");
    }

    // --- Phase 4: Multi-Profile Account Separation & Display Zoom ---
    {
        std::string orig_prof = HardwareBridge::active_profile_id();
        int orig_zoom = HardwareBridge::settings().app_zoom_percent;

        HardwareBridge::set_active_profile("personal", false);
        std::string personal_dir = HardwareBridge::get_app_data_dir("com.example.test");
        auto personal_acc = HardwareBridge::get_google_account();

        HardwareBridge::create_profile("selftest_work", "SelfTest Work");
        HardwareBridge::set_active_profile("selftest_work", false);
        std::string work_dir = HardwareBridge::get_app_data_dir("com.example.test");
        HardwareBridge::set_google_account("selftest.work@example.com", "SelfTest Work");
        auto work_acc = HardwareBridge::get_google_account();

        HardwareBridge::set_active_profile("personal", false);
        auto personal_acc_after = HardwareBridge::get_google_account();
        check(personal_dir != work_dir &&
              work_dir.find("selftest_work") != std::string::npos &&
              work_acc.email == "selftest.work@example.com" &&
              personal_acc_after.email == personal_acc.email,
              "Phase 4: Multi-profile data & Google account isolation");

        HardwareBridge::delete_profile("selftest_work");
        HardwareBridge::set_active_profile(orig_prof, false);

        HardwareBridge::settings().app_zoom_percent = 135;
        HardwareBridge::save_settings();
        HardwareBridge::load_settings();
        D2DRenderer r;
        r.set_zoom_scale(0.10f);
        float z_min = r.zoom_scale();
        r.set_zoom_scale(5.00f);
        float z_max = r.zoom_scale();
        check(HardwareBridge::settings().app_zoom_percent == 135 &&
              z_min >= 0.49f && z_min <= 0.51f &&
              z_max >= 2.49f && z_max <= 2.51f,
              "Phase 4: Display zoom persistence & clamping (50%..250%)");

        HardwareBridge::settings().app_zoom_percent = orig_zoom;
        HardwareBridge::save_settings();
    }

    std::cout << "=== ALL " << passed << " SELF-TESTS PASSED ===\n";
    return 0;
}

} // namespace

int main(int, char**) {
    using namespace og;

    // Attach to parent terminal if invoked from CLI without redirected pipes; zero console box when double-clicked!
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!hOut || hOut == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            FILE* fp = nullptr;
            freopen_s(&fp, "CONOUT$", "w", stdout);
            freopen_s(&fp, "CONOUT$", "w", stderr);
        }
    }

    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    std::vector<std::string> args;
    if (wargv) {
        for (int i = 0; i < wargc; ++i) args.push_back(wide_to_utf8(wargv[i]));
        LocalFree(wargv);
    }

    std::string apk_to_run;
    std::string screenshot_path;
    std::vector<std::pair<float, float>> sim_clicks;
    bool headless_run = false;
    bool inspect_only = false;

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--self-test") {
            return run_self_tests();
        } else if (arg == "--screenshot" && i + 1 < args.size()) {
            screenshot_path = args[++i];
        } else if (arg == "--zoom" && i + 1 < args.size()) {
            int pct = std::clamp(std::atoi(args[++i].c_str()), 50, 250);
            HardwareBridge::load_settings();
            HardwareBridge::settings().app_zoom_percent = pct;
            HardwareBridge::save_settings();
        } else if (arg == "--profile" && i + 1 < args.size()) {
            std::string pid = args[++i];
            HardwareBridge::create_profile(pid, pid);
            HardwareBridge::set_active_profile(pid, false);
        } else if (arg == "--list-profiles") {
            auto profs = HardwareBridge::list_profiles();
            std::string cur = HardwareBridge::active_profile_id();
            std::cout << "=== ShvungUp Account Profiles ===\n";
            for (const auto& p : profs) {
                std::cout << (p.id == cur ? "* " : "  ") << p.id << " | " << p.display_name << "\n";
            }
            return 0;
        } else if (arg == "--create-profile" && i + 1 < args.size()) {
            std::string pid = args[++i];
            HardwareBridge::create_profile(pid, pid);
            HardwareBridge::set_active_profile(pid, true);
            std::cout << "Created and switched active profile to: " << pid << "\n";
            return 0;
        } else if (arg == "--click" && i + 1 < args.size()) {
            std::string xy = args[++i];
            auto comma = xy.find(',');
            if (comma != std::string::npos) {
                sim_clicks.push_back({std::strtof(xy.substr(0, comma).c_str(), nullptr),
                                      std::strtof(xy.substr(comma + 1).c_str(), nullptr)});
            }
        } else if (arg == "--install") {
            return ShellIntegration::install_application(false) ? 0 : 1;
        } else if (arg == "--install-silent") {
            return ShellIntegration::install_application(true) ? 0 : 1;
        } else if (arg == "--uninstall") {
            return ShellIntegration::uninstall_application(true, false) ? 0 : 1;
        } else if (arg == "--uninstall-silent") {
            return ShellIntegration::uninstall_application(false, true) ? 0 : 1;
        } else if (arg == "--log-file" && i + 1 < args.size()) {
            Logger::instance().set_min_level(LogLevel::Debug);
            Logger::instance().set_live_log_file(fs_path(args[++i]));
        } else if (arg == "--export-logs" && i + 1 < args.size()) {
            bool ok = ShellIntegration::export_diagnostic_logs(args[++i]);
            std::cout << (ok ? "Logs exported.\n" : "Failed to export logs.\n");
            return ok ? 0 : 1;
        } else if (arg == "--register-apk") {
            bool ok = ShellIntegration::register_apk_association(ShellIntegration::current_exe_path());
            std::cout << (ok ? "Registered .apk association successfully.\n" : "Failed to register .apk association.\n");
            return ok ? 0 : 1;
        } else if (arg == "--unregister-apk") {
            ShellIntegration::unregister_apk_association();
            std::cout << "Unregistered .apk association.\n";
            return 0;
        } else if (arg == "--hardware") {
            auto net = HardwareBridge::get_network_status();
            auto wifi = HardwareBridge::scan_wifi_networks(false);
            auto bt_r = HardwareBridge::enumerate_bluetooth_radios();
            auto bt_d = HardwareBridge::enumerate_bluetooth_devices(false);
            auto cams = HardwareBridge::enumerate_cameras();
            auto aud  = HardwareBridge::enumerate_audio_outputs();
            auto bat  = HardwareBridge::get_battery_status();
            std::cout << "=== ShvungUp Live Hardware & Connectivity Status ===\n"
                      << "Network:   " << (net.online ? "Online" : "Offline")
                      << " | Adapter=" << net.adapter_name << " | IP=" << net.ipv4_address
                      << " | MAC=" << net.mac_address << "\n"
                      << "Wi-Fi:     SSID=" << (net.ssid.empty() ? "(none/ethernet)" : net.ssid)
                      << " | Signal=" << net.wifi_signal << "% | Visible APs=" << wifi.size() << "\n"
                      << "Bluetooth: Radios=" << bt_r.size() << " | Paired Devices=" << bt_d.size() << "\n"
                      << "Cameras:   " << cams.size() << "\n"
                      << "Audio:     " << aud.size() << " output(s) | Volume=" << HardwareBridge::get_master_volume_percent() << "%\n"
                      << "Battery:   " << bat.percent << "% | Charging=" << (bat.charging ? "yes" : "no")
                      << " | AC=" << (bat.ac_online ? "yes" : "no") << "\n";
            for (const auto& w : wifi) {
                std::cout << "  [Wi-Fi] " << (w.connected ? "* " : "  ") << w.ssid
                          << " (" << w.signal_quality << "%, " << w.auth_algo << ")\n";
            }
            for (const auto& b : bt_d) {
                std::cout << "  [BT]    " << (b.connected ? "* " : "  ") << b.name
                          << " (" << b.address_or_id << ")\n";
            }
            return 0;
        } else if (arg == "--info") {
            inspect_only = true;
        } else if (arg == "--headless") {
            headless_run = true;
        } else if (arg == "--verbose") {
            Logger::instance().set_min_level(LogLevel::Debug);
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "ShvungUp v" OPENGESHER_VERSION " - Single-Process Android APK Runtime for Windows\n"
                      << "Usage:\n"
                      << "  shvungup.exe                     Open Launcher Dashboard\n"
                      << "  shvungup.exe <app.apk>           Run APK in a single Windows process\n"
                      << "  shvungup.exe --info <app.apk>    Inspect APK manifest, DEX, and native libs\n"
                      << "  shvungup.exe --headless <app.apk> Run APK lifecycle headless (for CI/testing)\n"
                      << "  shvungup.exe --zoom <50..250>     Set & save app zoom percent\n"
                      << "  shvungup.exe --profile <id>       Run inside an isolated account profile\n"
                      << "  shvungup.exe --list-profiles      List isolated account profiles\n"
                      << "  shvungup.exe --create-profile <id> Create & activate an account profile\n"
                      << "  shvungup.exe --screenshot <out.png> Render initial or clicked screen to PNG\n"
                      << "  shvungup.exe --click <x,y>        Simulate tap before --screenshot/--headless\n"
                      << "  shvungup.exe --install            Install to Windows Apps & Start Menu\n"
                      << "  shvungup.exe --uninstall          Cleanly uninstall ShvungUp from Windows\n"
                      << "  shvungup.exe --log-file <out.log> Stream live verbose Logcat to file\n"
                      << "  shvungup.exe --hardware           Print live Wi-Fi, BT, Camera, Audio & Battery\n"
                      << "  shvungup.exe --register-apk      Register .apk double-click association\n"
                      << "  shvungup.exe --unregister-apk    Remove .apk file association\n"
                      << "  shvungup.exe --self-test         Run built-in 3-phase test suite\n";
            return 0;
        } else if (arg[0] != '-') {
            apk_to_run = arg;
        }
    }

    if (inspect_only && !apk_to_run.empty()) {
        ApkPackage pkg;
        if (!pkg.load(apk_to_run)) return 1;
        const auto& m = pkg.manifest();
        std::cout << "Package:    " << m.package_name << "\n"
                  << "App Label:  " << m.app_label << "\n"
                  << "Version:    " << m.version_name << " (" << m.version_code << ")\n"
                  << "SDK:        min=" << m.min_sdk << " target=" << m.target_sdk << "\n"
                  << "Launcher:   " << m.launcher_activity << "\n"
                  << "Resources:  " << pkg.resources().entry_count() << " entries\n"
                  << "DEX files:  " << pkg.dex_entries().size() << "\n"
                  << "Native .so: " << pkg.native_lib_entries().size() << "\n";
        return 0;
    }

    if (headless_run && !apk_to_run.empty()) {
        auto t0 = std::chrono::steady_clock::now();
        AndroidRuntime rt;
        if (!rt.load_apk(apk_to_run)) return 1;
        if (!rt.start_launcher_activity()) return 1;
        auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        char perf_buf[128];
        std::snprintf(perf_buf, sizeof(perf_buf), "startup=%lldms | RAM=%.2fMB",
                      static_cast<long long>(elapsed_ms), current_ram_mb());
        const uint64_t vm_ns = rt.vm().execution_nanos();
        char vm_buf[96];
        std::snprintf(vm_buf, sizeof(vm_buf), " | VM time=%.1fms (%.2f M insn/s)",
                      vm_ns / 1e6,
                      vm_ns ? (static_cast<double>(rt.vm().instructions_executed()) * 1e9 / static_cast<double>(vm_ns) / 1e6)
                            : 0.0);
        std::cout << "Headless launch OK: " << rt.app_title()
                  << " | " << perf_buf
                  << vm_buf
                  << " | VM instructions=" << rt.vm().instructions_executed()
                  << " | Native libs=" << rt.native_bridge().loaded_library_count() << "\n";
        if (auto root = rt.root_view()) {
            std::function<void(const std::shared_ptr<ViewNode>&, int)> dump = [&](const std::shared_ptr<ViewNode>& n, int d) {
                std::cout << std::string(d * 2, ' ') << "- [" << n->tag_name << "] id=0x"
                          << std::hex << n->id << std::dec
                          << " (" << static_cast<int>(n->bounds.left) << "," << static_cast<int>(n->bounds.top)
                          << " -> " << static_cast<int>(n->bounds.right) << "," << static_cast<int>(n->bounds.bottom) << ")"
                          << (n->gone ? " GONE" : (!n->visible ? " INVIS" : ""))
                          << (n->click_listener ? (" CLICK=" + n->click_listener->class_desc) : (n->native_on_click ? " NATIVE_CLICK" : ""))
                          << " text=\"" << n->text << "\"\n";
                for (const auto& c : n->children) dump(c, d + 1);
            };
            for (auto [cx, cy] : sim_clicks) {
                std::cout << ">>> Simulating click at (" << cx << ", " << cy << ") <<<\n";
                rt.on_pointer_down(cx, cy);
                rt.on_pointer_up(cx, cy);
            }
            if (auto cur_root = rt.root_view()) dump(cur_root, 0);
        }
        return 0;
    }

    if (!screenshot_path.empty()) {
        HardwareBridge::load_settings();
        float z = std::clamp(HardwareBridge::settings().app_zoom_percent, 50, 250) / 100.0f;
        float sys_scale = 1.0f;
        if (HDC sdc = GetDC(nullptr)) {
            sys_scale = std::max(1.0f, static_cast<float>(GetDeviceCaps(sdc, LOGPIXELSX)) / 96.0f);
            ReleaseDC(nullptr, sdc);
        }
        AndroidRuntime rt;
        rt.set_effective_scale(sys_scale * z);
        rt.on_resize(440.0f / z, 840.0f / z);
        if (!apk_to_run.empty()) {
            if (!rt.load_apk(apk_to_run) || !rt.start_launcher_activity()) return 1;
            rt.on_resize(440.0f / z, 840.0f / z);
        } else {
            LauncherDashboard::populate(rt, nullptr, nullptr, nullptr);
            rt.on_resize(440.0f / z, 840.0f / z);
        }
        for (auto [cx, cy] : sim_clicks) {
            rt.on_pointer_down(cx, cy);
            rt.on_pointer_up(cx, cy);
        }
        D2DRenderer renderer;
        renderer.set_zoom_scale(z);
        bool ok = renderer.render_to_png(rt, screenshot_path, 440, 840);
        std::cout << (ok ? ("Saved screenshot: " + screenshot_path + "\n") : "Screenshot failed!\n");
        return ok ? 0 : 1;
    }

    // GUI Single-Process Mode
    HardwareBridge::load_settings();
    AndroidRuntime runtime;
    Win32AppWindow window;

    auto profile_suffix = []() -> std::string {
        if (HardwareBridge::active_profile_id() == "personal") return "";
        return " [" + HardwareBridge::active_profile_name() + "]";
    };

    auto launch_apk = [&](const std::string& path) {
        if (runtime.load_apk(path) && runtime.start_launcher_activity()) {
            window.set_title(runtime.app_title() + profile_suffix() + " - ShvungUp");
        } else {
            runtime.show_toast("Failed to load APK: " + path);
        }
    };

    if (!window.create("ShvungUp - Android Runtime for Windows" + profile_suffix(), 440, 840)) {
        OG_LOGE("Main", "Failed to create Win32 window");
        return 1;
    }

    window.set_on_drop_apk(launch_apk);

    if (!apk_to_run.empty()) {
        launch_apk(apk_to_run);
    } else {
        LauncherDashboard::populate(runtime, window.hwnd(), launch_apk,
                                    [&window](float z) { window.apply_zoom(z, true); });
    }

    return window.run_loop(runtime);
}
