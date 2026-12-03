#pragma once

#include <unordered_set>
#include "opengesher/common.h"
#include "opengesher/dex.h"

namespace og {

class DalvikVM;
struct VmObject;
using ObjPtr = std::shared_ptr<VmObject>;

enum class ValKind : uint8_t {
    Null = 0,
    Int,
    Long,
    Float,
    Double,
    Object
};

struct Value {
    ValKind kind = ValKind::Null;
    int64_t raw = 0;
    ObjPtr obj;

    static Value null_val() { return Value{}; }
    static Value from_int(int32_t v) { Value r; r.kind = ValKind::Int; r.raw = v; return r; }
    static Value from_bool(bool b) { return from_int(b ? 1 : 0); }
    static Value from_long(int64_t v) { Value r; r.kind = ValKind::Long; r.raw = v; return r; }
    static Value from_float(float f) {
        Value r; r.kind = ValKind::Float;
        uint32_t bits = 0; std::memcpy(&bits, &f, 4);
        r.raw = static_cast<int32_t>(bits);
        return r;
    }
    static Value from_double(double d) {
        Value r; r.kind = ValKind::Double;
        uint64_t bits = 0; std::memcpy(&bits, &d, 8);
        r.raw = static_cast<int64_t>(bits);
        return r;
    }
    static Value from_obj(ObjPtr o) {
        Value r;
        if (!o) { r.kind = ValKind::Null; return r; }
        r.kind = ValKind::Object;
        r.obj = std::move(o);
        return r;
    }

    int32_t as_int() const { return static_cast<int32_t>(raw); }
    int64_t as_long() const { return raw; }
    float as_float() const {
        uint32_t bits = static_cast<uint32_t>(raw);
        float f = 0.0f; std::memcpy(&f, &bits, 4);
        return f;
    }
    double as_double() const {
        uint64_t bits = static_cast<uint64_t>(raw);
        double d = 0.0; std::memcpy(&d, &bits, 8);
        return d;
    }
    bool is_null() const { return kind == ValKind::Null || (kind == ValKind::Object && !obj); }
};

struct VmObject {
    std::string class_desc;
    std::unordered_map<std::string, Value> fields;
    std::string str_val;              // For java/lang/String, StringBuilder, etc.
    std::vector<Value> array_elems;   // For array types "[..."
    std::vector<std::pair<Value, Value>> map_entries; // Type-preserving HashMap storage
    std::string array_elem_type;
    std::shared_ptr<void> native_peer;
    std::unique_ptr<std::recursive_mutex> monitor; // Lazily allocated only on monitor-enter (saves ~48B/obj!)

    void lock_monitor() {
        if (!monitor) monitor = std::make_unique<std::recursive_mutex>();
        monitor->lock();
    }
    void unlock_monitor() {
        if (monitor) monitor->unlock();
    }

    Value get_field(const std::string& name) const {
        auto it = fields.find(name);
        return it != fields.end() ? it->second : Value::null_val();
    }
    void set_field(const std::string& name, Value v) {
        fields[name] = std::move(v);
    }
};

using NativeMethodFn = std::function<Value(DalvikVM&, const std::vector<Value>&)>;

struct VmMethod {
    std::string class_desc;
    std::string name;
    std::string proto_desc;
    uint32_t access_flags = 0;
    const DexFile* dex = nullptr;
    const DexEncodedMethod* dex_method = nullptr;
    NativeMethodFn native_fn;
};

struct VmClass {
    std::string desc;
    std::string super_desc = "Ljava/lang/Object;";
    std::vector<std::string> interfaces;
    bool clinit_done = false;
    bool dex_members_materialized = false;
    const DexFile* dex_source = nullptr;
    const DexClassDef* dex_def = nullptr;
    std::unordered_map<std::string, Value> static_fields;
    std::unordered_map<std::string, std::shared_ptr<VmMethod>> methods; // key: name + proto
    // Interpreter fast path: resolved method per DEX method id (nullptr = known missing).
    // Keyed by the DexMethodId itself, not its index: indices are per DEX file, so an index-only
    // key makes calls in one multidex file resolve to another file's method (getSystemService ->
    // getPackageName). The DexMethodId lives in its owning DexFile, so its address is a stable,
    // unique (file, index) identity.
    std::unordered_map<const DexMethodId*, std::shared_ptr<VmMethod>> dispatch;
};

// Optional hook for external JNI / ELF native library lookup
using JniResolverFn = std::function<bool(DalvikVM&, const std::string& class_desc,
                                         const std::string& method_name,
                                         const std::string& proto_desc,
                                         const std::vector<Value>& args,
                                         Value& out_ret)>;

class DalvikVM {
public:
    DalvikVM();

    // Load DEX bytecode into the VM
    bool load_dex(std::shared_ptr<DexFile> dex);

    // Class & native method registration
    bool has_class(const std::string& desc) const { return classes_.find(desc) != classes_.end(); }
    std::shared_ptr<VmClass> ensure_class(const std::string& desc,
                                          const std::string& super_desc = "Ljava/lang/Object;");
    void register_native(const std::string& class_desc,
                         const std::string& method_name,
                         const std::string& proto_desc, // "" matches any proto
                         NativeMethodFn fn);

    void set_jni_resolver(JniResolverFn fn) { jni_resolver_ = std::move(fn); }

    // Snapshot of the interpreted call stack (outermost first) as (class_desc, method_name).
    // Throwable.getStackTrace() builds StackTraceElements from it, so loggers that walk the
    // stack (Timber and friends) see real frames instead of an empty array.
    std::vector<std::pair<std::string, std::string>> capture_stack() const;

    // Generic signature declared by the class in its dex (empty when it has none).
    // Backs Class.getGenericSuperclass()/getGenericInterfaces() and java.lang.reflect.Type.
    std::string class_signature_of(const std::string& class_desc);

    // Declared instance fields (name, type descriptor) straight from the dex class definition;
    // Class.getDeclaredFields feeds Gson's reflective adapter with it.
    std::vector<std::pair<std::string, std::string>> class_instance_fields(const std::string& desc);

    // Object helpers
    ObjPtr new_object(const std::string& class_desc);
    ObjPtr new_string(const std::string& utf8);
    ObjPtr new_array(const std::string& array_desc, size_t len);
    ObjPtr get_class_object(const std::string& class_desc);
    std::string get_string(const ObjPtr& obj) const;
    std::string to_string(const Value& v);

    // Type checking
    bool is_instance_of(const std::string& sub_desc, const std::string& target_desc);
    std::string super_of(const std::string& desc) const {
        auto it = classes_.find(desc);
        return it != classes_.end() ? it->second->super_desc : "";
    }
    static std::string java_name_to_desc(const std::string& dot_name);
    static std::string desc_to_java_name(const std::string& desc);

    // Invocation
    void ensure_clinit(const std::string& class_desc);
    std::shared_ptr<VmMethod> resolve_method(const std::string& class_desc,
                                             const std::string& name,
                                             const std::string& proto,
                                             bool walk_super);
    Value invoke_method(const std::string& class_desc,
                        const std::string& method_name,
                        const std::string& proto_desc,
                        const std::vector<Value>& args,
                        bool virtual_dispatch = true);

    // Interpreter hot path: same semantics as invoke_method, but resolution is cached per
    // (receiver class, DEX method id) so no per-call string keys are built.
    Value invoke_mid(const std::string& class_desc,
                     uint32_t method_idx,
                     const struct DexMethodId& method_id,
                     const std::vector<Value>& args,
                     bool virtual_dispatch = true);

    // Static fields
    Value get_static_field(const std::string& class_desc, const std::string& field_name);
    void set_static_field(const std::string& class_desc, const std::string& field_name, Value v);

    // Exception state
    void throw_exception(const std::string& exc_class, const std::string& message);
    void throw_object(ObjPtr exc);
    bool has_exception() const { return pending_exception_ != nullptr; }
    ObjPtr take_exception() { auto e = pending_exception_; pending_exception_.reset(); return e; }
    ObjPtr peek_exception() const { return pending_exception_; }

    // Metrics
    uint64_t instructions_executed() const { return insn_counter_; }
    uint64_t execution_nanos() const { return exec_nanos_; }
    size_t loaded_class_count() const { return classes_.size(); }

    // Internal helper to count parameter slots from proto
    static int count_proto_args(const std::string& proto_desc, bool is_static);

private:
    void materialize_class(VmClass& cls);
    Value execute_dex_method(const VmMethod& method, const std::vector<Value>& args);
    Value dispatch_resolved(const std::shared_ptr<VmMethod>& m,
                            const std::string& class_desc,
                            const std::string& method_name,
                            const std::string& proto_desc,
                            const std::vector<Value>& args);

    std::vector<std::shared_ptr<DexFile>> dex_files_;
    std::unordered_map<std::string, std::shared_ptr<VmClass>> classes_;
    std::unordered_map<std::string, ObjPtr> class_objects_;
    std::unordered_map<std::string, NativeMethodFn> wildcard_natives_; // class::name -> fn
    // Classes we provide natively. A real device resolves these from the boot classpath, so any
    // copy an APK ships in its own dex (compat stubs that throw, e.g. android.os.LocaleList on
    // API<24) must not shadow the framework implementation.
    std::unordered_set<std::string> native_classes_;
    // Negative resolve cache: class::name::proto keys known to have no implementation.
    std::unordered_set<std::string> resolve_misses_;
    ObjPtr pending_exception_;
    ObjPtr caught_exception_;
    JniResolverFn jni_resolver_;
    uint64_t insn_counter_ = 0;
    uint64_t exec_nanos_ = 0; // wall time inside top-level interpreted frames
    int call_depth_ = 0;
    // Diagnostic call stack: pointers into VmMethod's own strings, so pushing a frame costs
    // nothing on the hot path (the text is only built when an exception is logged).
    std::vector<std::pair<const std::string*, const std::string*>> call_frames_;
};

// Registers java.lang.*, java.util.*, java.io.*, java.net.*, org.json.*
void register_java_stdlib(DalvikVM& vm);

} // namespace og
