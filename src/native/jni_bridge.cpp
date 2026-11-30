#include "opengesher/native_bridge.h"

namespace og {

// Minimal JNI 1.6 function table wired directly to NativeBridge + DalvikVM
struct JniEnvTable {
    void* reserved0;
    void* reserved1;
    void* reserved2;
    void* reserved3;
    int (*GetVersion)(void* env);
    uint64_t (*FindClass)(void* env, const char* name);
    uint64_t (*NewStringUTF)(void* env, const char* utf);
    const char* (*GetStringUTFChars)(void* env, uint64_t str, uint8_t* isCopy);
    NativeBridge* bridge;
};

static int jni_GetVersion(void*) { return 0x00010006; } // JNI_VERSION_1_6

static uint64_t jni_FindClass(void* env, const char* name) {
    auto* tbl = *reinterpret_cast<JniEnvTable**>(env);
    if (!tbl || !tbl->bridge || !tbl->bridge->vm() || !name) return 0;
    auto c = tbl->bridge->vm()->new_object("Ljava/lang/Class;");
    c->str_val = "L" + std::string(name) + ";";
    return tbl->bridge->to_jobject(c);
}

static uint64_t jni_NewStringUTF(void* env, const char* utf) {
    auto* tbl = *reinterpret_cast<JniEnvTable**>(env);
    if (!tbl || !tbl->bridge || !tbl->bridge->vm()) return 0;
    return tbl->bridge->to_jobject(tbl->bridge->vm()->new_string(utf ? utf : ""));
}

static const char* jni_GetStringUTFChars(void* env, uint64_t str, uint8_t* isCopy) {
    auto* tbl = *reinterpret_cast<JniEnvTable**>(env);
    if (isCopy) *isCopy = 0;
    if (!tbl || !tbl->bridge) return "";
    auto o = tbl->bridge->from_jobject(str);
    return o ? o->str_val.c_str() : "";
}

NativeBridge::NativeBridge() {
    auto* tbl = new JniEnvTable{};
    tbl->GetVersion = &jni_GetVersion;
    tbl->FindClass = &jni_FindClass;
    tbl->NewStringUTF = &jni_NewStringUTF;
    tbl->GetStringUTFChars = &jni_GetStringUTFChars;
    tbl->bridge = this;
    auto** env = new JniEnvTable*(tbl);
    jni_env_ptr_ = env;
    java_vm_ptr_ = env;

    arm64_.set_host_call_handler([this](uint64_t target, uint64_t* x) -> uint64_t {
        // Dispatch ARM64 calls to Bionic shims
        for (const auto& [_, elf] : libs_) {
            auto it = elf->external_trampolines.find(target);
            if (it != elf->external_trampolines.end()) {
                if (it->second == "__android_log_write") {
                    Logger::instance().log(LogLevel::Info,
                                           reinterpret_cast<const char*>(x[1]),
                                           reinterpret_cast<const char*>(x[2]));
                    return 0;
                }
            }
        }
        return 0;
    });
}

NativeBridge::~NativeBridge() {
    if (jni_env_ptr_) {
        auto** env = reinterpret_cast<JniEnvTable**>(jni_env_ptr_);
        delete *env;
        delete env;
        jni_env_ptr_ = nullptr;
    }
}

void NativeBridge::attach(const ApkPackage* apk, DalvikVM* vm) {
    apk_ = apk;
    vm_ = vm;
}

uint64_t NativeBridge::to_jobject(ObjPtr obj) {
    if (!obj) return 0;
    uint64_t h = next_handle_++;
    jni_handles_[h] = std::move(obj);
    return h;
}

ObjPtr NativeBridge::from_jobject(uint64_t handle) const {
    auto it = jni_handles_.find(handle);
    return it != jni_handles_.end() ? it->second : nullptr;
}

std::string NativeBridge::mangle_jni_name(const std::string& class_desc, const std::string& method_name) {
    std::string cls = class_desc;
    if (cls.size() >= 2 && cls.front() == 'L' && cls.back() == ';') {
        cls = cls.substr(1, cls.size() - 2);
    }
    std::string out = "Java_";
    for (char c : cls) {
        if (c == '/' || c == '.') out.push_back('_');
        else if (c == '_') out += "_1";
        else out.push_back(c);
    }
    out.push_back('_');
    for (char c : method_name) {
        if (c == '_') out += "_1";
        else out.push_back(c);
    }
    return out;
}

bool NativeBridge::load_library(const std::string& lib_name) {
    if (libs_.find(lib_name) != libs_.end()) return true;
    if (!apk_) return false;

    std::string so_name = "lib" + lib_name + ".so";
    // Prefer x86_64 first (runs natively via SysV trampoline), then arm64-v8a (runs on Arm64Engine)
    const char* abis[] = {"x86_64", "arm64-v8a"};
    for (const char* abi : abis) {
        std::string entry = std::string("lib/") + abi + "/" + so_name;
        std::vector<uint8_t> bytes;
        if (apk_->read_file(entry, bytes)) {
            return load_library_bytes(lib_name, bytes);
        }
    }
    OG_LOGW("NativeBridge", "Native library not found in APK: " + so_name);
    return false;
}

bool NativeBridge::load_library_bytes(const std::string& lib_name, const std::vector<uint8_t>& elf_bytes) {
    auto elf = ElfLoader::load_from_memory(lib_name, elf_bytes);
    if (!elf) return false;
    libs_[lib_name] = elf;

    // Invoke JNI_OnLoad if exported
    auto it = elf->exports.find("JNI_OnLoad");
    if (it != elf->exports.end()) {
        uint64_t ver = 0;
        if (elf->arch == ElfArch::X86_64) {
            ver = ElfLoader::call_x86_64_sysv(it->second, reinterpret_cast<uint64_t>(java_vm_ptr_), 0);
        } else if (elf->arch == ElfArch::AArch64) {
            ver = arm64_.call(it->second, reinterpret_cast<uint64_t>(java_vm_ptr_), 0);
        }
        OG_LOGI("NativeBridge", "JNI_OnLoad(" + lib_name + ") returned 0x" + ([&]() {
            char b[16]; std::snprintf(b, sizeof(b), "%llx", static_cast<unsigned long long>(ver)); return std::string(b);
        })());
    }
    return true;
}

bool NativeBridge::invoke_jni_method(const std::string& class_desc,
                                     const std::string& method_name,
                                     const std::string& proto_desc,
                                     const std::vector<Value>& args,
                                     Value& out_ret) {
    std::string sym = mangle_jni_name(class_desc, method_name);
    for (const auto& [name, elf] : libs_) {
        auto it = elf->exports.find(sym);
        if (it == elf->exports.end()) continue;

        uint64_t jargs[6]{};
        jargs[0] = reinterpret_cast<uint64_t>(jni_env_ptr_);
        jargs[1] = (!args.empty() && args[0].obj) ? to_jobject(args[0].obj) : 0;
        for (size_t i = 0; i < args.size() && i < 4; ++i) {
            // Static native methods pass args starting at args[0] into jargs[2..]
            // Instance native methods pass `this` in args[0], rest in args[1..]
            // Detect static vs instance via args count vs proto params
            int expected_instance = DalvikVM::count_proto_args(proto_desc, false);
            bool is_static = (static_cast<int>(args.size()) < expected_instance);
            size_t src_idx = is_static ? i : (i + 1);
            if (src_idx >= args.size()) break;
            const auto& v = args[src_idx];
            jargs[2 + i] = (v.kind == ValKind::Object) ? to_jobject(v.obj) : static_cast<uint64_t>(v.raw);
        }

        uint64_t raw_ret = 0;
        if (elf->arch == ElfArch::X86_64) {
            raw_ret = ElfLoader::call_x86_64_sysv(it->second, jargs[0], jargs[1], jargs[2], jargs[3], jargs[4], jargs[5]);
        } else if (elf->arch == ElfArch::AArch64) {
            raw_ret = arm64_.call(it->second, jargs[0], jargs[1], jargs[2], jargs[3], jargs[4], jargs[5]);
        }

        // Convert return type according to proto
        auto rp = proto_desc.rfind(')');
        std::string rtype = (rp != std::string::npos) ? proto_desc.substr(rp + 1) : "V";
        if (rtype == "V") out_ret = Value::null_val();
        else if (rtype == "I" || rtype == "Z" || rtype == "B" || rtype == "S" || rtype == "C")
            out_ret = Value::from_int(static_cast<int32_t>(raw_ret));
        else if (rtype == "J") out_ret = Value::from_long(static_cast<int64_t>(raw_ret));
        else if (!rtype.empty() && (rtype[0] == 'L' || rtype[0] == '['))
            out_ret = Value::from_obj(from_jobject(raw_ret));
        else
            out_ret = Value::from_int(static_cast<int32_t>(raw_ret));

        return true;
    }
    return false;
}

} // namespace og
