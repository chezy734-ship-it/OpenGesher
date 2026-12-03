#include "opengesher/vm.h"
#include <cmath>

namespace og {

DalvikVM::DalvikVM() {
    auto obj_cls = ensure_class("Ljava/lang/Object;", "");
    obj_cls->super_desc = "";
    register_java_stdlib(*this);
}

std::string DalvikVM::java_name_to_desc(const std::string& dot_name) {
    if (dot_name.empty()) return "";
    if (dot_name[0] == 'L' && dot_name.back() == ';') return dot_name;
    if (dot_name[0] == '[') return dot_name;
    std::string out = "L";
    for (char c : dot_name) out.push_back(c == '.' ? '/' : c);
    out.push_back(';');
    return out;
}

std::vector<std::pair<std::string, std::string>> DalvikVM::capture_stack() const {
    std::vector<std::pair<std::string, std::string>> out;
    out.reserve(call_frames_.size());
    for (const auto& f : call_frames_) out.emplace_back(*f.first, *f.second);
    return out;
}

std::string DalvikVM::class_signature_of(const std::string& class_desc) {
    auto it = classes_.find(class_desc);
    if (it == classes_.end() || !it->second->dex_source || !it->second->dex_def) return {};
    return it->second->dex_source->class_signature(*it->second->dex_def);
}

std::string DalvikVM::desc_to_java_name(const std::string& desc) {
    if (desc.size() >= 2 && desc[0] == 'L' && desc.back() == ';') {
        std::string out = desc.substr(1, desc.size() - 2);
        std::replace(out.begin(), out.end(), '/', '.');
        return out;
    }
    return desc;
}

std::shared_ptr<VmClass> DalvikVM::ensure_class(const std::string& desc, const std::string& super_desc) {
    auto it = classes_.find(desc);
    if (it != classes_.end()) {
        if (!super_desc.empty() && it->second->super_desc == "Ljava/lang/Object;" && super_desc != "Ljava/lang/Object;") {
            it->second->super_desc = super_desc;
        }
        return it->second;
    }
    auto cls = std::make_shared<VmClass>();
    cls->desc = desc;
    cls->super_desc = (desc == "Ljava/lang/Object;") ? "" : super_desc;
    classes_[desc] = cls;
    return cls;
}

void DalvikVM::register_native(const std::string& class_desc,
                               const std::string& method_name,
                               const std::string& proto_desc,
                               NativeMethodFn fn) {
    if (!resolve_misses_.empty()) resolve_misses_.clear();
    native_classes_.insert(class_desc);
    auto cls = ensure_class(class_desc);
    if (proto_desc.empty()) {
        wildcard_natives_[class_desc + "::" + method_name] = fn;
    } else {
        auto m = std::make_shared<VmMethod>();
        m->class_desc = class_desc;
        m->name = method_name;
        m->proto_desc = proto_desc;
        m->access_flags = ACC_NATIVE;
        m->native_fn = std::move(fn);
        cls->methods[method_name + proto_desc] = std::move(m);
    }
}

bool DalvikVM::load_dex(std::shared_ptr<DexFile> dex) {
    if (!dex) return false;
    dex_files_.push_back(dex);

    // Register lightweight class headers only — members & bytecode are materialized on first use!
    for (const auto& cd : dex->classes()) {
        // Boot classpath wins: skip the APK's copy of a framework class we implement natively.
        if (native_classes_.count(cd.class_desc)) continue;
        auto cls = ensure_class(cd.class_desc, cd.super_desc);
        cls->interfaces = cd.interfaces;
        cls->dex_source = dex.get();
        cls->dex_def = &cd;
    }
    return true;
}

std::vector<std::pair<std::string, std::string>> DalvikVM::class_instance_fields(const std::string& desc) {
    std::vector<std::pair<std::string, std::string>> out;
    auto it = classes_.find(desc);
    if (it == classes_.end() || !it->second->dex_source || !it->second->dex_def) return out;
    materialize_class(*it->second);
    for (const auto& f : it->second->dex_def->instance_fields)
        out.emplace_back(f.name, f.type_desc);
    return out;
}

void DalvikVM::materialize_class(VmClass& cls) {
    if (cls.dex_members_materialized || !cls.dex_source || !cls.dex_def) return;
    cls.dex_members_materialized = true;

    const DexFile& dex = *cls.dex_source;
    const DexClassDef& cd = *cls.dex_def;
    dex.ensure_class_members(cd);

    for (size_t i = 0; i < cd.static_fields.size(); ++i) {
        const auto& sf = cd.static_fields[i];
        if (i < cd.static_initial_values.size()) {
            const auto& iv = cd.static_initial_values[i];
            if (std::holds_alternative<int64_t>(iv)) {
                if (sf.type_desc == "J") cls.static_fields[sf.name] = Value::from_long(std::get<int64_t>(iv));
                else cls.static_fields[sf.name] = Value::from_int(static_cast<int32_t>(std::get<int64_t>(iv)));
            } else if (std::holds_alternative<double>(iv)) {
                if (sf.type_desc == "F") cls.static_fields[sf.name] = Value::from_float(static_cast<float>(std::get<double>(iv)));
                else cls.static_fields[sf.name] = Value::from_double(std::get<double>(iv));
            } else if (std::holds_alternative<std::string>(iv)) {
                cls.static_fields[sf.name] = Value::from_obj(new_string(std::get<std::string>(iv)));
            }
        }
    }

    auto add_methods = [&](const std::vector<DexEncodedMethod>& list) {
        for (const auto& dm : list) {
            auto m = std::make_shared<VmMethod>();
            m->class_desc = cd.class_desc;
            m->name = dm.name;
            m->proto_desc = dm.proto_desc;
            m->access_flags = dm.access_flags;
            m->dex = &dex;
            m->dex_method = &dm;
            cls.methods[dm.name + dm.proto_desc] = std::move(m);
        }
    };
    add_methods(cd.direct_methods);
    add_methods(cd.virtual_methods);
}

ObjPtr DalvikVM::new_object(const std::string& class_desc) {
    ensure_clinit(class_desc);
    auto o = std::make_shared<VmObject>();
    o->class_desc = class_desc;
    return o;
}

ObjPtr DalvikVM::new_string(const std::string& utf8) {
    auto o = std::make_shared<VmObject>();
    o->class_desc = "Ljava/lang/String;";
    o->str_val = utf8;
    return o;
}

ObjPtr DalvikVM::get_class_object(const std::string& class_desc) {
    auto it = class_objects_.find(class_desc);
    if (it != class_objects_.end()) return it->second;
    auto c = new_object("Ljava/lang/Class;");
    c->str_val = class_desc;
    class_objects_[class_desc] = c;
    return c;
}

ObjPtr DalvikVM::new_array(const std::string& array_desc, size_t len) {
    auto o = std::make_shared<VmObject>();
    o->class_desc = array_desc;
    o->array_elem_type = array_desc.size() > 1 ? array_desc.substr(1) : "Ljava/lang/Object;";
    o->array_elems.resize(len, Value::null_val());
    if (o->array_elem_type == "I" || o->array_elem_type == "B" || o->array_elem_type == "S" ||
        o->array_elem_type == "C" || o->array_elem_type == "Z") {
        for (auto& e : o->array_elems) e = Value::from_int(0);
    } else if (o->array_elem_type == "J") {
        for (auto& e : o->array_elems) e = Value::from_long(0);
    } else if (o->array_elem_type == "F") {
        for (auto& e : o->array_elems) e = Value::from_float(0.0f);
    } else if (o->array_elem_type == "D") {
        for (auto& e : o->array_elems) e = Value::from_double(0.0);
    }
    return o;
}

std::string DalvikVM::get_string(const ObjPtr& obj) const {
    if (!obj) return "";
    return obj->str_val;
}

std::string DalvikVM::to_string(const Value& v) {
    switch (v.kind) {
        case ValKind::Null: return "null";
        case ValKind::Int: return std::to_string(v.as_int());
        case ValKind::Long: return std::to_string(v.as_long());
        case ValKind::Float: {
            char b[64]; std::snprintf(b, sizeof(b), "%g", v.as_float()); return b;
        }
        case ValKind::Double: {
            char b[64]; std::snprintf(b, sizeof(b), "%g", v.as_double()); return b;
        }
        case ValKind::Object: {
            if (!v.obj) return "null";
            if (v.obj->class_desc == "Ljava/lang/String;" ||
                v.obj->class_desc == "Ljava/lang/StringBuilder;" ||
                v.obj->class_desc == "Ljava/lang/StringBuffer;") {
                return v.obj->str_val;
            }
            auto r = invoke_method(v.obj->class_desc, "toString", "()Ljava/lang/String;", {v}, true);
            if (!r.is_null() && r.obj) return r.obj->str_val;
            return v.obj->class_desc;
        }
    }
    return "";
}

bool DalvikVM::is_instance_of(const std::string& sub_desc, const std::string& target_desc) {
    if (sub_desc == target_desc || target_desc == "Ljava/lang/Object;") return true;
    if (!sub_desc.empty() && sub_desc[0] == '[') {
        if (target_desc == "Ljava/io/Serializable;" || target_desc == "Ljava/lang/Cloneable;") return true;
        if (!target_desc.empty() && target_desc[0] == '[') {
            return is_instance_of(sub_desc.substr(1), target_desc.substr(1));
        }
        return false;
    }

    auto push_builtin_supers = [](const std::string& cur, std::vector<std::string>& out) {
        if (cur == "Ljava/lang/reflect/ParameterizedType;" ||
            cur == "Ljava/lang/reflect/GenericArrayType;" ||
            cur == "Ljava/lang/reflect/WildcardType;" ||
            cur == "Ljava/lang/reflect/TypeVariable;") {
            // java.lang.reflect.Type is an interface; these are its only subtypes.
            out.push_back("Ljava/lang/reflect/Type;");
        } else if (cur == "Ljava/lang/Class;") {
            out.insert(out.end(), {"Ljava/lang/reflect/Type;", "Ljava/lang/reflect/AnnotatedElement;",
                                   "Ljava/lang/reflect/GenericDeclaration;", "Ljava/io/Serializable;"});
        } else if (cur == "Ljava/lang/String;") {
            out.insert(out.end(), {"Ljava/lang/CharSequence;", "Ljava/lang/Comparable;", "Ljava/io/Serializable;"});
        } else if (cur == "Ljava/lang/StringBuilder;" || cur == "Ljava/lang/StringBuffer;") {
            out.insert(out.end(), {"Ljava/lang/CharSequence;", "Ljava/lang/Appendable;", "Ljava/io/Serializable;"});
        } else if (cur == "Ljava/util/ArrayList;" || cur == "Ljava/util/LinkedList;" ||
                   cur == "Ljava/util/concurrent/CopyOnWriteArrayList;") {
            out.insert(out.end(), {"Ljava/util/AbstractList;", "Ljava/util/List;", "Ljava/util/Collection;", "Ljava/lang/Iterable;"});
        } else if (cur == "Ljava/util/List;" || cur == "Ljava/util/Set;" || cur == "Ljava/util/Queue;") {
            out.insert(out.end(), {"Ljava/util/Collection;", "Ljava/lang/Iterable;"});
        } else if (cur == "Ljava/util/Collection;") {
            out.push_back("Ljava/lang/Iterable;");
        } else if (cur == "Ljava/util/HashSet;" || cur == "Ljava/util/LinkedHashSet;") {
            out.insert(out.end(), {"Ljava/util/Set;", "Ljava/util/Collection;", "Ljava/lang/Iterable;"});
        } else if (cur == "Ljava/util/HashMap;" || cur == "Ljava/util/LinkedHashMap;" ||
                   cur == "Ljava/util/concurrent/ConcurrentHashMap;") {
            out.push_back("Ljava/util/Map;");
        } else if (cur == "Landroid/app/Application;" || cur == "Landroid/app/Service;") {
            out.push_back("Landroid/content/Context;");
        } else if (cur == "Ljava/util/concurrent/ScheduledExecutorService;") {
            out.insert(out.end(), {"Ljava/util/concurrent/ExecutorService;", "Ljava/util/concurrent/Executor;"});
        } else if (cur == "Ljava/util/concurrent/ScheduledThreadPoolExecutor;" ||
                   cur == "Ljava/util/concurrent/ThreadPoolExecutor;") {
            out.insert(out.end(), {"Ljava/util/concurrent/ScheduledExecutorService;",
                                   "Ljava/util/concurrent/ExecutorService;",
                                   "Ljava/util/concurrent/Executor;"});
        } else if (cur == "Ljava/util/concurrent/ExecutorService;") {
            out.push_back("Ljava/util/concurrent/Executor;");
        } else if (cur == "Ljava/lang/Integer;") {
            out.insert(out.end(), {"Ljava/lang/Number;", "Ljava/lang/Comparable;", "Ljava/io/Serializable;"});
        } else if (cur == "Ljava/lang/Long;" || cur == "Ljava/lang/Short;" || cur == "Ljava/lang/Byte;" ||
                   cur == "Ljava/lang/Float;" || cur == "Ljava/lang/Double;") {
            out.insert(out.end(), {"Ljava/lang/Number;", "Ljava/lang/Comparable;", "Ljava/io/Serializable;"});
        } else if (cur == "Ljava/lang/Number;") {
            out.push_back("Ljava/io/Serializable;");
        } else {
            // JDK classes we shim natively: their real hierarchy lives in the boot classpath, not in
            // the APK's dex, so casts/instanceof like (Reader) new StringReader(...) need it here.
            static const std::pair<const char*, const char*> kSupers[] = {
                {"Ljava/io/Reader;", "Ljava/io/Closeable;"},
                {"Ljava/io/Writer;", "Ljava/lang/Appendable;"},
                {"Ljava/io/Writer;", "Ljava/io/Closeable;"},
                {"Ljava/io/Writer;", "Ljava/io/Flushable;"},
                {"Ljava/io/InputStream;", "Ljava/io/Closeable;"},
                {"Ljava/io/OutputStream;", "Ljava/io/Closeable;"},
                {"Ljava/io/OutputStream;", "Ljava/io/Flushable;"},
                {"Ljava/io/StringReader;", "Ljava/io/Reader;"},
                {"Ljava/io/BufferedReader;", "Ljava/io/Reader;"},
                {"Ljava/io/CharArrayReader;", "Ljava/io/Reader;"},
                {"Ljava/io/InputStreamReader;", "Ljava/io/Reader;"},
                {"Ljava/io/FileReader;", "Ljava/io/InputStreamReader;"},
                {"Ljava/io/FilterReader;", "Ljava/io/Reader;"},
                {"Ljava/io/PushbackReader;", "Ljava/io/FilterReader;"},
                {"Ljava/io/LineNumberReader;", "Ljava/io/BufferedReader;"},
                {"Ljava/io/StringWriter;", "Ljava/io/Writer;"},
                {"Ljava/io/CharArrayWriter;", "Ljava/io/Writer;"},
                {"Ljava/io/BufferedWriter;", "Ljava/io/Writer;"},
                {"Ljava/io/OutputStreamWriter;", "Ljava/io/Writer;"},
                {"Ljava/io/FileWriter;", "Ljava/io/OutputStreamWriter;"},
                {"Ljava/io/PrintWriter;", "Ljava/io/Writer;"},
                {"Ljava/io/ByteArrayInputStream;", "Ljava/io/InputStream;"},
                {"Ljava/io/FileInputStream;", "Ljava/io/InputStream;"},
                {"Ljava/io/FilterInputStream;", "Ljava/io/InputStream;"},
                {"Ljava/io/BufferedInputStream;", "Ljava/io/FilterInputStream;"},
                {"Ljava/io/DataInputStream;", "Ljava/io/FilterInputStream;"},
                {"Ljava/io/ByteArrayOutputStream;", "Ljava/io/OutputStream;"},
                {"Ljava/io/FileOutputStream;", "Ljava/io/OutputStream;"},
                {"Ljava/io/FilterOutputStream;", "Ljava/io/OutputStream;"},
                {"Ljava/io/BufferedOutputStream;", "Ljava/io/FilterOutputStream;"},
                {"Ljava/io/PrintStream;", "Ljava/io/FilterOutputStream;"},
                {"Ljava/io/DataOutputStream;", "Ljava/io/FilterOutputStream;"},
                {"Ljava/io/ObjectInputStream;", "Ljava/io/InputStream;"},
                {"Ljava/io/ObjectOutputStream;", "Ljava/io/OutputStream;"},
                {"Ljavax/net/ssl/SSLSocketFactory;", "Ljavax/net/SocketFactory;"},
                {"Ljavax/net/ssl/SSLSocket;", "Ljava/net/Socket;"},
            };
            for (const auto& e : kSupers) {
                if (cur == e.first) out.push_back(e.second);
            }
        }
    };

    std::vector<std::string> queue = {sub_desc};
    std::unordered_map<std::string, bool> visited;
    visited[sub_desc] = true;
    for (size_t qi = 0; qi < queue.size() && qi < 160; ++qi) {
        const std::string cur = queue[qi];
        if (cur == target_desc) return true;

        std::vector<std::string> nexts;
        push_builtin_supers(cur, nexts);

        auto it = classes_.find(cur);
        if (it != classes_.end()) {
            if (!it->second->super_desc.empty()) nexts.push_back(it->second->super_desc);
            for (const auto& iface : it->second->interfaces) nexts.push_back(iface);
        }
        for (const auto& nx : nexts) {
            if (nx == target_desc) return true;
            if (!visited[nx]) {
                visited[nx] = true;
                queue.push_back(nx);
            }
        }
    }
    return false;
}

void DalvikVM::ensure_clinit(const std::string& class_desc) {
    auto it = classes_.find(class_desc);
    if (it == classes_.end()) return;
    materialize_class(*it->second);
    if (it->second->clinit_done) return;
    it->second->clinit_done = true;
    if (!it->second->super_desc.empty()) {
        ensure_clinit(it->second->super_desc);
    }
    auto mit = it->second->methods.find("<clinit>()V");
    if (mit != it->second->methods.end()) {
        invoke_method(class_desc, "<clinit>", "()V", {}, false);
    }
}

Value DalvikVM::get_static_field(const std::string& class_desc, const std::string& field_name) {
    ensure_clinit(class_desc);
    std::string cur = class_desc;
    for (int d = 0; d < 16 && !cur.empty(); ++d) {
        auto it = classes_.find(cur);
        if (it == classes_.end()) break;
        auto fit = it->second->static_fields.find(field_name);
        if (fit != it->second->static_fields.end()) return fit->second;
        cur = it->second->super_desc;
    }
    return Value::null_val();
}

void DalvikVM::set_static_field(const std::string& class_desc, const std::string& field_name, Value v) {
    auto cls = ensure_class(class_desc);
    cls->static_fields[field_name] = std::move(v);
}

void DalvikVM::throw_exception(const std::string& exc_class, const std::string& message) {
    auto o = new_object(exc_class);
    o->set_field("detailMessage", Value::from_obj(new_string(message)));
    o->str_val = exc_class + ": " + message;
    pending_exception_ = o;
    if (!call_frames_.empty()) {
        std::string trace;
        size_t start = call_frames_.size() > 10 ? call_frames_.size() - 10 : 0;
        for (size_t i = start; i < call_frames_.size(); ++i)
            trace += "\n    at " + *call_frames_[i].first + "->" + *call_frames_[i].second;
        OG_LOGD("DalvikVM", "Exception origin:" + trace);
    }
}

void DalvikVM::throw_object(ObjPtr exc) {
    pending_exception_ = std::move(exc);
    if (!call_frames_.empty()) {
        std::string trace;
        size_t start = call_frames_.size() > 10 ? call_frames_.size() - 10 : 0;
        for (size_t i = start; i < call_frames_.size(); ++i)
            trace += "\n    at " + *call_frames_[i].first + "->" + *call_frames_[i].second;
        OG_LOGD("DalvikVM", "Exception origin:" + trace);
    }
}

int DalvikVM::count_proto_args(const std::string& proto_desc, bool is_static) {
    int count = is_static ? 0 : 1;
    size_t i = 1; // skip '('
    while (i < proto_desc.size() && proto_desc[i] != ')') {
        char c = proto_desc[i];
        if (c == 'L') {
            auto semi = proto_desc.find(';', i);
            i = (semi == std::string::npos) ? proto_desc.size() : semi + 1;
            count += 1;
        } else if (c == '[') {
            ++i;
            while (i < proto_desc.size() && proto_desc[i] == '[') ++i;
            if (i < proto_desc.size() && proto_desc[i] == 'L') {
                auto semi = proto_desc.find(';', i);
                i = (semi == std::string::npos) ? proto_desc.size() : semi + 1;
            } else {
                ++i;
            }
            count += 1;
        } else {
            ++i;
            count += (c == 'J' || c == 'D') ? 2 : 1;
        }
    }
    return count;
}

std::shared_ptr<VmMethod> DalvikVM::resolve_method(const std::string& class_desc,
                                                   const std::string& name,
                                                   const std::string& proto,
                                                   bool walk_super) {
    // Look one exact class up (materializing it if it came from DEX).
    auto lookup_class = [&](const std::string& cls) -> std::shared_ptr<VmMethod> {
        auto cit = classes_.find(cls);
        if (cit != classes_.end()) materialize_class(*cit->second);
        // Allow wildcard native overrides for Java/Android framework shims (handles R8-obfuscated signatures)
        if (cls.rfind("Landroid", 0) == 0 || cls.rfind("Ljava/", 0) == 0) {
            auto wit = wildcard_natives_.find(cls + "::" + name);
            if (wit != wildcard_natives_.end()) {
                auto wm = std::make_shared<VmMethod>();
                wm->class_desc = cls;
                wm->name = name;
                wm->proto_desc = proto;
                wm->access_flags = ACC_NATIVE;
                wm->native_fn = wit->second;
                return wm;
            }
        }
        if (cit != classes_.end()) {
            auto mit = cit->second->methods.find(name + proto);
            if (mit != cit->second->methods.end()) return mit->second;
        }
        auto wit = wildcard_natives_.find(cls + "::" + name);
        if (wit != wildcard_natives_.end()) {
            auto wm = std::make_shared<VmMethod>();
            wm->class_desc = cls;
            wm->name = name;
            wm->proto_desc = proto;
            wm->access_flags = ACC_NATIVE;
            wm->native_fn = wit->second;
            return wm;
        }
        return nullptr;
    };

    // Negative cache: a miss is expensive (super chain + interface walk), so remember it.
    const std::string miss_key = class_desc + '\x01' + name + '\x01' + proto + (walk_super ? "\x01s" : "\x01e");
    if (!resolve_misses_.empty() && resolve_misses_.find(miss_key) != resolve_misses_.end()) return nullptr;

    // R8/D8 core-library desugaring (minSdk < 24/26) rewrites java.util.* / java.time.* / java.util.function.*
    // references to the j$. package. The shims are registered under the real java.* names, so map back.
    auto desugared_alias = [](const std::string& cls) -> std::string {
        if (cls.rfind("Lj$/", 0) == 0) return "Ljava/" + cls.substr(4);
        return std::string();
    };

    std::string cur = class_desc;
    for (int depth = 0; depth < 32 && !cur.empty(); ++depth) {
        if (auto m = lookup_class(cur)) return m;
        if (auto alias = desugared_alias(cur); !alias.empty()) {
            if (auto m = lookup_class(alias)) return m;
        }

        auto cit = classes_.find(cur);
        if (cit == classes_.end()) {
            auto alias = desugared_alias(cur);
            auto ait = alias.empty() ? classes_.end() : classes_.find(alias);
            if (ait != classes_.end() && walk_super) {
                cur = ait->second->super_desc;
                continue;
            }
            break;
        }
        if (!walk_super) break;
        cur = cit->second->super_desc;
    }

    // Second pass: interfaces. Framework shims are frequently registered on interfaces
    // (java.util.Collection.addAll, java.lang.Iterable.iterator, ...) while the call site targets a
    // concrete class such as HashSet. Only native or implemented (default) methods are accepted.
    std::vector<std::string> iface_queue;
    auto collect_interfaces = [&](const std::string& start) {
        std::string c = start;
        for (int depth = 0; depth < 32 && !c.empty(); ++depth) {
            auto it = classes_.find(c);
            if (it == classes_.end()) {
                auto alias = desugared_alias(c);
                if (alias.empty()) break;
                c = alias;
                it = classes_.find(c);
                if (it == classes_.end()) break;
            }
            materialize_class(*it->second);
            for (const auto& i : it->second->interfaces) iface_queue.push_back(i);
            if (!walk_super) break;
            c = it->second->super_desc;
        }
    };
    collect_interfaces(class_desc);
    for (size_t i = 0; i < iface_queue.size() && i < 64; ++i) {
        const std::string iface = iface_queue[i];
        if (auto m = lookup_class(iface)) {
            if ((m->access_flags & ACC_NATIVE) || (m->dex_method && m->dex_method->has_code)) return m;
        }
        auto it = classes_.find(iface);
        if (it != classes_.end()) {
            materialize_class(*it->second);
            for (const auto& sup : it->second->interfaces) iface_queue.push_back(sup);
        }
    }
    if (resolve_misses_.size() < 400000) resolve_misses_.insert(miss_key);
    return nullptr;
}

Value DalvikVM::invoke_method(const std::string& class_desc,
                              const std::string& method_name,
                              const std::string& proto_desc,
                              const std::vector<Value>& args,
                              bool virtual_dispatch) {
    if (call_depth_ > 256) {
        throw_exception("Ljava/lang/StackOverflowError;", "Call depth exceeded");
        return Value::null_val();
    }

    std::string target_cls = class_desc;
    if (virtual_dispatch && !args.empty() && args[0].kind == ValKind::Object && args[0].obj) {
        target_cls = args[0].obj->class_desc;
    }

    ensure_clinit(target_cls);
    auto m = resolve_method(target_cls, method_name, proto_desc, true);
    if (!m && target_cls != class_desc) {
        m = resolve_method(class_desc, method_name, proto_desc, true);
    }

    return dispatch_resolved(m, class_desc, method_name, proto_desc, args);
}

Value DalvikVM::invoke_mid(const std::string& class_desc,
                           uint32_t method_idx,
                           const DexMethodId& method_id,
                           const std::vector<Value>& args,
                           bool virtual_dispatch) {
    if (call_depth_ > 256) {
        throw_exception("Ljava/lang/StackOverflowError;", "Call depth exceeded");
        return Value::null_val();
    }

    const std::string* target = &class_desc;
    if (virtual_dispatch && !args.empty() && args[0].kind == ValKind::Object && args[0].obj) {
        target = &args[0].obj->class_desc;
    }
    ensure_clinit(*target);

    std::shared_ptr<VmMethod> m;
    auto cit = classes_.find(*target);
    if (cit != classes_.end()) {
        auto& cache = cit->second->dispatch;
        auto cached = cache.find(&method_id);
        if (cached != cache.end()) {
            m = cached->second;
        } else {
            m = resolve_method(*target, method_id.name, method_id.proto_desc, true);
            cache.emplace(&method_id, m);
        }
    } else {
        m = resolve_method(*target, method_id.name, method_id.proto_desc, true);
    }
    if (!m && *target != class_desc) {
        m = resolve_method(class_desc, method_id.name, method_id.proto_desc, true);
    }
    return dispatch_resolved(m, class_desc, method_id.name, method_id.proto_desc, args);
}

Value DalvikVM::dispatch_resolved(const std::shared_ptr<VmMethod>& m,
                                  const std::string& class_desc,
                                  const std::string& method_name,
                                  const std::string& proto_desc,
                                  const std::vector<Value>& args) {
    // If method is native or missing, try external JNI / ELF native resolver
    if (m && (m->access_flags & ACC_NATIVE) && !m->native_fn && jni_resolver_) {
        Value ret;
        if (jni_resolver_(*this, m->class_desc, m->name, m->proto_desc, args, ret)) {
            return ret;
        }
    }

    if (!m) {
        // Handle clone() on any array type ("[...") directly!
        if (method_name == "clone" && !args.empty() && args[0].obj &&
            !args[0].obj->class_desc.empty() && args[0].obj->class_desc[0] == '[') {
            auto copy = new_array(args[0].obj->class_desc, args[0].obj->array_elems.size());
            copy->array_elems = args[0].obj->array_elems;
            return Value::from_obj(copy);
        }
        // Check external JNI resolver before warning
        if (jni_resolver_) {
            Value ret;
            if (jni_resolver_(*this, class_desc, method_name, proto_desc, args, ret)) {
                return ret;
            }
        }
        // Graceful stub for unimplemented constructor or framework method
        if (method_name == "<init>") return Value::null_val();
        OG_LOGD("DalvikVM", "Unimplemented method stub: " + class_desc + "->" + method_name + proto_desc);
        auto rp = proto_desc.rfind(')');
        if (rp != std::string::npos) {
            std::string ret_t = proto_desc.substr(rp + 1);
            if (ret_t == "Ljava/util/List;" || ret_t == "Ljava/util/Collection;" || ret_t == "Ljava/lang/Iterable;")
                return Value::from_obj(new_object("Ljava/util/ArrayList;"));
            if (ret_t == "Ljava/util/Set;")
                return Value::from_obj(new_object("Ljava/util/HashSet;"));
            if (ret_t == "Ljava/util/Map;")
                return Value::from_obj(new_object("Ljava/util/HashMap;"));
            if (ret_t == "Ljava/util/Iterator;")
                return Value::from_obj(new_object("Ljava/util/Iterator;"));
        }
        return Value::null_val();
    }

    ++call_depth_;
    Value result = Value::null_val();
    call_frames_.emplace_back(&m->class_desc, &m->name);
        if (m->native_fn) {
        result = m->native_fn(*this, args);
    } else if (m->dex_method && m->dex_method->has_code) {
        result = execute_dex_method(*m, args);
    }
    call_frames_.pop_back();
    --call_depth_;
    return result;
}

// ============================================================================
// Dalvik Register-Based Bytecode Interpreter (Full Core Opcode Set 0x00..0xE2)
// ============================================================================
Value DalvikVM::execute_dex_method(const VmMethod& method, const std::vector<Value>& args) {
    // Timed per top-level frame only, so nested calls are not double counted.
    struct ExecTimer {
        DalvikVM* vm;
        bool active;
        std::chrono::steady_clock::time_point start;
        ~ExecTimer() {
            if (active) vm->exec_nanos_ += static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - start).count());
        }
    } exec_timer{this, call_depth_ <= 1, std::chrono::steady_clock::now()};

    const DexFile& dex = *method.dex;
    dex.ensure_method_code(*method.dex_method);
    const DexCodeItem& code = method.dex_method->code;
    const auto& insns = code.insns;
    const size_t n = insns.size();

    // Registers are pooled per call depth: no per-call heap allocation, and held references
    // are released when the frame returns.
    static thread_local std::deque<std::vector<Value>> reg_pool;
    const size_t frame_depth = static_cast<size_t>(call_depth_);
    if (reg_pool.size() <= frame_depth) reg_pool.resize(frame_depth + 1);
    auto& regs = reg_pool[frame_depth];
    regs.assign(std::max<size_t>(code.registers_size, 1), Value::from_int(0));
    struct FrameRelease {
        std::vector<Value>& v;
        ~FrameRelease() { v.clear(); }
    } frame_release{regs};

    // Place incoming arguments in the last `ins_size` registers (handling wide 64-bit slots!)
    int reg_idx = static_cast<int>(code.registers_size) - static_cast<int>(code.ins_size);
    if (reg_idx < 0) reg_idx = 0;
    for (const auto& a : args) {
        if (reg_idx < static_cast<int>(regs.size())) {
            regs[reg_idx] = a;
        }
        if (a.kind == ValKind::Long || a.kind == ValKind::Double) {
            reg_idx += 2;
        } else {
            reg_idx += 1;
        }
    }

    Value last_result = Value::null_val();
    size_t pc = 0;

    auto handle_exception = [&](size_t fault_pc) -> bool {
        if (!pending_exception_) return false;
        std::string exc_cls = pending_exception_->class_desc;
        for (const auto& tb : code.tries) {
            if (fault_pc >= tb.start_addr && fault_pc < tb.start_addr + tb.insn_count) {
                for (const auto& h : tb.handlers) {
                    if (h.type_desc.empty() || is_instance_of(exc_cls, h.type_desc)) {
                        // Clear pending_exception_ immediately upon entering catch handler!
                        // (D8/R8 omits move-exception if catch block ignores the variable!)
                        caught_exception_ = take_exception();
                        pc = h.addr;
                        return true;
                    }
                }
            }
        }
        return false;
    };

    auto invoke_helper = [&](uint16_t midx, const std::vector<int>& arg_regs,
                             bool is_static, bool is_virtual, bool is_super) {
        const auto& mid = dex.method_at(midx);
        const auto& proto = dex.proto_at(mid.proto_idx);

        // Reusable per-depth argument buffer: avoids a heap allocation on every invoke.
        // deque keeps references stable when nested frames grow the pool
        static thread_local std::deque<std::vector<Value>> arg_pool;
        const size_t depth = static_cast<size_t>(call_depth_);
        if (arg_pool.size() <= depth) arg_pool.resize(depth + 1);
        auto& call_args = arg_pool[depth];
        call_args.clear();
        size_t pos = 0;
        if (!is_static && pos < arg_regs.size()) {
            call_args.push_back(regs[arg_regs[pos++]]);
        }
        for (const auto& pt : proto.params) {
            if (pos >= arg_regs.size()) break;
            Value v = regs[arg_regs[pos]];
            if (pt == "J" || pt == "D") {
                if (pt == "J") v.kind = ValKind::Long;
                else v.kind = ValKind::Double;
                pos += 2;
            } else {
                if (pt == "F") v.kind = ValKind::Float;
                pos += 1;
            }
            call_args.push_back(std::move(v));
        }

        std::string target_cls = mid.class_desc;
        if (is_super) {
            auto cit = classes_.find(method.class_desc);
            if (cit != classes_.end() && !cit->second->super_desc.empty()) {
                target_cls = cit->second->super_desc;
            }
        }
        last_result = invoke_mid(target_cls, midx, mid, call_args, is_virtual);
        call_args.clear(); // release argument references back to the pool
    };

    size_t local_steps = 0;
    while (pc < n) {
        ++insn_counter_;
        if (++local_steps > 2'000'000ULL) {
            OG_LOGW("DalvikVM", "Instruction limit reached in " + method.class_desc + "->" + method.name + method.proto_desc);
            throw_exception("Ljava/lang/RuntimeException;", "Instruction limit reached");
            return Value::null_val();
        }

        size_t cur_pc = pc;
        uint16_t unit = insns[pc];
        uint8_t op = static_cast<uint8_t>(unit & 0xFFu);
        uint8_t aa = static_cast<uint8_t>((unit >> 8) & 0xFFu);

        switch (op) {
            case 0x00: pc += 1; break; // nop

            // Move operations
            case 0x01: case 0x04: case 0x07: // move / move-wide / move-object (4-bit)
                regs[aa & 0xF] = regs[(aa >> 4) & 0xF];
                pc += 1;
                break;
            case 0x02: case 0x05: case 0x08: // move/from16
                regs[aa] = regs[insns[pc + 1]];
                pc += 2;
                break;
            case 0x03: case 0x06: case 0x09: // move/16
                regs[insns[pc + 1]] = regs[insns[pc + 2]];
                pc += 3;
                break;

            // Move result / exception
            case 0x0a: case 0x0b: case 0x0c:
                regs[aa] = last_result;
                pc += 1;
                break;
            case 0x0d:
                regs[aa] = Value::from_obj(caught_exception_ ? caught_exception_ : take_exception());
                caught_exception_.reset();
                pc += 1;
                break;

            // Return
            case 0x0e: return Value::null_val(); // return-void
            case 0x0f: case 0x10: case 0x11: return regs[aa];

            // Constants
            case 0x12: { // const/4 vA, #+B
                int32_t imm = static_cast<int8_t>(aa & 0xF0) >> 4;
                regs[aa & 0xF] = Value::from_int(imm);
                pc += 1;
                break;
            }
            case 0x13: // const/16
                regs[aa] = Value::from_int(static_cast<int16_t>(insns[pc + 1]));
                pc += 2;
                break;
            case 0x14: { // const
                int32_t v = static_cast<int32_t>(static_cast<uint32_t>(insns[pc + 1]) |
                                                 (static_cast<uint32_t>(insns[pc + 2]) << 16));
                regs[aa] = Value::from_int(v);
                pc += 3;
                break;
            }
            case 0x15: { // const/high16
                int32_t v = static_cast<int32_t>(static_cast<uint32_t>(insns[pc + 1]) << 16);
                regs[aa] = Value::from_int(v);
                pc += 2;
                break;
            }
            case 0x16: // const-wide/16
                regs[aa] = Value::from_long(static_cast<int16_t>(insns[pc + 1]));
                pc += 2;
                break;
            case 0x17: { // const-wide/32
                int32_t v = static_cast<int32_t>(static_cast<uint32_t>(insns[pc + 1]) |
                                                 (static_cast<uint32_t>(insns[pc + 2]) << 16));
                regs[aa] = Value::from_long(v);
                pc += 3;
                break;
            }
            case 0x18: { // const-wide
                uint64_t v = static_cast<uint64_t>(insns[pc + 1]) |
                             (static_cast<uint64_t>(insns[pc + 2]) << 16) |
                             (static_cast<uint64_t>(insns[pc + 3]) << 32) |
                             (static_cast<uint64_t>(insns[pc + 4]) << 48);
                regs[aa] = Value::from_long(static_cast<int64_t>(v));
                pc += 5;
                break;
            }
            case 0x19: { // const-wide/high16
                uint64_t v = static_cast<uint64_t>(insns[pc + 1]) << 48;
                regs[aa] = Value::from_long(static_cast<int64_t>(v));
                pc += 2;
                break;
            }
            case 0x1a: // const-string
                regs[aa] = Value::from_obj(new_string(dex.string_at(insns[pc + 1])));
                pc += 2;
                break;
            case 0x1b: { // const-string/jumbo
                uint32_t idx = static_cast<uint32_t>(insns[pc + 1]) | (static_cast<uint32_t>(insns[pc + 2]) << 16);
                regs[aa] = Value::from_obj(new_string(dex.string_at(idx)));
                pc += 3;
                break;
            }
            case 0x1c: { // const-class
                regs[aa] = Value::from_obj(get_class_object(dex.type_at(insns[pc + 1])));
                pc += 2;
                break;
            }

            // Monitors (lazily allocated mutex per object)
            case 0x1d: // monitor-enter
                if (regs[aa].obj) regs[aa].obj->lock_monitor();
                pc += 1;
                break;
            case 0x1e: // monitor-exit
                if (regs[aa].obj) regs[aa].obj->unlock_monitor();
                pc += 1;
                break;

            // Type checks & allocations
            case 0x1f: { // check-cast
                const std::string& target = dex.type_at(insns[pc + 1]);
                if (!regs[aa].is_null() && regs[aa].obj && !is_instance_of(regs[aa].obj->class_desc, target)) {
                    throw_exception("Ljava/lang/ClassCastException;",
                                    regs[aa].obj->class_desc + " cannot be cast to " + target);
                    if (!handle_exception(cur_pc)) return Value::null_val();
                    break;
                }
                pc += 2;
                break;
            }
            case 0x20: { // instance-of
                int dst = aa & 0xF, src = (aa >> 4) & 0xF;
                std::string target = dex.type_at(insns[pc + 1]);
                bool ok = !regs[src].is_null() && regs[src].obj && is_instance_of(regs[src].obj->class_desc, target);
                regs[dst] = Value::from_bool(ok);
                pc += 2;
                break;
            }
            case 0x21: { // array-length
                int dst = aa & 0xF, src = (aa >> 4) & 0xF;
                if (!regs[src].obj) {
                    throw_exception("Ljava/lang/NullPointerException;", "array-length on null");
                    if (!handle_exception(cur_pc)) return Value::null_val();
                    break;
                }
                regs[dst] = Value::from_int(static_cast<int32_t>(regs[src].obj->array_elems.size()));
                pc += 1;
                break;
            }
            case 0x22: // new-instance
                regs[aa] = Value::from_obj(new_object(dex.type_at(insns[pc + 1])));
                pc += 2;
                break;
            case 0x23: { // new-array
                int dst = aa & 0xF, len_reg = (aa >> 4) & 0xF;
                int32_t len = std::max(0, regs[len_reg].as_int());
                regs[dst] = Value::from_obj(new_array(dex.type_at(insns[pc + 1]), static_cast<size_t>(len)));
                pc += 2;
                break;
            }
            case 0x24: { // filled-new-array
                int count = (aa >> 4) & 0xF;
                uint16_t tidx = insns[pc + 1];
                uint16_t argw = insns[pc + 2];
                int rlist[5] = { argw & 0xF, (argw >> 4) & 0xF, (argw >> 8) & 0xF, (argw >> 12) & 0xF, aa & 0xF };
                auto arr = new_array(dex.type_at(tidx), static_cast<size_t>(count));
                for (int i = 0; i < count; ++i) arr->array_elems[i] = regs[rlist[i]];
                last_result = Value::from_obj(arr);
                pc += 3;
                break;
            }
            case 0x25: { // filled-new-array/range
                int count = aa;
                uint16_t tidx = insns[pc + 1];
                uint16_t first = insns[pc + 2];
                auto arr = new_array(dex.type_at(tidx), static_cast<size_t>(count));
                for (int i = 0; i < count; ++i) arr->array_elems[i] = regs[first + i];
                last_result = Value::from_obj(arr);
                pc += 3;
                break;
            }
            case 0x26: { // fill-array-data
                int32_t off = static_cast<int32_t>(static_cast<uint32_t>(insns[pc + 1]) |
                                                   (static_cast<uint32_t>(insns[pc + 2]) << 16));
                size_t p = cur_pc + off;
                if (regs[aa].obj && p + 4 <= n && insns[p] == 0x0300) {
                    uint16_t elem_w = insns[p + 1];
                    uint32_t count = static_cast<uint32_t>(insns[p + 2]) | (static_cast<uint32_t>(insns[p + 3]) << 16);
                    const uint8_t* raw = reinterpret_cast<const uint8_t*>(&insns[p + 4]);
                    auto& elems = regs[aa].obj->array_elems;
                    for (uint32_t i = 0; i < count && i < elems.size(); ++i) {
                        if (elem_w == 1) elems[i] = Value::from_int(static_cast<int8_t>(raw[i]));
                        else if (elem_w == 2) elems[i] = Value::from_int(read_i16(raw + i * 2));
                        else if (elem_w == 4) elems[i] = Value::from_int(read_i32(raw + i * 4));
                        else if (elem_w == 8) elems[i] = Value::from_long(static_cast<int64_t>(read_u64(raw + i * 8)));
                    }
                }
                pc += 3;
                break;
            }
            case 0x27: // throw
                throw_object(regs[aa].obj);
                if (!handle_exception(cur_pc)) return Value::null_val();
                break;

            // Branches
            case 0x28: pc = cur_pc + static_cast<int8_t>(aa); break; // goto
            case 0x29: pc = cur_pc + static_cast<int16_t>(insns[pc + 1]); break; // goto/16
            case 0x2a: { // goto/32
                int32_t off = static_cast<int32_t>(static_cast<uint32_t>(insns[pc + 1]) |
                                                   (static_cast<uint32_t>(insns[pc + 2]) << 16));
                pc = cur_pc + off;
                break;
            }
            case 0x2b: { // packed-switch
                int32_t off = static_cast<int32_t>(static_cast<uint32_t>(insns[pc + 1]) |
                                                   (static_cast<uint32_t>(insns[pc + 2]) << 16));
                size_t p = cur_pc + off;
                bool matched = false;
                if (p + 4 <= n && insns[p] == 0x0100) {
                    uint16_t sz = insns[p + 1];
                    int32_t first_key = static_cast<int32_t>(static_cast<uint32_t>(insns[p + 2]) |
                                                             (static_cast<uint32_t>(insns[p + 3]) << 16));
                    int32_t val = regs[aa].as_int();
                    if (val >= first_key && val < first_key + sz) {
                        size_t idx = static_cast<size_t>(val - first_key);
                        int32_t target = static_cast<int32_t>(static_cast<uint32_t>(insns[p + 4 + idx * 2]) |
                                                              (static_cast<uint32_t>(insns[p + 5 + idx * 2]) << 16));
                        pc = cur_pc + target;
                        matched = true;
                    }
                }
                if (!matched) pc += 3;
                break;
            }
            case 0x2c: { // sparse-switch
                int32_t off = static_cast<int32_t>(static_cast<uint32_t>(insns[pc + 1]) |
                                                   (static_cast<uint32_t>(insns[pc + 2]) << 16));
                size_t p = cur_pc + off;
                bool matched = false;
                if (p + 2 <= n && insns[p] == 0x0200) {
                    uint16_t sz = insns[p + 1];
                    int32_t val = regs[aa].as_int();
                    for (uint16_t i = 0; i < sz; ++i) {
                        int32_t key = static_cast<int32_t>(static_cast<uint32_t>(insns[p + 2 + i * 2]) |
                                                           (static_cast<uint32_t>(insns[p + 3 + i * 2]) << 16));
                        if (key == val) {
                            size_t toff = p + 2 + static_cast<size_t>(sz) * 2 + i * 2;
                            int32_t target = static_cast<int32_t>(static_cast<uint32_t>(insns[toff]) |
                                                                  (static_cast<uint32_t>(insns[toff + 1]) << 16));
                            pc = cur_pc + target;
                            matched = true;
                            break;
                        }
                    }
                }
                if (!matched) pc += 3;
                break;
            }

            // Comparisons
            case 0x2d: case 0x2e: { // cmpl-float / cmpg-float
                int b = insns[pc + 1] & 0xFF, c = (insns[pc + 1] >> 8) & 0xFF;
                float x = regs[b].as_float(), y = regs[c].as_float();
                int r = (std::isnan(x) || std::isnan(y)) ? (op == 0x2d ? -1 : 1) : (x < y ? -1 : (x > y ? 1 : 0));
                regs[aa] = Value::from_int(r);
                pc += 2;
                break;
            }
            case 0x2f: case 0x30: { // cmpl-double / cmpg-double
                int b = insns[pc + 1] & 0xFF, c = (insns[pc + 1] >> 8) & 0xFF;
                double x = regs[b].as_double(), y = regs[c].as_double();
                int r = (std::isnan(x) || std::isnan(y)) ? (op == 0x2f ? -1 : 1) : (x < y ? -1 : (x > y ? 1 : 0));
                regs[aa] = Value::from_int(r);
                pc += 2;
                break;
            }
            case 0x31: { // cmp-long
                int b = insns[pc + 1] & 0xFF, c = (insns[pc + 1] >> 8) & 0xFF;
                int64_t x = regs[b].as_long(), y = regs[c].as_long();
                regs[aa] = Value::from_int(x < y ? -1 : (x > y ? 1 : 0));
                pc += 2;
                break;
            }

            // Conditional branches (2 regs)
            case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: case 0x37: {
                int a = aa & 0xF, b = (aa >> 4) & 0xF;
                int16_t off = static_cast<int16_t>(insns[pc + 1]);
                bool cond = false;
                if (op == 0x32 || op == 0x33) {
                    bool eq = (regs[a].kind == ValKind::Object || regs[b].kind == ValKind::Object ||
                               regs[a].kind == ValKind::Null || regs[b].kind == ValKind::Null)
                                  ? (regs[a].obj == regs[b].obj)
                                  : (regs[a].as_int() == regs[b].as_int());
                    cond = (op == 0x32) ? eq : !eq;
                } else {
                    int32_t x = regs[a].as_int(), y = regs[b].as_int();
                    if (op == 0x34) cond = x < y;
                    else if (op == 0x35) cond = x >= y;
                    else if (op == 0x36) cond = x > y;
                    else if (op == 0x37) cond = x <= y;
                }
                pc = cond ? (cur_pc + off) : (pc + 2);
                break;
            }
            // Conditional branches (vs zero)
            case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: {
                int16_t off = static_cast<int16_t>(insns[pc + 1]);
                bool cond = false;
                if (op == 0x38 || op == 0x39) {
                    bool is_zero = (regs[aa].kind == ValKind::Object || regs[aa].kind == ValKind::Null)
                                       ? regs[aa].is_null()
                                       : (regs[aa].as_int() == 0);
                    cond = (op == 0x38) ? is_zero : !is_zero;
                } else {
                    int32_t x = regs[aa].as_int();
                    if (op == 0x3a) cond = x < 0;
                    else if (op == 0x3b) cond = x >= 0;
                    else if (op == 0x3c) cond = x > 0;
                    else if (op == 0x3d) cond = x <= 0;
                }
                pc = cond ? (cur_pc + off) : (pc + 2);
                break;
            }

            // Array get/put (0x44..0x51)
            case 0x44: case 0x45: case 0x46: case 0x47: case 0x48: case 0x49: case 0x4a: {
                int arr = insns[pc + 1] & 0xFF, idx = (insns[pc + 1] >> 8) & 0xFF;
                int32_t i = regs[idx].as_int();
                if (!regs[arr].obj || i < 0 || static_cast<size_t>(i) >= regs[arr].obj->array_elems.size()) {
                    throw_exception("Ljava/lang/ArrayIndexOutOfBoundsException;",
                                    "Index " + std::to_string(i) + " in " + method.class_desc + "." + method.name);
                    if (!handle_exception(cur_pc)) return Value::null_val();
                    break;
                }
                regs[aa] = regs[arr].obj->array_elems[i];
                pc += 2;
                break;
            }
            case 0x4b: case 0x4c: case 0x4d: case 0x4e: case 0x4f: case 0x50: case 0x51: {
                int arr = insns[pc + 1] & 0xFF, idx = (insns[pc + 1] >> 8) & 0xFF;
                int32_t i = regs[idx].as_int();
                if (!regs[arr].obj || i < 0 || static_cast<size_t>(i) >= regs[arr].obj->array_elems.size()) {
                    throw_exception("Ljava/lang/ArrayIndexOutOfBoundsException;",
                                    "Index " + std::to_string(i) + " in " + method.class_desc + "." + method.name);
                    if (!handle_exception(cur_pc)) return Value::null_val();
                    break;
                }
                regs[arr].obj->array_elems[i] = regs[aa];
                pc += 2;
                break;
            }

            // Instance field get/put (0x52..0x5f)
            case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: case 0x58: {
                int dst = aa & 0xF, obj = (aa >> 4) & 0xF;
                const auto& fid = dex.field_at(insns[pc + 1]);
                if (!regs[obj].obj) {
                    throw_exception("Ljava/lang/NullPointerException;",
                                    "iget " + fid.class_desc + "->" + fid.name + " in " + method.class_desc + "." + method.name);
                    if (!handle_exception(cur_pc)) return Value::null_val();
                    break;
                }
                regs[dst] = regs[obj].obj->get_field(fid.name);
                pc += 2;
                break;
            }
            case 0x59: case 0x5a: case 0x5b: case 0x5c: case 0x5d: case 0x5e: case 0x5f: {
                int src = aa & 0xF, obj = (aa >> 4) & 0xF;
                const auto& fid = dex.field_at(insns[pc + 1]);
                if (!regs[obj].obj) {
                    throw_exception("Ljava/lang/NullPointerException;",
                                    "iput " + fid.class_desc + "->" + fid.name + " in " + method.class_desc + "." + method.name);
                    if (!handle_exception(cur_pc)) return Value::null_val();
                    break;
                }
                regs[obj].obj->set_field(fid.name, regs[src]);
                pc += 2;
                break;
            }

            // Static field get/put (0x60..0x6d)
            case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x66: {
                const auto& fid = dex.field_at(insns[pc + 1]);
                regs[aa] = get_static_field(fid.class_desc, fid.name);
                pc += 2;
                break;
            }
            case 0x67: case 0x68: case 0x69: case 0x6a: case 0x6b: case 0x6c: case 0x6d: {
                const auto& fid = dex.field_at(insns[pc + 1]);
                set_static_field(fid.class_desc, fid.name, regs[aa]);
                pc += 2;
                break;
            }

            // Invoke (35c)
            case 0x6e: case 0x6f: case 0x70: case 0x71: case 0x72: {
                int count = (aa >> 4) & 0xF;
                uint16_t midx = insns[pc + 1];
                uint16_t argw = insns[pc + 2];
                int rlist[5] = { argw & 0xF, (argw >> 4) & 0xF, (argw >> 8) & 0xF, (argw >> 12) & 0xF, aa & 0xF };
                std::vector<int> aregs(rlist, rlist + std::min(count, 5));
                invoke_helper(midx, aregs, op == 0x71, op == 0x6e || op == 0x72, op == 0x6f);
                if (has_exception()) {
                    if (!handle_exception(cur_pc)) return Value::null_val();
                    break;
                }
                pc += 3;
                break;
            }
            // Invoke/range (3rc)
            case 0x74: case 0x75: case 0x76: case 0x77: case 0x78: {
                int count = aa;
                uint16_t midx = insns[pc + 1];
                uint16_t first = insns[pc + 2];
                std::vector<int> aregs;
                aregs.reserve(count);
                for (int i = 0; i < count; ++i) aregs.push_back(first + i);
                invoke_helper(midx, aregs, op == 0x77, op == 0x74 || op == 0x78, op == 0x75);
                if (has_exception()) {
                    if (!handle_exception(cur_pc)) return Value::null_val();
                    break;
                }
                pc += 3;
                break;
            }

            // Unary & conversions (0x7b..0x8f)
            case 0x7b: regs[aa & 0xF] = Value::from_int(-regs[(aa >> 4) & 0xF].as_int()); pc += 1; break;
            case 0x7c: regs[aa & 0xF] = Value::from_int(~regs[(aa >> 4) & 0xF].as_int()); pc += 1; break;
            case 0x7d: regs[aa & 0xF] = Value::from_long(-regs[(aa >> 4) & 0xF].as_long()); pc += 1; break;
            case 0x7e: regs[aa & 0xF] = Value::from_long(~regs[(aa >> 4) & 0xF].as_long()); pc += 1; break;
            case 0x7f: regs[aa & 0xF] = Value::from_float(-regs[(aa >> 4) & 0xF].as_float()); pc += 1; break;
            case 0x80: regs[aa & 0xF] = Value::from_double(-regs[(aa >> 4) & 0xF].as_double()); pc += 1; break;
            case 0x81: regs[aa & 0xF] = Value::from_long(regs[(aa >> 4) & 0xF].as_int()); pc += 1; break;
            case 0x82: regs[aa & 0xF] = Value::from_float(static_cast<float>(regs[(aa >> 4) & 0xF].as_int())); pc += 1; break;
            case 0x83: regs[aa & 0xF] = Value::from_double(static_cast<double>(regs[(aa >> 4) & 0xF].as_int())); pc += 1; break;
            case 0x84: regs[aa & 0xF] = Value::from_int(static_cast<int32_t>(regs[(aa >> 4) & 0xF].as_long())); pc += 1; break;
            case 0x85: regs[aa & 0xF] = Value::from_float(static_cast<float>(regs[(aa >> 4) & 0xF].as_long())); pc += 1; break;
            case 0x86: regs[aa & 0xF] = Value::from_double(static_cast<double>(regs[(aa >> 4) & 0xF].as_long())); pc += 1; break;
            case 0x87: regs[aa & 0xF] = Value::from_int(static_cast<int32_t>(regs[(aa >> 4) & 0xF].as_float())); pc += 1; break;
            case 0x88: regs[aa & 0xF] = Value::from_long(static_cast<int64_t>(regs[(aa >> 4) & 0xF].as_float())); pc += 1; break;
            case 0x89: regs[aa & 0xF] = Value::from_double(static_cast<double>(regs[(aa >> 4) & 0xF].as_float())); pc += 1; break;
            case 0x8a: regs[aa & 0xF] = Value::from_int(static_cast<int32_t>(regs[(aa >> 4) & 0xF].as_double())); pc += 1; break;
            case 0x8b: regs[aa & 0xF] = Value::from_long(static_cast<int64_t>(regs[(aa >> 4) & 0xF].as_double())); pc += 1; break;
            case 0x8c: regs[aa & 0xF] = Value::from_float(static_cast<float>(regs[(aa >> 4) & 0xF].as_double())); pc += 1; break;
            case 0x8d: regs[aa & 0xF] = Value::from_int(static_cast<int8_t>(regs[(aa >> 4) & 0xF].as_int())); pc += 1; break;
            case 0x8e: regs[aa & 0xF] = Value::from_int(static_cast<uint16_t>(regs[(aa >> 4) & 0xF].as_int())); pc += 1; break;
            case 0x8f: regs[aa & 0xF] = Value::from_int(static_cast<int16_t>(regs[(aa >> 4) & 0xF].as_int())); pc += 1; break;

            // Binary 3-reg int (0x90..0x9a)
            case 0x90: case 0x91: case 0x92: case 0x93: case 0x94:
            case 0x95: case 0x96: case 0x97: case 0x98: case 0x99: case 0x9a: {
                int b = insns[pc + 1] & 0xFF, c = (insns[pc + 1] >> 8) & 0xFF;
                int32_t x = regs[b].as_int(), y = regs[c].as_int(), r = 0;
                switch (op) {
                    case 0x90: r = x + y; break;
                    case 0x91: r = x - y; break;
                    case 0x92: r = x * y; break;
                    case 0x93: r = (y != 0) ? x / y : 0; break;
                    case 0x94: r = (y != 0) ? x % y : 0; break;
                    case 0x95: r = x & y; break;
                    case 0x96: r = x | y; break;
                    case 0x97: r = x ^ y; break;
                    case 0x98: r = x << (y & 31); break;
                    case 0x99: r = x >> (y & 31); break;
                    case 0x9a: r = static_cast<int32_t>(static_cast<uint32_t>(x) >> (y & 31)); break;
                }
                regs[aa] = Value::from_int(r);
                pc += 2;
                break;
            }
            // Binary 3-reg long (0x9b..0xa5)
            case 0x9b: case 0x9c: case 0x9d: case 0x9e: case 0x9f:
            case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: case 0xa5: {
                int b = insns[pc + 1] & 0xFF, c = (insns[pc + 1] >> 8) & 0xFF;
                int64_t x = regs[b].as_long(), y = regs[c].as_long(), r = 0;
                switch (op) {
                    case 0x9b: r = x + y; break;
                    case 0x9c: r = x - y; break;
                    case 0x9d: r = x * y; break;
                    case 0x9e: r = (y != 0) ? x / y : 0; break;
                    case 0x9f: r = (y != 0) ? x % y : 0; break;
                    case 0xa0: r = x & y; break;
                    case 0xa1: r = x | y; break;
                    case 0xa2: r = x ^ y; break;
                    case 0xa3: r = x << (y & 63); break;
                    case 0xa4: r = x >> (y & 63); break;
                    case 0xa5: r = static_cast<int64_t>(static_cast<uint64_t>(x) >> (y & 63)); break;
                }
                regs[aa] = Value::from_long(r);
                pc += 2;
                break;
            }
            // Binary 3-reg float (0xa6..0xaa)
            case 0xa6: case 0xa7: case 0xa8: case 0xa9: case 0xaa: {
                int b = insns[pc + 1] & 0xFF, c = (insns[pc + 1] >> 8) & 0xFF;
                float x = regs[b].as_float(), y = regs[c].as_float(), r = 0;
                if (op == 0xa6) r = x + y; else if (op == 0xa7) r = x - y;
                else if (op == 0xa8) r = x * y; else if (op == 0xa9) r = x / y;
                else r = std::fmod(x, y);
                regs[aa] = Value::from_float(r);
                pc += 2;
                break;
            }
            // Binary 3-reg double (0xab..0xaf)
            case 0xab: case 0xac: case 0xad: case 0xae: case 0xaf: {
                int b = insns[pc + 1] & 0xFF, c = (insns[pc + 1] >> 8) & 0xFF;
                double x = regs[b].as_double(), y = regs[c].as_double(), r = 0;
                if (op == 0xab) r = x + y; else if (op == 0xac) r = x - y;
                else if (op == 0xad) r = x * y; else if (op == 0xae) r = x / y;
                else r = std::fmod(x, y);
                regs[aa] = Value::from_double(r);
                pc += 2;
                break;
            }

            // Binary 2addr int (0xb0..0xba)
            case 0xb0: case 0xb1: case 0xb2: case 0xb3: case 0xb4:
            case 0xb5: case 0xb6: case 0xb7: case 0xb8: case 0xb9: case 0xba: {
                int a = aa & 0xF, b = (aa >> 4) & 0xF;
                int32_t x = regs[a].as_int(), y = regs[b].as_int(), r = 0;
                switch (op) {
                    case 0xb0: r = x + y; break;
                    case 0xb1: r = x - y; break;
                    case 0xb2: r = x * y; break;
                    case 0xb3: r = (y != 0) ? x / y : 0; break;
                    case 0xb4: r = (y != 0) ? x % y : 0; break;
                    case 0xb5: r = x & y; break;
                    case 0xb6: r = x | y; break;
                    case 0xb7: r = x ^ y; break;
                    case 0xb8: r = x << (y & 31); break;
                    case 0xb9: r = x >> (y & 31); break;
                    case 0xba: r = static_cast<int32_t>(static_cast<uint32_t>(x) >> (y & 31)); break;
                }
                regs[a] = Value::from_int(r);
                pc += 1;
                break;
            }
            // Binary 2addr long (0xbb..0xc5)
            case 0xbb: case 0xbc: case 0xbd: case 0xbe: case 0xbf:
            case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: case 0xc5: {
                int a = aa & 0xF, b = (aa >> 4) & 0xF;
                int64_t x = regs[a].as_long(), y = regs[b].as_long(), r = 0;
                switch (op) {
                    case 0xbb: r = x + y; break;
                    case 0xbc: r = x - y; break;
                    case 0xbd: r = x * y; break;
                    case 0xbe: r = (y != 0) ? x / y : 0; break;
                    case 0xbf: r = (y != 0) ? x % y : 0; break;
                    case 0xc0: r = x & y; break;
                    case 0xc1: r = x | y; break;
                    case 0xc2: r = x ^ y; break;
                    case 0xc3: r = x << (y & 63); break;
                    case 0xc4: r = x >> (y & 63); break;
                    case 0xc5: r = static_cast<int64_t>(static_cast<uint64_t>(x) >> (y & 63)); break;
                }
                regs[a] = Value::from_long(r);
                pc += 1;
                break;
            }
            // Binary 2addr float/double (0xc6..0xcf)
            case 0xc6: case 0xc7: case 0xc8: case 0xc9: case 0xca: {
                int a = aa & 0xF, b = (aa >> 4) & 0xF;
                float x = regs[a].as_float(), y = regs[b].as_float(), r = 0;
                if (op == 0xc6) r = x + y; else if (op == 0xc7) r = x - y;
                else if (op == 0xc8) r = x * y; else if (op == 0xc9) r = x / y;
                else r = std::fmod(x, y);
                regs[a] = Value::from_float(r);
                pc += 1;
                break;
            }
            case 0xcb: case 0xcc: case 0xcd: case 0xce: case 0xcf: {
                int a = aa & 0xF, b = (aa >> 4) & 0xF;
                double x = regs[a].as_double(), y = regs[b].as_double(), r = 0;
                if (op == 0xcb) r = x + y; else if (op == 0xcc) r = x - y;
                else if (op == 0xcd) r = x * y; else if (op == 0xce) r = x / y;
                else r = std::fmod(x, y);
                regs[a] = Value::from_double(r);
                pc += 1;
                break;
            }

            // Binary lit16 (0xd0..0xd7)
            case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: case 0xd7: {
                int a = aa & 0xF, b = (aa >> 4) & 0xF;
                int32_t x = regs[b].as_int(), imm = static_cast<int16_t>(insns[pc + 1]), r = 0;
                switch (op) {
                    case 0xd0: r = x + imm; break;
                    case 0xd1: r = imm - x; break; // rsub-int
                    case 0xd2: r = x * imm; break;
                    case 0xd3: r = (imm != 0) ? x / imm : 0; break;
                    case 0xd4: r = (imm != 0) ? x % imm : 0; break;
                    case 0xd5: r = x & imm; break;
                    case 0xd6: r = x | imm; break;
                    case 0xd7: r = x ^ imm; break;
                }
                regs[a] = Value::from_int(r);
                pc += 2;
                break;
            }
            // Binary lit8 (0xd8..0xe2)
            case 0xd8: case 0xd9: case 0xda: case 0xdb: case 0xdc:
            case 0xdd: case 0xde: case 0xdf: case 0xe0: case 0xe1: case 0xe2: {
                int b = insns[pc + 1] & 0xFF;
                int32_t imm = static_cast<int8_t>((insns[pc + 1] >> 8) & 0xFF);
                int32_t x = regs[b].as_int(), r = 0;
                switch (op) {
                    case 0xd8: r = x + imm; break;
                    case 0xd9: r = imm - x; break;
                    case 0xda: r = x * imm; break;
                    case 0xdb: r = (imm != 0) ? x / imm : 0; break;
                    case 0xdc: r = (imm != 0) ? x % imm : 0; break;
                    case 0xdd: r = x & imm; break;
                    case 0xde: r = x | imm; break;
                    case 0xdf: r = x ^ imm; break;
                    case 0xe0: r = x << (imm & 31); break;
                    case 0xe1: r = x >> (imm & 31); break;
                    case 0xe2: r = static_cast<int32_t>(static_cast<uint32_t>(x) >> (imm & 31)); break;
                }
                regs[aa] = Value::from_int(r);
                pc += 2;
                break;
            }

            default:
                OG_LOGW("DalvikVM", "Unhandled opcode 0x" + ([&]() {
                    char b[8]; std::snprintf(b, sizeof(b), "%02x", op); return std::string(b);
                })() + " in " + method.class_desc + "->" + method.name);
                return Value::null_val();
        }
    }
    return Value::null_val();
}

} // namespace og
