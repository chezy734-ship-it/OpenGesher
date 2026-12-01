#include "opengesher/vm.h"
#include "opengesher/framework.h"
#include <cmath>
#include <cctype>
#include <random>
#include <regex>
#include <thread>

namespace og {

void register_java_stdlib(DalvikVM& vm) {
    // ========================================================================
    // Standard Exception Hierarchy (so Throwable.<init> & getMessage work!)
    // ========================================================================
    vm.ensure_class("Ljava/lang/Throwable;", "Ljava/lang/Object;");
    vm.ensure_class("Ljava/lang/Error;", "Ljava/lang/Throwable;");
    vm.ensure_class("Ljava/lang/Exception;", "Ljava/lang/Throwable;");
    vm.ensure_class("Ljava/lang/RuntimeException;", "Ljava/lang/Exception;");
    vm.ensure_class("Ljava/lang/NullPointerException;", "Ljava/lang/RuntimeException;");
    vm.ensure_class("Ljava/lang/IllegalStateException;", "Ljava/lang/RuntimeException;");
    vm.ensure_class("Ljava/lang/IllegalArgumentException;", "Ljava/lang/RuntimeException;");
    vm.ensure_class("Ljava/lang/UnsupportedOperationException;", "Ljava/lang/RuntimeException;");
    vm.ensure_class("Ljava/lang/IndexOutOfBoundsException;", "Ljava/lang/RuntimeException;");
    vm.ensure_class("Ljava/lang/ArrayIndexOutOfBoundsException;", "Ljava/lang/IndexOutOfBoundsException;");
    vm.ensure_class("Ljava/lang/ClassCastException;", "Ljava/lang/RuntimeException;");
    vm.ensure_class("Ljava/lang/NumberFormatException;", "Ljava/lang/IllegalArgumentException;");
    vm.ensure_class("Ljava/lang/ClassNotFoundException;", "Ljava/lang/Exception;");
    vm.ensure_class("Ljava/lang/ReflectiveOperationException;", "Ljava/lang/Exception;");
    vm.ensure_class("Ljava/lang/InstantiationException;", "Ljava/lang/ReflectiveOperationException;");
    vm.ensure_class("Ljava/lang/IllegalAccessException;", "Ljava/lang/ReflectiveOperationException;");
    vm.ensure_class("Ljava/io/IOException;", "Ljava/lang/Exception;");

    // Collections hierarchy
    vm.ensure_class("Ljava/util/AbstractCollection;", "Ljava/lang/Object;");
    vm.ensure_class("Ljava/util/AbstractList;", "Ljava/util/AbstractCollection;");
    vm.ensure_class("Ljava/util/ArrayList;", "Ljava/util/AbstractList;");
    vm.ensure_class("Ljava/util/LinkedList;", "Ljava/util/AbstractList;");
    vm.ensure_class("Ljava/util/Vector;", "Ljava/util/AbstractList;");
    vm.ensure_class("Ljava/util/Stack;", "Ljava/util/Vector;");
    vm.ensure_class("Ljava/util/concurrent/CopyOnWriteArrayList;", "Ljava/util/ArrayList;");
    vm.ensure_class("Ljava/util/HashSet;", "Ljava/util/ArrayList;");
    vm.ensure_class("Ljava/util/LinkedHashSet;", "Ljava/util/HashSet;");
    vm.ensure_class("Ljava/util/EnumSet;", "Ljava/util/HashSet;");
    vm.ensure_class("Ljava/util/concurrent/CopyOnWriteArraySet;", "Ljava/util/ArrayList;");

    vm.ensure_class("Ljava/util/AbstractMap;", "Ljava/lang/Object;");
    vm.ensure_class("Ljava/util/HashMap;", "Ljava/util/AbstractMap;");
    vm.ensure_class("Ljava/util/LinkedHashMap;", "Ljava/util/HashMap;");
    vm.ensure_class("Ljava/util/WeakHashMap;", "Ljava/util/HashMap;");
    vm.ensure_class("Ljava/util/TreeMap;", "Ljava/util/HashMap;");
    vm.ensure_class("Ljava/util/concurrent/ConcurrentHashMap;", "Ljava/util/HashMap;");

    // Boxed numeric hierarchy (Integer/Long/Float/Double/Short/Byte -> Number)
    vm.ensure_class("Ljava/lang/Number;", "Ljava/lang/Object;");
    vm.ensure_class("Ljava/lang/Integer;", "Ljava/lang/Number;");
    vm.ensure_class("Ljava/lang/Long;", "Ljava/lang/Number;");
    vm.ensure_class("Ljava/lang/Float;", "Ljava/lang/Number;");
    vm.ensure_class("Ljava/lang/Double;", "Ljava/lang/Number;");
    vm.ensure_class("Ljava/lang/Short;", "Ljava/lang/Number;");
    vm.ensure_class("Ljava/lang/Byte;", "Ljava/lang/Number;");
    vm.ensure_class("Ljava/lang/String;", "Ljava/lang/Object;")->interfaces.push_back("Ljava/lang/CharSequence;");
    vm.ensure_class("Ljava/lang/StringBuilder;", "Ljava/lang/Object;")->interfaces.push_back("Ljava/lang/CharSequence;");
    vm.ensure_class("Ljava/lang/StringBuffer;", "Ljava/lang/Object;")->interfaces.push_back("Ljava/lang/CharSequence;");

    // Reference hierarchy
    vm.ensure_class("Ljava/lang/ref/Reference;", "Ljava/lang/Object;");
    vm.ensure_class("Ljava/lang/ref/WeakReference;", "Ljava/lang/ref/Reference;");
    vm.ensure_class("Ljava/lang/ref/SoftReference;", "Ljava/lang/ref/Reference;");

    // ========================================================================
    // java.lang.Object
    // ========================================================================
    vm.register_native("Ljava/lang/Object;", "<init>", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/Object;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_string("null"));
            if (!a[0].obj->str_val.empty()) return Value::from_obj(v.new_string(a[0].obj->str_val));
            return Value::from_obj(v.new_string(DalvikVM::desc_to_java_name(a[0].obj->class_desc)));
        });
    vm.register_native("Ljava/lang/Object;", "equals", "(Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_bool(false);
            return Value::from_bool(a[0].obj == a[1].obj);
        });
    vm.register_native("Ljava/lang/Object;", "hashCode", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            return Value::from_int(static_cast<int32_t>(reinterpret_cast<uintptr_t>(a[0].obj.get()) & 0x7FFFFFFF));
        });
    vm.register_native("Ljava/lang/Object;", "getClass", "()Ljava/lang/Class;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto c = v.new_object("Ljava/lang/Class;");
            if (!a.empty() && a[0].obj) c->str_val = a[0].obj->class_desc;
            return Value::from_obj(c);
        });
    vm.register_native("Ljava/lang/Object;", "clone", "()Ljava/lang/Object;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            const auto& src = a[0].obj;
            auto dst = v.new_object(src->class_desc);
            dst->fields = src->fields;
            dst->str_val = src->str_val;
            dst->array_elems = src->array_elems;
            dst->array_elem_type = src->array_elem_type;
            dst->native_peer = src->native_peer;
            return Value::from_obj(dst);
        });

    // ========================================================================
    // java.lang.Enum (Critical for AndroidX Lifecycle & Kotlin enums!)
    // ========================================================================
    vm.ensure_class("Ljava/lang/Enum;", "Ljava/lang/Object;");
    vm.register_native("Ljava/lang/Enum;", "<init>", "(Ljava/lang/String;I)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj) {
                a[0].obj->set_field("name", a[1]);
                a[0].obj->set_field("ordinal", a[2]);
                a[0].obj->str_val = v.get_string(a[1].obj);
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/Enum;", "name", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) return Value::from_obj(v.new_string(a[0].obj->str_val));
            return Value::from_obj(v.new_string(""));
        });
    vm.register_native("Ljava/lang/Enum;", "ordinal", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) return a[0].obj->get_field("ordinal");
            return Value::from_int(0);
        });
    vm.register_native("Ljava/lang/Enum;", "compareTo", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                int o1 = a[0].obj->get_field("ordinal").as_int();
                int o2 = a[1].obj->get_field("ordinal").as_int();
                return Value::from_int(o1 - o2);
            }
            return Value::from_int(0);
        });
    vm.register_native("Ljava/lang/Enum;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) return Value::from_obj(v.new_string(a[0].obj->str_val));
            return Value::from_obj(v.new_string(""));
        });

    // ========================================================================
    // java.lang.ref.Reference / WeakReference / SoftReference
    // ========================================================================
    vm.register_native("Ljava/lang/ref/Reference;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("referent", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/ref/WeakReference;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("referent", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/ref/SoftReference;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("referent", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/ref/Reference;", "get", "()Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) return a[0].obj->get_field("referent");
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/ref/Reference;", "clear", "()V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->set_field("referent", Value::null_val());
            return Value::null_val();
        });

    // ========================================================================
    // java.lang.Class
    // ========================================================================
    vm.register_native("Ljava/lang/Class;", "getName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(DalvikVM::desc_to_java_name(v.get_string(a[0].obj))));
        });
    vm.register_native("Ljava/lang/Class;", "getCanonicalName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(DalvikVM::desc_to_java_name(v.get_string(a[0].obj))));
        });
    vm.register_native("Ljava/lang/Class;", "getSimpleName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string full = DalvikVM::desc_to_java_name(v.get_string(a[0].obj));
            auto dot = full.rfind('.');
            return Value::from_obj(v.new_string(dot == std::string::npos ? full : full.substr(dot + 1)));
        });
    vm.register_native("Ljava/lang/Class;", "isAssignableFrom", "(Ljava/lang/Class;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj || !a[1].obj) return Value::from_bool(false);
            return Value::from_bool(v.is_instance_of(a[1].obj->str_val, a[0].obj->str_val));
        });
    vm.register_native("Ljava/lang/Class;", "isInstance", "(Ljava/lang/Object;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj || !a[1].obj) return Value::from_bool(false);
            return Value::from_bool(v.is_instance_of(a[1].obj->class_desc, a[0].obj->str_val));
        });
    vm.register_native("Ljava/lang/Class;", "isArray", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(!a.empty() && a[0].obj && !a[0].obj->str_val.empty() && a[0].obj->str_val[0] == '[');
        });
    vm.register_native("Ljava/lang/Class;", "isPrimitive", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(!a.empty() && a[0].obj && a[0].obj->str_val.size() == 1);
        });
    vm.register_native("Ljava/lang/Class;", "isAnonymousClass", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/lang/Class;", "isLocalClass", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/lang/Class;", "getField", "(Ljava/lang/String;)Ljava/lang/reflect/Field;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto f = v.new_object("Ljava/lang/reflect/Field;");
            if (a.size() >= 2 && a[0].obj) {
                f->set_field("cls", Value::from_obj(v.new_string(a[0].obj->str_val)));
                f->str_val = v.get_string(a[1].obj);
            }
            return Value::from_obj(f);
        });
    vm.register_native("Ljava/lang/reflect/Field;", "get", "(Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            std::string fname = a[0].obj->str_val;
            if (a.size() >= 2 && a[1].obj) return a[1].obj->get_field(fname);
            std::string cls = v.get_string(a[0].obj->get_field("cls").obj);
            return v.get_static_field(cls, fname);
        });
    vm.register_native("Ljava/lang/Class;", "forName", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty()) {
                v.throw_exception("Ljava/lang/ClassNotFoundException;", "null");
                return Value::null_val();
            }
            std::string name = v.get_string(a[0].obj);
            std::string desc = DalvikVM::java_name_to_desc(name);
            if (!v.has_class(desc)) {
                v.throw_exception("Ljava/lang/ClassNotFoundException;", name);
                return Value::null_val();
            }
            auto c = v.new_object("Ljava/lang/Class;");
            c->str_val = desc;
            return Value::from_obj(c);
        });
    vm.register_native("Ljava/lang/Class;", "newInstance", "()Ljava/lang/Object;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            std::string desc = a[0].obj->str_val;
            auto inst = v.new_object(desc);
            v.invoke_method(desc, "<init>", "()V", {Value::from_obj(inst)}, false);
            return Value::from_obj(inst);
        });

    // ========================================================================
    // java.lang.String
    // ========================================================================
    vm.register_native("Ljava/lang/String;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                if (a[1].obj->class_desc == "Ljava/lang/String;") {
                    a[0].obj->str_val = a[1].obj->str_val;
                } else if (a[1].obj->class_desc == "[B" || a[1].obj->class_desc == "[C") {
                    std::string s;
                    for (const auto& e : a[1].obj->array_elems) s.push_back(static_cast<char>(e.as_int()));
                    a[0].obj->str_val = std::move(s);
                }
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/String;", "length", "()I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_int(a.empty() ? 0 : static_cast<int32_t>(v.get_string(a[0].obj).size()));
        });
    vm.register_native("Ljava/lang/String;", "isEmpty", "()Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_bool(a.empty() || v.get_string(a[0].obj).empty());
        });
    vm.register_native("Ljava/lang/String;", "equals", "(Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj || !a[1].obj) return Value::from_bool(false);
            return Value::from_bool(a[0].obj->str_val == a[1].obj->str_val);
        });
    vm.register_native("Ljava/lang/String;", "equalsIgnoreCase", "(Ljava/lang/String;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj || !a[1].obj) return Value::from_bool(false);
            std::string s1 = v.get_string(a[0].obj), s2 = v.get_string(a[1].obj);
            if (s1.size() != s2.size()) return Value::from_bool(false);
            for (size_t i = 0; i < s1.size(); ++i)
                if (std::tolower(static_cast<unsigned char>(s1[i])) != std::tolower(static_cast<unsigned char>(s2[i])))
                    return Value::from_bool(false);
            return Value::from_bool(true);
        });
    vm.register_native("Ljava/lang/String;", "contains", "(Ljava/lang/CharSequence;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_bool(false);
            return Value::from_bool(v.get_string(a[0].obj).find(v.get_string(a[1].obj)) != std::string::npos);
        });
    vm.register_native("Ljava/lang/String;", "startsWith", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_bool(false);
            auto s = v.get_string(a[0].obj), p = v.get_string(a[1].obj);
            return Value::from_bool(s.rfind(p, 0) == 0);
        });
    vm.register_native("Ljava/lang/String;", "endsWith", "(Ljava/lang/String;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_bool(false);
            auto s = v.get_string(a[0].obj), suf = v.get_string(a[1].obj);
            return Value::from_bool(s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0);
        });
    vm.register_native("Ljava/lang/String;", "indexOf", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_int(-1);
            std::string s = v.get_string(a[0].obj);
            size_t from = (a.size() >= 3) ? static_cast<size_t>(std::max(0, a[2].as_int())) : 0;
            size_t pos = std::string::npos;
            if (a[1].kind == ValKind::Int) pos = s.find(static_cast<char>(a[1].as_int()), from);
            else pos = s.find(v.get_string(a[1].obj), from);
            return Value::from_int(pos == std::string::npos ? -1 : static_cast<int32_t>(pos));
        });
    vm.register_native("Ljava/lang/String;", "lastIndexOf", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_int(-1);
            std::string s = v.get_string(a[0].obj);
            size_t pos = (a[1].kind == ValKind::Int) ? s.rfind(static_cast<char>(a[1].as_int()))
                                                     : s.rfind(v.get_string(a[1].obj));
            return Value::from_int(pos == std::string::npos ? -1 : static_cast<int32_t>(pos));
        });
    vm.register_native("Ljava/lang/String;", "concat", "(Ljava/lang/String;)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(v.get_string(a[0].obj) + v.get_string(a[1].obj)));
        });
    vm.register_native("Ljava/lang/String;", "substring", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            size_t b = static_cast<size_t>(std::max(0, a[1].as_int()));
            size_t e = (a.size() >= 3) ? static_cast<size_t>(std::max(0, a[2].as_int())) : s.size();
            if (b > s.size()) b = s.size();
            if (e > s.size()) e = s.size();
            return Value::from_obj(v.new_string(e >= b ? s.substr(b, e - b) : ""));
        });
    vm.register_native("Ljava/lang/String;", "trim", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            size_t l = 0, r = s.size();
            while (l < r && std::isspace(static_cast<unsigned char>(s[l]))) ++l;
            while (r > l && std::isspace(static_cast<unsigned char>(s[r - 1]))) --r;
            return Value::from_obj(v.new_string(s.substr(l, r - l)));
        });
    vm.register_native("Ljava/lang/String;", "toLowerCase", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return Value::from_obj(v.new_string(s));
        });
    vm.register_native("Ljava/lang/String;", "toUpperCase", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            return Value::from_obj(v.new_string(s));
        });
    vm.register_native("Ljava/lang/String;", "replace", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            if (a.size() >= 3) {
                std::string from = (a[1].kind == ValKind::Int) ? std::string(1, static_cast<char>(a[1].as_int())) : v.to_string(a[1]);
                std::string to   = (a[2].kind == ValKind::Int) ? std::string(1, static_cast<char>(a[2].as_int())) : v.to_string(a[2]);
                if (!from.empty()) {
                    size_t pos = 0;
                    while ((pos = s.find(from, pos)) != std::string::npos) {
                        s.replace(pos, from.size(), to);
                        pos += to.size();
                    }
                }
            }
            return Value::from_obj(v.new_string(s));
        });
    vm.register_native("Ljava/lang/String;", "split", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            std::string delim = a.size() >= 2 ? v.get_string(a[1].obj) : " ";
            std::vector<std::string> parts;
            try {
                std::regex re(delim);
                std::sregex_token_iterator it(s.begin(), s.end(), re, -1), end;
                for (; it != end; ++it) parts.push_back(*it);
            } catch (...) {
                parts.push_back(s);
            }
            auto arr = v.new_array("[Ljava/lang/String;", parts.size());
            for (size_t i = 0; i < parts.size(); ++i) arr->array_elems[i] = Value::from_obj(v.new_string(parts[i]));
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/lang/String;", "format", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            // Supports String.format(fmt, Object...) and String.format(Locale, fmt, Object...)
            size_t fmt_idx = (a.size() >= 2 && a[0].obj && a[0].obj->class_desc == "Ljava/util/Locale;") ? 1 : 0;
            if (fmt_idx >= a.size()) return Value::from_obj(v.new_string(""));
            std::string fmt = v.get_string(a[fmt_idx].obj);
            std::vector<Value> fargs;
            if (fmt_idx + 1 < a.size() && a[fmt_idx + 1].obj) fargs = a[fmt_idx + 1].obj->array_elems;
            std::string out;
            size_t ai = 0;
            for (size_t i = 0; i < fmt.size(); ++i) {
                if (fmt[i] == '%' && i + 1 < fmt.size()) {
                    if (fmt[i + 1] == '%') { out.push_back('%'); ++i; continue; }
                    size_t j = i + 1;
                    while (j < fmt.size() && !std::isalpha(static_cast<unsigned char>(fmt[j]))) ++j;
                    if (j < fmt.size()) {
                        out += (ai < fargs.size()) ? v.to_string(fargs[ai++]) : "";
                        i = j;
                        continue;
                    }
                }
                out.push_back(fmt[i]);
            }
            return Value::from_obj(v.new_string(out));
        });
    vm.register_native("Ljava/lang/String;", "valueOf", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty()) return Value::from_obj(v.new_string(""));
            return Value::from_obj(v.new_string(v.to_string(a[0])));
        });
    vm.register_native("Ljava/lang/String;", "getBytes", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            auto arr = v.new_array("[B", s.size());
            for (size_t i = 0; i < s.size(); ++i) arr->array_elems[i] = Value::from_int(static_cast<int8_t>(s[i]));
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/lang/String;", "toCharArray", "()[C",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            auto arr = v.new_array("[C", s.size());
            for (size_t i = 0; i < s.size(); ++i) arr->array_elems[i] = Value::from_int(static_cast<uint8_t>(s[i]));
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/lang/String;", "charAt", "(I)C",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            int idx = a[1].as_int();
            return Value::from_int((idx >= 0 && static_cast<size_t>(idx) < s.size()) ? static_cast<uint8_t>(s[idx]) : 0);
        });
    vm.register_native("Ljava/lang/String;", "hashCode", "()I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            int32_t h = 0;
            for (unsigned char c : s) h = 31 * h + c;
            return Value::from_int(h);
        });

    // ========================================================================
    // java.lang.StringBuilder / StringBuffer
    // ========================================================================
    for (const char* cls : {"Ljava/lang/StringBuilder;", "Ljava/lang/StringBuffer;"}) {
        vm.register_native(cls, "<init>", "",
            [](DalvikVM&, const std::vector<Value>& a) {
                if (a.size() >= 2 && a[0].obj && a[1].kind == ValKind::Object && a[1].obj) {
                    a[0].obj->str_val = a[1].obj->str_val;
                }
                return Value::null_val();
            });
        vm.register_native(cls, "append", "",
            [](DalvikVM& v, const std::vector<Value>& a) {
                if (a.size() >= 2 && a[0].obj) {
                    a[0].obj->str_val += v.to_string(a[1]);
                }
                return a.empty() ? Value::null_val() : a[0];
            });
        vm.register_native(cls, "toString", "()Ljava/lang/String;",
            [](DalvikVM& v, const std::vector<Value>& a) {
                return Value::from_obj(v.new_string(a.empty() ? "" : v.get_string(a[0].obj)));
            });
        vm.register_native(cls, "length", "()I",
            [](DalvikVM& v, const std::vector<Value>& a) {
                return Value::from_int(a.empty() ? 0 : static_cast<int32_t>(v.get_string(a[0].obj).size()));
            });
        vm.register_native(cls, "setLength", "(I)V",
            [](DalvikVM&, const std::vector<Value>& a) {
                if (a.size() >= 2 && a[0].obj) a[0].obj->str_val.resize(std::max(0, a[1].as_int()));
                return Value::null_val();
            });
    }

    // ========================================================================
    // java.lang.System
    // ========================================================================
    auto out_stream = vm.new_object("Ljava/io/PrintStream;");
    vm.set_static_field("Ljava/lang/System;", "out", Value::from_obj(out_stream));
    vm.set_static_field("Ljava/lang/System;", "err", Value::from_obj(out_stream));

    vm.register_native("Ljava/io/PrintStream;", "println", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            OG_LOGI("System.out", (a.size() >= 2) ? v.to_string(a[1]) : "");
            return Value::null_val();
        });
    vm.register_native("Ljava/io/PrintStream;", "print", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2) OG_LOGI("System.out", v.to_string(a[1]));
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/System;", "currentTimeMillis", "()J",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_long(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        });
    vm.register_native("Ljava/lang/System;", "nanoTime", "()J",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_long(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        });
    vm.register_native("Ljava/lang/System;", "identityHashCode", "(Ljava/lang/Object;)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            return Value::from_int(static_cast<int32_t>(reinterpret_cast<uintptr_t>(a[0].obj.get()) & 0x7FFFFFFF));
        });
    vm.register_native("Ljava/lang/System;", "arraycopy", "(Ljava/lang/Object;ILjava/lang/Object;II)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 5 && a[0].obj && a[2].obj) {
                int sp = a[1].as_int(), dp = a[3].as_int(), len = a[4].as_int();
                for (int i = 0; i < len; ++i) {
                    if (sp + i >= 0 && static_cast<size_t>(sp + i) < a[0].obj->array_elems.size() &&
                        dp + i >= 0 && static_cast<size_t>(dp + i) < a[2].obj->array_elems.size()) {
                        a[2].obj->array_elems[dp + i] = a[0].obj->array_elems[sp + i];
                    }
                }
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/System;", "getProperty", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string k = (a.size() >= 1) ? v.get_string(a[0].obj) : "";
            if (k == "os.name") return Value::from_obj(v.new_string("Linux"));
            if (k == "os.arch") return Value::from_obj(v.new_string("aarch64"));
            if (k == "line.separator") return Value::from_obj(v.new_string("\n"));
            if (a.size() >= 2) return a[1];
            return Value::null_val();
        });

    // ========================================================================
    // Boxed Primitives & Math
    // ========================================================================
    vm.register_native("Ljava/lang/Integer;", "valueOf", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            int val = (a[0].kind == ValKind::Object) ? std::atoi(v.get_string(a[0].obj).c_str()) : a[0].as_int();
            auto o = v.new_object("Ljava/lang/Integer;");
            o->set_field("value", Value::from_int(val));
            o->str_val = std::to_string(val);
            return Value::from_obj(o);
        });
    vm.register_native("Ljava/lang/Integer;", "intValue", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("value") : Value::from_int(0);
        });
    vm.register_native("Ljava/lang/Integer;", "parseInt", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            try {
                int radix = (a.size() >= 2) ? a[1].as_int() : 10;
                return Value::from_int(std::stoi(v.get_string(a[0].obj), nullptr, radix));
            } catch (...) { return Value::from_int(0); }
        });
    vm.register_native("Ljava/lang/Integer;", "toString", "(I)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(std::to_string(a[0].as_int())));
        });
    vm.register_native("Ljava/lang/Long;", "valueOf", "(J)Ljava/lang/Long;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto o = v.new_object("Ljava/lang/Long;");
            o->set_field("value", a[0]);
            o->str_val = std::to_string(a[0].as_long());
            return Value::from_obj(o);
        });
    vm.register_native("Ljava/lang/Long;", "longValue", "()J",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("value") : Value::from_long(0);
        });
    vm.register_native("Ljava/lang/Boolean;", "valueOf", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            bool b = (a[0].kind == ValKind::Object) ? (v.get_string(a[0].obj) == "true") : (a[0].as_int() != 0);
            auto o = v.new_object("Ljava/lang/Boolean;");
            o->set_field("value", Value::from_bool(b));
            o->str_val = b ? "true" : "false";
            return Value::from_obj(o);
        });
    vm.register_native("Ljava/lang/Boolean;", "booleanValue", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("value") : Value::from_bool(false);
        });
    vm.register_native("Ljava/lang/Float;", "valueOf", "(F)Ljava/lang/Float;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto o = v.new_object("Ljava/lang/Float;");
            o->set_field("value", a[0]);
            return Value::from_obj(o);
        });
    vm.register_native("Ljava/lang/Float;", "floatValue", "()F",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("value") : Value::from_float(0.0f);
        });
    vm.register_native("Ljava/lang/Double;", "parseDouble", "(Ljava/lang/String;)D",
        [](DalvikVM& v, const std::vector<Value>& a) {
            try { return Value::from_double(std::stod(v.get_string(a[0].obj))); }
            catch (...) { return Value::from_double(0.0); }
        });

    vm.register_native("Ljava/lang/Math;", "max", "(II)I",
        [](DalvikVM&, const std::vector<Value>& a) { return Value::from_int(std::max(a[0].as_int(), a[1].as_int())); });
    vm.register_native("Ljava/lang/Math;", "min", "(II)I",
        [](DalvikVM&, const std::vector<Value>& a) { return Value::from_int(std::min(a[0].as_int(), a[1].as_int())); });
    vm.register_native("Ljava/lang/Math;", "abs", "(I)I",
        [](DalvikVM&, const std::vector<Value>& a) { return Value::from_int(std::abs(a[0].as_int())); });
    vm.register_native("Ljava/lang/Math;", "sqrt", "(D)D",
        [](DalvikVM&, const std::vector<Value>& a) { return Value::from_double(std::sqrt(a[0].as_double())); });
    vm.register_native("Ljava/lang/Math;", "sin", "(D)D",
        [](DalvikVM&, const std::vector<Value>& a) { return Value::from_double(std::sin(a[0].as_double())); });
    vm.register_native("Ljava/lang/Math;", "cos", "(D)D",
        [](DalvikVM&, const std::vector<Value>& a) { return Value::from_double(std::cos(a[0].as_double())); });
    vm.register_native("Ljava/lang/Math;", "round", "(F)I",
        [](DalvikVM&, const std::vector<Value>& a) { return Value::from_int(static_cast<int32_t>(std::lround(a[0].as_float()))); });

    // ========================================================================
    // Collections: ArrayList, HashMap, WeakHashMap, CopyOnWrite*, Collections, Arrays, Objects
    // ========================================================================
    vm.register_native("Ljava/util/ArrayList;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].kind == ValKind::Object && a[1].obj) {
                a[0].obj->array_elems = a[1].obj->array_elems;
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/ArrayList;", "add", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() == 2 && a[0].obj) a[0].obj->array_elems.push_back(a[1]);
            else if (a.size() == 3 && a[0].obj) {
                size_t idx = std::min<size_t>(static_cast<size_t>(std::max(0, a[1].as_int())), a[0].obj->array_elems.size());
                a[0].obj->array_elems.insert(a[0].obj->array_elems.begin() + idx, a[2]);
            }
            return Value::from_bool(true);
        });
    vm.register_native("Ljava/util/ArrayList;", "get", "(I)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            int i = a[1].as_int();
            if (a[0].obj && i >= 0 && static_cast<size_t>(i) < a[0].obj->array_elems.size())
                return a[0].obj->array_elems[i];
            return Value::null_val();
        });
    vm.register_native("Ljava/util/ArrayList;", "size", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_int((!a.empty() && a[0].obj) ? static_cast<int32_t>(a[0].obj->array_elems.size()) : 0);
        });
    vm.register_native("Ljava/util/ArrayList;", "isEmpty", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(a.empty() || !a[0].obj || a[0].obj->array_elems.empty());
        });
    vm.register_native("Ljava/util/ArrayList;", "clear", "()V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->array_elems.clear();
            return Value::null_val();
        });
    vm.register_native("Ljava/util/ArrayList;", "remove", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].kind == ValKind::Int) {
                int i = a[1].as_int();
                if (i >= 0 && static_cast<size_t>(i) < a[0].obj->array_elems.size()) {
                    auto old = a[0].obj->array_elems[i];
                    a[0].obj->array_elems.erase(a[0].obj->array_elems.begin() + i);
                    return old;
                }
            }
            return Value::from_bool(false);
        });

    // Type-preserving HashMap (keeps exact Character/Integer/Enum/String/Object keys!)
    auto map_key_eq = [](DalvikVM& v, const Value& k1, const Value& k2) -> bool {
        if (k1.kind != k2.kind) return false;
        if (k1.kind != ValKind::Object) return k1.raw == k2.raw;
        if (k1.obj == k2.obj) return true;
        if (!k1.obj || !k2.obj) return false;
        if (k1.obj->class_desc == k2.obj->class_desc &&
            (k1.obj->class_desc == "Ljava/lang/String;" ||
             k1.obj->class_desc == "Ljava/lang/Character;" ||
             k1.obj->class_desc == "Ljava/lang/Integer;")) {
            return k1.obj->str_val == k2.obj->str_val;
        }
        auto eq = v.invoke_method(k1.obj->class_desc, "equals", "(Ljava/lang/Object;)Z", {k1, k2}, true);
        return eq.as_int() != 0;
    };

    vm.register_native("Ljava/util/HashMap;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/util/HashMap;", "put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
        [map_key_eq](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj) {
                for (auto& kv : a[0].obj->map_entries) {
                    if (map_key_eq(v, kv.first, a[1])) {
                        Value old = kv.second;
                        kv.second = a[2];
                        return old;
                    }
                }
                a[0].obj->map_entries.push_back({a[1], a[2]});
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/HashMap;", "get", "(Ljava/lang/Object;)Ljava/lang/Object;",
        [map_key_eq](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                for (const auto& kv : a[0].obj->map_entries) {
                    if (map_key_eq(v, kv.first, a[1])) return kv.second;
                }
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/HashMap;", "remove", "(Ljava/lang/Object;)Ljava/lang/Object;",
        [map_key_eq](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                auto& entries = a[0].obj->map_entries;
                for (auto it = entries.begin(); it != entries.end(); ++it) {
                    if (map_key_eq(v, it->first, a[1])) {
                        Value old = it->second;
                        entries.erase(it);
                        return old;
                    }
                }
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/HashMap;", "containsKey", "(Ljava/lang/Object;)Z",
        [map_key_eq](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                for (const auto& kv : a[0].obj->map_entries) {
                    if (map_key_eq(v, kv.first, a[1])) return Value::from_bool(true);
                }
            }
            return Value::from_bool(false);
        });
    vm.register_native("Ljava/util/HashMap;", "size", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_int((!a.empty() && a[0].obj) ? static_cast<int32_t>(a[0].obj->map_entries.size()) : 0);
        });
    vm.register_native("Ljava/util/HashMap;", "isEmpty", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(a.empty() || !a[0].obj || a[0].obj->map_entries.empty());
        });
    vm.register_native("Ljava/util/HashMap;", "clear", "()V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->map_entries.clear();
            return Value::null_val();
        });

    vm.register_native("Ljava/util/ArrayList;", "iterator", "()Ljava/util/Iterator;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto it = v.new_object("Ljava/util/Iterator;");
            if (!a.empty() && a[0].obj) it->array_elems = a[0].obj->array_elems;
            it->set_field("idx", Value::from_int(0));
            return Value::from_obj(it);
        });
    vm.register_native("Ljava/util/Iterator;", "hasNext", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_bool(false);
            int idx = a[0].obj->get_field("idx").as_int();
            return Value::from_bool(idx >= 0 && static_cast<size_t>(idx) < a[0].obj->array_elems.size());
        });
    vm.register_native("Ljava/util/Iterator;", "next", "()Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            int idx = a[0].obj->get_field("idx").as_int();
            if (idx >= 0 && static_cast<size_t>(idx) < a[0].obj->array_elems.size()) {
                a[0].obj->set_field("idx", Value::from_int(idx + 1));
                return a[0].obj->array_elems[idx];
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/HashMap;", "keySet", "()Ljava/util/Set;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto s = v.new_object("Ljava/util/HashSet;");
            if (!a.empty() && a[0].obj) {
                for (const auto& kv : a[0].obj->map_entries) s->array_elems.push_back(kv.first);
            }
            return Value::from_obj(s);
        });
    vm.register_native("Ljava/util/HashMap;", "values", "()Ljava/util/Collection;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto list = v.new_object("Ljava/util/ArrayList;");
            if (!a.empty() && a[0].obj) {
                for (const auto& kv : a[0].obj->map_entries) list->array_elems.push_back(kv.second);
            }
            return Value::from_obj(list);
        });
    vm.register_native("Ljava/util/HashMap;", "entrySet", "()Ljava/util/Set;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto s = v.new_object("Ljava/util/HashSet;");
            if (!a.empty() && a[0].obj) {
                for (const auto& kv : a[0].obj->map_entries) {
                    auto e = v.new_object("Ljava/util/Map$Entry;");
                    e->set_field("key", kv.first);
                    e->set_field("value", kv.second);
                    s->array_elems.push_back(Value::from_obj(e));
                }
            }
            return Value::from_obj(s);
        });
    vm.register_native("Ljava/util/HashMap;", "putAll", "(Ljava/util/Map;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                for (const auto& kv : a[1].obj->map_entries) a[0].obj->map_entries.push_back(kv);
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/Map$Entry;", "getKey", "()Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("key") : Value::null_val();
        });
    vm.register_native("Ljava/util/Map$Entry;", "getValue", "()Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("value") : Value::null_val();
        });

    vm.register_native("Ljava/lang/Character;", "valueOf", "(C)Ljava/lang/Character;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto o = v.new_object("Ljava/lang/Character;");
            int ch = a.empty() ? 0 : a[0].as_int();
            o->set_field("value", Value::from_int(ch));
            o->str_val = std::string(1, static_cast<char>(ch & 0xFF));
            return Value::from_obj(o);
        });
    vm.register_native("Ljava/lang/Character;", "charValue", "()C",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("value") : Value::from_int(0);
        });

    vm.register_native("Ljava/util/EnumSet;", "allOf", "(Ljava/lang/Class;)Ljava/util/EnumSet;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto es = v.new_object("Ljava/util/EnumSet;");
            if (!a.empty() && a[0].obj && !a[0].obj->str_val.empty()) {
                std::string edesc = a[0].obj->str_val;
                auto vals = v.invoke_method(edesc, "values", "()[" + edesc, {}, false);
                if (!vals.is_null() && vals.obj) es->array_elems = vals.obj->array_elems;
            }
            return Value::from_obj(es);
        });
    vm.register_native("Ljava/util/EnumSet;", "noneOf", "(Ljava/lang/Class;)Ljava/util/EnumSet;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/util/EnumSet;")); });
    vm.register_native("Ljava/util/EnumSet;", "of", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto es = v.new_object("Ljava/util/EnumSet;");
            for (const auto& x : a) es->array_elems.push_back(x);
            return Value::from_obj(es);
        });

    vm.register_native("Ljava/util/Collections;", "synchronizedMap", "(Ljava/util/Map;)Ljava/util/Map;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Collections;", "unmodifiableMap", "(Ljava/util/Map;)Ljava/util/Map;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Collections;", "unmodifiableSet", "(Ljava/util/Set;)Ljava/util/Set;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Collections;", "synchronizedList", "(Ljava/util/List;)Ljava/util/List;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Collections;", "unmodifiableList", "(Ljava/util/List;)Ljava/util/List;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Collections;", "emptyList", "()Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/util/ArrayList;")); });
    vm.register_native("Ljava/util/Collections;", "emptyMap", "()Ljava/util/Map;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/util/HashMap;")); });
    vm.register_native("Ljava/util/Collections;", "singleton", "(Ljava/lang/Object;)Ljava/util/Set;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto s = v.new_object("Ljava/util/HashSet;");
            if (!a.empty()) s->array_elems.push_back(a[0]);
            return Value::from_obj(s);
        });
    vm.register_native("Ljava/util/Collections;", "singletonList", "(Ljava/lang/Object;)Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto list = v.new_object("Ljava/util/ArrayList;");
            if (!a.empty()) list->array_elems.push_back(a[0]);
            return Value::from_obj(list);
        });

    vm.register_native("Ljava/util/Arrays;", "asList", "([Ljava/lang/Object;)Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto list = v.new_object("Ljava/util/ArrayList;");
            if (!a.empty() && a[0].obj) list->array_elems = a[0].obj->array_elems;
            return Value::from_obj(list);
        });
    vm.register_native("Ljava/util/Objects;", "requireNonNull", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Objects;", "equals", "(Ljava/lang/Object;Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_bool(false);
            if (a[0].obj == a[1].obj) return Value::from_bool(true);
            if (a[0].obj && a[1].obj && a[0].obj->class_desc == "Ljava/lang/String;" && a[1].obj->class_desc == "Ljava/lang/String;")
                return Value::from_bool(a[0].obj->str_val == a[1].obj->str_val);
            return Value::from_bool(false);
        });

    // ========================================================================
    // java.util.regex.Pattern & Matcher
    // ========================================================================
    vm.register_native("Ljava/util/regex/Pattern;", "compile", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto p = v.new_object("Ljava/util/regex/Pattern;");
            if (!a.empty()) p->str_val = v.get_string(a[0].obj);
            return Value::from_obj(p);
        });
    vm.register_native("Ljava/util/regex/Pattern;", "matcher", "(Ljava/lang/CharSequence;)Ljava/util/regex/Matcher;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto m = v.new_object("Ljava/util/regex/Matcher;");
            if (a.size() >= 2 && a[0].obj) {
                m->set_field("pattern", Value::from_obj(v.new_string(a[0].obj->str_val)));
                m->set_field("input", Value::from_obj(v.new_string(v.to_string(a[1]))));
            }
            return Value::from_obj(m);
        });
    vm.register_native("Ljava/util/regex/Matcher;", "find", "()Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_bool(false);
            try {
                std::regex re(v.get_string(a[0].obj->get_field("pattern").obj));
                std::string inp = v.get_string(a[0].obj->get_field("input").obj);
                return Value::from_bool(std::regex_search(inp, re));
            } catch (...) { return Value::from_bool(false); }
        });
    vm.register_native("Ljava/util/regex/Matcher;", "matches", "()Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_bool(false);
            try {
                std::regex re(v.get_string(a[0].obj->get_field("pattern").obj));
                std::string inp = v.get_string(a[0].obj->get_field("input").obj);
                return Value::from_bool(std::regex_match(inp, re));
            } catch (...) { return Value::from_bool(false); }
        });

    // ========================================================================
    // java.text.DecimalFormatSymbols & java.util.Locale
    // ========================================================================
    vm.register_native("Ljava/text/DecimalFormatSymbols;", "getInstance", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/text/DecimalFormatSymbols;"));
        });
    vm.register_native("Ljava/text/DecimalFormatSymbols;", "getDecimalSeparator", "()C",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int('.'); });
    vm.register_native("Ljava/text/DecimalFormatSymbols;", "getGroupingSeparator", "()C",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(','); });
    vm.register_native("Ljava/text/DecimalFormatSymbols;", "getZeroDigit", "()C",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int('0'); });
    vm.register_native("Ljava/text/DecimalFormatSymbols;", "getMinusSign", "()C",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int('-'); });

    auto def_locale = vm.new_object("Ljava/util/Locale;");
    def_locale->str_val = "en_US";
    vm.set_static_field("Ljava/util/Locale;", "US", Value::from_obj(def_locale));
    vm.set_static_field("Ljava/util/Locale;", "ENGLISH", Value::from_obj(def_locale));
    vm.set_static_field("Ljava/util/Locale;", "ROOT", Value::from_obj(def_locale));
    vm.register_native("Ljava/util/Locale;", "getDefault", "",
        [def_locale](DalvikVM&, const std::vector<Value>&) { return Value::from_obj(def_locale); });
    vm.register_native("Ljava/util/Locale;", "getLanguage", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_string("en")); });
    vm.register_native("Ljava/util/Locale;", "getCountry", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_string("US")); });

    // ========================================================================
    // java.util.concurrent.*
    // ========================================================================
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "newUpdater", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto u = v.new_object("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;");
            if (a.size() >= 3) u->str_val = v.get_string(a[2].obj);
            return Value::from_obj(u);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "compareAndSet", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 4 && a[0].obj && a[1].obj) {
                a[1].obj->set_field(a[0].obj->str_val, a[3]);
                return Value::from_bool(true);
            }
            return Value::from_bool(false);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "get", "(Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) return a[1].obj->get_field(a[0].obj->str_val);
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "set", "(Ljava/lang/Object;Ljava/lang/Object;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj && a[1].obj) a[1].obj->set_field(a[0].obj->str_val, a[2]);
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("value", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "get", "()Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("value") : Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "set", "(Ljava/lang/Object;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("value", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "compareAndSet", "(Ljava/lang/Object;Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj) { a[0].obj->set_field("value", a[2]); return Value::from_bool(true); }
            return Value::from_bool(false);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "newUpdater", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto u = v.new_object("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;");
            if (a.size() >= 2) u->str_val = v.get_string(a[1].obj);
            return Value::from_obj(u);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "newUpdater", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto u = v.new_object("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;");
            if (a.size() >= 2) u->str_val = v.get_string(a[1].obj);
            return Value::from_obj(u);
        });
    vm.register_native("Ljava/lang/Runtime;", "getRuntime", "()Ljava/lang/Runtime;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/lang/Runtime;")); });
    vm.register_native("Ljava/lang/Runtime;", "availableProcessors", "()I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(4); });
    vm.register_native("Ljava/lang/Runtime;", "maxMemory", "()J",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_long(256LL * 1024 * 1024); });
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "toNanos", "(J)J",
        [](DalvikVM&, const std::vector<Value>& a) { return a.size() >= 2 ? Value::from_long(a[1].as_long() * 1000000LL) : Value::from_long(0); });
    vm.register_native("Ljava/util/concurrent/Executors;", "newFixedThreadPool", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/util/concurrent/ExecutorService;"));
        });
    vm.register_native("Ljava/util/concurrent/Executors;", "newSingleThreadExecutor", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/util/concurrent/ExecutorService;"));
        });
    vm.register_native("Ljava/util/concurrent/ExecutorService;", "execute", "(Ljava/lang/Runnable;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj) v.invoke_method(a[1].obj->class_desc, "run", "()V", {a[1]}, true);
            return Value::null_val();
        });

    // ========================================================================
    // java.lang.Thread & java.lang.Throwable
    // ========================================================================
    auto main_thread = vm.new_object("Ljava/lang/Thread;");
    main_thread->str_val = "main";
    vm.set_static_field("Ljava/lang/Thread;", "__main__", Value::from_obj(main_thread));

    vm.register_native("Ljava/lang/Thread;", "currentThread", "()Ljava/lang/Thread;",
        [main_thread](DalvikVM&, const std::vector<Value>&) { return Value::from_obj(main_thread); });
    vm.register_native("Ljava/lang/Thread;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("target", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/Thread;", "start", "()V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                auto target = a[0].obj->get_field("target");
                if (!target.is_null() && target.obj) {
                    v.invoke_method(target.obj->class_desc, "run", "()V", {target}, true);
                } else {
                    v.invoke_method(a[0].obj->class_desc, "run", "()V", {a[0]}, true);
                }
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/Thread;", "sleep", "(J)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].as_long() > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min<int64_t>(a[0].as_long(), 2000)));
            }
            return Value::null_val();
        });

    vm.register_native("Ljava/lang/Throwable;", "<init>", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                a[0].obj->set_field("detailMessage", a[1]);
                a[0].obj->str_val = v.to_string(a[1]);
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/Throwable;", "getMessage", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) return a[0].obj->get_field("detailMessage");
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/Throwable;", "getStackTrace", "()[Ljava/lang/StackTraceElement;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_array("[Ljava/lang/StackTraceElement;", 0));
        });
    vm.register_native("Ljava/lang/Throwable;", "setStackTrace", "([Ljava/lang/StackTraceElement;)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/util/concurrent/ThreadLocalRandom;", "current", "()Ljava/util/concurrent/ThreadLocalRandom;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/util/concurrent/ThreadLocalRandom;"));
        });
    vm.register_native("Ljava/util/concurrent/ThreadLocalRandom;", "nextInt", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            static std::mt19937 rng(42);
            if (a.size() >= 2 && a[1].as_int() > 0) return Value::from_int(static_cast<int32_t>(rng() % a[1].as_int()));
            return Value::from_int(static_cast<int32_t>(rng()));
        });

    // ========================================================================
    // java.net.URL / HttpURLConnection (backed by WinHTTP -> Windows Root Certs!)
    // ========================================================================
    vm.register_native("Ljava/net/URL;", "<init>", "(Ljava/lang/String;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->str_val = v.get_string(a[1].obj);
            return Value::null_val();
        });
    vm.register_native("Ljava/net/URL;", "openConnection", "()Ljava/net/URLConnection;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto conn = v.new_object("Ljava/net/HttpURLConnection;");
            conn->str_val = v.get_string(a[0].obj);
            conn->set_field("method", Value::from_obj(v.new_string("GET")));
            return Value::from_obj(conn);
        });
    vm.register_native("Ljava/net/HttpURLConnection;", "setRequestMethod", "(Ljava/lang/String;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("method", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/net/HttpURLConnection;", "getResponseCode", "()I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            auto resp = WinHttpBridge::request(
                v.get_string(a[0].obj->get_field("method").obj),
                a[0].obj->str_val);
            a[0].obj->set_field("status", Value::from_int(resp.status_code));
            a[0].obj->set_field("body", Value::from_obj(v.new_string(resp.body)));
            return Value::from_int(resp.status_code);
        });
    vm.register_native("Ljava/net/HttpURLConnection;", "getInputStream", "()Ljava/io/InputStream;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto is = v.new_object("Ljava/io/ByteArrayInputStream;");
            if (!a.empty() && a[0].obj) {
                auto body_val = a[0].obj->get_field("body");
                if (body_val.is_null()) {
                    auto resp = WinHttpBridge::request("GET", a[0].obj->str_val);
                    is->str_val = resp.body;
                } else {
                    is->str_val = v.get_string(body_val.obj);
                }
            }
            return Value::from_obj(is);
        });

    // ========================================================================
    // java.io.*
    // ========================================================================
    vm.register_native("Ljava/io/InputStreamReader;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) a[0].obj->str_val = a[1].obj->str_val;
            return Value::null_val();
        });
    vm.register_native("Ljava/io/BufferedReader;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                a[0].obj->str_val = a[1].obj->str_val;
                a[0].obj->set_field("pos", Value::from_int(0));
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/io/BufferedReader;", "readLine", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            const auto& s = a[0].obj->str_val;
            size_t pos = static_cast<size_t>(a[0].obj->get_field("pos").as_int());
            if (pos >= s.size()) return Value::null_val();
            auto nl = s.find('\n', pos);
            std::string line;
            if (nl == std::string::npos) {
                line = s.substr(pos);
                pos = s.size();
            } else {
                line = s.substr(pos, nl - pos);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                pos = nl + 1;
            }
            a[0].obj->set_field("pos", Value::from_int(static_cast<int32_t>(pos)));
            return Value::from_obj(v.new_string(line));
        });
    vm.register_native("Ljava/io/File;", "<init>", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() == 2 && a[0].obj) a[0].obj->str_val = v.to_string(a[1]);
            else if (a.size() >= 3 && a[0].obj) a[0].obj->str_val = v.to_string(a[1]) + "/" + v.to_string(a[2]);
            return Value::null_val();
        });
    vm.register_native("Ljava/io/File;", "getAbsolutePath", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(v.get_string(a[0].obj)));
        });
    vm.register_native("Ljava/io/File;", "getPath", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(v.get_string(a[0].obj)));
        });
    vm.register_native("Ljava/io/File;", "getName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto p = fs_path(v.get_string(a[0].obj));
            return Value::from_obj(v.new_string(wide_to_utf8(p.filename().wstring())));
        });
    vm.register_native("Ljava/io/File;", "exists", "()Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_bool(std::filesystem::exists(fs_path(v.get_string(a[0].obj))));
        });
    vm.register_native("Ljava/io/File;", "mkdirs", "()Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::error_code ec;
            return Value::from_bool(std::filesystem::create_directories(fs_path(v.get_string(a[0].obj)), ec));
        });

    // ========================================================================
    // Collection interfaces, String.matches, Locale.forLanguageTag, AtomicReference
    // ========================================================================
    auto make_iter = [](DalvikVM& v, const std::vector<Value>& a) {
        auto it = v.new_object("Ljava/util/Iterator;");
        if (!a.empty() && a[0].obj) it->array_elems = a[0].obj->array_elems;
        it->set_field("idx", Value::from_int(0));
        return Value::from_obj(it);
    };
    vm.register_native("Ljava/lang/Iterable;", "iterator", "()Ljava/util/Iterator;", make_iter);
    vm.register_native("Ljava/util/Collection;", "iterator", "()Ljava/util/Iterator;", make_iter);
    vm.register_native("Ljava/util/List;", "iterator", "()Ljava/util/Iterator;", make_iter);
    vm.register_native("Ljava/util/Set;", "iterator", "()Ljava/util/Iterator;", make_iter);
    vm.register_native("Ljava/util/HashSet;", "iterator", "()Ljava/util/Iterator;", make_iter);

    auto add_all_fn = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 2 && a[0].obj && a[1].obj) {
            for (const auto& e : a[1].obj->array_elems) a[0].obj->array_elems.push_back(e);
            return Value::from_bool(!a[1].obj->array_elems.empty());
        }
        return Value::from_bool(false);
    };
    vm.register_native("Ljava/util/ArrayList;", "addAll", "", add_all_fn);
    vm.register_native("Ljava/util/List;", "addAll", "", add_all_fn);
    vm.register_native("Ljava/util/Collection;", "addAll", "", add_all_fn);
    vm.register_native("Ljava/util/Collection;", "removeAll", "(Ljava/util/Collection;)Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/util/Collections;", "reverse", "(Ljava/util/List;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) std::reverse(a[0].obj->array_elems.begin(), a[0].obj->array_elems.end());
            return Value::null_val();
        });
    vm.register_native("Ljava/util/Collections;", "emptyList", "()Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/util/ArrayList;")); });
    vm.register_native("Ljava/util/Collections;", "singletonList", "(Ljava/lang/Object;)Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto l = v.new_object("Ljava/util/ArrayList;");
            if (!a.empty()) l->array_elems.push_back(a[0]);
            return Value::from_obj(l);
        });

    vm.register_native("Ljava/lang/String;", "matches", "(Ljava/lang/String;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_bool(false);
            try { return Value::from_bool(std::regex_match(v.get_string(a[0].obj), std::regex(v.get_string(a[1].obj)))); }
            catch (...) { return Value::from_bool(false); }
        });
    vm.register_native("Ljava/util/Locale;", "forLanguageTag", "(Ljava/lang/String;)Ljava/util/Locale;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto loc = v.new_object("Ljava/util/Locale;");
            loc->str_val = a.empty() ? "en-US" : v.get_string(a[0].obj);
            return Value::from_obj(loc);
        });
    vm.register_native("Ljava/lang/Long;", "getLong", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto o = v.new_object("Ljava/lang/Long;");
            int64_t def = (a.size() >= 2 && a[1].kind == ValKind::Long) ? a[1].as_long() : 0;
            o->set_field("value", Value::from_long(def));
            return Value::from_obj(o);
        });

    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("val", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "get", "()Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? a[0].obj->get_field("val") : Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "set", "(Ljava/lang/Object;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("val", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "getAndSet", "(Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                Value old = a[0].obj->get_field("val");
                a[0].obj->set_field("val", a[1]);
                return old;
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "compareAndSet", "(Ljava/lang/Object;Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj) {
                Value cur = a[0].obj->get_field("val");
                if (cur.obj == a[1].obj) {
                    a[0].obj->set_field("val", a[2]);
                    return Value::from_bool(true);
                }
            }
            return Value::from_bool(false);
        });
}

} // namespace og
