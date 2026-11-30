#pragma once

#include "opengesher/common.h"
#include "opengesher/apk.h"
#include "opengesher/vm.h"

namespace og {

// ============================================================================
// Bionic / Android NDK Symbol Shims
// ============================================================================
class BionicShims {
public:
    static void* resolve_symbol(const std::string& name);
    static std::vector<std::string> exported_symbols();
};

// ============================================================================
// ELF64 Loader (Supports EM_X86_64 and EM_AARCH64)
// ============================================================================
enum class ElfArch {
    Unknown = 0,
    X86_64  = 62,
    AArch64 = 183
};

struct LoadedElf {
    std::string name;
    ElfArch arch = ElfArch::Unknown;
    uint8_t* image_base = nullptr;
    size_t image_size = 0;
    uint64_t load_bias = 0;
    std::unordered_map<std::string, uint64_t> exports; // symbol -> runtime address
    std::vector<std::string> needed_libs;
    std::vector<uint64_t> init_funcs;
    std::unordered_map<uint64_t, std::string> external_trampolines; // addr -> symbol name (for ARM64 calls)

    ~LoadedElf();
};

class ElfLoader {
public:
    static std::shared_ptr<LoadedElf> load_from_memory(const std::string& name,
                                                       const std::vector<uint8_t>& bytes);
    static uint64_t call_x86_64_sysv(uint64_t func_addr,
                                     uint64_t a0 = 0, uint64_t a1 = 0, uint64_t a2 = 0,
                                     uint64_t a3 = 0, uint64_t a4 = 0, uint64_t a5 = 0);
};

// ============================================================================
// ARM64 (AArch64) In-Process Execution Engine
// ============================================================================
class Arm64Engine {
public:
    using HostCallHandler = std::function<uint64_t(uint64_t target_addr, uint64_t* x_regs)>;

    Arm64Engine();
    ~Arm64Engine();

    void set_host_call_handler(HostCallHandler h) { host_handler_ = std::move(h); }

    uint64_t call(uint64_t entry_addr,
                  uint64_t x0 = 0, uint64_t x1 = 0, uint64_t x2 = 0, uint64_t x3 = 0,
                  uint64_t x4 = 0, uint64_t x5 = 0, uint64_t x6 = 0, uint64_t x7 = 0);

    uint64_t instructions_executed() const { return insn_count_; }

private:
    uint64_t x_[31]{};
    double d_[32]{}; // Scalar double / single-precision FP registers (V0..V31 low 64 bits)
    uint64_t sp_ = 0;
    uint64_t pc_ = 0;
    bool flag_n_ = false, flag_z_ = false, flag_c_ = false, flag_v_ = false;
    std::vector<uint8_t> stack_;
    HostCallHandler host_handler_;
    uint64_t insn_count_ = 0;
};

// ============================================================================
// JNI 1.6 Bridge + Native Library Manager
// ============================================================================
class NativeBridge {
public:
    NativeBridge();
    ~NativeBridge();

    void attach(const ApkPackage* apk, DalvikVM* vm);
    bool load_library(const std::string& lib_name);
    bool load_library_bytes(const std::string& lib_name, const std::vector<uint8_t>& elf_bytes);

    bool invoke_jni_method(const std::string& class_desc,
                           const std::string& method_name,
                           const std::string& proto_desc,
                           const std::vector<Value>& args,
                           Value& out_ret);

    size_t loaded_library_count() const { return libs_.size(); }
    static std::string mangle_jni_name(const std::string& class_desc, const std::string& method_name);

    // Handle table helpers used by JNIEnv callbacks
    uint64_t to_jobject(ObjPtr obj);
    ObjPtr from_jobject(uint64_t handle) const;
    DalvikVM* vm() const { return vm_; }

private:
    const ApkPackage* apk_ = nullptr;
    DalvikVM* vm_ = nullptr;
    std::unordered_map<std::string, std::shared_ptr<LoadedElf>> libs_;
    std::unordered_map<uint64_t, ObjPtr> jni_handles_;
    uint64_t next_handle_ = 0x1000;
    Arm64Engine arm64_;
    void* jni_env_ptr_ = nullptr;
    void* java_vm_ptr_ = nullptr;
};

// ============================================================================
// OpenGL ES 2.0/3.0 -> Windows WGL / ANGLE Bridge
// ============================================================================
class GlesBridge {
public:
    GlesBridge();
    ~GlesBridge();

    bool initialize(void* hwnd);
    void shutdown();
    void viewport(int x, int y, int w, int h);
    void clear_color(float r, float g, float b, float a);
    void clear(uint32_t mask);
    void swap_buffers();

    bool is_initialized() const { return initialized_; }
    bool using_angle() const { return using_angle_; }
    std::string renderer_info() const { return renderer_info_; }

private:
    void* hwnd_ = nullptr;
    void* hdc_ = nullptr;
    void* hglrc_ = nullptr;
    bool initialized_ = false;
    bool using_angle_ = false;
    std::string renderer_info_;
};

} // namespace og
