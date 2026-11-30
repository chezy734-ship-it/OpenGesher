#pragma once

#include "opengesher/common.h"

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
    void ensure_class_members(const DexClassDef& cls) const;
    void ensure_method_code(const DexEncodedMethod& method) const;
    size_t string_count() const { return strings_.size(); }
    size_t method_count() const { return methods_.size(); }

private:
    static uint32_t read_uleb128(const uint8_t*& p, const uint8_t* end);
    static int32_t read_sleb128(const uint8_t*& p, const uint8_t* end);
    void parse_code_item(const uint8_t* base, size_t size, uint32_t offset, DexCodeItem& out) const;
    void parse_static_values(const uint8_t* base, size_t size, uint32_t offset, const DexClassDef& cls) const;

    std::vector<uint8_t> raw_data_; // Kept for lazy on-demand class/code parsing
    std::vector<std::string> strings_;
    std::vector<std::string> types_;
    std::vector<DexProtoId> protos_;
    std::vector<DexFieldId> fields_;
    std::vector<DexMethodId> methods_;
    std::vector<DexClassDef> classes_;
};

} // namespace og
