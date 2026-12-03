#pragma once

#include "opengesher/common.h"

#include <deque>

namespace og {

// Access flags (DEX specification)
constexpr uint32_t ACC_PUBLIC       = 0x0001;
constexpr uint32_t ACC_PRIVATE      = 0x0002;
constexpr uint32_t ACC_PROTECTED    = 0x0004;
constexpr uint32_t ACC_STATIC       = 0x0008;
constexpr uint32_t ACC_FINAL        = 0x0010;
constexpr uint32_t ACC_SYNCHRONIZED = 0x0020;
constexpr uint32_t ACC_NATIVE       = 0x0100;
constexpr uint32_t ACC_INTERFACE    = 0x0200;
constexpr uint32_t ACC_ABSTRACT     = 0x0400;
constexpr uint32_t ACC_CONSTRUCTOR  = 0x10000;

struct DexProtoId {
    std::string shorty;
    std::string return_type;
    std::vector<std::string> params;
    std::string descriptor; // "(II)V"
};

struct DexFieldId {
    std::string class_desc;
    std::string type_desc;
    std::string name;
};

struct DexMethodId {
    std::string class_desc;
    std::string name;
    uint32_t proto_idx = 0;
    std::string proto_desc;
};

struct DexCatchHandler {
    std::string type_desc; // empty string => catch-all
    uint32_t addr = 0;
};

struct DexTryBlock {
    uint32_t start_addr = 0;
    uint32_t insn_count = 0;
    std::vector<DexCatchHandler> handlers;
};

struct DexCodeItem {
    uint16_t registers_size = 0;
    uint16_t ins_size = 0;
    uint16_t outs_size = 0;
    std::vector<uint16_t> insns;
    std::vector<DexTryBlock> tries;
};

struct DexEncodedField {
    uint32_t field_idx = 0;
    uint32_t access_flags = 0;
    std::string name;
    std::string type_desc;
};

struct DexEncodedMethod {
    uint32_t method_idx = 0;
    uint32_t access_flags = 0;
    std::string name;
    std::string proto_desc;
    uint32_t code_off = 0; // Lazy on-demand code_item parsing for low-end PCs!
    bool has_code = false;
    mutable bool code_loaded = false;
    mutable DexCodeItem code;
};

struct DexClassDef {
    std::string class_desc;
    std::string super_desc;
    uint32_t access_flags = 0;
    uint32_t class_data_off = 0;
    uint32_t static_vals_off = 0;
    uint32_t annotations_off = 0;
    // Generic signature ("Lbase/Foo<Ljava/lang/String;>;"), read from the
    // dalvik.annotation.Signature system annotation on first reflection use.
    mutable bool signature_loaded = false;
    mutable std::string signature;
    mutable bool members_loaded = false;
    std::vector<std::string> interfaces;
    mutable std::vector<DexEncodedField> static_fields;
    mutable std::vector<DexEncodedField> instance_fields;
    mutable std::vector<DexEncodedMethod> direct_methods;
    mutable std::vector<DexEncodedMethod> virtual_methods;
    mutable std::vector<std::variant<std::monostate, int64_t, double, std::string>> static_initial_values;
};

class DexFile {
public:
    bool parse(std::vector<uint8_t> data);

    const std::string& string_at(uint32_t idx) const;
    const std::string& type_at(uint32_t idx) const;
    const DexProtoId& proto_at(uint32_t idx) const;
    const DexFieldId& field_at(uint32_t idx) const;
    const DexMethodId& method_at(uint32_t idx) const;

    const std::vector<DexClassDef>& classes() const { return classes_; }
    // Generic signature of a class, or "" when the dex has none (R8 may strip it).
    const std::string& class_signature(const DexClassDef& cls) const;
    void ensure_class_members(const DexClassDef& cls) const;
    void ensure_method_code(const DexEncodedMethod& method) const;
    size_t string_count() const { return string_ids_size_; }
    size_t method_count() const { return method_ids_size_; }

private:
    static uint32_t read_uleb128(const uint8_t*& p, const uint8_t* end);
    static int32_t read_sleb128(const uint8_t*& p, const uint8_t* end);
    void parse_code_item(const uint8_t* base, size_t size, uint32_t offset, DexCodeItem& out) const;
    void parse_static_values(const uint8_t* base, size_t size, uint32_t offset, const DexClassDef& cls) const;

    // Auxiliary tables are parsed on demand: a 9-DEX app carries ~380k method ids, and only a
    // small fraction is ever touched. Lazy parse keeps startup and RAM low on weak PCs.
    const std::string& load_string(uint32_t idx) const;
    const std::string& load_type(uint32_t idx) const;
    const DexProtoId& load_proto(uint32_t idx) const;
    const DexFieldId& load_field(uint32_t idx) const;
    const DexMethodId& load_method(uint32_t idx) const;

    std::vector<uint8_t> raw_data_; // Kept for lazy on-demand class/code parsing
    uint32_t string_ids_size_ = 0;
    uint32_t string_ids_off_ = 0;
    uint32_t type_ids_size_ = 0;
    uint32_t type_ids_off_ = 0;
    uint32_t proto_ids_size_ = 0;
    uint32_t proto_ids_off_ = 0;
    uint32_t field_ids_size_ = 0;
    uint32_t field_ids_off_ = 0;
    uint32_t method_ids_size_ = 0;
    uint32_t method_ids_off_ = 0;
    // idx -> slot in the lazy store (-1 = not parsed yet). A flat int32 table keeps the
    // interpreter's iget/invoke path to a single indexed load, and the deque keeps parsed
    // entries stable for the `const T&` accessors.
    mutable std::vector<int32_t> string_slot_;
    mutable std::vector<int32_t> type_slot_;
    mutable std::vector<int32_t> proto_slot_;
    mutable std::vector<int32_t> field_slot_;
    mutable std::vector<int32_t> method_slot_;
    mutable std::deque<std::string> string_store_;
    mutable std::deque<std::string> type_store_;
    mutable std::deque<DexProtoId> proto_store_;
    mutable std::deque<DexFieldId> field_store_;
    mutable std::deque<DexMethodId> method_store_;
    std::vector<DexClassDef> classes_;
};

} // namespace og
