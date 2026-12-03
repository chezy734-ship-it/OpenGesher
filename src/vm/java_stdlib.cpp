#include "opengesher/vm.h"
#include "opengesher/framework.h"
#include <algorithm>
#include <cmath>
#include <cctype>
#include <random>
#include <chrono>
#include <cstring>
#include <regex>
#include <thread>

namespace og {

static std::vector<Value> extract_collection_elems(DalvikVM& v, const Value& col) {
    if (col.kind != ValKind::Object || !col.obj) return {};
    if (!col.obj->array_elems.empty()) return col.obj->array_elems;
    const auto& cd = col.obj->class_desc;
    if (cd != "Ljava/util/ArrayList;" && cd != "Ljava/util/HashSet;" &&
        cd != "Ljava/util/LinkedList;" && cd != "Ljava/util/Vector;" &&
        cd != "Ljava/util/LinkedHashSet;") {
        auto arr = v.invoke_method(cd, "toArray", "()[Ljava/lang/Object;", {col}, true);
        if (v.has_exception()) (void)v.take_exception();
        if (arr.kind == ValKind::Object && arr.obj) return arr.obj->array_elems;
    }
    return {};
}

// --- Cryptographic digests (java.security.MessageDigest) ---------------------
// Compact self-contained SHA-1 / SHA-256 / MD5. Libraries such as Crashlytics and
// analytics hash ids and signatures through MessageDigest; without real digests the
// callers dereference a null byte[] and abort Application.onCreate.
static uint32_t rotl32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }

static std::vector<uint8_t> sha1_digest(const std::vector<uint8_t>& msg) {
    std::vector<uint8_t> d = msg;
    d.push_back(0x80);
    while (d.size() % 64 != 56) d.push_back(0);
    const uint64_t bits = static_cast<uint64_t>(msg.size()) * 8;
    for (int i = 7; i >= 0; --i) d.push_back(static_cast<uint8_t>((bits >> (i * 8)) & 0xFF));
    uint32_t h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE, h3 = 0x10325476, h4 = 0xC3D2E1F0;
    for (size_t off = 0; off < d.size(); off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(d[off + i * 4]) << 24) | (uint32_t(d[off + i * 4 + 1]) << 16) |
                   (uint32_t(d[off + i * 4 + 2]) << 8) | uint32_t(d[off + i * 4 + 3]);
        for (int i = 16; i < 80; ++i) w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, e = h3, f = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t g, k;
            if (i < 20) { g = (b & c) | (~b & e); k = 0x5A827999; }
            else if (i < 40) { g = b ^ c ^ e; k = 0x6ED9EBA1; }
            else if (i < 60) { g = (b & c) | (b & e) | (c & e); k = 0x8F1BBCDC; }
            else { g = b ^ c ^ e; k = 0xCA62C1D6; }
            uint32_t t = rotl32(a, 5) + g + f + k + w[i];
            f = e; e = c; c = rotl32(b, 30); b = a; a = t;
        }
        h0 += a; h1 += b; h2 += c; h3 += e; h4 += f;
    }
    std::vector<uint8_t> out;
    out.reserve(20);
    for (uint32_t h : {h0, h1, h2, h3, h4})
        for (int i = 3; i >= 0; --i) out.push_back(static_cast<uint8_t>((h >> (i * 8)) & 0xFF));
    return out;
}

static std::vector<uint8_t> sha256_digest(const std::vector<uint8_t>& msg) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    std::vector<uint8_t> d = msg;
    d.push_back(0x80);
    while (d.size() % 64 != 56) d.push_back(0);
    const uint64_t bits = static_cast<uint64_t>(msg.size()) * 8;
    for (int i = 7; i >= 0; --i) d.push_back(static_cast<uint8_t>((bits >> (i * 8)) & 0xFF));
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    for (size_t off = 0; off < d.size(); off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t(d[off + i * 4]) << 24) | (uint32_t(d[off + i * 4 + 1]) << 16) |
                   (uint32_t(d[off + i * 4 + 2]) << 8) | uint32_t(d[off + i * 4 + 3]);
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotl32(w[i - 15], 7) ^ rotl32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotl32(w[i - 2], 17) ^ rotl32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], e = h[3], f = h[4], g = h[5], o = h[6], p = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = rotl32(f, 6) ^ rotl32(f, 11) ^ rotl32(f, 25);
            uint32_t ch = (f & g) ^ (~f & o);
            uint32_t t1 = p + S1 + ch + K[i] + w[i];
            uint32_t S0 = rotl32(a, 2) ^ rotl32(a, 13) ^ rotl32(a, 22);
            uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + mj;
            p = o; o = g; g = f; f = e + t1;
            e = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += e;
        h[4] += f; h[5] += g; h[6] += o; h[7] += p;
    }
    std::vector<uint8_t> out;
    out.reserve(32);
    for (uint32_t v : h)
        for (int i = 3; i >= 0; --i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    return out;
}

static std::vector<uint8_t> md5_digest(const std::vector<uint8_t>& msg) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const int S[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                              5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                              4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                              6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    std::vector<uint8_t> d = msg;
    d.push_back(0x80);
    while (d.size() % 64 != 56) d.push_back(0);
    const uint64_t bits = static_cast<uint64_t>(msg.size()) * 8;
    for (int i = 0; i < 8; ++i) d.push_back(static_cast<uint8_t>((bits >> (i * 8)) & 0xFF));
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    for (size_t off = 0; off < d.size(); off += 64) {
        uint32_t m[16];
        for (int i = 0; i < 16; ++i)
            m[i] = uint32_t(d[off + i * 4]) | (uint32_t(d[off + i * 4 + 1]) << 8) |
                   (uint32_t(d[off + i * 4 + 2]) << 16) | (uint32_t(d[off + i * 4 + 3]) << 24);
        uint32_t a = h[0], b = h[1], c = h[2], e = h[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) { f = (b & c) | (~b & e); g = i; }
            else if (i < 32) { f = (e & b) | (~e & c); g = (5 * i + 1) % 16; }
            else if (i < 48) { f = b ^ c ^ e; g = (3 * i + 5) % 16; }
            else { f = c ^ (b | ~e); g = (7 * i) % 16; }
            uint32_t tmp = e;
            e = c;
            c = b;
            b = b + rotl32(a + f + K[i] + m[g], S[i]);
            a = tmp;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += e;
    }
    std::vector<uint8_t> out;
    out.reserve(16);
    for (uint32_t v : h)
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    return out;
}

// --- Java regex -> std::regex (ECMAScript) ----------------------------------
// Java patterns use anchors and constructs that std::regex rejects (\A, \z, \Q..\E,
// possessive quantifiers). Unsupported ones made Pattern.compile throw, so every
// validation using Pattern (e.g. Firebase's API-key check) silently failed.
static std::string normalize_java_regex(const std::string& p) {
    std::string out;
    out.reserve(p.size() + 8);
    for (size_t i = 0; i < p.size(); ++i) {
        char c = p[i];
        if (c != '\\' || i + 1 >= p.size()) {
            out += c;
            continue;
        }
        char n = p[i + 1];
        if (n == 'A') { out += '^'; ++i; continue; }
        if (n == 'z' || n == 'Z') { out += '$'; ++i; continue; }
        if (n == 'Q') {
            size_t end = p.find("\\E", i + 2);
            std::string lit = p.substr(i + 2, end == std::string::npos ? std::string::npos : end - i - 2);
            for (char lc : lit) {
                if (std::strchr(".^$|()[]{}*+?\\", lc)) out += '\\';
                out += lc;
            }
            i = (end == std::string::npos) ? p.size() : end + 1;
            continue;
        }
        if (n == 'E') { ++i; continue; }
        out += c;
        out += n;
        ++i;
    }
    // Possessive quantifiers (X*+, X++, X?+, X{n,m}+) behave like greedy ones here.
    std::string fixed;
    fixed.reserve(out.size());
    for (size_t i = 0; i < out.size(); ++i) {
        fixed += out[i];
        bool quant = out[i] == '*' || out[i] == '+' || out[i] == '?';
        if (quant && i + 1 < out.size() && out[i + 1] == '+') ++i;
        else if (out[i] == '}' && i + 1 < out.size() && out[i + 1] == '+') ++i;
    }
    return fixed;
}

// --- java.nio.ByteBuffer helpers -------------------------------------------
// The buffer contents live in VmObject::str_val, position/limit in fields.
static bool bb_little(const VmObject& o) { return o.get_field("__le").as_int() != 0; }
static int32_t bb_pos(const VmObject& o) { return o.get_field("__pos").as_int(); }
static int32_t bb_lim(const VmObject& o) { return o.get_field("__lim").as_int(); }
static uint64_t bb_load(const std::string& b, size_t off, int bytes, bool le) {
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) {
        size_t idx = le ? off + static_cast<size_t>(i) : off + static_cast<size_t>(bytes - 1 - i);
        v = (v << 8) | static_cast<uint8_t>(idx < b.size() ? b[idx] : 0);
    }
    return v;
}
static void bb_store(std::string& b, size_t off, uint64_t v, int bytes, bool le) {
    for (int i = 0; i < bytes; ++i) {
        size_t idx = le ? off + static_cast<size_t>(i) : off + static_cast<size_t>(bytes - 1 - i);
        if (idx < b.size()) b[idx] = static_cast<char>((v >> (i * 8)) & 0xFF);
    }
}

// java.util.Random: the JDK's 48-bit linear congruential generator, state kept per object.
static uint64_t random_next_bits(const ObjPtr& o, int bits) {
    Value sv = o->get_field("__seed");
    uint64_t seed = sv.kind == ValKind::Long ? static_cast<uint64_t>(sv.as_long()) : 0;
    seed = (seed * 0x5DEECE66DULL + 0xBULL) & ((1ULL << 48) - 1);
    o->set_field("__seed", Value::from_long(static_cast<int64_t>(seed)));
    return seed >> (48 - bits);
}

// ----------------------------------------------------------------------------
// Java generic signatures (dex Signature annotation) -> java.lang.reflect.Type
// ----------------------------------------------------------------------------
namespace {

struct JavaTypeRef {
    enum Kind { Class, Primitive, Array, TypeVar, Wildcard, Parameterized } kind = Class;
    std::string desc;               // Class/Primitive/Array descriptor
    std::string name;               // TypeVar identifier / raw class name
    std::vector<JavaTypeRef> args;  // type arguments, or the single array component
};

struct JavaSigParser {
    const std::string& s;
    size_t i = 0;
    explicit JavaSigParser(const std::string& sig) : s(sig) {}

    char peek() const { return i < s.size() ? s[i] : '\0'; }
    bool eat(char c) { if (peek() == c) { ++i; return true; } return false; }
    std::string read_until(const char* stops) {
        size_t start = i;
        while (i < s.size() && !std::strchr(stops, s[i])) ++i;
        return s.substr(start, i - start);
    }

    void parse_type_args(std::vector<JavaTypeRef>& out) {
        if (!eat('<')) return;
        while (i < s.size() && peek() != '>') {
            if (eat('*')) {
                JavaTypeRef w; w.kind = JavaTypeRef::Wildcard;
                out.push_back(w);
            } else if (eat('+') || eat('-')) {
                JavaTypeRef w; w.kind = JavaTypeRef::Wildcard;
                w.args.push_back(parse_type());
                out.push_back(w);
            } else {
                out.push_back(parse_type());
            }
        }
        eat('>');
    }

    JavaTypeRef parse_type() {
        JavaTypeRef t;
        if (eat('[')) {
            t.kind = JavaTypeRef::Array;
            t.args.push_back(parse_type());
            return t;
        }
        if (eat('T')) {
            t.kind = JavaTypeRef::TypeVar;
            t.name = read_until(";");
            eat(';');
            return t;
        }
        if (eat('L')) {
            std::string path = read_until("<;.");
            std::string full = path;
            if (peek() == '<') {
                t.kind = JavaTypeRef::Parameterized;
                parse_type_args(t.args);
                while (eat('.')) {
                    std::string inner = read_until("<;.");
                    full += "$" + inner;
                    if (peek() == '<') parse_type_args(t.args);
                }
                eat(';');
            } else {
                while (eat('.')) full += "$" + read_until("<;.");
                eat(';');
                t.kind = JavaTypeRef::Class;
            }
            t.desc = "L" + full + ";";
            t.name = full;
            return t;
        }
        if (i < s.size()) {
            t.kind = JavaTypeRef::Primitive;
            t.desc = std::string(1, s[i++]);
        }
        return t;
    }

    // ClassSignature: TypeParameters? SuperclassSignature SuperinterfaceSignature*
    std::vector<JavaTypeRef> parse_class_signature() {
        if (eat('<')) {
            int depth = 1;
            while (i < s.size() && depth > 0) {
                if (s[i] == '<') ++depth;
                else if (s[i] == '>') --depth;
                ++i;
            }
        }
        std::vector<JavaTypeRef> out;
        while (i < s.size()) out.push_back(parse_type());
        return out;
    }
};

Value java_type_to_value(DalvikVM& v, const JavaTypeRef& t) {
    switch (t.kind) {
        case JavaTypeRef::Primitive:
        case JavaTypeRef::Class:
            return Value::from_obj(v.get_class_object(t.desc));
        case JavaTypeRef::Array: {
            if (t.args.empty()) return Value::from_obj(v.get_class_object("[Ljava/lang/Object;"));
            const JavaTypeRef& comp = t.args[0];
            if (comp.kind == JavaTypeRef::Class || comp.kind == JavaTypeRef::Primitive)
                return Value::from_obj(v.get_class_object("[" + comp.desc));
            auto gat = v.new_object("Ljava/lang/reflect/GenericArrayType;");
            gat->set_field("genericComponentType", java_type_to_value(v, comp));
            return Value::from_obj(gat);
        }
        case JavaTypeRef::TypeVar: {
            auto tv = v.new_object("Ljava/lang/reflect/TypeVariable;");
            tv->set_field("name", Value::from_obj(v.new_string(t.name)));
            auto bounds = v.new_array("[Ljava/lang/reflect/Type;", 1);
            bounds->array_elems[0] = Value::from_obj(v.get_class_object("Ljava/lang/Object;"));
            tv->set_field("bounds", Value::from_obj(bounds));
            return Value::from_obj(tv);
        }
        case JavaTypeRef::Wildcard: {
            auto wt = v.new_object("Ljava/lang/reflect/WildcardType;");
            auto upper = v.new_array("[Ljava/lang/reflect/Type;", t.args.empty() ? 1 : 0);
            if (t.args.empty()) upper->array_elems[0] = Value::from_obj(v.get_class_object("Ljava/lang/Object;"));
            else upper->array_elems[0] = java_type_to_value(v, t.args[0]);
            wt->set_field("upperBounds", Value::from_obj(upper));
            wt->set_field("lowerBounds", Value::from_obj(v.new_array("[Ljava/lang/reflect/Type;", 0)));
            return Value::from_obj(wt);
        }
        case JavaTypeRef::Parameterized: {
            auto pt = v.new_object("Ljava/lang/reflect/ParameterizedType;");
            pt->set_field("rawType", Value::from_obj(v.get_class_object(t.desc)));
            auto args = v.new_array("[Ljava/lang/reflect/Type;", t.args.size());
            for (size_t k = 0; k < t.args.size(); ++k) args->array_elems[k] = java_type_to_value(v, t.args[k]);
            pt->set_field("actualTypeArguments", Value::from_obj(args));
            pt->set_field("ownerType", Value::null_val());
            pt->set_field("typeName", Value::from_obj(v.new_string(
                DalvikVM::desc_to_java_name(t.desc) + (t.args.empty() ? "" : "<...>"))));
            return Value::from_obj(pt);
        }
    }
    return Value::null_val();
}

// StringReader.read(char[], int, int): Gson's JsonReader pulls every character through it.
Value string_reader_read(const Value& self, const Value& buf, int off, int len) {
    if (!self.obj || !buf.obj || len <= 0) return Value::from_int(-1);
    const std::string& s = self.obj->str_val;
    int pos = self.obj->get_field("__pos").as_int();
    if (pos < 0 || pos >= static_cast<int>(s.size())) return Value::from_int(-1);
    int n = std::min(len, static_cast<int>(s.size()) - pos);
    auto& arr = buf.obj->array_elems;
    for (int i = 0; i < n; ++i) {
        if (static_cast<size_t>(off + i) >= arr.size()) break;
        arr[off + i] = Value::from_int(static_cast<unsigned char>(s[pos + i]));
    }
    self.obj->set_field("__pos", Value::from_int(pos + n));
    return Value::from_int(n);
}

Value class_superclass_value(DalvikVM& v, const Value& cls) {
    if (!cls.obj || cls.obj->str_val.empty()) return Value::null_val();
    const std::string& desc = cls.obj->str_val;
    if (desc == "Ljava/lang/Object;") return Value::null_val();
    std::string sup = v.super_of(desc);
    if (!sup.empty()) return Value::from_obj(v.get_class_object(sup));
    return Value::null_val();
}

} // namespace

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

    // JDK/platform exception hierarchy. These classes are not inside the APK, so without an
    // explicit superclass they were treated as java.lang.Object and `except Ljava/lang/Throwable`
    // rejected them ("NoSuchElementException cannot be cast to Throwable").
    for (const auto& e : {
             std::pair<const char*, const char*>{"Ljava/util/NoSuchElementException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/util/InputMismatchException;", "Ljava/util/NoSuchElementException;"},
             {"Ljava/util/EmptyStackException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/util/ConcurrentModificationException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/util/IllegalFormatException;", "Ljava/lang/IllegalArgumentException;"},
             {"Ljava/util/regex/PatternSyntaxException;", "Ljava/lang/IllegalArgumentException;"},
             {"Ljava/lang/ArithmeticException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/lang/SecurityException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/lang/ArrayStoreException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/lang/NegativeArraySizeException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/lang/StringIndexOutOfBoundsException;", "Ljava/lang/IndexOutOfBoundsException;"},
             {"Ljava/lang/CloneNotSupportedException;", "Ljava/lang/Exception;"},
             {"Ljava/lang/InterruptedException;", "Ljava/lang/Exception;"},
             {"Ljava/lang/AssertionError;", "Ljava/lang/Error;"},
             {"Ljava/lang/LinkageError;", "Ljava/lang/Error;"},
             {"Ljava/lang/NoClassDefFoundError;", "Ljava/lang/LinkageError;"},
             {"Ljava/lang/ExceptionInInitializerError;", "Ljava/lang/LinkageError;"},
             {"Ljava/lang/VirtualMachineError;", "Ljava/lang/Error;"},
             {"Ljava/lang/OutOfMemoryError;", "Ljava/lang/VirtualMachineError;"},
             {"Ljava/lang/StackOverflowError;", "Ljava/lang/VirtualMachineError;"},
             {"Ljava/util/concurrent/TimeoutException;", "Ljava/lang/Exception;"},
             {"Ljava/util/concurrent/ExecutionException;", "Ljava/lang/Exception;"},
             {"Ljava/util/concurrent/BrokenBarrierException;", "Ljava/lang/Exception;"},
             {"Ljava/util/concurrent/InterruptedException;", "Ljava/lang/Exception;"},
             {"Ljava/util/concurrent/CancellationException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/util/concurrent/RejectedExecutionException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/util/concurrent/CompletionException;", "Ljava/lang/RuntimeException;"},
             {"Ljava/io/FileNotFoundException;", "Ljava/io/IOException;"},
             {"Ljava/io/EOFException;", "Ljava/io/IOException;"},
             {"Ljava/io/InterruptedIOException;", "Ljava/io/IOException;"},
             {"Ljava/io/UnsupportedEncodingException;", "Ljava/io/IOException;"},
             {"Ljava/net/SocketException;", "Ljava/io/IOException;"},
             {"Ljava/net/MalformedURLException;", "Ljava/io/IOException;"},
             {"Ljava/net/UnknownHostException;", "Ljava/io/IOException;"},
             {"Ljava/security/GeneralSecurityException;", "Ljava/lang/Exception;"},
             {"Ljava/security/NoSuchAlgorithmException;", "Ljava/security/GeneralSecurityException;"},
             {"Ljava/security/InvalidKeyException;", "Ljava/security/GeneralSecurityException;"},
             {"Ljava/text/ParseException;", "Ljava/lang/Exception;"},
         }) {
        vm.ensure_class(e.first, e.second);
    }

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
            if (a[0].obj->class_desc == "Ljava/lang/String;") return a[0];
            if (!a[0].obj->str_val.empty()) return Value::from_obj(v.new_string(a[0].obj->str_val));
            return Value::from_obj(v.new_string(DalvikVM::desc_to_java_name(a[0].obj->class_desc)));
        });
    vm.register_native("Ljava/lang/String;", "toString", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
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
            std::string desc = (!a.empty() && a[0].obj) ? a[0].obj->class_desc : "Ljava/lang/Object;";
            return Value::from_obj(v.get_class_object(desc));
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
    // Class.getPackage(): Room derives its generated implementation name from it
    // (package + "_Impl"); a null package makes Class.forName look up a dotted name.
    vm.register_native("Ljava/lang/Class;", "getPackage", "()Ljava/lang/Package;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string full = DalvikVM::desc_to_java_name(a.empty() || !a[0].obj ? "" : a[0].obj->str_val);
            auto dot = full.rfind('.');
            auto pkg = v.new_object("Ljava/lang/Package;");
            pkg->set_field("name", Value::from_obj(v.new_string(dot == std::string::npos ? "" : full.substr(0, dot))));
            return Value::from_obj(pkg);
        });
    vm.register_native("Ljava/lang/Class;", "getPackageName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string full = DalvikVM::desc_to_java_name(a.empty() || !a[0].obj ? "" : a[0].obj->str_val);
            auto dot = full.rfind('.');
            return Value::from_obj(v.new_string(dot == std::string::npos ? "" : full.substr(0, dot)));
        });
    vm.register_native("Ljava/lang/Package;", "getName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_string(""));
            Value n = a[0].obj->get_field("name");
            return n.obj ? n : Value::from_obj(v.new_string(""));
        });
    vm.register_native("Ljava/lang/Class;", "getClassLoader", "()Ljava/lang/ClassLoader;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/lang/ClassLoader;"));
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
    vm.register_native("Ljava/lang/Class;", "getSuperclass", "()Ljava/lang/Class;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return a.empty() ? Value::null_val() : class_superclass_value(v, a[0]);
        });
    // Class.getGenericSuperclass(): the signature's first type carries the actual type arguments
    // Gson's TypeToken capture needs ("new TypeToken<List<Foo>>() {}").
    vm.register_native("Ljava/lang/Class;", "getGenericSuperclass", "()Ljava/lang/reflect/Type;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty()) return Value::null_val();
            if (a[0].obj && !a[0].obj->str_val.empty()) {
                std::string sig = v.class_signature_of(a[0].obj->str_val);
                if (!sig.empty()) {
                    auto parts = JavaSigParser(sig).parse_class_signature();
                    if (!parts.empty()) return java_type_to_value(v, parts[0]);
                }
            }
            return class_superclass_value(v, a[0]);
        });
    vm.register_native("Ljava/lang/Class;", "getInterfaces", "()[Ljava/lang/Class;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_array("[Ljava/lang/Class;", 0));
        });
    vm.register_native("Ljava/lang/Class;", "getGenericInterfaces", "()[Ljava/lang/reflect/Type;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj || a[0].obj->str_val.empty())
                return Value::from_obj(v.new_array("[Ljava/lang/reflect/Type;", 0));
            std::string sig = v.class_signature_of(a[0].obj->str_val);
            if (sig.empty()) return Value::from_obj(v.new_array("[Ljava/lang/reflect/Type;", 0));
            auto parts = JavaSigParser(sig).parse_class_signature();
            auto arr = v.new_array("[Ljava/lang/reflect/Type;", parts.size() > 1 ? parts.size() - 1 : 0);
            for (size_t k = 1; k < parts.size(); ++k) arr->array_elems[k - 1] = java_type_to_value(v, parts[k]);
            return Value::from_obj(arr);
        });
    // java.lang.reflect.Type family, built from the parsed signature.
    vm.register_native("Ljava/lang/reflect/ParameterizedType;", "getRawType", "()Ljava/lang/reflect/Type;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return a[0].obj->get_field("rawType");
        });
    vm.register_native("Ljava/lang/reflect/ParameterizedType;", "getActualTypeArguments", "()[Ljava/lang/reflect/Type;",
        [](DalvikVM& v, const std::vector<Value>& a) -> Value {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_array("[Ljava/lang/reflect/Type;", 0));
            Value args = a[0].obj->get_field("actualTypeArguments");
            return args.obj ? args : Value::from_obj(v.new_array("[Ljava/lang/reflect/Type;", 0));
        });
    vm.register_native("Ljava/lang/reflect/ParameterizedType;", "getOwnerType", "()Ljava/lang/reflect/Type;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return a[0].obj->get_field("ownerType");
        });
    vm.register_native("Ljava/lang/reflect/GenericArrayType;", "getGenericComponentType", "()Ljava/lang/reflect/Type;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return a[0].obj->get_field("genericComponentType");
        });
    vm.register_native("Ljava/lang/reflect/WildcardType;", "getUpperBounds", "()[Ljava/lang/reflect/Type;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return a[0].obj->get_field("upperBounds");
        });
    vm.register_native("Ljava/lang/reflect/WildcardType;", "getLowerBounds", "()[Ljava/lang/reflect/Type;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return a[0].obj->get_field("lowerBounds");
        });
    vm.register_native("Ljava/lang/reflect/TypeVariable;", "getName", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return a[0].obj->get_field("name");
        });
    vm.register_native("Ljava/lang/reflect/TypeVariable;", "getBounds", "()[Ljava/lang/reflect/Type;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return a[0].obj->get_field("bounds");
        });
    vm.register_native("Ljava/lang/reflect/Type;", "getTypeName", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_string(""));
            Value tn = a[0].obj->get_field("typeName");
            if (tn.obj) return tn;
            if (!a[0].obj->str_val.empty())
                return Value::from_obj(v.new_string(DalvikVM::desc_to_java_name(a[0].obj->str_val)));
            return Value::from_obj(v.new_string(""));
        });
    vm.register_native("Ljava/lang/Class;", "isInterface", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/lang/Class;", "cast", "(Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.size() >= 2 ? a[1] : Value::null_val();
        });
    vm.register_native("Ljava/lang/reflect/Array;", "newInstance", "(Ljava/lang/Class;I)Ljava/lang/Object;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string comp = (!a.empty() && a[0].obj && !a[0].obj->str_val.empty()) ? a[0].obj->str_val : "Ljava/lang/Object;";
            int len = a.size() >= 2 ? std::max(0, a[1].as_int()) : 0;
            return Value::from_obj(v.new_array("[" + comp, static_cast<size_t>(len)));
        });
    vm.register_native("Ljava/lang/Class;", "isArray", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(!a.empty() && a[0].obj && !a[0].obj->str_val.empty() && a[0].obj->str_val[0] == '[');
        });
    vm.register_native("Ljava/lang/Class;", "getComponentType", "()Ljava/lang/Class;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj && a[0].obj->str_val.size() > 1 && a[0].obj->str_val[0] == '[') {
                return Value::from_obj(v.get_class_object(a[0].obj->str_val.substr(1)));
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/Class;", "isPrimitive", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(!a.empty() && a[0].obj && a[0].obj->str_val.size() == 1);
        });
    vm.register_native("Ljava/lang/Class;", "isAnonymousClass", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/lang/Class;", "isLocalClass", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/lang/Class;", "isMemberClass", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/lang/Class;", "getModifiers", "()I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(0x0001); }); // PUBLIC
    vm.register_native("Ljava/lang/reflect/Modifier;", "isPublic", "(I)Z",
        [](DalvikVM&, const std::vector<Value>& a) { return Value::from_bool(a.empty() || (a[0].as_int() & 0x0001) != 0); });
    vm.register_native("Ljava/lang/reflect/Modifier;", "isStatic", "(I)Z",
        [](DalvikVM&, const std::vector<Value>& a) { return Value::from_bool(!a.empty() && (a[0].as_int() & 0x0008) != 0); });
    vm.register_native("Ljava/lang/Class;", "getClassLoader", "()Ljava/lang/ClassLoader;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/lang/ClassLoader;")); });
    vm.register_native("Ljava/lang/ClassLoader;", "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::null_val();
            std::string name = v.get_string(a[1].obj);
            std::string desc = DalvikVM::java_name_to_desc(name);
            if (!v.has_class(desc)) {
                v.throw_exception("Ljava/lang/ClassNotFoundException;", name);
                return Value::null_val();
            }
            return Value::from_obj(v.get_class_object(desc));
        });
    auto get_ctor_fn = [](DalvikVM& v, const std::vector<Value>& a) {
        auto ctor = v.new_object("Ljava/lang/reflect/Constructor;");
        if (!a.empty() && a[0].obj) ctor->str_val = a[0].obj->str_val;
        if (a.size() >= 2 && a[1].obj) ctor->array_elems = a[1].obj->array_elems;
        return Value::from_obj(ctor);
    };
    vm.register_native("Ljava/lang/Class;", "getConstructor", "([Ljava/lang/Class;)Ljava/lang/reflect/Constructor;", get_ctor_fn);
    vm.register_native("Ljava/lang/Class;", "getDeclaredConstructor", "([Ljava/lang/Class;)Ljava/lang/reflect/Constructor;", get_ctor_fn);
    vm.register_native("Ljava/lang/reflect/Constructor;", "setAccessible", "(Z)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/reflect/Constructor;", "newInstance", "([Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj || a[0].obj->str_val.empty()) return Value::null_val();
            std::string desc = a[0].obj->str_val;
            auto inst = v.new_object(desc);
            std::string proto = "(";
            std::vector<Value> cargs = { Value::from_obj(inst) };
            for (const auto& pt : a[0].obj->array_elems) {
                if (pt.obj) proto += pt.obj->str_val;
            }
            proto += ")V";
            if (a.size() >= 2 && a[1].obj) {
                for (const auto& av : a[1].obj->array_elems) cargs.push_back(av);
            }
            v.invoke_method(desc, "<init>", proto, cargs, false);
            return Value::from_obj(inst);
        });
    // Gson walks Class.getDeclaredFields() while building reflective adapters: a null array NPEs
    // in getBoundFields, which the splash's migration chain swallows.
    auto make_field = [](DalvikVM& v, const std::string& owner, const std::string& name,
                         const std::string& type) {
        auto f = v.new_object("Ljava/lang/reflect/Field;");
        f->set_field("cls", Value::from_obj(v.new_string(owner)));
        f->set_field("__type", Value::from_obj(v.new_string(type)));
        f->str_val = name;
        return f;
    };
    vm.register_native("Ljava/lang/Class;", "getDeclaredFields", "()[Ljava/lang/reflect/Field;",
        [make_field](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_array("[Ljava/lang/reflect/Field;", 0));
            std::string owner = a[0].obj->str_val;
            auto fields = v.class_instance_fields(owner);
            auto arr = v.new_array("[Ljava/lang/reflect/Field;", fields.size());
            for (size_t i = 0; i < fields.size(); ++i)
                arr->array_elems[i] = Value::from_obj(make_field(v, owner, fields[i].first, fields[i].second));
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/lang/Class;", "getFields", "()[Ljava/lang/reflect/Field;",
        [make_field](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_array("[Ljava/lang/reflect/Field;", 0));
            std::string owner = a[0].obj->str_val;
            auto fields = v.class_instance_fields(owner);
            auto arr = v.new_array("[Ljava/lang/reflect/Field;", fields.size());
            for (size_t i = 0; i < fields.size(); ++i)
                arr->array_elems[i] = Value::from_obj(make_field(v, owner, fields[i].first, fields[i].second));
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/lang/Class;", "getDeclaredField", "(Ljava/lang/String;)Ljava/lang/reflect/Field;",
        [make_field](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::null_val();
            std::string owner = a[0].obj->str_val;
            std::string want = v.get_string(a[1].obj);
            for (const auto& f : v.class_instance_fields(owner))
                if (f.first == want) return Value::from_obj(make_field(v, owner, f.first, f.second));
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/reflect/Field;", "getName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(a.empty() || !a[0].obj ? "" : a[0].obj->str_val));
        });
    vm.register_native("Ljava/lang/reflect/Field;", "getType", "()Ljava/lang/Class;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return Value::from_obj(v.get_class_object(v.get_string(a[0].obj->get_field("__type").obj)));
        });
    vm.register_native("Ljava/lang/reflect/Field;", "getGenericType", "()Ljava/lang/reflect/Type;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return Value::from_obj(v.get_class_object(v.get_string(a[0].obj->get_field("__type").obj)));
        });
    vm.register_native("Ljava/lang/reflect/Field;", "getDeclaringClass", "()Ljava/lang/Class;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return Value::from_obj(v.get_class_object(v.get_string(a[0].obj->get_field("cls").obj)));
        });
    vm.register_native("Ljava/lang/reflect/Field;", "getModifiers", "()I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(1); });
    vm.register_native("Ljava/lang/reflect/Field;", "isSynthetic", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/lang/reflect/Field;", "set", "(Ljava/lang/Object;Ljava/lang/Object;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 3 || !a[0].obj || !a[1].obj) return Value::null_val();
            std::string type = v.get_string(a[0].obj->get_field("__type").obj);
            Value val = a[2];
            if (type == "Z" && val.kind == ValKind::Object && val.obj)
                val = Value::from_bool(val.obj->str_val == "true" || !val.obj->str_val.empty());
            a[1].obj->set_field(a[0].obj->str_val, val);
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/reflect/Field;", "getAnnotations", "()[Ljava/lang/annotation/Annotation;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_array("[Ljava/lang/annotation/Annotation;", 0));
        });
    vm.register_native("Ljava/lang/reflect/Field;", "getDeclaredAnnotations", "()[Ljava/lang/annotation/Annotation;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_array("[Ljava/lang/annotation/Annotation;", 0));
        });
    vm.register_native("Ljava/lang/reflect/Field;", "isAnnotationPresent", "(Ljava/lang/Class;)Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/lang/reflect/Field;", "getAnnotation", "(Ljava/lang/Class;)Ljava/lang/annotation/Annotation;",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/reflect/Field;", "hashCode", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            return Value::from_int(static_cast<int32_t>(std::hash<std::string>{}(a[0].obj->str_val)));
        });
    vm.register_native("Ljava/lang/reflect/Field;", "equals", "(Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj || !a[1].obj) return Value::from_bool(false);
            return Value::from_bool(a[0].obj->str_val == a[1].obj->str_val);
        });
    vm.register_native("Ljava/lang/reflect/Field;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(a.empty() || !a[0].obj ? "" : a[0].obj->str_val));
        });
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
    auto get_method_fn = [](DalvikVM& v, const std::vector<Value>& a) {
        auto m = v.new_object("Ljava/lang/reflect/Method;");
        if (!a.empty() && a[0].obj) m->set_field("cls", Value::from_obj(v.new_string(a[0].obj->str_val)));
        if (a.size() >= 2 && a[1].obj) m->str_val = v.get_string(a[1].obj);
        std::string ap = "(";
        if (a.size() >= 3 && a[2].obj) {
            for (const auto& pt : a[2].obj->array_elems) {
                if (pt.obj && !pt.obj->str_val.empty()) ap += pt.obj->str_val;
            }
        }
        ap += ")";
        m->set_field("arg_prefix", Value::from_obj(v.new_string(ap)));
        return Value::from_obj(m);
    };
    vm.register_native("Ljava/lang/Class;", "getMethod", "(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;", get_method_fn);
    vm.register_native("Ljava/lang/Class;", "getDeclaredMethod", "(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;", get_method_fn);
    vm.register_native("Ljava/lang/reflect/AccessibleObject;", "setAccessible", "(Z)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/reflect/AccessibleObject;", "isAccessible", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    vm.register_native("Ljava/lang/reflect/Method;", "setAccessible", "(Z)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/reflect/Method;", "invoke", "(Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            std::string cls = v.get_string(a[0].obj->get_field("cls").obj);
            std::string mname = a[0].obj->str_val;
            std::string ap = v.get_string(a[0].obj->get_field("arg_prefix").obj);
            if (cls.empty() || mname.empty()) return Value::null_val();
            std::vector<Value> cargs;
            if (a.size() >= 2 && !a[1].is_null()) cargs.push_back(a[1]);
            if (a.size() >= 3 && a[2].obj) {
                for (const auto& av : a[2].obj->array_elems) cargs.push_back(av);
            }
            static const char* kRets[] = {
                "Landroid/os/Handler;", "Ljava/lang/Object;", "Ljava/lang/String;",
                "Landroid/view/View;", "V", "Z", "I", "J"
            };
            for (const char* rt : kRets) {
                std::string proto = ap + rt;
                if (v.resolve_method(cls, mname, proto, true)) {
                    return v.invoke_method(cls, mname, proto, cargs, !a[1].is_null());
                }
            }
            return Value::null_val();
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
            return Value::from_obj(v.get_class_object(desc));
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
    auto charseq_subseq = [](DalvikVM& v, const std::vector<Value>& a) {
        std::string s = !a.empty() ? v.get_string(a[0].obj) : "";
        size_t b = a.size() >= 2 ? static_cast<size_t>(std::max(0, a[1].as_int())) : 0;
        size_t e = a.size() >= 3 ? static_cast<size_t>(std::max(0, a[2].as_int())) : s.size();
        b = std::min(b, s.size());
        e = std::clamp(e, b, s.size());
        return Value::from_obj(v.new_string(s.substr(b, e - b)));
    };
    vm.register_native("Ljava/lang/String;", "subSequence", "(II)Ljava/lang/CharSequence;", charseq_subseq);
    vm.register_native("Ljava/lang/CharSequence;", "subSequence", "(II)Ljava/lang/CharSequence;", charseq_subseq);
    vm.register_native("Ljava/lang/CharSequence;", "length", "()I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_int(!a.empty() ? static_cast<int32_t>(v.get_string(a[0].obj).size()) : 0);
        });
    vm.register_native("Ljava/lang/CharSequence;", "charAt", "(I)C",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = !a.empty() ? v.get_string(a[0].obj) : "";
            int idx = a.size() >= 2 ? a[1].as_int() : 0;
            return Value::from_int((idx >= 0 && static_cast<size_t>(idx) < s.size()) ? static_cast<uint8_t>(s[idx]) : 0);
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
    vm.register_native("Ljava/lang/String;", "matches", "(Ljava/lang/String;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::from_bool(false);
            try {
                std::regex re(normalize_java_regex(v.get_string(a[1].obj)));
                return Value::from_bool(std::regex_match(v.get_string(a[0].obj), re));
            } catch (...) { return Value::from_bool(false); }
        });
    vm.register_native("Ljava/lang/String;", "replaceAll", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 3 || !a[0].obj) return Value::from_obj(v.new_string(""));
            std::string s = v.get_string(a[0].obj);
            try {
                std::regex re(normalize_java_regex(v.get_string(a[1].obj)));
                return Value::from_obj(v.new_string(std::regex_replace(s, re, v.get_string(a[2].obj))));
            } catch (...) { return Value::from_obj(v.new_string(s)); }
        });
    vm.register_native("Ljava/lang/String;", "replaceFirst", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 3 || !a[0].obj) return Value::from_obj(v.new_string(""));
            std::string s = v.get_string(a[0].obj);
            try {
                std::regex re(normalize_java_regex(v.get_string(a[1].obj)));
                return Value::from_obj(v.new_string(
                    std::regex_replace(s, re, v.get_string(a[2].obj), std::regex_constants::format_first_only)));
            } catch (...) { return Value::from_obj(v.new_string(s)); }
        });
    vm.register_native("Ljava/lang/String;", "split", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string s = v.get_string(a[0].obj);
            std::string delim = a.size() >= 2 ? v.get_string(a[1].obj) : " ";
            std::vector<std::string> parts;
            try {
                std::regex re(normalize_java_regex(delim));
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
    auto append_utf8_cp = [](std::string& out, uint32_t cp) {
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    };
    vm.register_native("Ljava/lang/String;", "valueOf", "(C)Ljava/lang/String;",
        [append_utf8_cp](DalvikVM& v, const std::vector<Value>& a) {
            std::string s;
            if (!a.empty()) append_utf8_cp(s, static_cast<uint32_t>(a[0].as_int() & 0xFFFF));
            return Value::from_obj(v.new_string(s));
        });
    vm.register_native("Ljava/lang/String;", "valueOf", "(Z)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string((!a.empty() && a[0].as_int() != 0) ? "true" : "false"));
        });
    vm.register_native("Ljava/lang/String;", "valueOf", "([C)Ljava/lang/String;",
        [append_utf8_cp](DalvikVM& v, const std::vector<Value>& a) {
            std::string s;
            if (!a.empty() && a[0].obj) {
                for (const auto& ch : a[0].obj->array_elems) {
                    append_utf8_cp(s, static_cast<uint32_t>(ch.as_int() & 0xFFFF));
                }
            }
            return Value::from_obj(v.new_string(s));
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
    vm.register_native("Ljava/lang/Integer;", "highestOneBit", "(I)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            uint32_t i = a.empty() ? 0 : static_cast<uint32_t>(a[0].as_int());
            if (i == 0) return Value::from_int(0);
            uint32_t bit = 1u << 31;
            while ((i & bit) == 0) bit >>= 1;
            return Value::from_int(static_cast<int32_t>(bit));
        });
    vm.register_native("Ljava/lang/Integer;", "lowestOneBit", "(I)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            int32_t i = a.empty() ? 0 : a[0].as_int();
            return Value::from_int(i & -i);
        });
    vm.register_native("Ljava/lang/Integer;", "bitCount", "(I)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            uint32_t i = a.empty() ? 0 : static_cast<uint32_t>(a[0].as_int());
            int cnt = 0;
            while (i) { cnt += static_cast<int>(i & 1u); i >>= 1; }
            return Value::from_int(cnt);
        });
    vm.register_native("Ljava/lang/Integer;", "numberOfLeadingZeros", "(I)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            uint32_t i = a.empty() ? 0 : static_cast<uint32_t>(a[0].as_int());
            if (i == 0) return Value::from_int(32);
            int n = 0;
            while ((i & 0x80000000u) == 0) { ++n; i <<= 1; }
            return Value::from_int(n);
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

    // Boxed-type and Math constants are static fields; without them callers read null
    // (e.g. a SharedPreferences wrapper passing Boolean.FALSE as a default value).
    {
        auto boxed = [&](const char* desc, Value v, const char* text) {
            auto o = vm.new_object(desc);
            o->set_field("value", v);
            o->str_val = text;
            return Value::from_obj(o);
        };
        vm.set_static_field("Ljava/lang/Boolean;", "TRUE", boxed("Ljava/lang/Boolean;", Value::from_bool(true), "true"));
        vm.set_static_field("Ljava/lang/Boolean;", "FALSE", boxed("Ljava/lang/Boolean;", Value::from_bool(false), "false"));
        vm.set_static_field("Ljava/lang/Integer;", "MAX_VALUE", Value::from_int(std::numeric_limits<int32_t>::max()));
        vm.set_static_field("Ljava/lang/Integer;", "MIN_VALUE", Value::from_int(std::numeric_limits<int32_t>::min()));
        vm.set_static_field("Ljava/lang/Long;", "MAX_VALUE", Value::from_long(std::numeric_limits<int64_t>::max()));
        vm.set_static_field("Ljava/lang/Long;", "MIN_VALUE", Value::from_long(std::numeric_limits<int64_t>::min()));
        vm.set_static_field("Ljava/lang/Double;", "MAX_VALUE", Value::from_double(std::numeric_limits<double>::max()));
        vm.set_static_field("Ljava/lang/Double;", "MIN_VALUE", Value::from_double(std::numeric_limits<double>::min()));
        vm.set_static_field("Ljava/lang/Double;", "NaN", Value::from_double(std::numeric_limits<double>::quiet_NaN()));
        vm.set_static_field("Ljava/lang/Double;", "POSITIVE_INFINITY", Value::from_double(std::numeric_limits<double>::infinity()));
        vm.set_static_field("Ljava/lang/Double;", "NEGATIVE_INFINITY", Value::from_double(-std::numeric_limits<double>::infinity()));
        vm.set_static_field("Ljava/lang/Float;", "MAX_VALUE", Value::from_float(std::numeric_limits<float>::max()));
        vm.set_static_field("Ljava/lang/Float;", "MIN_VALUE", Value::from_float(std::numeric_limits<float>::min()));
        vm.set_static_field("Ljava/lang/Float;", "NaN", Value::from_float(std::numeric_limits<float>::quiet_NaN()));
        vm.set_static_field("Ljava/lang/Character;", "MIN_VALUE", Value::from_int(0));
        vm.set_static_field("Ljava/lang/Character;", "MAX_VALUE", Value::from_int(0xFFFF));
        vm.set_static_field("Ljava/lang/Math;", "PI", Value::from_double(3.14159265358979323846));
        vm.set_static_field("Ljava/lang/Math;", "E", Value::from_double(2.71828182845904523536));
    }

    // ========================================================================
    // java.math.* (BigDecimal, BigInteger, MathContext, RoundingMode)
    // ========================================================================
    auto format_decimal = [](double d) -> std::string {
        if (std::isnan(d) || std::isinf(d)) return "0";
        if (std::abs(d) < 1e15 && std::floor(d) == d) {
            long long iv = static_cast<long long>(d);
            return std::to_string(iv);
        }
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.12f", d);
        std::string s(buf);
        if (s.find('.') != std::string::npos) {
            while (!s.empty() && s.back() == '0') s.pop_back();
            if (!s.empty() && s.back() == '.') s.pop_back();
        }
        return s.empty() ? "0" : s;
    };
    auto make_bd = [format_decimal](DalvikVM& v, double d) -> Value {
        auto o = v.new_object("Ljava/math/BigDecimal;");
        o->set_field("val", Value::from_double(d));
        o->str_val = format_decimal(d);
        return Value::from_obj(o);
    };
    auto bd_val = [](const Value& x) -> double {
        return (x.kind == ValKind::Object && x.obj) ? x.obj->get_field("val").as_double() : 0.0;
    };
    vm.ensure_class("Ljava/math/RoundingMode;", "Ljava/lang/Enum;");
    for (const char* rm : {"UP", "DOWN", "CEILING", "FLOOR", "HALF_UP", "HALF_DOWN", "HALF_EVEN", "UNNECESSARY"}) {
        auto rmo = vm.new_object("Ljava/math/RoundingMode;");
        rmo->str_val = rm;
        vm.set_static_field("Ljava/math/RoundingMode;", rm, Value::from_obj(rmo));
    }
    vm.ensure_class("Ljava/math/MathContext;", "Ljava/lang/Object;");
    for (const char* mc : {"DECIMAL32", "DECIMAL64", "DECIMAL128", "UNLIMITED"}) {
        auto mco = vm.new_object("Ljava/math/MathContext;");
        mco->str_val = mc;
        vm.set_static_field("Ljava/math/MathContext;", mc, Value::from_obj(mco));
    }
    vm.register_native("Ljava/math/MathContext;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("precision", a[1]);
            return Value::null_val();
        });
    vm.set_static_field("Ljava/math/BigInteger;", "ZERO", Value::from_obj([&](){ auto o = vm.new_object("Ljava/math/BigInteger;"); o->set_field("val", Value::from_long(0)); o->str_val = "0"; return o; }()));
    vm.set_static_field("Ljava/math/BigInteger;", "ONE",  Value::from_obj([&](){ auto o = vm.new_object("Ljava/math/BigInteger;"); o->set_field("val", Value::from_long(1)); o->str_val = "1"; return o; }()));
    vm.set_static_field("Ljava/math/BigInteger;", "TEN",  Value::from_obj([&](){ auto o = vm.new_object("Ljava/math/BigInteger;"); o->set_field("val", Value::from_long(10)); o->str_val = "10"; return o; }()));
    vm.register_native("Ljava/math/BigInteger;", "<init>", "(Ljava/lang/String;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                std::string s = v.get_string(a[1].obj);
                int64_t val = 0;
                try { val = std::stoll(s); } catch (...) {}
                a[0].obj->set_field("val", Value::from_long(val));
                a[0].obj->str_val = std::to_string(val);
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/math/BigInteger;", "valueOf", "(J)Ljava/math/BigInteger;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto o = v.new_object("Ljava/math/BigInteger;");
            int64_t val = a.empty() ? 0 : a[0].as_long();
            o->set_field("val", Value::from_long(val));
            o->str_val = std::to_string(val);
            return Value::from_obj(o);
        });
    vm.register_native("Ljava/math/BigInteger;", "multiply", "(Ljava/math/BigInteger;)Ljava/math/BigInteger;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            int64_t x = (!a.empty() && a[0].obj) ? a[0].obj->get_field("val").as_long() : 0;
            int64_t y = (a.size() >= 2 && a[1].obj) ? a[1].obj->get_field("val").as_long() : 0;
            auto o = v.new_object("Ljava/math/BigInteger;");
            o->set_field("val", Value::from_long(x * y));
            o->str_val = std::to_string(x * y);
            return Value::from_obj(o);
        });
    vm.register_native("Ljava/math/BigInteger;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string((!a.empty() && a[0].obj && !a[0].obj->str_val.empty()) ? a[0].obj->str_val : "0"));
        });

    vm.set_static_field("Ljava/math/BigDecimal;", "ZERO", make_bd(vm, 0.0));
    vm.set_static_field("Ljava/math/BigDecimal;", "ONE",  make_bd(vm, 1.0));
    vm.set_static_field("Ljava/math/BigDecimal;", "TEN",  make_bd(vm, 10.0));
    vm.register_native("Ljava/math/BigDecimal;", "<init>", "",
        [format_decimal](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                double d = 0.0;
                if (a[1].kind == ValKind::Object && a[1].obj) {
                    if (a[1].obj->class_desc == "Ljava/math/BigInteger;") {
                        d = static_cast<double>(a[1].obj->get_field("val").as_long());
                    } else {
                        try { d = std::stod(v.get_string(a[1].obj)); } catch (...) {}
                    }
                } else {
                    d = a[1].as_double();
                }
                a[0].obj->set_field("val", Value::from_double(d));
                a[0].obj->str_val = format_decimal(d);
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/math/BigDecimal;", "valueOf", "(D)Ljava/math/BigDecimal;",
        [make_bd](DalvikVM& v, const std::vector<Value>& a) { return make_bd(v, a.empty() ? 0.0 : a[0].as_double()); });
    vm.register_native("Ljava/math/BigDecimal;", "valueOf", "(J)Ljava/math/BigDecimal;",
        [make_bd](DalvikVM& v, const std::vector<Value>& a) { return make_bd(v, a.empty() ? 0.0 : static_cast<double>(a[0].as_long())); });
    vm.register_native("Ljava/math/BigDecimal;", "add", "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;",
        [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) {
            return make_bd(v, (a.size() >= 2) ? (bd_val(a[0]) + bd_val(a[1])) : 0.0);
        });
    vm.register_native("Ljava/math/BigDecimal;", "subtract", "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;",
        [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) {
            return make_bd(v, (a.size() >= 2) ? (bd_val(a[0]) - bd_val(a[1])) : 0.0);
        });
    vm.register_native("Ljava/math/BigDecimal;", "multiply", "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;",
        [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) {
            return make_bd(v, (a.size() >= 2) ? (bd_val(a[0]) * bd_val(a[1])) : 0.0);
        });
    auto bd_div = [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) {
        double y = (a.size() >= 2) ? bd_val(a[1]) : 1.0;
        if (y == 0.0) {
            v.throw_exception("Ljava/lang/ArithmeticException;", "Division by zero");
            return Value::null_val();
        }
        return make_bd(v, bd_val(a[0]) / y);
    };
    vm.register_native("Ljava/math/BigDecimal;", "divide", "", bd_div);
    vm.register_native("Ljava/math/BigDecimal;", "remainder", "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;",
        [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) {
            double y = (a.size() >= 2) ? bd_val(a[1]) : 1.0;
            return make_bd(v, y != 0.0 ? std::fmod(bd_val(a[0]), y) : 0.0);
        });
    vm.register_native("Ljava/math/BigDecimal;", "pow", "",
        [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) {
            int p = (a.size() >= 2) ? a[1].as_int() : 1;
            return make_bd(v, !a.empty() ? std::pow(bd_val(a[0]), p) : 0.0);
        });
    vm.register_native("Ljava/math/BigDecimal;", "sqrt", "",
        [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) {
            double x = !a.empty() ? bd_val(a[0]) : 0.0;
            return make_bd(v, x >= 0.0 ? std::sqrt(x) : 0.0);
        });
    vm.register_native("Ljava/math/BigDecimal;", "negate", "()Ljava/math/BigDecimal;",
        [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) { return make_bd(v, !a.empty() ? -bd_val(a[0]) : 0.0); });
    vm.register_native("Ljava/math/BigDecimal;", "plus", "()Ljava/math/BigDecimal;",
        [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) { return make_bd(v, !a.empty() ? bd_val(a[0]) : 0.0); });
    vm.register_native("Ljava/math/BigDecimal;", "setScale", "",
        [make_bd, bd_val](DalvikVM& v, const std::vector<Value>& a) { return make_bd(v, !a.empty() ? bd_val(a[0]) : 0.0); });
    vm.register_native("Ljava/math/BigDecimal;", "compareTo", "(Ljava/math/BigDecimal;)I",
        [bd_val](DalvikVM&, const std::vector<Value>& a) {
            double x = !a.empty() ? bd_val(a[0]) : 0.0;
            double y = a.size() >= 2 ? bd_val(a[1]) : 0.0;
            return Value::from_int(x < y ? -1 : (x > y ? 1 : 0));
        });
    vm.register_native("Ljava/math/BigDecimal;", "doubleValue", "()D",
        [bd_val](DalvikVM&, const std::vector<Value>& a) { return Value::from_double(!a.empty() ? bd_val(a[0]) : 0.0); });
    vm.register_native("Ljava/math/BigDecimal;", "floatValue", "()F",
        [bd_val](DalvikVM&, const std::vector<Value>& a) { return Value::from_float(!a.empty() ? static_cast<float>(bd_val(a[0])) : 0.0f); });
    vm.register_native("Ljava/math/BigDecimal;", "intValue", "()I",
        [bd_val](DalvikVM&, const std::vector<Value>& a) { return Value::from_int(!a.empty() ? static_cast<int32_t>(bd_val(a[0])) : 0); });
    vm.register_native("Ljava/math/BigDecimal;", "longValue", "()J",
        [bd_val](DalvikVM&, const std::vector<Value>& a) { return Value::from_long(!a.empty() ? static_cast<int64_t>(bd_val(a[0])) : 0); });
    vm.register_native("Ljava/math/BigDecimal;", "toString", "()Ljava/lang/String;",
        [format_decimal, bd_val](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj && !a[0].obj->str_val.empty()) {
                return Value::from_obj(v.new_string(a[0].obj->str_val));
            }
            return Value::from_obj(v.new_string(!a.empty() ? format_decimal(bd_val(a[0])) : "0"));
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
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].kind == ValKind::Object && a[1].obj) {
                a[0].obj->array_elems = extract_collection_elems(v, a[1]);
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/HashSet;", "<init>", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].kind == ValKind::Object && a[1].obj) {
                a[0].obj->array_elems = extract_collection_elems(v, a[1]);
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
    auto list_set_fn = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 3 && a[0].obj) {
            int i = a[1].as_int();
            if (i >= 0 && static_cast<size_t>(i) < a[0].obj->array_elems.size()) {
                Value old = a[0].obj->array_elems[static_cast<size_t>(i)];
                a[0].obj->array_elems[static_cast<size_t>(i)] = a[2];
                return old;
            }
        }
        return Value::null_val();
    };
    vm.register_native("Ljava/util/ArrayList;", "set", "(ILjava/lang/Object;)Ljava/lang/Object;", list_set_fn);
    vm.register_native("Ljava/util/List;", "set", "(ILjava/lang/Object;)Ljava/lang/Object;", list_set_fn);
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
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].kind == ValKind::Int) {
                int i = a[1].as_int();
                if (i >= 0 && static_cast<size_t>(i) < a[0].obj->array_elems.size()) {
                    auto old = a[0].obj->array_elems[i];
                    a[0].obj->array_elems.erase(a[0].obj->array_elems.begin() + i);
                    return old;
                }
            } else if (a.size() >= 2 && a[0].obj && a[1].kind == ValKind::Object) {
                auto& elems = a[0].obj->array_elems;
                for (size_t i = 0; i < elems.size(); ++i) {
                    const auto& e = elems[i];
                    bool match = (e.obj == a[1].obj);
                    if (!match && e.obj && a[1].obj && e.obj->class_desc == "Ljava/lang/String;" &&
                        a[1].obj->class_desc == "Ljava/lang/String;" && e.obj->str_val == a[1].obj->str_val) {
                        match = true;
                    } else if (!match && e.obj && a[1].obj) {
                        auto eq = v.invoke_method(e.obj->class_desc, "equals", "(Ljava/lang/Object;)Z", {e, a[1]}, true);
                        if (eq.as_int() != 0) match = true;
                    }
                    if (match) {
                        elems.erase(elems.begin() + static_cast<ptrdiff_t>(i));
                        return Value::from_bool(true);
                    }
                }
            }
            return Value::from_bool(false);
        });
    auto list_index_of = [](DalvikVM& v, const std::vector<Value>& a) -> Value {
        if (a.size() >= 2 && a[0].obj) {
            const auto& elems = a[0].obj->array_elems;
            for (size_t i = 0; i < elems.size(); ++i) {
                const auto& e = elems[i];
                if (e.obj == a[1].obj) return Value::from_int(static_cast<int32_t>(i));
                if (e.obj && a[1].obj && e.obj->class_desc == "Ljava/lang/String;" &&
                    a[1].obj->class_desc == "Ljava/lang/String;" && e.obj->str_val == a[1].obj->str_val)
                    return Value::from_int(static_cast<int32_t>(i));
                if (e.obj && a[1].obj) {
                    auto eq = v.invoke_method(e.obj->class_desc, "equals", "(Ljava/lang/Object;)Z", {e, a[1]}, true);
                    if (eq.as_int() != 0) return Value::from_int(static_cast<int32_t>(i));
                }
            }
        }
        return Value::from_int(-1);
    };
    vm.register_native("Ljava/util/ArrayList;", "indexOf", "(Ljava/lang/Object;)I", list_index_of);
    vm.register_native("Ljava/util/List;", "indexOf", "(Ljava/lang/Object;)I", list_index_of);
    vm.register_native("Ljava/util/ArrayList;", "lastIndexOf", "(Ljava/lang/Object;)I",
        [](DalvikVM& v, const std::vector<Value>& a) -> Value {
            if (a.size() >= 2 && a[0].obj) {
                const auto& elems = a[0].obj->array_elems;
                for (ptrdiff_t i = static_cast<ptrdiff_t>(elems.size()) - 1; i >= 0; --i) {
                    const auto& e = elems[static_cast<size_t>(i)];
                    if (e.obj == a[1].obj) return Value::from_int(static_cast<int32_t>(i));
                    if (e.obj && a[1].obj && e.obj->class_desc == "Ljava/lang/String;" &&
                        a[1].obj->class_desc == "Ljava/lang/String;" && e.obj->str_val == a[1].obj->str_val)
                        return Value::from_int(static_cast<int32_t>(i));
                    if (e.obj && a[1].obj) {
                        auto eq = v.invoke_method(e.obj->class_desc, "equals", "(Ljava/lang/Object;)Z", {e, a[1]}, true);
                        if (eq.as_int() != 0) return Value::from_int(static_cast<int32_t>(i));
                    }
                }
            }
            return Value::from_int(-1);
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
    vm.register_native("Ljava/lang/Character;", "isDigit", "(C)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            uint32_t c = a.empty() ? 0 : static_cast<uint32_t>(a[0].as_int());
            return Value::from_bool(c >= '0' && c <= '9');
        });
    vm.register_native("Ljava/lang/Character;", "isLetter", "(C)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            uint32_t c = a.empty() ? 0 : static_cast<uint32_t>(a[0].as_int());
            return Value::from_bool((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'));
        });
    vm.register_native("Ljava/lang/Character;", "isLetterOrDigit", "(C)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            uint32_t c = a.empty() ? 0 : static_cast<uint32_t>(a[0].as_int());
            return Value::from_bool((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'));
        });
    vm.register_native("Ljava/lang/Character;", "isWhitespace", "(C)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            uint32_t c = a.empty() ? 0 : static_cast<uint32_t>(a[0].as_int());
            return Value::from_bool(c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f');
        });
    vm.register_native("Ljava/lang/Character;", "digit", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_int(-1);
            uint32_t c = static_cast<uint32_t>(a[0].as_int());
            int radix = a[1].as_int();
            if (radix < 2 || radix > 36) return Value::from_int(-1);
            int d = -1;
            if (c >= '0' && c <= '9') d = static_cast<int>(c - '0');
            else if (c >= 'a' && c <= 'z') d = static_cast<int>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'Z') d = static_cast<int>(c - 'A' + 10);
            return Value::from_int((d >= 0 && d < radix) ? d : -1);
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
    vm.register_native("Ljava/util/Arrays;", "toString", "([Ljava/lang/Object;)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string out = "[";
            if (!a.empty() && a[0].obj) {
                const auto& elems = a[0].obj->array_elems;
                for (size_t i = 0; i < elems.size(); ++i) {
                    if (i) out += ", ";
                    if (!elems[i].obj) out += "null";
                    else if (elems[i].obj->class_desc == "Ljava/lang/String;") out += elems[i].obj->str_val;
                    else out += elems[i].obj->str_val.empty() ? elems[i].obj->class_desc : elems[i].obj->str_val;
                }
            }
            out += "]";
            return Value::from_obj(v.new_string(out));
        });
    vm.register_native("Ljava/util/Collections;", "addAll", "(Ljava/util/Collection;[Ljava/lang/Object;)Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj || !a[1].obj) return Value::from_bool(false);
            auto& dst = a[0].obj->array_elems;
            const bool is_set = a[0].obj->class_desc == "Ljava/util/HashSet;" ||
                                a[0].obj->class_desc == "Ljava/util/Set;" ||
                                a[0].obj->class_desc == "Ljava/util/LinkedHashSet;" ||
                                a[0].obj->class_desc == "Ljava/util/TreeSet;";
            if (is_set) {
                for (const auto& e : a[1].obj->array_elems) {
                    bool dup = false;
                    for (const auto& d : dst) {
                        if (d.kind != e.kind) continue;
                        if (d.kind != ValKind::Object) { if (d.raw == e.raw) { dup = true; break; } continue; }
                        if (d.obj == e.obj) { dup = true; break; }
                        if (!d.obj || !e.obj) continue;
                        // Equal class name text does NOT make two objects equal: never compare by str_val alone.
                        if (d.obj->class_desc == "Ljava/lang/String;" && e.obj->class_desc == "Ljava/lang/String;" &&
                            d.obj->str_val == e.obj->str_val) { dup = true; break; }
                        auto eq = v.invoke_method(d.obj->class_desc, "equals", "(Ljava/lang/Object;)Z", {d, e}, true);
                        if (eq.as_int() != 0) { dup = true; break; }
                    }
                    if (!dup) dst.push_back(e);
                }
                return Value::from_bool(true);
            }
            dst.insert(dst.end(), a[1].obj->array_elems.begin(), a[1].obj->array_elems.end());
            return Value::from_bool(true);
        });
    vm.register_native("Ljava/util/Collections;", "emptySet", "()Ljava/util/Set;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/util/HashSet;")); });
    vm.register_native("Ljava/util/Collections;", "newSetFromMap", "(Ljava/util/Map;)Ljava/util/Set;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto s = v.new_object("Ljava/util/HashSet;");
            if (!a.empty() && a[0].obj) s->array_elems = a[0].obj->array_elems;
            return Value::from_obj(s);
        });
    vm.register_native("Ljava/util/Collections;", "unmodifiableList", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Collections;", "unmodifiableMap", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Collections;", "unmodifiableSet", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Collections;", "synchronizedList", "",
        [](DalvikVM&, const std::vector<Value>& a) { return a.empty() ? Value::null_val() : a[0]; });
    vm.register_native("Ljava/util/Iterator;", "remove", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "get", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.empty() || !a[0].obj ? Value::from_int(0) : a[0].obj->get_field("value");
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "set", "(I)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("value", a[1]);
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "addAndGet", "(I)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::from_int(0);
            int32_t nv = a[0].obj->get_field("value").as_int() + a[1].as_int();
            a[0].obj->set_field("value", Value::from_int(nv));
            return Value::from_int(nv);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "incrementAndGet", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            int32_t nv = a[0].obj->get_field("value").as_int() + 1;
            a[0].obj->set_field("value", Value::from_int(nv));
            return Value::from_int(nv);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "decrementAndGet", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            int32_t nv = a[0].obj->get_field("value").as_int() - 1;
            a[0].obj->set_field("value", Value::from_int(nv));
            return Value::from_int(nv);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "getAndSet", "(I)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::from_int(0);
            auto old = a[0].obj->get_field("value");
            a[0].obj->set_field("value", a[1]);
            return old;
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "compareAndSet", "(II)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 3 || !a[0].obj) return Value::from_bool(false);
            if (a[0].obj->get_field("value").as_int() != a[1].as_int()) return Value::from_bool(false);
            a[0].obj->set_field("value", a[2]);
            return Value::from_bool(true);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicBoolean;", "get", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(!a.empty() && a[0].obj && a[0].obj->get_field("value").as_int() != 0);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicBoolean;", "set", "(Z)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("value", Value::from_int(a[1].as_int() != 0 ? 1 : 0));
            return Value::null_val();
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
            if (!a.empty()) p->str_val = normalize_java_regex(v.get_string(a[0].obj));
            return Value::from_obj(p);
        });
    vm.register_native("Ljava/util/regex/Pattern;", "quote", "(Ljava/lang/String;)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::string src = (!a.empty() && a[0].obj) ? v.get_string(a[0].obj) : std::string();
            std::string out = "\\Q";
            out += src;
            out += "\\E";
            return Value::from_obj(v.new_string(out));
        });
    vm.register_native("Ljava/util/regex/Pattern;", "pattern", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(a.empty() || !a[0].obj ? "" : a[0].obj->str_val));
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
    vm.register_native("Ljava/util/concurrent/atomic/AtomicBoolean;", "<init>", "()V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->set_field("value", Value::from_bool(false));
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicBoolean;", "<init>", "(Z)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("value", Value::from_bool(a[1].as_int() != 0));
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicBoolean;", "get", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return (!a.empty() && a[0].obj) ? Value::from_bool(a[0].obj->get_field("value").as_int() != 0) : Value::from_bool(false);
        });
    auto ab_set = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("value", Value::from_bool(a[1].as_int() != 0));
        return Value::null_val();
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicBoolean;", "set", "(Z)V", ab_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicBoolean;", "lazySet", "(Z)V", ab_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicBoolean;", "getAndSet", "(Z)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                bool old = a[0].obj->get_field("value").as_int() != 0;
                a[0].obj->set_field("value", Value::from_bool(a[1].as_int() != 0));
                return Value::from_bool(old);
            }
            return Value::from_bool(false);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicBoolean;", "compareAndSet", "(ZZ)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj) {
                bool cur = a[0].obj->get_field("value").as_int() != 0;
                if (cur == (a[1].as_int() != 0)) {
                    a[0].obj->set_field("value", Value::from_bool(a[2].as_int() != 0));
                    return Value::from_bool(true);
                }
            }
            return Value::from_bool(false);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "newUpdater", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto u = v.new_object("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;");
            if (a.size() >= 3) u->str_val = v.get_string(a[2].obj);
            return Value::from_obj(u);
        });
    auto arfu_cas = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 4 && a[0].obj && a[1].obj) {
            Value cur = a[1].obj->get_field(a[0].obj->str_val);
            if (cur.obj == a[2].obj) {
                a[1].obj->set_field(a[0].obj->str_val, a[3]);
                return Value::from_bool(true);
            }
        }
        return Value::from_bool(false);
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "compareAndSet", "", arfu_cas);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "weakCompareAndSet", "", arfu_cas);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "get", "(Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) return a[1].obj->get_field(a[0].obj->str_val);
            return Value::null_val();
        });
    auto arfu_set = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 3 && a[0].obj && a[1].obj) a[1].obj->set_field(a[0].obj->str_val, a[2]);
        return Value::null_val();
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "set", "(Ljava/lang/Object;Ljava/lang/Object;)V", arfu_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "lazySet", "(Ljava/lang/Object;Ljava/lang/Object;)V", arfu_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;", "getAndSet", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj && a[1].obj) {
                Value old = a[1].obj->get_field(a[0].obj->str_val);
                a[1].obj->set_field(a[0].obj->str_val, a[2]);
                return old;
            }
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
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "getAndSet", "(Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                Value old = a[0].obj->get_field("value");
                a[0].obj->set_field("value", a[1]);
                return old;
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "compareAndSet", "(Ljava/lang/Object;Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj) {
                Value cur = a[0].obj->get_field("value");
                if (cur.obj == a[1].obj) {
                    a[0].obj->set_field("value", a[2]);
                    return Value::from_bool(true);
                }
            }
            return Value::from_bool(false);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "getAndIncrement", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            int32_t old = a[0].obj->get_field("value").as_int();
            a[0].obj->set_field("value", Value::from_int(old + 1));
            return Value::from_int(old);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "getAndDecrement", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            int32_t old = a[0].obj->get_field("value").as_int();
            a[0].obj->set_field("value", Value::from_int(old - 1));
            return Value::from_int(old);
        });
    vm.register_native("Ljava/util/concurrent/Future;", "cancel", "(Z)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->set_field("done", Value::from_int(1));
            return Value::from_bool(true);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "get", "()J",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.empty() || !a[0].obj ? Value::from_long(0) : a[0].obj->get_field("value");
        });
    auto atomic_long_set = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("value", Value::from_long(a[1].as_long()));
        return Value::null_val();
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "set", "(J)V", atomic_long_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "lazySet", "(J)V", atomic_long_set);
    auto atomic_long_cas = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() < 3 || !a[0].obj) return Value::from_bool(false);
        if (a[0].obj->get_field("value").as_long() != a[1].as_long()) return Value::from_bool(false);
        a[0].obj->set_field("value", Value::from_long(a[2].as_long()));
        return Value::from_bool(true);
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "compareAndSet", "(JJ)Z", atomic_long_cas);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "weakCompareAndSet", "(JJ)Z", atomic_long_cas);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "getAndSet", "(J)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::from_long(0);
            int64_t old = a[0].obj->get_field("value").as_long();
            a[0].obj->set_field("value", Value::from_long(a[1].as_long()));
            return Value::from_long(old);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "addAndGet", "(J)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::from_long(0);
            int64_t nv = a[0].obj->get_field("value").as_long() + a[1].as_long();
            a[0].obj->set_field("value", Value::from_long(nv));
            return Value::from_long(nv);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "getAndAdd", "(J)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::from_long(0);
            int64_t old = a[0].obj->get_field("value").as_long();
            a[0].obj->set_field("value", Value::from_long(old + a[1].as_long()));
            return Value::from_long(old);
        });
    auto atomic_long_inc = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.empty() || !a[0].obj) return Value::from_long(0);
        int64_t nv = a[0].obj->get_field("value").as_long() + 1;
        a[0].obj->set_field("value", Value::from_long(nv));
        return Value::from_long(nv);
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "incrementAndGet", "()J", atomic_long_inc);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "getAndIncrement", "()J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_long(0);
            int64_t old = a[0].obj->get_field("value").as_long();
            a[0].obj->set_field("value", Value::from_long(old + 1));
            return Value::from_long(old);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "decrementAndGet", "()J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_long(0);
            int64_t nv = a[0].obj->get_field("value").as_long() - 1;
            a[0].obj->set_field("value", Value::from_long(nv));
            return Value::from_long(nv);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLong;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->set_field("value", Value::from_long(a.size() >= 2 ? a[1].as_long() : 0));
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicInteger;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->set_field("value", Value::from_int(a.size() >= 2 ? a[1].as_int() : 0));
            return Value::null_val();
        });
    // AtomicReference (single-threaded VM: plain field storage is enough)
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "get", "()Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.empty() || !a[0].obj ? Value::null_val() : a[0].obj->get_field("value");
        });
    auto atomic_ref_set = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("value", a[1]);
        return Value::null_val();
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "set", "(Ljava/lang/Object;)V", atomic_ref_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "lazySet", "(Ljava/lang/Object;)V", atomic_ref_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "compareAndSet", "(Ljava/lang/Object;Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 3 || !a[0].obj) return Value::from_bool(false);
            if (a[0].obj->get_field("value").obj != a[1].obj) return Value::from_bool(false);
            a[0].obj->set_field("value", a[2]);
            return Value::from_bool(true);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReference;", "getAndSet", "(Ljava/lang/Object;)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::null_val();
            Value old = a[0].obj->get_field("value");
            a[0].obj->set_field("value", a[1]);
            return old;
        });

    // java.util.concurrent.locks — the VM is single threaded, so locks are no-ops.
    auto lock_noop = [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); };
    auto lock_true = [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); };
    for (const char* lk : {"Ljava/util/concurrent/locks/Lock;",
                          "Ljava/util/concurrent/locks/ReentrantLock$",
                          "Ljava/util/concurrent/Lock;"}) {
        std::string ld = lk;
        if (ld.back() == '$') ld.pop_back();
        vm.register_native(ld, "lock", "()V", lock_noop);
        vm.register_native(ld, "unlock", "()V", lock_noop);
        vm.register_native(ld, "lockInterruptibly", "()V", lock_noop);
        vm.register_native(ld, "tryLock", "", lock_true);
        vm.register_native(ld, "newCondition", "()Ljava/util/concurrent/locks/Condition;",
            [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/util/concurrent/locks/Condition;")); });
    }
    vm.register_native("Ljava/util/concurrent/locks/Condition;", "await", "", lock_true);
    vm.register_native("Ljava/util/concurrent/locks/Condition;", "signal", "()V", lock_noop);
    vm.register_native("Ljava/util/concurrent/locks/Condition;", "signalAll", "()V", lock_noop);
    auto rw_lock = [](DalvikVM& v, const std::vector<Value>&) {
        return Value::from_obj(v.new_object("Ljava/util/concurrent/locks/Lock;"));
    };
    vm.register_native("Ljava/util/concurrent/locks/ReadWriteLock;", "readLock", "()Ljava/util/concurrent/locks/Lock;", rw_lock);
    vm.register_native("Ljava/util/concurrent/locks/ReadWriteLock;", "writeLock", "()Ljava/util/concurrent/locks/Lock;", rw_lock);

    // Arrays.hashCode / deepHashCode / toString (identity-based hashing is stable and cheap)
    vm.register_native("Ljava/util/Arrays;", "hashCode", "([Ljava/lang/Object;)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            int32_t h = 1;
            for (const auto& e : a[0].obj->array_elems)
                h = h * 31 + static_cast<int32_t>(e.obj ? reinterpret_cast<uintptr_t>(e.obj.get()) & 0xFFFF : e.raw);
            return Value::from_int(h);
        });
    vm.register_native("Ljava/util/Arrays;", "deepHashCode", "([Ljava/lang/Object;)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            return Value::from_int(static_cast<int32_t>(a[0].obj->array_elems.size()));
        });

    // System property helpers
    auto system_int = [](DalvikVM&, const std::vector<Value>& a) {
        return a.size() >= 3 ? a[2] : (a.size() >= 2 ? Value::from_int(0) : Value::from_int(0));
    };
    vm.register_native("Ljava/lang/Integer;", "getInteger", "(Ljava/lang/String;I)Ljava/lang/Integer;", system_int);
    vm.register_native("Ljava/lang/Integer;", "getInteger", "(Ljava/lang/String;)Ljava/lang/Integer;",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/Boolean;", "getBoolean", "(Ljava/lang/String;)Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/lang/Long;", "getLong", "(Ljava/lang/String;J)Ljava/lang/Long;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.size() >= 3 ? a[2] : Value::from_long(0);
        });
    vm.register_native("Ljava/util/TimeZone;", "getTimeZone", "(Ljava/lang/String;)Ljava/util/TimeZone;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto tz = v.new_object("Ljava/util/TimeZone;");
            tz->str_val = "UTC";
            return Value::from_obj(tz);
        });
    vm.register_native("Ljava/util/TimeZone;", "getDefault", "()Ljava/util/TimeZone;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto tz = v.new_object("Ljava/util/TimeZone;");
            tz->str_val = "UTC";
            return Value::from_obj(tz);
        });
    vm.register_native("Ljava/util/TimeZone;", "getID", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(!a.empty() && a[0].obj ? a[0].obj->str_val : "UTC"));
        });
    vm.register_native("Ljava/util/TimeZone;", "getOffset", "(J)I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(0); });
    vm.register_native("Ljava/util/TimeZone;", "getRawOffset", "()I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(0); });
    vm.register_native("Ljava/util/TimeZone;", "useDaylightTime", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/util/concurrent/Executors;", "defaultThreadFactory", "()Ljava/util/concurrent/ThreadFactory;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/util/concurrent/ThreadFactory;")); });
    // Executors here run tasks inline, so a latch is already open by the time await() runs.
    vm.ensure_class("Ljava/util/concurrent/CountDownLatch;");
    vm.register_native("Ljava/util/concurrent/CountDownLatch;", "<init>", "(I)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj)
                a[0].obj->set_field("count", Value::from_int(a.size() >= 2 ? a[1].as_int() : 0));
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/CountDownLatch;", "countDown", "()V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                int32_t c = a[0].obj->get_field("count").as_int();
                if (c > 0) a[0].obj->set_field("count", Value::from_int(c - 1));
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/CountDownLatch;", "getCount", "()J",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_long(a.empty() || !a[0].obj ? 0 : a[0].obj->get_field("count").as_int());
        });
    vm.register_native("Ljava/util/concurrent/CountDownLatch;", "await", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(a.empty() || !a[0].obj || a[0].obj->get_field("count").as_int() <= 0);
        });
    vm.register_native("Ljava/util/concurrent/ThreadFactory;", "newThread", "(Ljava/lang/Runnable;)Ljava/lang/Thread;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto t = v.new_object("Ljava/lang/Thread;");
            if (a.size() >= 2) t->set_field("target", a[1]);
            return Value::from_obj(t);
        });
    // ========================================================================
    // java.security.MessageDigest — real SHA-1 / SHA-256 / MD5 digests
    // ========================================================================
    vm.ensure_class("Ljava/security/MessageDigest;");
    vm.register_native("Ljava/security/MessageDigest;", "getInstance", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto md = v.new_object("Ljava/security/MessageDigest;");
            std::string algo = (a.size() >= 1 && a[0].obj) ? v.get_string(a[0].obj) : std::string("SHA-256");
            std::string up;
            for (char c : algo)
                if (c != '-' && c != '_') up.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
            md->set_field("__algo", Value::from_obj(v.new_string(up)));
            return Value::from_obj(md);
        });
    vm.register_native("Ljava/security/MessageDigest;", "update", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            auto append = [](VmObject* md, const Value& from, size_t start, size_t len) {
                if (!md || from.kind != ValKind::Object || !from.obj) return;
                const auto& elems = from.obj->array_elems;
                size_t begin = std::min(start, elems.size());
                size_t end = (len == static_cast<size_t>(-1)) ? elems.size() : std::min(elems.size(), begin + len);
                for (size_t i = begin; i < end; ++i)
                    md->str_val.push_back(static_cast<char>(elems[i].as_int() & 0xFF));
            };
            if (a.size() >= 2 && a[1].kind == ValKind::Object && a[1].obj &&
                a[1].obj->class_desc.rfind("[B", 0) == 0) {
                if (a.size() >= 4) append(a[0].obj.get(), a[1], static_cast<size_t>(a[2].as_int()), static_cast<size_t>(a[3].as_int()));
                else append(a[0].obj.get(), a[1], 0, static_cast<size_t>(-1));
            } else if (a.size() >= 2) {
                a[0].obj->str_val.push_back(static_cast<char>(a[1].as_int() & 0xFF));
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/security/MessageDigest;", "digest", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            if (a.size() >= 2 && a[1].kind == ValKind::Object && a[1].obj) {
                const auto& extra = a[1].obj->array_elems;
                for (const auto& e : extra) a[0].obj->str_val.push_back(static_cast<char>(e.as_int() & 0xFF));
            }
            std::vector<uint8_t> msg(a[0].obj->str_val.begin(), a[0].obj->str_val.end());
            auto algo_val = a[0].obj->get_field("__algo");
            std::string algo = algo_val.obj ? algo_val.obj->str_val : std::string("SHA256");
            std::vector<uint8_t> out = (algo == "MD5") ? md5_digest(msg)
                                    : (algo == "SHA1") ? sha1_digest(msg)
                                    : sha256_digest(msg);
            a[0].obj->str_val.clear();
            auto arr = v.new_array("[B", out.size());
            for (size_t i = 0; i < out.size(); ++i) arr->array_elems[i] = Value::from_int(out[i]);
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/security/MessageDigest;", "reset", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->str_val.clear();
            return Value::null_val();
        });
    vm.register_native("Ljava/security/MessageDigest;", "getAlgorithm", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            return a[0].obj->get_field("__algo");
        });
    vm.register_native("Ljava/security/MessageDigest;", "isEqual", "([B[B)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 3 || !a[1].obj || !a[2].obj) return Value::from_bool(false);
            const auto& x = a[1].obj->array_elems;
            const auto& y = a[2].obj->array_elems;
            if (x.size() != y.size()) return Value::from_bool(false);
            for (size_t i = 0; i < x.size(); ++i)
                if ((x[i].as_int() & 0xFF) != (y[i].as_int() & 0xFF)) return Value::from_bool(false);
            return Value::from_bool(true);
        });

    // ========================================================================
    // java.nio.ByteBuffer / ByteOrder — real buffers (Crashlytics builds ids in them)
    // ========================================================================
    vm.ensure_class("Ljava/nio/ByteBuffer;");
    vm.ensure_class("Ljava/nio/ByteOrder;");
    auto make_order = [](DalvikVM& v, const char* name) {
        auto o = v.new_object("Ljava/nio/ByteOrder;");
        o->str_val = name;
        return Value::from_obj(o);
    };
    vm.set_static_field("Ljava/nio/ByteOrder;", "BIG_ENDIAN", make_order(vm, "BIG_ENDIAN"));
    vm.set_static_field("Ljava/nio/ByteOrder;", "LITTLE_ENDIAN", make_order(vm, "LITTLE_ENDIAN"));
    vm.register_native("Ljava/nio/ByteOrder;", "nativeOrder", "()Ljava/nio/ByteOrder;",
        [make_order](DalvikVM& v, const std::vector<Value>&) { return make_order(v, "LITTLE_ENDIAN"); });
    vm.register_native("Ljava/nio/ByteOrder;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(a.empty() || !a[0].obj ? "BIG_ENDIAN" : a[0].obj->str_val));
        });
    auto bb_new = [](DalvikVM& v, const std::string& data) {
        auto b = v.new_object("Ljava/nio/ByteBuffer;");
        b->str_val = data;
        b->set_field("__pos", Value::from_int(0));
        b->set_field("__lim", Value::from_int(static_cast<int32_t>(data.size())));
        b->set_field("__le", Value::from_int(0));
        return b;
    };
    auto bb_put_num = [](DalvikVM&, const std::vector<Value>& a, int bytes, uint64_t raw) {
        if (a.empty() || !a[0].obj) return Value::null_val();
        auto& o = *a[0].obj;
        int32_t p = bb_pos(o);
        bb_store(o.str_val, static_cast<size_t>(p), raw, bytes, bb_little(o));
        o.set_field("__pos", Value::from_int(p + bytes));
        return a[0];
    };
    auto bb_raw = [](DalvikVM&, const std::vector<Value>& a, int bytes) {
        if (a.empty() || !a[0].obj) return static_cast<uint64_t>(0);
        auto& o = *a[0].obj;
        int32_t p = bb_pos(o);
        uint64_t raw = bb_load(o.str_val, static_cast<size_t>(p), bytes, bb_little(o));
        o.set_field("__pos", Value::from_int(p + bytes));
        return raw;
    };
    vm.register_native("Ljava/nio/ByteBuffer;", "allocate", "(I)Ljava/nio/ByteBuffer;",
        [bb_new](DalvikVM& v, const std::vector<Value>& a) {
            int32_t n = a.empty() ? 0 : a[0].as_int();
            return Value::from_obj(bb_new(v, std::string(static_cast<size_t>(n < 0 ? 0 : n), '\0')));
        });
    vm.register_native("Ljava/util/UUID;", "randomUUID", "()Ljava/util/UUID;",
        [](DalvikVM& v, const std::vector<Value>&) {
            static std::mt19937_64 rng{std::random_device{}()};
            uint64_t hi = rng(), lo = rng();
            auto u = v.new_object("Ljava/util/UUID;");
            u->set_field("__msb", Value::from_long(static_cast<int64_t>(
                (hi & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL)));
            u->set_field("__lsb", Value::from_long(static_cast<int64_t>(
                (lo & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL)));
            return Value::from_obj(u);
        });
    vm.register_native("Ljava/util/UUID;", "getMostSignificantBits", "()J",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.empty() || !a[0].obj ? Value::from_long(0) : a[0].obj->get_field("__msb");
        });
    vm.register_native("Ljava/util/UUID;", "getLeastSignificantBits", "()J",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.empty() || !a[0].obj ? Value::from_long(0) : a[0].obj->get_field("__lsb");
        });

    vm.register_native("Ljava/nio/ByteBuffer;", "wrap", "([B)Ljava/nio/ByteBuffer;",
        [bb_new](DalvikVM& v, const std::vector<Value>& a) {
            std::string data;
            if (!a.empty() && a[0].obj)
                for (const auto& e : a[0].obj->array_elems) data.push_back(static_cast<char>(e.as_int() & 0xFF));
            return Value::from_obj(bb_new(v, data));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "putInt", "(I)Ljava/nio/ByteBuffer;",
        [bb_put_num](DalvikVM& v, const std::vector<Value>& a) {
            return bb_put_num(v, a, 4, static_cast<uint32_t>(a.size() >= 2 ? a[1].as_int() : 0));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "putLong", "(J)Ljava/nio/ByteBuffer;",
        [bb_put_num](DalvikVM& v, const std::vector<Value>& a) {
            return bb_put_num(v, a, 8, static_cast<uint64_t>(a.size() >= 2 ? a[1].as_long() : 0));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "putShort", "(S)Ljava/nio/ByteBuffer;",
        [bb_put_num](DalvikVM& v, const std::vector<Value>& a) {
            return bb_put_num(v, a, 2, static_cast<uint16_t>(a.size() >= 2 ? a[1].as_int() : 0));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "put", "(B)Ljava/nio/ByteBuffer;",
        [bb_put_num](DalvikVM& v, const std::vector<Value>& a) {
            return bb_put_num(v, a, 1, static_cast<uint8_t>(a.size() >= 2 ? a[1].as_int() : 0));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "putFloat", "(F)Ljava/nio/ByteBuffer;",
        [bb_put_num](DalvikVM& v, const std::vector<Value>& a) {
            float f = a.size() >= 2 ? a[1].as_float() : 0.0f;
            uint32_t u;
            std::memcpy(&u, &f, 4);
            return bb_put_num(v, a, 4, u);
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "putDouble", "(D)Ljava/nio/ByteBuffer;",
        [bb_put_num](DalvikVM& v, const std::vector<Value>& a) {
            double d = a.size() >= 2 ? static_cast<double>(a[1].as_float()) : 0.0;
            uint64_t u;
            std::memcpy(&u, &d, 8);
            return bb_put_num(v, a, 8, u);
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "getInt", "()I",
        [bb_raw](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_int(static_cast<int32_t>(bb_raw(v, a, 4)));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "getLong", "()J",
        [bb_raw](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_long(static_cast<int64_t>(bb_raw(v, a, 8)));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "getShort", "()S",
        [bb_raw](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_int(static_cast<int16_t>(bb_raw(v, a, 2)));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "get", "()B",
        [bb_raw](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_int(static_cast<int8_t>(bb_raw(v, a, 1)));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "array", "()[B",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            const std::string& data = a[0].obj->str_val;
            auto arr = v.new_array("[B", data.size());
            for (size_t i = 0; i < data.size(); ++i)
                arr->array_elems[i] = Value::from_int(static_cast<uint8_t>(data[i]));
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "arrayOffset", "()I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(0); });
    vm.register_native("Ljava/nio/ByteBuffer;", "hasArray", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    vm.register_native("Ljava/nio/ByteBuffer;", "isDirect", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    vm.register_native("Ljava/nio/ByteBuffer;", "capacity", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_int(a.empty() || !a[0].obj ? 0 : static_cast<int32_t>(a[0].obj->str_val.size()));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "position", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_int(a.empty() || !a[0].obj ? 0 : bb_pos(*a[0].obj));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "position", "(I)Ljava/nio/Buffer;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("__pos", Value::from_int(a[1].as_int()));
            return a.empty() ? Value::null_val() : a[0];
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "limit", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_int(a.empty() || !a[0].obj ? 0 : bb_lim(*a[0].obj));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "limit", "(I)Ljava/nio/Buffer;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("__lim", Value::from_int(a[1].as_int()));
            return a.empty() ? Value::null_val() : a[0];
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "remaining", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            return Value::from_int(bb_lim(*a[0].obj) - bb_pos(*a[0].obj));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "hasRemaining", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_bool(false);
            return Value::from_bool(bb_lim(*a[0].obj) > bb_pos(*a[0].obj));
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "order", "()Ljava/nio/ByteOrder;",
        [make_order](DalvikVM& v, const std::vector<Value>& a) {
            return make_order(v, (!a.empty() && a[0].obj && bb_little(*a[0].obj)) ? "LITTLE_ENDIAN" : "BIG_ENDIAN");
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "order", "(Ljava/nio/ByteOrder;)Ljava/nio/ByteBuffer;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj)
                a[0].obj->set_field("__le", Value::from_int(
                    (a[1].obj && a[1].obj->str_val == "LITTLE_ENDIAN") ? 1 : 0));
            return a.empty() ? Value::null_val() : a[0];
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "flip", "()Ljava/nio/Buffer;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                auto& o = *a[0].obj;
                o.set_field("__lim", Value::from_int(bb_pos(o)));
                o.set_field("__pos", Value::from_int(0));
            }
            return a.empty() ? Value::null_val() : a[0];
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "rewind", "()Ljava/nio/Buffer;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->set_field("__pos", Value::from_int(0));
            return a.empty() ? Value::null_val() : a[0];
        });
    vm.register_native("Ljava/nio/ByteBuffer;", "clear", "()Ljava/nio/Buffer;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                auto& o = *a[0].obj;
                o.set_field("__pos", Value::from_int(0));
                o.set_field("__lim", Value::from_int(static_cast<int32_t>(o.str_val.size())));
            }
            return a.empty() ? Value::null_val() : a[0];
        });

    vm.register_native("Ljava/nio/ByteBuffer;", "put", "([B)Ljava/nio/ByteBuffer;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            if (a.size() < 2 || !a[1].obj) return a[0];
            auto& o = *a[0].obj;
            int32_t p = bb_pos(o);
            for (const auto& e : a[1].obj->array_elems) {
                if (static_cast<size_t>(p) < o.str_val.size())
                    o.str_val[static_cast<size_t>(p)] = static_cast<char>(e.as_int() & 0xFF);
                ++p;
            }
            o.set_field("__pos", Value::from_int(p));
            return a[0];
        });

    // java.util.Date — real millisecond timestamps
    vm.ensure_class("Ljava/util/Date;");
    vm.register_native("Ljava/util/Date;", "<init>", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            long long ms = (a.size() >= 2) ? a[1].as_long()
                        : std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch()).count();
            a[0].obj->set_field("__time", Value::from_long(ms));
            return Value::null_val();
        });
    vm.register_native("Ljava/util/Date;", "getTime", "()J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_long(0);
            auto t = a[0].obj->get_field("__time");
            if (!t.is_null()) return t;
            return Value::from_long(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        });

    vm.register_native("Landroid/util/Base64;", "encodeToString", "([BI)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::from_obj(v.new_string(""));
            static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string out;
            auto& b = a[0].obj->array_elems;
            for (size_t i = 0; i < b.size(); i += 3) {
                uint32_t n = (static_cast<uint32_t>(b[i].as_int()) & 0xFF) << 16;
                if (i + 1 < b.size()) n |= (static_cast<uint32_t>(b[i + 1].as_int()) & 0xFF) << 8;
                if (i + 2 < b.size()) n |= static_cast<uint32_t>(b[i + 2].as_int()) & 0xFF;
                out.push_back(tbl[(n >> 18) & 63]);
                out.push_back(tbl[(n >> 12) & 63]);
                out.push_back(i + 1 < b.size() ? tbl[(n >> 6) & 63] : '=');
                out.push_back(i + 2 < b.size() ? tbl[n & 63] : '=');
            }
            return Value::from_obj(v.new_string(out));
        });
    vm.register_native("Landroid/util/Base64;", "encode", "([BI)[B",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            // Flags: 1 = NO_PADDING, 8 = URL_SAFE, 2 = NO_WRAP (we never wrap).
            int32_t flags = a.size() >= 2 ? a[1].as_int() : 0;
            const bool url_safe = (flags & 8) != 0;
            const bool pad = (flags & 1) == 0;
            const char* tbl = url_safe ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                                       : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            const auto& src = a[0].obj->array_elems;
            std::string out;
            for (size_t i = 0; i < src.size(); i += 3) {
                uint32_t n = (static_cast<uint32_t>(src[i].as_int()) & 0xFF) << 16;
                if (i + 1 < src.size()) n |= (static_cast<uint32_t>(src[i + 1].as_int()) & 0xFF) << 8;
                if (i + 2 < src.size()) n |= static_cast<uint32_t>(src[i + 2].as_int()) & 0xFF;
                out.push_back(tbl[(n >> 18) & 63]);
                out.push_back(tbl[(n >> 12) & 63]);
                if (i + 1 < src.size()) out.push_back(tbl[(n >> 6) & 63]);
                else if (pad) out.push_back('=');
                if (i + 2 < src.size()) out.push_back(tbl[n & 63]);
                else if (pad) out.push_back('=');
            }
            auto arr = v.new_array("[B", out.size());
            for (size_t i = 0; i < out.size(); ++i) arr->array_elems[i] = Value::from_int(static_cast<uint8_t>(out[i]));
            return Value::from_obj(arr);
        });
    vm.register_native("Landroid/util/Base64;", "decode", "(Ljava/lang/String;I)[B",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            const std::string& s = a[0].obj->str_val;
            auto out = v.new_array("[B", 0);
            auto val = [](char c) -> int {
                if (c >= 'A' && c <= 'Z') return c - 'A';
                if (c >= 'a' && c <= 'z') return c - 'a' + 26;
                if (c >= '0' && c <= '9') return c - '0' + 52;
                if (c == '+') return 62;
                if (c == '/') return 63;
                return -1;
            };
            std::vector<uint8_t> bytes;
            int buf = 0, bits = 0;
            for (char c : s) {
                int d = val(c);
                if (d < 0) continue;
                buf = (buf << 6) | d;
                bits += 6;
                if (bits >= 8) {
                    bits -= 8;
                    bytes.push_back(static_cast<uint8_t>((buf >> bits) & 0xFF));
                }
            }
            out->array_elems.reserve(bytes.size());
            for (uint8_t b : bytes) out->array_elems.push_back(Value::from_int(b));
            return Value::from_obj(out);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "newUpdater", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto u = v.new_object("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;");
            if (a.size() >= 2) u->str_val = v.get_string(a[1].obj);
            return Value::from_obj(u);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "get", "(Ljava/lang/Object;)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj)
                return Value::from_long(a[1].obj->get_field(a[0].obj->str_val).as_long());
            return Value::from_long(0);
        });
    auto alfu_set = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 3 && a[0].obj && a[1].obj)
            a[1].obj->set_field(a[0].obj->str_val, Value::from_long(a[2].as_long()));
        return Value::null_val();
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "set", "(Ljava/lang/Object;J)V", alfu_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "lazySet", "(Ljava/lang/Object;J)V", alfu_set);
    auto alfu_cas = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 4 && a[0].obj && a[1].obj) {
            int64_t cur = a[1].obj->get_field(a[0].obj->str_val).as_long();
            if (cur == a[2].as_long()) {
                a[1].obj->set_field(a[0].obj->str_val, Value::from_long(a[3].as_long()));
                return Value::from_bool(true);
            }
        }
        return Value::from_bool(false);
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "compareAndSet", "(Ljava/lang/Object;JJ)Z", alfu_cas);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "weakCompareAndSet", "(Ljava/lang/Object;JJ)Z", alfu_cas);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "getAndSet", "(Ljava/lang/Object;J)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj && a[1].obj) {
                int64_t cur = a[1].obj->get_field(a[0].obj->str_val).as_long();
                a[1].obj->set_field(a[0].obj->str_val, Value::from_long(a[2].as_long()));
                return Value::from_long(cur);
            }
            return Value::from_long(0);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "incrementAndGet", "(Ljava/lang/Object;)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                int64_t nv = a[1].obj->get_field(a[0].obj->str_val).as_long() + 1;
                a[1].obj->set_field(a[0].obj->str_val, Value::from_long(nv));
                return Value::from_long(nv);
            }
            return Value::from_long(0);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "decrementAndGet", "(Ljava/lang/Object;)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                int64_t nv = a[1].obj->get_field(a[0].obj->str_val).as_long() - 1;
                a[1].obj->set_field(a[0].obj->str_val, Value::from_long(nv));
                return Value::from_long(nv);
            }
            return Value::from_long(0);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "addAndGet", "(Ljava/lang/Object;J)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj && a[1].obj) {
                int64_t nv = a[1].obj->get_field(a[0].obj->str_val).as_long() + a[2].as_long();
                a[1].obj->set_field(a[0].obj->str_val, Value::from_long(nv));
                return Value::from_long(nv);
            }
            return Value::from_long(0);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;", "getAndAdd", "(Ljava/lang/Object;J)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj && a[1].obj) {
                int64_t cur = a[1].obj->get_field(a[0].obj->str_val).as_long();
                a[1].obj->set_field(a[0].obj->str_val, Value::from_long(cur + a[2].as_long()));
                return Value::from_long(cur);
            }
            return Value::from_long(0);
        });

    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "newUpdater", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto u = v.new_object("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;");
            if (a.size() >= 2) u->str_val = v.get_string(a[1].obj);
            return Value::from_obj(u);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "get", "(Ljava/lang/Object;)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj)
                return Value::from_int(a[1].obj->get_field(a[0].obj->str_val).as_int());
            return Value::from_int(0);
        });
    auto aifu_set = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 3 && a[0].obj && a[1].obj)
            a[1].obj->set_field(a[0].obj->str_val, Value::from_int(a[2].as_int()));
        return Value::null_val();
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "set", "(Ljava/lang/Object;I)V", aifu_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "lazySet", "(Ljava/lang/Object;I)V", aifu_set);
    auto aifu_cas = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 4 && a[0].obj && a[1].obj) {
            int32_t cur = a[1].obj->get_field(a[0].obj->str_val).as_int();
            if (cur == a[2].as_int()) {
                a[1].obj->set_field(a[0].obj->str_val, Value::from_int(a[3].as_int()));
                return Value::from_bool(true);
            }
        }
        return Value::from_bool(false);
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "compareAndSet", "(Ljava/lang/Object;II)Z", aifu_cas);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "weakCompareAndSet", "(Ljava/lang/Object;II)Z", aifu_cas);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "getAndSet", "(Ljava/lang/Object;I)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 3 && a[0].obj && a[1].obj) {
                int32_t cur = a[1].obj->get_field(a[0].obj->str_val).as_int();
                a[1].obj->set_field(a[0].obj->str_val, Value::from_int(a[2].as_int()));
                return Value::from_int(cur);
            }
            return Value::from_int(0);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "incrementAndGet", "(Ljava/lang/Object;)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                int32_t nv = a[1].obj->get_field(a[0].obj->str_val).as_int() + 1;
                a[1].obj->set_field(a[0].obj->str_val, Value::from_int(nv));
                return Value::from_int(nv);
            }
            return Value::from_int(0);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;", "decrementAndGet", "(Ljava/lang/Object;)I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                int32_t nv = a[1].obj->get_field(a[0].obj->str_val).as_int() - 1;
                a[1].obj->set_field(a[0].obj->str_val, Value::from_int(nv));
                return Value::from_int(nv);
            }
            return Value::from_int(0);
        });

    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceArray;", "<init>", "(I)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->array_elems.assign(static_cast<size_t>(std::max(0, a[1].as_int())), Value::null_val());
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceArray;", "<init>", "([Ljava/lang/Object;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) a[0].obj->array_elems = a[1].obj->array_elems;
            return Value::null_val();
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceArray;", "length", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_int((!a.empty() && a[0].obj) ? static_cast<int32_t>(a[0].obj->array_elems.size()) : 0);
        });
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceArray;", "get", "(I)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                int i = a[1].as_int();
                if (i >= 0 && static_cast<size_t>(i) < a[0].obj->array_elems.size()) return a[0].obj->array_elems[static_cast<size_t>(i)];
            }
            return Value::null_val();
        });
    auto ara_set = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 3 && a[0].obj) {
            int i = a[1].as_int();
            if (i >= 0) {
                if (static_cast<size_t>(i) >= a[0].obj->array_elems.size()) a[0].obj->array_elems.resize(static_cast<size_t>(i) + 1);
                a[0].obj->array_elems[static_cast<size_t>(i)] = a[2];
            }
        }
        return Value::null_val();
    };
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceArray;", "set", "(ILjava/lang/Object;)V", ara_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceArray;", "lazySet", "(ILjava/lang/Object;)V", ara_set);
    vm.register_native("Ljava/util/concurrent/atomic/AtomicReferenceArray;", "compareAndSet", "(ILjava/lang/Object;Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 4 && a[0].obj) {
                int i = a[1].as_int();
                if (i >= 0 && static_cast<size_t>(i) < a[0].obj->array_elems.size() && a[0].obj->array_elems[static_cast<size_t>(i)].obj == a[2].obj) {
                    a[0].obj->array_elems[static_cast<size_t>(i)] = a[3];
                    return Value::from_bool(true);
                }
            }
            return Value::from_bool(false);
        });
    vm.register_native("Ljava/lang/Runtime;", "getRuntime", "()Ljava/lang/Runtime;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/lang/Runtime;")); });
    vm.register_native("Ljava/lang/Runtime;", "availableProcessors", "()I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(4); });
    vm.register_native("Ljava/lang/Runtime;", "maxMemory", "()J",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_long(256LL * 1024 * 1024); });
    // TimeUnit: the constants are static fields, so they must exist or callers receive null
    // ("unit == null" from gms Preconditions while Crashlytics built its executors).
    {
        const std::pair<const char*, long long> kTimeUnits[] = {
            {"NANOSECONDS", 1LL}, {"MICROSECONDS", 1000LL}, {"MILLISECONDS", 1000000LL},
            {"SECONDS", 1000000000LL}, {"MINUTES", 60000000000LL},
            {"HOURS", 3600000000000LL}, {"DAYS", 86400000000000LL}};
        for (const auto& u : kTimeUnits) {
            auto obj = vm.new_object("Ljava/util/concurrent/TimeUnit;");
            obj->set_field("nanos", Value::from_long(u.second));
            vm.set_static_field("Ljava/util/concurrent/TimeUnit;", u.first, Value::from_obj(obj));
        }
    }
    auto tu_nanos = [](DalvikVM&, const std::vector<Value>& a) -> long long {
        if (a.empty() || !a[0].obj) return 1;
        Value n = a[0].obj->get_field("nanos");
        long long v = n.as_long();
        return v > 0 ? v : 1;
    };
    auto tu_scale = [tu_nanos](long long target) {
        return [tu_nanos, target](DalvikVM& vm, const std::vector<Value>& a) {
            if (a.size() < 2) return Value::from_long(0);
            return Value::from_long(a[1].as_long() * tu_nanos(vm, a) / target);
        };
    };
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "toNanos", "(J)J", tu_scale(1));
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "toMicros", "(J)J", tu_scale(1000LL));
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "toMillis", "(J)J", tu_scale(1000000LL));
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "toSeconds", "(J)J", tu_scale(1000000000LL));
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "toMinutes", "(J)J", tu_scale(60000000000LL));
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "toHours", "(J)J", tu_scale(3600000000000LL));
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "toDays", "(J)J", tu_scale(86400000000000LL));
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "convert", "(JLjava/util/concurrent/TimeUnit;)J",
        [tu_nanos](DalvikVM& vm, const std::vector<Value>& a) {
            if (a.size() < 3 || !a[2].obj) return Value::from_long(0);
            Value other = a[2].obj->get_field("nanos");
            long long dst = other.as_long();
            return Value::from_long(a[1].as_long() * tu_nanos(vm, a) / (dst > 0 ? dst : 1));
        });
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "sleep", "(J)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "timedWait", "(Ljava/lang/Object;J)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "values", "()[Ljava/util/concurrent/TimeUnit;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto arr = v.new_object("[Ljava/util/concurrent/TimeUnit;");
            for (const char* n : {"NANOSECONDS", "MICROSECONDS", "MILLISECONDS", "SECONDS",
                                  "MINUTES", "HOURS", "DAYS"})
                arr->array_elems.push_back(v.get_static_field("Ljava/util/concurrent/TimeUnit;", n));
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/util/concurrent/TimeUnit;", "name", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            Value n = a[0].obj->get_field("name");
            if (n.obj) return n;
            long long ns = a[0].obj->get_field("nanos").as_long();
            const char* name = ns == 1 ? "NANOSECONDS" : ns == 1000 ? "MICROSECONDS" :
                               ns == 1000000 ? "MILLISECONDS" : ns == 1000000000 ? "SECONDS" :
                               ns == 60000000000LL ? "MINUTES" : ns == 3600000000000LL ? "HOURS" : "DAYS";
            return Value::from_obj(v.new_string(name));
        });
    // Crashlytics wraps its executors with these; returning null made Tasks.call(...) throw
    // "Executor must not be null" and aborted Application.onCreate.
    vm.register_native("Ljava/util/concurrent/Executors;", "unconfigurableExecutorService",
        "(Ljava/util/concurrent/ExecutorService;)Ljava/util/concurrent/ExecutorService;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.empty() ? Value::null_val() : a[0];
        });
    vm.register_native("Ljava/util/concurrent/Executors;", "unconfigurableScheduledExecutorService",
        "(Ljava/util/concurrent/ScheduledExecutorService;)Ljava/util/concurrent/ScheduledExecutorService;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.empty() ? Value::null_val() : a[0];
        });
    vm.register_native("Ljava/util/concurrent/Executors;", "newFixedThreadPool", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/util/concurrent/ExecutorService;"));
        });
    vm.register_native("Ljava/util/concurrent/Executors;", "newSingleThreadExecutor", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/util/concurrent/ExecutorService;"));
        });
    vm.register_native("Ljava/util/concurrent/Executors;", "newCachedThreadPool", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/util/concurrent/ExecutorService;"));
        });
    auto new_scheduled_pool = [](DalvikVM& v, const std::vector<Value>&) {
        return Value::from_obj(v.new_object("Ljava/util/concurrent/ScheduledThreadPoolExecutor;"));
    };
    // Concurrent queues: back them with the same flat element vector the other collections use.
    auto queue_offer = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 2 && a[0].obj) a[0].obj->array_elems.push_back(a[1]);
        return Value::from_bool(true);
    };
    auto queue_poll = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.empty() || !a[0].obj || a[0].obj->array_elems.empty()) return Value::null_val();
        Value v = a[0].obj->array_elems.front();
        a[0].obj->array_elems.erase(a[0].obj->array_elems.begin());
        return v;
    };
    auto queue_peek = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.empty() || !a[0].obj || a[0].obj->array_elems.empty()) return Value::null_val();
        return a[0].obj->array_elems.front();
    };
    auto queue_empty = [](DalvikVM&, const std::vector<Value>& a) {
        return Value::from_bool(a.empty() || !a[0].obj || a[0].obj->array_elems.empty());
    };
    auto queue_size = [](DalvikVM&, const std::vector<Value>& a) {
        return Value::from_int(a.empty() || !a[0].obj ? 0 : static_cast<int32_t>(a[0].obj->array_elems.size()));
    };
    for (const char* q : {"Ljava/util/concurrent/ConcurrentLinkedQueue;",
                          "Ljava/util/concurrent/LinkedBlockingQueue;",
                          "Ljava/util/concurrent/ArrayBlockingQueue;",
                          "Ljava/util/concurrent/LinkedBlockingDeque;"}) {
        std::string qd = q;
        vm.register_native(qd, "offer", "", queue_offer);
        vm.register_native(qd, "add", "", queue_offer);
        vm.register_native(qd, "put", "", queue_offer);
        vm.register_native(qd, "poll", "", queue_poll);
        vm.register_native(qd, "take", "", queue_poll);
        vm.register_native(qd, "remove", "", queue_poll);
        vm.register_native(qd, "peek", "", queue_peek);
        vm.register_native(qd, "element", "", queue_peek);
        vm.register_native(qd, "isEmpty", "", queue_empty);
        vm.register_native(qd, "size", "", queue_size);
        vm.register_native(qd, "clear", "()V", [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->array_elems.clear();
            return Value::null_val();
        });
    }
    // Calls are often compiled against the Queue/Deque interfaces, so the interface types
    // need the same shims (gms Task keeps its listener queue behind java.util.Queue; without
    // these, queued callbacks were silently dropped and await() timed out).
    for (const char* q : {"Ljava/util/Queue;", "Ljava/util/Deque;"}) {
        std::string qd = q;
        vm.register_native(qd, "add", "", queue_offer);
        vm.register_native(qd, "offer", "", queue_offer);
        vm.register_native(qd, "push", "", queue_offer);
        vm.register_native(qd, "poll", "", queue_poll);
        vm.register_native(qd, "pop", "", queue_poll);
        vm.register_native(qd, "remove", "", queue_poll);
        vm.register_native(qd, "peek", "", queue_peek);
        vm.register_native(qd, "element", "", queue_peek);
        vm.register_native(qd, "isEmpty", "", queue_empty);
        vm.register_native(qd, "size", "", queue_size);
    }
    vm.register_native("Ljava/util/concurrent/ScheduledThreadPoolExecutor;", "equals", "(Ljava/lang/Object;)Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(a.size() >= 2 && a[0].obj && a[0].obj == a[1].obj);
        });
    vm.register_native("Ljava/util/concurrent/ScheduledThreadPoolExecutor;", "shutdown", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/util/concurrent/ScheduledThreadPoolExecutor;", "shutdownNow", "()Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/util/ArrayList;")); });
    vm.register_native("Ljava/util/concurrent/Executors;", "newScheduledThreadPool", "", new_scheduled_pool);
    vm.register_native("Ljava/util/concurrent/Executors;", "newSingleThreadScheduledExecutor", "", new_scheduled_pool);
    // Scheduling shims run the task inline and hand back an already-finished future.
    auto scheduled_run = [](DalvikVM& v, const std::vector<Value>& a) {
        if (a.size() >= 2 && a[1].obj) {
            v.invoke_method(a[1].obj->class_desc, "run", "()V", {a[1]}, true);
        }
        auto fut = v.new_object("Ljava/util/concurrent/FutureTask;");
        fut->set_field("done", Value::from_int(1));
        return Value::from_obj(fut);
    };
    vm.register_native("Ljava/util/concurrent/ScheduledExecutorService;", "schedule", "", scheduled_run);
    vm.register_native("Ljava/util/concurrent/ScheduledExecutorService;", "scheduleAtFixedRate", "", scheduled_run);
    vm.register_native("Ljava/util/concurrent/ScheduledExecutorService;", "scheduleWithFixedDelay", "", scheduled_run);
    vm.register_native("Ljava/util/concurrent/ScheduledExecutorService;", "execute", "(Ljava/lang/Runnable;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj) v.invoke_method(a[1].obj->class_desc, "run", "()V", {a[1]}, true);
            return Value::null_val();
        });
    auto executor_run = [](DalvikVM& v, const std::vector<Value>& a) {
        if (a.size() >= 2 && a[1].obj) v.invoke_method(a[1].obj->class_desc, "run", "()V", {a[1]}, true);
        return Value::null_val();
    };
    vm.register_native("Ljava/util/concurrent/ExecutorService;", "execute", "(Ljava/lang/Runnable;)V", executor_run);
    vm.register_native("Ljava/util/concurrent/Executor;", "execute", "(Ljava/lang/Runnable;)V", executor_run);
    vm.register_native("Ljava/util/concurrent/ThreadPoolExecutor;", "execute", "(Ljava/lang/Runnable;)V", executor_run);
    // Scheduled pools are created by our own natives and have no DEX class, so the interface
    // lookups above cannot find them: register the same shims on the concrete descriptor too.
    vm.register_native("Ljava/util/concurrent/ScheduledThreadPoolExecutor;", "execute", "(Ljava/lang/Runnable;)V", executor_run);
    vm.register_native("Ljava/util/concurrent/ScheduledThreadPoolExecutor;", "schedule", "", scheduled_run);
    vm.register_native("Ljava/util/concurrent/ScheduledThreadPoolExecutor;", "scheduleAtFixedRate", "", scheduled_run);
    vm.register_native("Ljava/util/concurrent/ScheduledThreadPoolExecutor;", "scheduleWithFixedDelay", "", scheduled_run);
    vm.register_native("Ljava/util/concurrent/ScheduledThreadPoolExecutor;", "submit", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[1].obj) v.invoke_method(a[1].obj->class_desc, "run", "()V", {a[1]}, true);
            auto fut = v.new_object("Ljava/util/concurrent/FutureTask;");
            fut->set_field("done", Value::from_int(1));
            return Value::from_obj(fut);
        });
    vm.register_native("Ljava/util/concurrent/ThreadPoolExecutor;", "allowCoreThreadTimeOut", "(Z)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/util/concurrent/ThreadPoolExecutor;", "shutdown", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/util/concurrent/ThreadPoolExecutor;", "shutdownNow", "()Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_object("Ljava/util/ArrayList;")); });

    // ========================================================================
    // java.lang.Thread & java.lang.Throwable
    // ========================================================================
    auto main_thread = vm.new_object("Ljava/lang/Thread;");
    main_thread->str_val = "main";
    vm.set_static_field("Ljava/lang/Thread;", "__main__", Value::from_obj(main_thread));

    vm.register_native("Ljava/lang/Thread;", "currentThread", "()Ljava/lang/Thread;",
        [main_thread](DalvikVM&, const std::vector<Value>&) { return Value::from_obj(main_thread); });
    vm.register_native("Ljava/lang/Thread;", "getId", "()J",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_long(1); });
    vm.register_native("Ljava/lang/Thread;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("target", a[1]);
            return Value::null_val();
        });
    static thread_local int g_park_spins = 0;
    static thread_local int g_thread_start_depth = 0;
    vm.register_native("Ljava/lang/Thread;", "setDaemon", "(Z)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("__daemon__", Value::from_int(a[1].as_int() != 0 ? 1 : 0));
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/Thread;", "isDaemon", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(!a.empty() && a[0].obj && a[0].obj->get_field("__daemon__").as_int() != 0);
        });
    vm.register_native("Ljava/lang/Thread;", "interrupted", "()Z",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_bool(g_park_spins >= 2);
        });
    vm.register_native("Ljava/lang/Thread;", "isInterrupted", "()Z",
        [](DalvikVM&, const std::vector<Value>&) {
            return Value::from_bool(g_park_spins >= 2);
        });
    vm.register_native("Ljava/lang/Thread;", "interrupt", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/Thread;", "start", "()V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                int prev_spins = g_park_spins;
                g_park_spins = 0;
                ++g_thread_start_depth;
                auto target = a[0].obj->get_field("target");
                if (!target.is_null() && target.obj) {
                    v.invoke_method(target.obj->class_desc, "run", "()V", {target}, true);
                } else {
                    v.invoke_method(a[0].obj->class_desc, "run", "()V", {a[0]}, true);
                }
                if (v.has_exception()) (void)v.take_exception();
                --g_thread_start_depth;
                g_park_spins = prev_spins;
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/Thread;", "sleep", "(J)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].as_long() > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min<int64_t>(a[0].as_long(), 50)));
            }
            return Value::null_val();
        });
    // java.lang.ThreadLocal (used by R8-desugared ThreadLocalRandom and by many app caches)
    vm.register_native("Ljava/lang/ThreadLocal;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->set_field("__tl_set", Value::from_int(0));
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/ThreadLocal;", "initialValue", "()Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/ThreadLocal;", "get", "()Ljava/lang/Object;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            if (a[0].obj->get_field("__tl_set").as_int() != 0) return a[0].obj->get_field("__tl_value");
            // Call the subclass initialValue() override (its signature may be covariant).
            const std::string cls = a[0].obj->class_desc;
            Value val = v.invoke_method(cls, "initialValue", "()Ljava/lang/Object;", {a[0]}, true);
            if (val.is_null()) {
                Value typed = v.invoke_method(cls, "initialValue", "()" + cls, {a[0]}, true);
                if (!typed.is_null()) val = typed;
            }
            a[0].obj->set_field("__tl_value", val);
            a[0].obj->set_field("__tl_set", Value::from_int(1));
            return val;
        });
    vm.register_native("Ljava/lang/ThreadLocal;", "set", "(Ljava/lang/Object;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                a[0].obj->set_field("__tl_value", a[1]);
                a[0].obj->set_field("__tl_set", Value::from_int(1));
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/ThreadLocal;", "remove", "()V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                a[0].obj->set_field("__tl_value", Value::null_val());
                a[0].obj->set_field("__tl_set", Value::from_int(0));
            }
            return Value::null_val();
        });

    auto lock_park = [](DalvikVM& v, const std::vector<Value>&) {
        if (++g_park_spins >= 4 && g_thread_start_depth > 0) {
            v.throw_exception("Ljava/lang/InterruptedException;", "worker idle");
        }
        return Value::null_val();
    };
    vm.register_native("Ljava/util/concurrent/locks/LockSupport;", "park", "()V", lock_park);
    vm.register_native("Ljava/util/concurrent/locks/LockSupport;", "park", "(Ljava/lang/Object;)V", lock_park);
    vm.register_native("Ljava/util/concurrent/locks/LockSupport;", "parkNanos", "(J)V", lock_park);
    vm.register_native("Ljava/util/concurrent/locks/LockSupport;", "parkNanos", "(Ljava/lang/Object;J)V", lock_park);
    vm.register_native("Ljava/util/concurrent/locks/LockSupport;", "unpark", "(Ljava/lang/Thread;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            static thread_local int g_unpark_depth = 0;
            if (!a.empty() && a[0].obj && g_thread_start_depth == 0 && g_unpark_depth < 8) {
                int prev_spins = g_park_spins;
                g_park_spins = 0;
                ++g_thread_start_depth;
                ++g_unpark_depth;
                auto target = a[0].obj->get_field("target");
                if (!target.is_null() && target.obj) {
                    v.invoke_method(target.obj->class_desc, "run", "()V", {target}, true);
                } else {
                    v.invoke_method(a[0].obj->class_desc, "run", "()V", {a[0]}, true);
                }
                if (v.has_exception()) (void)v.take_exception();
                --g_unpark_depth;
                --g_thread_start_depth;
                g_park_spins = prev_spins;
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
    vm.register_native("Ljava/lang/Throwable;", "initCause", "(Ljava/lang/Throwable;)Ljava/lang/Throwable;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("cause", a[1]);
            return a.empty() ? Value::null_val() : a[0];
        });
    vm.register_native("Ljava/lang/Throwable;", "getCause", "()Ljava/lang/Throwable;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) return a[0].obj->get_field("cause");
            return Value::null_val();
        });
    vm.register_native("Ljava/lang/Throwable;", "fillInStackTrace", "()Ljava/lang/Throwable;",
        [](DalvikVM&, const std::vector<Value>& a) {
            return a.empty() ? Value::null_val() : a[0];
        });
    vm.register_native("Ljava/lang/Throwable;", "addSuppressed", "(Ljava/lang/Throwable;)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/Throwable;", "getSuppressed", "()[Ljava/lang/Throwable;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_array("[Ljava/lang/Throwable;", 0));
        });
    vm.register_native("Ljava/lang/Throwable;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_string("null"));
            std::string out = a[0].obj->class_desc;
            if (!a[0].obj->str_val.empty()) out += ": " + a[0].obj->str_val;
            return Value::from_obj(v.new_string(out));
        });
    vm.register_native("Ljava/lang/Throwable;", "printStackTrace", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/lang/Throwable;", "getStackTrace", "()[Ljava/lang/StackTraceElement;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto frames = v.capture_stack();
            auto arr = v.new_array("[Ljava/lang/StackTraceElement;", frames.size());
            for (size_t i = 0; i < frames.size(); ++i) {
                auto e = v.new_object("Ljava/lang/StackTraceElement;");
                e->set_field("className", Value::from_obj(v.new_string(DalvikVM::desc_to_java_name(frames[i].first))));
                e->set_field("methodName", Value::from_obj(v.new_string(frames[i].second)));
                e->set_field("fileName", Value::from_obj(v.new_string("")));
                e->set_field("lineNumber", Value::from_int(0));
                arr->array_elems[i] = Value::from_obj(e);
            }
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/lang/StackTraceElement;", "getClassName", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            Value s = a[0].obj->get_field("className");
            return s.obj ? s : Value::null_val();
        });
    vm.register_native("Ljava/lang/StackTraceElement;", "getMethodName", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            Value s = a[0].obj->get_field("methodName");
            return s.obj ? s : Value::null_val();
        });
    vm.register_native("Ljava/lang/StackTraceElement;", "getFileName", "()Ljava/lang/String;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            Value s = a[0].obj->get_field("fileName");
            return s.obj ? s : Value::null_val();
        });
    vm.register_native("Ljava/lang/StackTraceElement;", "getLineNumber", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            return a[0].obj->get_field("lineNumber");
        });
    vm.register_native("Ljava/lang/StackTraceElement;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_string(""));
            Value cn = a[0].obj->get_field("className");
            Value mn = a[0].obj->get_field("methodName");
            return Value::from_obj(v.new_string(v.get_string(cn.obj) + "." + v.get_string(mn.obj)));
        });
    vm.register_native("Ljava/lang/Throwable;", "setStackTrace", "([Ljava/lang/StackTraceElement;)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/util/Random;", "<init>", "()V",
        [](DalvikVM&, const std::vector<Value>& a) {
            static uint64_t seq = 0;
            uint64_t s = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                         (++seq * 0x9E3779B97F4A7C15ULL);
            if (!a.empty() && a[0].obj)
                a[0].obj->set_field("__seed", Value::from_long(static_cast<int64_t>((s ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1))));
            return Value::null_val();
        });
    vm.register_native("Ljava/util/Random;", "<init>", "(J)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj)
                a[0].obj->set_field("__seed", Value::from_long(static_cast<int64_t>(
                    (static_cast<uint64_t>(a.size() >= 2 ? a[1].as_long() : 0) ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1))));
            return Value::null_val();
        });
    vm.register_native("Ljava/util/Random;", "setSeed", "(J)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj)
                a[0].obj->set_field("__seed", Value::from_long(static_cast<int64_t>(
                    (static_cast<uint64_t>(a.size() >= 2 ? a[1].as_long() : 0) ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1))));
            return Value::null_val();
        });
    vm.register_native("Ljava/util/Random;", "nextInt", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            return Value::from_int(static_cast<int32_t>(random_next_bits(a[0].obj, 32)));
        });
    vm.register_native("Ljava/util/Random;", "nextInt", "(I)I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            int32_t bound = a.size() >= 2 ? a[1].as_int() : 0;
            if (bound <= 0) {
                v.throw_exception("Ljava/lang/IllegalArgumentException;", "bound must be positive");
                return Value::from_int(0);
            }
            if ((bound & -bound) == bound)
                return Value::from_int(static_cast<int32_t>((static_cast<int64_t>(bound) *
                    static_cast<int64_t>(random_next_bits(a[0].obj, 31))) >> 31));
            int32_t bits, val;
            do {
                bits = static_cast<int32_t>(random_next_bits(a[0].obj, 31));
                val = bits % bound;
            } while (bits - val + (bound - 1) < 0);
            return Value::from_int(val);
        });
    vm.register_native("Ljava/util/Random;", "nextLong", "()J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_long(0);
            uint64_t hi = random_next_bits(a[0].obj, 32);
            uint64_t lo = random_next_bits(a[0].obj, 32);
            return Value::from_long(static_cast<int64_t>((hi << 32) + lo));
        });
    vm.register_native("Ljava/util/Random;", "nextDouble", "()D",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_double(0.0);
            uint64_t hi = random_next_bits(a[0].obj, 26);
            uint64_t lo = random_next_bits(a[0].obj, 27);
            return Value::from_double(static_cast<double>((hi << 27) + lo) / 9007199254740992.0);
        });
    vm.register_native("Ljava/util/Random;", "nextFloat", "()F",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_float(0.0f);
            return Value::from_float(static_cast<float>(random_next_bits(a[0].obj, 24)) / 16777216.0f);
        });
    vm.register_native("Ljava/util/Random;", "nextBoolean", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_bool(false);
            return Value::from_bool(random_next_bits(a[0].obj, 1) != 0);
        });
    vm.register_native("Ljava/util/Random;", "nextBytes", "([B)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj || !a[1].obj) return Value::null_val();
            auto& bytes = a[1].obj->array_elems;
            size_t i = 0;
            while (i < bytes.size()) {
                for (uint32_t rnd = static_cast<uint32_t>(random_next_bits(a[0].obj, 32));
                     i < bytes.size() && rnd != 0; rnd >>= 8) {
                    bytes[i++] = Value::from_int(static_cast<int32_t>(static_cast<int8_t>(rnd)));
                }
            }
            return Value::null_val();
        });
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
    vm.register_native("Ljava/util/concurrent/ThreadLocalRandom;", "nextLong", "",
        [](DalvikVM&, const std::vector<Value>&) {
            static std::mt19937_64 rng(42);
            return Value::from_long(static_cast<int64_t>(rng() & 0x7FFFFFFFFFFFFFFFLL));
        });
    vm.register_native("Ljava/util/concurrent/ThreadLocalRandom;", "nextDouble", "",
        [](DalvikVM&, const std::vector<Value>&) {
            static std::mt19937_64 rng(42);
            return Value::from_double(static_cast<double>(rng() >> 11) / 9007199254740992.0);
        });
    vm.register_native("Ljava/util/concurrent/ThreadLocalRandom;", "nextBoolean", "",
        [](DalvikVM&, const std::vector<Value>&) {
            static std::mt19937 rng(42);
            return Value::from_bool((rng() & 1u) != 0);
        });

    // java.io.Reader / StringReader / StringWriter (Gson JSON parsing and writing)
    vm.register_native("Ljava/io/StringReader;", "<init>", "(Ljava/lang/String;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                a[0].obj->str_val = v.get_string(a[1].obj);
                a[0].obj->set_field("__pos", Value::from_int(0));
            }
            return Value::null_val();
        });
    auto reader_read_fn = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() < 4) return Value::from_int(-1);
        return string_reader_read(a[0], a[1], a[2].as_int(), a[3].as_int());
    };
    vm.register_native("Ljava/io/StringReader;", "read", "([CII)I", reader_read_fn);
    vm.register_native("Ljava/io/Reader;", "read", "([CII)I", reader_read_fn);
    // Reader.read(C[]) and read() must funnel into the concrete read(C[],int,int): Kotlin's
    // copyTo loop otherwise spins on a zero-length stub read until the instruction limit.
    vm.register_native("Ljava/io/Reader;", "read", "([C)I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj || !a[1].obj) return Value::from_int(-1);
            int len = static_cast<int>(a[1].obj->array_elems.size());
            if (len <= 0) return Value::from_int(0);
            return v.invoke_method(a[0].obj->class_desc, "read", "([CII)I",
                                   {a[0], a[1], Value::from_int(0), Value::from_int(len)}, true);
        });
    vm.register_native("Ljava/io/Reader;", "read", "()I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(-1);
            auto buf = v.new_array("[C", 1);
            Value r = v.invoke_method(a[0].obj->class_desc, "read", "([CII)I",
                                      {a[0], Value::from_obj(buf), Value::from_int(0), Value::from_int(1)}, true);
            if (r.as_int() <= 0) return Value::from_int(-1);
            return Value::from_int(buf->array_elems[0].as_int());
        });
    vm.register_native("Ljava/io/Reader;", "skip", "(J)J",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_long(0); });
    vm.register_native("Ljava/io/Reader;", "close", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/io/Reader;", "ready", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    // Writer.write(C[])/write(C[],int,int)/write(int): append into the sink's text buffer so
    // copyTo and JSON writers produce the expected string.
    vm.register_native("Ljava/io/Writer;", "write", "([CII)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 4 || !a[0].obj || !a[1].obj) return Value::null_val();
            int off = a[2].as_int(), len = a[3].as_int();
            auto& arr = a[1].obj->array_elems;
            for (int i = 0; i < len && static_cast<size_t>(off + i) < arr.size(); ++i)
                a[0].obj->str_val.push_back(static_cast<char>(arr[off + i].as_int()));
            return Value::null_val();
        });
    vm.register_native("Ljava/io/Writer;", "write", "([C)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj || !a[1].obj) return Value::null_val();
            int len = static_cast<int>(a[1].obj->array_elems.size());
            return v.invoke_method(a[0].obj->class_desc, "write", "([CII)V",
                                   {a[0], a[1], Value::from_int(0), Value::from_int(len)}, true);
        });
    vm.register_native("Ljava/io/Writer;", "write", "(I)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->str_val.push_back(static_cast<char>(a[1].as_int()));
            return Value::null_val();
        });
    vm.register_native("Ljava/io/Writer;", "write", "(Ljava/lang/String;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->str_val += a[1].obj ? a[1].obj->str_val : "";
            return Value::null_val();
        });
    vm.register_native("Ljava/io/Writer;", "flush", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/io/Writer;", "close", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });

    // java.io.BufferedReader: not part of the app dex, so reads must be delegated to the wrapped
    // reader (Kotlin copyTo spins forever on a zero-returning stub).
    auto buffered_reader_init = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("__in", a[1]);
        return Value::null_val();
    };
    vm.register_native("Ljava/io/BufferedReader;", "<init>", "(Ljava/io/Reader;)V", buffered_reader_init);
    vm.register_native("Ljava/io/BufferedReader;", "<init>", "(Ljava/io/Reader;I)V", buffered_reader_init);
    vm.register_native("Ljava/io/BufferedReader;", "read", "([CII)I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 4 || !a[0].obj) return Value::from_int(-1);
            Value inner = a[0].obj->get_field("__in");
            if (inner.kind != ValKind::Object || !inner.obj) return Value::from_int(-1);
            return v.invoke_method(inner.obj->class_desc, "read", "([CII)I",
                                   {inner, a[1], a[2], a[3]}, true);
        });
    vm.register_native("Ljava/io/BufferedReader;", "read", "()I",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(-1);
            Value inner = a[0].obj->get_field("__in");
            if (inner.kind != ValKind::Object || !inner.obj) return Value::from_int(-1);
            auto buf = v.new_array("[C", 1);
            Value r = v.invoke_method(inner.obj->class_desc, "read", "([CII)I",
                                      {inner, Value::from_obj(buf), Value::from_int(0), Value::from_int(1)}, true);
            if (r.as_int() <= 0) return Value::from_int(-1);
            return Value::from_int(buf->array_elems[0].as_int());
        });
    vm.register_native("Ljava/io/BufferedReader;", "readLine", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            Value inner = a[0].obj->get_field("__in");
            if (inner.kind != ValKind::Object || !inner.obj) return Value::null_val();
            auto buf = v.new_array("[C", 1);
            std::string line;
            bool got = false;
            while (true) {
                Value r = v.invoke_method(inner.obj->class_desc, "read", "([CII)I",
                                          {inner, Value::from_obj(buf), Value::from_int(0), Value::from_int(1)}, true);
                if (r.as_int() <= 0) break;
                got = true;
                char c = static_cast<char>(buf->array_elems[0].as_int() & 0xFF);
                if (c == '\n') break;
                if (c == '\r') continue;
                line.push_back(c);
            }
            if (!got && line.empty()) return Value::null_val();
            return Value::from_obj(v.new_string(line));
        });
    vm.register_native("Ljava/io/BufferedReader;", "close", "()V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                Value inner = a[0].obj->get_field("__in");
                if (inner.kind == ValKind::Object && inner.obj)
                    v.invoke_method(inner.obj->class_desc, "close", "()V", {inner}, true);
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/io/BufferedReader;", "ready", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    vm.register_native("Ljava/io/BufferedReader;", "skip", "(J)J",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_long(0); });
    vm.register_native("Ljava/io/BufferedReader;", "mark", "(I)V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/io/BufferedReader;", "reset", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/io/StringReader;", "read", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(-1);
            const std::string& s = a[0].obj->str_val;
            int pos = a[0].obj->get_field("__pos").as_int();
            if (pos < 0 || pos >= static_cast<int>(s.size())) return Value::from_int(-1);
            a[0].obj->set_field("__pos", Value::from_int(pos + 1));
            return Value::from_int(static_cast<unsigned char>(s[pos]));
        });
    vm.register_native("Ljava/io/StringReader;", "close", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/io/StringReader;", "ready", "()Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
    vm.register_native("Ljava/io/StringWriter;", "write", "(Ljava/lang/String;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) a[0].obj->str_val += a[1].obj ? a[1].obj->str_val : "";
            return Value::null_val();
        });
    vm.register_native("Ljava/io/StringWriter;", "write", "([CII)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 4 || !a[0].obj || !a[1].obj) return Value::null_val();
            int off = a[2].as_int(), len = a[3].as_int();
            auto& arr = a[1].obj->array_elems;
            for (int i = 0; i < len && static_cast<size_t>(off + i) < arr.size(); ++i)
                a[0].obj->str_val.push_back(static_cast<char>(arr[off + i].as_int()));
            return Value::null_val();
        });
    vm.register_native("Ljava/io/StringWriter;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(a.empty() || !a[0].obj ? "" : a[0].obj->str_val));
        });

    // javax.net.ssl.TrustManagerFactory: OkHttp builds its platform trust manager during init and
    // NPEs on a null result (platformTrustManager -> checkNotNull).
    vm.register_native("Ljavax/net/ssl/TrustManagerFactory;", "getDefaultAlgorithm", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>&) { return Value::from_obj(v.new_string("PKIX")); });
    vm.register_native("Ljavax/net/ssl/TrustManagerFactory;", "getInstance", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljavax/net/ssl/TrustManagerFactory;"));
        });
    vm.register_native("Ljavax/net/ssl/TrustManagerFactory;", "init", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljavax/net/ssl/TrustManagerFactory;", "getTrustManagers", "()[Ljavax/net/ssl/TrustManager;",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto arr = v.new_array("[Ljavax/net/ssl/TrustManager;", 1);
            arr->array_elems[0] = Value::from_obj(v.new_object("Ljavax/net/ssl/X509TrustManager;"));
            return Value::from_obj(arr);
        });
    vm.register_native("Ljavax/net/ssl/X509TrustManager;", "checkClientTrusted", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljavax/net/ssl/X509TrustManager;", "checkServerTrusted", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljavax/net/ssl/X509TrustManager;", "getAcceptedIssuers", "()[Ljava/security/cert/X509Certificate;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_array("[Ljava/security/cert/X509Certificate;", 0));
        });
    vm.register_native("Ljavax/net/ssl/SSLContext;", "getInstance", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljavax/net/ssl/SSLContext;"));
        });
    vm.register_native("Ljavax/net/ssl/SSLContext;", "getDefault", "()Ljavax/net/ssl/SSLContext;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljavax/net/ssl/SSLContext;"));
        });
    vm.register_native("Ljavax/net/ssl/SSLContext;", "init", "",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljavax/net/ssl/SSLContext;", "getSocketFactory", "()Ljavax/net/ssl/SSLSocketFactory;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljavax/net/ssl/SSLSocketFactory;"));
        });
    vm.register_native("Ljavax/net/ssl/SSLContext;", "getServerSocketFactory", "()Ljavax/net/ssl/SSLServerSocketFactory;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljavax/net/ssl/SSLServerSocketFactory;"));
        });
    vm.register_native("Ljava/net/ProxySelector;", "getDefault", "()Ljava/net/ProxySelector;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/net/ProxySelector;"));
        });
    vm.register_native("Ljava/net/ProxySelector;", "select", "(Ljava/net/URI;)Ljava/util/List;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_object("Ljava/util/ArrayList;"));
        });

    // java.security.Security: OkHttp picks its TLS platform from Security.getProviders()[0], so an
    // empty provider list is an ArrayIndexOutOfBoundsException during Application init.
    vm.register_native("Ljava/security/Security;", "getProviders", "",
        [](DalvikVM& v, const std::vector<Value>&) {
            auto prov = v.new_object("Ljava/security/Provider;");
            prov->set_field("name", Value::from_obj(v.new_string("AndroidOpenSSL")));
            auto arr = v.new_array("[Ljava/security/Provider;", 1);
            arr->array_elems[0] = Value::from_obj(prov);
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/security/Provider;", "getName", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_string(""));
            Value n = a[0].obj->get_field("name");
            return n.obj ? n : Value::from_obj(v.new_string(""));
        });
    vm.register_native("Ljava/security/Provider;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_obj(v.new_string(""));
            Value n = a[0].obj->get_field("name");
            return n.obj ? n : Value::from_obj(v.new_string(""));
        });
    vm.register_native("Ljava/security/Security;", "getProvider", "(Ljava/lang/String;)Ljava/security/Provider;",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/security/Security;", "addProvider", "(Ljava/security/Provider;)I",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_int(-1); });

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

    // StandardCharsets & Charset
    auto utf8_cs = vm.new_object("Ljava/nio/charset/Charset;");
    utf8_cs->str_val = "UTF-8";
    vm.set_static_field("Ljava/nio/charset/StandardCharsets;", "UTF_8", Value::from_obj(utf8_cs));
    vm.register_native("Ljava/nio/charset/Charset;", "forName", "(Ljava/lang/String;)Ljava/nio/charset/Charset;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            auto cs = v.new_object("Ljava/nio/charset/Charset;");
            cs->str_val = a.empty() ? "UTF-8" : v.get_string(a[0].obj);
            return Value::from_obj(cs);
        });
    vm.register_native("Ljava/nio/charset/Charset;", "defaultCharset", "()Ljava/nio/charset/Charset;",
        [utf8_cs](DalvikVM&, const std::vector<Value>&) { return Value::from_obj(utf8_cs); });

    // InputStream & ByteArrayInputStream
    auto is_avail = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.empty() || !a[0].obj) return Value::from_int(0);
        size_t pos = static_cast<size_t>(std::max(0, a[0].obj->get_field("pos").as_int()));
        size_t sz = a[0].obj->str_val.size();
        return Value::from_int(pos < sz ? static_cast<int32_t>(sz - pos) : 0);
    };
    auto is_read = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.empty() || !a[0].obj) return Value::from_int(-1);
        const std::string& data = a[0].obj->str_val;
        size_t pos = static_cast<size_t>(std::max(0, a[0].obj->get_field("pos").as_int()));
        if (a.size() == 1) {
            if (pos >= data.size()) return Value::from_int(-1);
            uint8_t b = static_cast<uint8_t>(data[pos]);
            a[0].obj->set_field("pos", Value::from_int(static_cast<int32_t>(pos + 1)));
            return Value::from_int(b);
        }
        if (a.size() >= 2 && a[1].obj) {
            if (pos >= data.size()) return Value::from_int(-1);
            size_t off = (a.size() >= 3) ? static_cast<size_t>(std::max(0, a[2].as_int())) : 0;
            size_t len = (a.size() >= 4) ? static_cast<size_t>(std::max(0, a[3].as_int())) : a[1].obj->array_elems.size();
            size_t avail = data.size() - pos;
            size_t n = std::min({avail, len, off < a[1].obj->array_elems.size() ? a[1].obj->array_elems.size() - off : 0});
            for (size_t i = 0; i < n; ++i) {
                a[1].obj->array_elems[off + i] = Value::from_int(static_cast<int8_t>(data[pos + i]));
            }
            a[0].obj->set_field("pos", Value::from_int(static_cast<int32_t>(pos + n)));
            return Value::from_int(static_cast<int32_t>(n));
        }
        return Value::from_int(-1);
    };
    vm.register_native("Ljava/io/InputStream;", "available", "()I", is_avail);
    vm.register_native("Ljava/io/InputStream;", "read", "", is_read);
    vm.register_native("Ljava/io/InputStream;", "close", "()V", [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/io/ByteArrayInputStream;", "<init>", "([B)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                std::string s;
                s.reserve(a[1].obj->array_elems.size());
                for (const auto& e : a[1].obj->array_elems) s.push_back(static_cast<char>(e.as_int()));
                a[0].obj->str_val = std::move(s);
                a[0].obj->set_field("pos", Value::from_int(0));
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/io/ByteArrayInputStream;", "available", "()I", is_avail);
    vm.register_native("Ljava/io/ByteArrayInputStream;", "read", "", is_read);
    vm.register_native("Ljava/io/ByteArrayInputStream;", "close", "()V", [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });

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
    vm.register_native("Ljava/io/BufferedReader;", "read", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(-1);
            const auto& s = a[0].obj->str_val;
            size_t pos = static_cast<size_t>(a[0].obj->get_field("pos").as_int());
            if (pos >= s.size()) return Value::from_int(-1);
            a[0].obj->set_field("pos", Value::from_int(static_cast<int32_t>(pos + 1)));
            return Value::from_int(static_cast<uint8_t>(s[pos]));
        });
    vm.register_native("Ljava/io/BufferedReader;", "ready", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_bool(false);
            return Value::from_bool(static_cast<size_t>(a[0].obj->get_field("pos").as_int()) < a[0].obj->str_val.size());
        });
    vm.register_native("Ljava/io/BufferedReader;", "close", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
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
    vm.register_native("Ljava/io/File;", "getParent", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            std::string p = v.get_string(a[0].obj);
            while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
            auto slash = p.find_last_of("/\\");
            if (slash == std::string::npos) return Value::null_val();
            if (slash == 0) return Value::from_obj(v.new_string(p.substr(0, 1)));
            return Value::from_obj(v.new_string(p.substr(0, slash)));
        });
    vm.register_native("Ljava/io/File;", "getParentFile", "()Ljava/io/File;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            std::string p = v.get_string(a[0].obj);
            while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
            auto slash = p.find_last_of("/\\");
            if (slash == std::string::npos) return Value::null_val();
            auto f = v.new_object("Ljava/io/File;");
            f->str_val = slash == 0 ? p.substr(0, 1) : p.substr(0, slash);
            return Value::from_obj(f);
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
    vm.register_native("Ljava/io/File;", "isDirectory", "()Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::error_code ec;
            return Value::from_bool(std::filesystem::is_directory(fs_path(v.get_string(a[0].obj)), ec));
        });
    vm.register_native("Ljava/io/File;", "isFile", "()Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::error_code ec;
            return Value::from_bool(std::filesystem::is_regular_file(fs_path(v.get_string(a[0].obj)), ec));
        });
    vm.register_native("Ljava/io/File;", "length", "()J",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::error_code ec;
            auto sz = std::filesystem::file_size(fs_path(v.get_string(a[0].obj)), ec);
            return Value::from_long(ec ? 0 : static_cast<int64_t>(sz));
        });
    vm.register_native("Ljava/io/File;", "mkdir", "()Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::error_code ec;
            return Value::from_bool(std::filesystem::create_directory(fs_path(v.get_string(a[0].obj)), ec));
        });
    vm.register_native("Ljava/io/File;", "delete", "()Z",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::error_code ec;
            return Value::from_bool(std::filesystem::remove(fs_path(v.get_string(a[0].obj)), ec));
        });
    vm.register_native("Ljava/io/File;", "list", "()[Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            std::vector<std::string> names;
            std::error_code ec;
            for (const auto& e : std::filesystem::directory_iterator(fs_path(v.get_string(a[0].obj)), ec))
                names.push_back(wide_to_utf8(e.path().filename().wstring()));
            if (names.empty()) return Value::null_val();
            auto arr = v.new_array("[Ljava/lang/String;", names.size());
            for (size_t i = 0; i < names.size(); ++i) arr->array_elems[i] = Value::from_obj(v.new_string(names[i]));
            return Value::from_obj(arr);
        });

    // ========================================================================
    // java.io.FileInputStream & ByteArrayOutputStream — real byte streams.
    // Without them read([BII) returned 0 forever, so "while ((n = read(...)) != -1)"
    // loops spun until the instruction limit and Application.onCreate aborted.
    // ========================================================================
    auto fips_open = [](DalvikVM& v, const Value& src) {
        auto f = v.new_object("Ljava/io/FileInputStream;");
        std::string path = (src.kind == ValKind::Object && src.obj) ? src.obj->str_val : std::string();
        if (!path.empty()) {
            std::ifstream in(fs_path(path), std::ios::binary);
            if (in) f->str_val.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        f->set_field("__pos", Value::from_int(0));
        return f;
    };
    vm.register_native("Ljava/io/FileInputStream;", "<init>", "",
        [fips_open](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::null_val();
            auto f = fips_open(v, a[1]);
            a[0].obj->str_val = f->str_val;
            a[0].obj->set_field("__pos", Value::from_int(0));
            return Value::null_val();
        });
    vm.register_native("Ljava/io/FileInputStream;", "read", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(-1);
            auto& o = *a[0].obj;
            int32_t pos = o.get_field("__pos").as_int();
            if (a.size() < 2 || !a[1].obj) {
                if (pos < 0 || static_cast<size_t>(pos) >= o.str_val.size()) return Value::from_int(-1);
                o.set_field("__pos", Value::from_int(pos + 1));
                return Value::from_int(static_cast<uint8_t>(o.str_val[static_cast<size_t>(pos)]));
            }
            auto& buf = a[1].obj->array_elems;
            size_t off = (a.size() >= 3) ? static_cast<size_t>(std::max(0, a[2].as_int())) : 0;
            size_t len = (a.size() >= 4) ? static_cast<size_t>(std::max(0, a[3].as_int())) : buf.size();
            if (pos < 0 || static_cast<size_t>(pos) >= o.str_val.size()) return Value::from_int(-1);
            size_t n = std::min(len, o.str_val.size() - static_cast<size_t>(pos));
            n = std::min(n, buf.size() > off ? buf.size() - off : 0);
            for (size_t i = 0; i < n; ++i)
                buf[off + i] = Value::from_int(static_cast<uint8_t>(o.str_val[static_cast<size_t>(pos) + i]));
            o.set_field("__pos", Value::from_int(pos + static_cast<int32_t>(n)));
            return Value::from_int(static_cast<int32_t>(n == 0 ? -1 : n));
        });
    vm.register_native("Ljava/io/FileInputStream;", "available", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::from_int(0);
            auto& o = *a[0].obj;
            int32_t pos = o.get_field("__pos").as_int();
            return Value::from_int(pos >= 0 && static_cast<size_t>(pos) < o.str_val.size()
                                       ? static_cast<int32_t>(o.str_val.size() - static_cast<size_t>(pos))
                                       : 0);
        });
    vm.register_native("Ljava/io/FileInputStream;", "skip", "(J)J",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::from_long(0);
            auto& o = *a[0].obj;
            int32_t pos = o.get_field("__pos").as_int();
            int64_t target = std::min<int64_t>(static_cast<int64_t>(o.str_val.size()), pos + a[1].as_long());
            o.set_field("__pos", Value::from_int(static_cast<int32_t>(target)));
            return Value::from_long(target - pos);
        });
    vm.register_native("Ljava/io/FileInputStream;", "close", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });

    vm.register_native("Ljava/io/ByteArrayOutputStream;", "<init>", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->str_val.clear();
            return Value::null_val();
        });
    vm.register_native("Ljava/io/ByteArrayOutputStream;", "write", "",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            auto& o = *a[0].obj;
            if (a.size() >= 2 && a[1].kind == ValKind::Object && a[1].obj) {
                const auto& src = a[1].obj->array_elems;
                size_t off = (a.size() >= 4) ? static_cast<size_t>(std::max(0, a[2].as_int())) : 0;
                size_t len = (a.size() >= 4) ? static_cast<size_t>(std::max(0, a[3].as_int())) : src.size();
                size_t end = std::min(src.size(), off + len);
                for (size_t i = std::min(off, src.size()); i < end; ++i)
                    o.str_val.push_back(static_cast<char>(src[i].as_int() & 0xFF));
            } else if (a.size() >= 2) {
                o.str_val.push_back(static_cast<char>(a[1].as_int() & 0xFF));
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/io/ByteArrayOutputStream;", "toByteArray", "()[B",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) return Value::null_val();
            const std::string& data = a[0].obj->str_val;
            auto arr = v.new_array("[B", data.size());
            for (size_t i = 0; i < data.size(); ++i)
                arr->array_elems[i] = Value::from_int(static_cast<uint8_t>(data[i]));
            return Value::from_obj(arr);
        });
    vm.register_native("Ljava/io/ByteArrayOutputStream;", "size", "()I",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_int(a.empty() || !a[0].obj ? 0 : static_cast<int32_t>(a[0].obj->str_val.size()));
        });
    vm.register_native("Ljava/io/ByteArrayOutputStream;", "reset", "()V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->str_val.clear();
            return Value::null_val();
        });
    vm.register_native("Ljava/io/ByteArrayOutputStream;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string(a.empty() || !a[0].obj ? "" : a[0].obj->str_val));
        });
    vm.register_native("Ljava/io/ByteArrayOutputStream;", "flush", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
    vm.register_native("Ljava/io/ByteArrayOutputStream;", "close", "()V",
        [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });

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

    // Interface-level mutators: framework shims whose runtime class has no ArrayList natives land
    // here, and a stub add() leaves the list empty (later Iterator.next -> NoSuchElementException).
    auto iface_add_fn = [](DalvikVM&, const std::vector<Value>& a) {
        if (a.size() == 2 && a[0].obj) {
            a[0].obj->array_elems.push_back(a[1]);
            return Value::from_bool(true);
        }
        if (a.size() == 3 && a[0].obj) {
            size_t idx = std::min<size_t>(static_cast<size_t>(std::max(0, a[1].as_int())),
                                          a[0].obj->array_elems.size());
            a[0].obj->array_elems.insert(a[0].obj->array_elems.begin() + static_cast<ptrdiff_t>(idx), a[2]);
            return Value::null_val();
        }
        return Value::from_bool(false);
    };
    vm.register_native("Ljava/util/Collection;", "add", "(Ljava/lang/Object;)Z", iface_add_fn);
    vm.register_native("Ljava/util/List;", "add", "", iface_add_fn);
    vm.register_native("Ljava/util/Set;", "add", "(Ljava/lang/Object;)Z", iface_add_fn);
    vm.register_native("Ljava/util/List;", "get", "(I)Ljava/lang/Object;",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj) {
                int i = a[1].as_int();
                if (i >= 0 && static_cast<size_t>(i) < a[0].obj->array_elems.size())
                    return a[0].obj->array_elems[static_cast<size_t>(i)];
            }
            return Value::null_val();
        });
    auto iface_size_fn = [](DalvikVM&, const std::vector<Value>& a) {
        return Value::from_int((!a.empty() && a[0].obj) ? static_cast<int32_t>(a[0].obj->array_elems.size()) : 0);
    };
    vm.register_native("Ljava/util/List;", "size", "()I", iface_size_fn);
    vm.register_native("Ljava/util/Collection;", "size", "()I", iface_size_fn);
    vm.register_native("Ljava/util/List;", "isEmpty", "()Z",
        [](DalvikVM&, const std::vector<Value>& a) {
            return Value::from_bool(a.empty() || !a[0].obj || a[0].obj->array_elems.empty());
        });
    vm.register_native("Ljava/util/List;", "clear", "()V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) a[0].obj->array_elems.clear();
            return Value::null_val();
        });
    vm.register_native("Ljava/util/List;", "remove", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 2 || !a[0].obj) return Value::from_bool(false);
            auto& elems = a[0].obj->array_elems;
            if (a[1].kind == ValKind::Int) {
                int i = a[1].as_int();
                if (i >= 0 && static_cast<size_t>(i) < elems.size()) {
                    Value old = elems[static_cast<size_t>(i)];
                    elems.erase(elems.begin() + i);
                    return old;
                }
                return Value::null_val();
            }
            for (size_t i = 0; i < elems.size(); ++i) {
                bool match = elems[i].obj == a[1].obj;
                if (!match && elems[i].obj && a[1].obj) {
                    auto eq = v.invoke_method(elems[i].obj->class_desc, "equals", "(Ljava/lang/Object;)Z",
                                              {elems[i], a[1]}, true);
                    match = eq.as_int() != 0;
                }
                if (match) {
                    elems.erase(elems.begin() + static_cast<ptrdiff_t>(i));
                    return Value::from_bool(true);
                }
            }
            return Value::from_bool(false);
        });

    auto add_all_fn = [](DalvikVM& v, const std::vector<Value>& a) {
        if (a.size() >= 2 && a[0].obj && a[1].obj) {
            auto src_elems = extract_collection_elems(v, a[1]);
            for (const auto& e : src_elems) a[0].obj->array_elems.push_back(e);
            return Value::from_bool(!src_elems.empty());
        }
        return Value::from_bool(false);
    };
    vm.register_native("Ljava/util/ArrayList;", "addAll", "", add_all_fn);
    vm.register_native("Ljava/util/List;", "addAll", "", add_all_fn);
    vm.register_native("Ljava/util/Collection;", "addAll", "", add_all_fn);
    // Set.addAll must de-duplicate; framework Set classes are not in DEX, so the interface
    // lookup cannot find Collection.addAll — register the concrete classes explicitly.
    auto set_add_all_fn = [](DalvikVM& v, const std::vector<Value>& a) {
        if (a.size() < 2 || !a[0].obj) return Value::from_bool(false);
        bool changed = false;
        auto src_elems = extract_collection_elems(v, a[1]);
        for (const auto& e : src_elems) {
            bool dup = false;
            for (const auto& have : a[0].obj->array_elems) {
                if (have.kind != e.kind) continue;
                if (have.kind != ValKind::Object) { if (have.raw == e.raw) { dup = true; break; } continue; }
                if (have.obj == e.obj) { dup = true; break; }
                if (!have.obj || !e.obj) continue;
                auto eq = v.invoke_method(have.obj->class_desc, "equals", "(Ljava/lang/Object;)Z", {have, e}, true);
                if (eq.as_int() != 0) { dup = true; break; }
            }
            if (!dup) { a[0].obj->array_elems.push_back(e); changed = true; }
        }
        return Value::from_bool(changed);
    };
    vm.register_native("Ljava/util/HashSet;", "addAll", "", set_add_all_fn);
    vm.register_native("Ljava/util/LinkedHashSet;", "addAll", "", set_add_all_fn);
    vm.register_native("Ljava/util/Set;", "addAll", "", set_add_all_fn);
    vm.register_native("Ljava/util/TreeSet;", "addAll", "", set_add_all_fn);
    vm.register_native("Ljava/util/Collection;", "removeAll", "(Ljava/util/Collection;)Z",
        [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
    auto coll_size = [](DalvikVM&, const std::vector<Value>& a) {
        return Value::from_int((!a.empty() && a[0].obj) ? static_cast<int32_t>(a[0].obj->array_elems.size()) : 0);
    };
    auto coll_empty = [](DalvikVM&, const std::vector<Value>& a) {
        return Value::from_bool(a.empty() || !a[0].obj || a[0].obj->array_elems.empty());
    };
    auto coll_contains = [](DalvikVM& v, const std::vector<Value>& a) {
        if (a.size() < 2 || !a[0].obj) return Value::from_bool(false);
        for (const auto& e : a[0].obj->array_elems) {
            if (e.kind == a[1].kind) {
                if (e.kind != ValKind::Object && e.raw == a[1].raw) return Value::from_bool(true);
                if (e.obj == a[1].obj) return Value::from_bool(true);
                if (e.obj && a[1].obj && e.obj->class_desc == "Ljava/lang/String;" &&
                    a[1].obj->class_desc == "Ljava/lang/String;" && e.obj->str_val == a[1].obj->str_val)
                    return Value::from_bool(true);
                if (e.obj && a[1].obj) {
                    auto eq = v.invoke_method(e.obj->class_desc, "equals", "(Ljava/lang/Object;)Z", {e, a[1]}, true);
                    if (eq.as_int() != 0) return Value::from_bool(true);
                }
            }
        }
        return Value::from_bool(false);
    };
    vm.register_native("Ljava/util/Collection;", "size", "()I", coll_size);
    vm.register_native("Ljava/util/List;", "size", "()I", coll_size);
    vm.register_native("Ljava/util/Set;", "size", "()I", coll_size);
    vm.register_native("Ljava/util/HashSet;", "size", "()I", coll_size);
    vm.register_native("Ljava/util/Collection;", "isEmpty", "()Z", coll_empty);
    vm.register_native("Ljava/util/List;", "isEmpty", "()Z", coll_empty);
    vm.register_native("Ljava/util/Set;", "isEmpty", "()Z", coll_empty);
    vm.register_native("Ljava/util/HashSet;", "isEmpty", "()Z", coll_empty);
    vm.register_native("Ljava/util/ArrayList;", "contains", "(Ljava/lang/Object;)Z", coll_contains);
    vm.register_native("Ljava/util/List;", "contains", "(Ljava/lang/Object;)Z", coll_contains);
    vm.register_native("Ljava/util/Set;", "contains", "(Ljava/lang/Object;)Z", coll_contains);
    vm.register_native("Ljava/util/HashSet;", "contains", "(Ljava/lang/Object;)Z", coll_contains);
    vm.register_native("Ljava/util/Collection;", "contains", "(Ljava/lang/Object;)Z", coll_contains);
    vm.register_native("Ljava/util/HashSet;", "add", "(Ljava/lang/Object;)Z",
        [coll_contains](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && coll_contains(v, a).as_int() == 0) {
                a[0].obj->array_elems.push_back(a[1]);
                return Value::from_bool(true);
            }
            return Value::from_bool(false);
        });
    vm.register_native("Ljava/util/Arrays;", "copyOf", "",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.empty() || !a[0].obj) {
                return Value::from_obj(v.new_array("[Ljava/lang/Object;", 0));
            }
            int new_len = a.size() >= 2 ? std::max(0, a[1].as_int()) : 0;
            auto out = v.new_array(a[0].obj->class_desc, static_cast<size_t>(new_len));
            size_t copy_len = std::min<size_t>(static_cast<size_t>(new_len), a[0].obj->array_elems.size());
            for (size_t i = 0; i < copy_len; ++i) {
                out->array_elems[i] = a[0].obj->array_elems[i];
            }
            return Value::from_obj(out);
        });
    vm.register_native("Ljava/util/Arrays;", "copyOfRange", "([Ljava/lang/Object;II)[Ljava/lang/Object;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() < 3 || !a[0].obj) return Value::from_obj(v.new_array("[Ljava/lang/Object;", 0));
            int from = std::max(0, a[1].as_int());
            int to = std::max(from, a[2].as_int());
            auto out = v.new_array(a[0].obj->class_desc, static_cast<size_t>(to - from));
            for (int i = from; i < to && static_cast<size_t>(i) < a[0].obj->array_elems.size(); ++i)
                out->array_elems[i - from] = a[0].obj->array_elems[i];
            return Value::from_obj(out);
        });
    vm.register_native("Ljava/util/UUID;", "randomUUID", "()Ljava/util/UUID;",
        [](DalvikVM& v, const std::vector<Value>&) {
            static uint64_t seq = 1000;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "550e8400-e29b-41d4-a716-%012llx", static_cast<unsigned long long>(++seq));
            auto u = v.new_object("Ljava/util/UUID;");
            u->str_val = buf;
            return Value::from_obj(u);
        });
    vm.register_native("Ljava/util/UUID;", "toString", "()Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            return Value::from_obj(v.new_string((!a.empty() && a[0].obj) ? a[0].obj->str_val : "00000000-0000-0000-0000-000000000000"));
        });
    auto to_array_fn = [](DalvikVM& v, const std::vector<Value>& a) {
        if (a.empty() || !a[0].obj) return Value::from_obj(v.new_array("[Ljava/lang/Object;", 0));
        std::string arr_desc = (a.size() >= 2 && a[1].obj) ? a[1].obj->class_desc : "[Ljava/lang/Object;";
        auto out = v.new_array(arr_desc, a[0].obj->array_elems.size());
        out->array_elems = a[0].obj->array_elems;
        return Value::from_obj(out);
    };
    vm.register_native("Ljava/util/ArrayList;", "toArray", "", to_array_fn);
    vm.register_native("Ljava/util/List;", "toArray", "", to_array_fn);
    vm.register_native("Ljava/util/Set;", "toArray", "", to_array_fn);
    vm.register_native("Ljava/util/HashSet;", "toArray", "", to_array_fn);
    vm.register_native("Ljava/util/Collection;", "toArray", "", to_array_fn);
    vm.register_native("Ljava/lang/Integer;", "toHexString", "(I)Ljava/lang/String;",
        [](DalvikVM& v, const std::vector<Value>& a) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%x", a.empty() ? 0u : static_cast<uint32_t>(a[0].as_int()));
            return Value::from_obj(v.new_string(buf));
        });
    vm.register_native("Ljava/lang/Thread;", "getStackTrace", "()[Ljava/lang/StackTraceElement;",
        [](DalvikVM& v, const std::vector<Value>&) {
            return Value::from_obj(v.new_array("[Ljava/lang/StackTraceElement;", 0));
        });
    vm.register_native("Ljava/util/Collections;", "reverse", "(Ljava/util/List;)V",
        [](DalvikVM&, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) std::reverse(a[0].obj->array_elems.begin(), a[0].obj->array_elems.end());
            return Value::null_val();
        });
    vm.register_native("Ljava/util/Collections;", "sort", "(Ljava/util/List;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (!a.empty() && a[0].obj) {
                auto& elems = a[0].obj->array_elems;
                std::stable_sort(elems.begin(), elems.end(), [&](const Value& x, const Value& y) {
                    if (!x.obj || !y.obj) return !x.obj && y.obj;
                    if (x.obj->class_desc == "Ljava/lang/String;" && y.obj->class_desc == "Ljava/lang/String;") {
                        return x.obj->str_val < y.obj->str_val;
                    }
                    auto cmp = v.invoke_method(x.obj->class_desc, "compareTo", "(Ljava/lang/Object;)I", {x, y}, true);
                    if (v.has_exception()) { (void)v.take_exception(); return false; }
                    return cmp.as_int() < 0;
                });
            }
            return Value::null_val();
        });
    vm.register_native("Ljava/util/Collections;", "sort", "(Ljava/util/List;Ljava/util/Comparator;)V",
        [](DalvikVM& v, const std::vector<Value>& a) {
            if (a.size() >= 2 && a[0].obj && a[1].obj) {
                auto& elems = a[0].obj->array_elems;
                std::stable_sort(elems.begin(), elems.end(), [&](const Value& x, const Value& y) {
                    auto cmp = v.invoke_method(a[1].obj->class_desc, "compare", "(Ljava/lang/Object;Ljava/lang/Object;)I",
                                               {a[1], x, y}, true);
                    if (v.has_exception()) { (void)v.take_exception(); return false; }
                    return cmp.as_int() < 0;
                });
            }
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

    // ========================================================================
    // java.util.logging: apps (and their crash/log reporters) require a live Logger.
    // Host-side output goes through the ShvungUp logger, so JUL calls are silent no-ops.
    // ========================================================================
    {
        auto noop = [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); };
        vm.register_native("Ljava/util/logging/Logger;", "getLogger", "",
            [](DalvikVM& v, const std::vector<Value>& a) {
                auto lg = v.new_object("Ljava/util/logging/Logger;");
                if (a.size() >= 2 && a[1].obj) lg->str_val = v.get_string(a[1].obj);
                lg->set_field("__jul_parent", v.get_static_field("Ljava/util/logging/Logger;", "__root__"));
                return Value::from_obj(lg);
            });
        vm.register_native("Ljava/util/logging/Logger;", "getName", "()Ljava/lang/String;",
            [](DalvikVM& v, const std::vector<Value>& a) {
                return Value::from_obj(v.new_string(a.empty() || !a[0].obj ? "" : a[0].obj->str_val));
            });
        vm.register_native("Ljava/util/logging/Logger;", "getParent", "()Ljava/util/logging/Logger;",
            [](DalvikVM&, const std::vector<Value>& a) {
                return a.empty() || !a[0].obj ? Value::null_val() : a[0].obj->get_field("__jul_parent");
            });
        vm.register_native("Ljava/util/logging/Logger;", "setParent", "(Ljava/util/logging/Logger;)V",
            [](DalvikVM&, const std::vector<Value>& a) {
                if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("__jul_parent", a[1]);
                return Value::null_val();
            });
        vm.register_native("Ljava/util/logging/Logger;", "setUseParentHandlers", "(Z)V", noop);
        vm.register_native("Ljava/util/logging/Logger;", "getUseParentHandlers", "()Z",
            [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
        vm.register_native("Ljava/util/logging/Logger;", "setLevel", "(Ljava/util/logging/Level;)V",
            [](DalvikVM&, const std::vector<Value>& a) {
                if (a.size() >= 2 && a[0].obj) a[0].obj->set_field("__jul_level", a[1]);
                return Value::null_val();
            });
        vm.register_native("Ljava/util/logging/Logger;", "getLevel", "()Ljava/util/logging/Level;",
            [](DalvikVM&, const std::vector<Value>& a) {
                return a.empty() || !a[0].obj ? Value::null_val() : a[0].obj->get_field("__jul_level");
            });
        vm.register_native("Ljava/util/logging/Logger;", "addHandler", "(Ljava/util/logging/Handler;)V",
            [](DalvikVM&, const std::vector<Value>& a) {
                if (a.size() >= 2 && a[0].obj) a[0].obj->array_elems.push_back(a[1]);
                return Value::null_val();
            });
        vm.register_native("Ljava/util/logging/Logger;", "removeHandler", "(Ljava/util/logging/Handler;)V", noop);
        vm.register_native("Ljava/util/logging/Logger;", "isLoggable", "(Ljava/util/logging/Level;)Z",
            [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(false); });
        for (const char* m : {"log", "info", "warning", "severe", "fine", "finer", "finest", "config",
                              "entering", "exiting", "logp", "logrb", "throwing"}) {
            vm.register_native("Ljava/util/logging/Logger;", m, "", noop);
        }

        vm.register_native("Ljava/util/logging/Logger;", "getHandlers", "()[Ljava/util/logging/Handler;",
            [](DalvikVM& v, const std::vector<Value>& a) {
                auto arr = v.new_array("[Ljava/util/logging/Handler;", a.empty() || !a[0].obj ? 0 : a[0].obj->array_elems.size());
                if (!a.empty() && a[0].obj) arr->array_elems = a[0].obj->array_elems;
                return Value::from_obj(arr);
            });
        vm.register_native("Ljava/util/logging/Handler;", "setLevel", "(Ljava/util/logging/Level;)V", noop);
        vm.register_native("Ljava/util/logging/Handler;", "getLevel", "()Ljava/util/logging/Level;",
            [](DalvikVM&, const std::vector<Value>&) { return Value::null_val(); });
        vm.register_native("Ljava/util/logging/Handler;", "setFormatter", "(Ljava/util/logging/Formatter;)V", noop);
        vm.register_native("Ljava/util/logging/Handler;", "getFormatter", "()Ljava/util/logging/Formatter;",
            [](DalvikVM& v, const std::vector<Value>&) {
                return Value::from_obj(v.new_object("Ljava/util/logging/Formatter;"));
            });
        vm.register_native("Ljava/util/logging/Handler;", "close", "()V", noop);
        vm.register_native("Ljava/util/logging/Handler;", "flush", "()V", noop);

        auto log_manager = vm.new_object("Ljava/util/logging/LogManager;");
        vm.set_static_field("Ljava/util/logging/LogManager;", "__instance__", Value::from_obj(log_manager));
        vm.register_native("Ljava/util/logging/LogManager;", "getLogManager", "()Ljava/util/logging/LogManager;",
            [log_manager](DalvikVM&, const std::vector<Value>&) { return Value::from_obj(log_manager); });
        vm.register_native("Ljava/util/logging/LogManager;", "addLogger", "(Ljava/util/logging/Logger;)Z",
            [](DalvikVM&, const std::vector<Value>&) { return Value::from_bool(true); });
        vm.register_native("Ljava/util/logging/LogManager;", "getLogger", "(Ljava/lang/String;)Ljava/util/logging/Logger;",
            [](DalvikVM& v, const std::vector<Value>& a) {
                auto lg = v.new_object("Ljava/util/logging/Logger;");
                if (a.size() >= 2 && a[1].obj) lg->str_val = v.get_string(a[1].obj);
                return Value::from_obj(lg);
            });
        vm.register_native("Ljava/util/logging/LogManager;", "readConfiguration", "", noop);

        auto make_level = [](DalvikVM& v, const char* name, int32_t value) {
            auto lvl = v.new_object("Ljava/util/logging/Level;");
            lvl->str_val = name;
            lvl->set_field("name", Value::from_obj(v.new_string(name)));
            lvl->set_field("value", Value::from_int(value));
            return lvl;
        };
        for (auto [name, value] : {std::pair<const char*, int32_t>{"OFF", INT32_MAX}, {"SEVERE", 1000},
                                   {"WARNING", 900}, {"INFO", 800}, {"CONFIG", 700}, {"FINE", 500},
                                   {"FINER", 400}, {"FINEST", 300}, {"ALL", INT32_MIN}}) {
            vm.set_static_field("Ljava/util/logging/Level;", name, Value::from_obj(make_level(vm, name, value)));
        }
        vm.register_native("Ljava/util/logging/Level;", "getName", "()Ljava/lang/String;",
            [](DalvikVM& v, const std::vector<Value>& a) {
                return Value::from_obj(v.new_string(a.empty() || !a[0].obj ? "" : a[0].obj->str_val));
            });
        vm.register_native("Ljava/util/logging/Level;", "intValue", "()I",
            [](DalvikVM&, const std::vector<Value>& a) {
                return a.empty() || !a[0].obj ? Value::from_int(0) : a[0].obj->get_field("value");
            });
        vm.register_native("Ljava/util/logging/Level;", "parse", "(Ljava/lang/String;)Ljava/util/logging/Level;",
            [make_level](DalvikVM& v, const std::vector<Value>& a) {
                return Value::from_obj(make_level(v, "INFO", 800));
            });
        vm.set_static_field("Ljava/util/logging/Level;", "__ok__", Value::from_int(1));
    }
}

} // namespace og
