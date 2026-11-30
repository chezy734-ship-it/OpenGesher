#include "opengesher/dex.h"

namespace og {

static const std::string EMPTY_STR;
static const DexProtoId EMPTY_PROTO;
static const DexFieldId EMPTY_FIELD;
static const DexMethodId EMPTY_METHOD;

uint32_t DexFile::read_uleb128(const uint8_t*& p, const uint8_t* end) {
    uint32_t result = 0;
    int shift = 0;
    while (p < end && shift < 35) {
        uint8_t b = *p++;
        result |= static_cast<uint32_t>(b & 0x7Fu) << shift;
        if ((b & 0x80u) == 0) break;
        shift += 7;
    }
    return result;
}

int32_t DexFile::read_sleb128(const uint8_t*& p, const uint8_t* end) {
    int32_t result = 0;
    int shift = 0;
    uint8_t b = 0;
    while (p < end && shift < 35) {
        b = *p++;
        result |= static_cast<int32_t>(b & 0x7Fu) << shift;
        shift += 7;
        if ((b & 0x80u) == 0) break;
    }
    if (shift < 32 && (b & 0x40u)) {
        result |= -(1 << shift);
    }
    return result;
}

bool DexFile::parse(std::vector<uint8_t> data) {
    if (data.size() < 112) {
        OG_LOGE("DexFile", "DEX data too small");
        return false;
    }
    if (std::memcmp(data.data(), "dex\n", 4) != 0) {
        OG_LOGE("DexFile", "Invalid DEX magic");
        return false;
    }

    raw_data_ = std::move(data);
    const uint8_t* base = raw_data_.data();
    const size_t sz = raw_data_.size();

    uint32_t string_ids_size = read_u32(base + 56);
    uint32_t string_ids_off  = read_u32(base + 60);
    uint32_t type_ids_size   = read_u32(base + 64);
    uint32_t type_ids_off    = read_u32(base + 68);
    uint32_t proto_ids_size  = read_u32(base + 72);
    uint32_t proto_ids_off   = read_u32(base + 76);
    uint32_t field_ids_size  = read_u32(base + 80);
    uint32_t field_ids_off   = read_u32(base + 84);
    uint32_t method_ids_size = read_u32(base + 88);
    uint32_t method_ids_off  = read_u32(base + 92);
    uint32_t class_defs_size = read_u32(base + 96);
    uint32_t class_defs_off  = read_u32(base + 100);

    // 1. Strings
    strings_.resize(string_ids_size);
    for (uint32_t i = 0; i < string_ids_size; ++i) {
        if (string_ids_off + (i + 1) * 4 > sz) break;
        uint32_t data_off = read_u32(base + string_ids_off + i * 4);
        if (data_off >= sz) continue;
        const uint8_t* p = base + data_off;
        const uint8_t* end = base + sz;
        read_uleb128(p, end); // utf16_size
        const uint8_t* start = p;
        while (p < end && *p != 0) ++p;
        strings_[i].assign(reinterpret_cast<const char*>(start), p - start);
    }

    // 2. Types
    types_.resize(type_ids_size);
    for (uint32_t i = 0; i < type_ids_size; ++i) {
        if (type_ids_off + (i + 1) * 4 > sz) break;
        uint32_t desc_idx = read_u32(base + type_ids_off + i * 4);
        types_[i] = string_at(desc_idx);
    }

    // 3. Protos
    protos_.resize(proto_ids_size);
    for (uint32_t i = 0; i < proto_ids_size; ++i) {
        if (proto_ids_off + (i + 1) * 12 > sz) break;
        const uint8_t* pp = base + proto_ids_off + i * 12;
        uint32_t shorty_idx = read_u32(pp + 0);
        uint32_t ret_idx    = read_u32(pp + 4);
        uint32_t params_off = read_u32(pp + 8);
        DexProtoId pr;
        pr.shorty = string_at(shorty_idx);
        pr.return_type = type_at(ret_idx);
        std::string desc = "(";
        if (params_off != 0 && params_off + 4 <= sz) {
            uint32_t pcount = read_u32(base + params_off);
            for (uint32_t k = 0; k < pcount && params_off + 4 + (k + 1) * 2 <= sz; ++k) {
                uint16_t tidx = read_u16(base + params_off + 4 + k * 2);
                std::string pt = type_at(tidx);
                pr.params.push_back(pt);
                desc += pt;
            }
        }
        desc += ")";
        desc += pr.return_type;
        pr.descriptor = std::move(desc);
        protos_[i] = std::move(pr);
    }

    // 4. Fields
    fields_.resize(field_ids_size);
    for (uint32_t i = 0; i < field_ids_size; ++i) {
        if (field_ids_off + (i + 1) * 8 > sz) break;
        const uint8_t* fp = base + field_ids_off + i * 8;
        fields_[i].class_desc = type_at(read_u16(fp + 0));
        fields_[i].type_desc  = type_at(read_u16(fp + 2));
        fields_[i].name       = string_at(read_u32(fp + 4));
    }

    // 5. Methods
    methods_.resize(method_ids_size);
    for (uint32_t i = 0; i < method_ids_size; ++i) {
        if (method_ids_off + (i + 1) * 8 > sz) break;
        const uint8_t* mp = base + method_ids_off + i * 8;
        methods_[i].class_desc = type_at(read_u16(mp + 0));
        methods_[i].proto_idx  = read_u16(mp + 2);
        methods_[i].name       = string_at(read_u32(mp + 4));
        methods_[i].proto_desc = proto_at(methods_[i].proto_idx).descriptor;
    }

    // 6. Class definitions
    classes_.reserve(class_defs_size);
    for (uint32_t i = 0; i < class_defs_size; ++i) {
        if (class_defs_off + (i + 1) * 32 > sz) break;
        const uint8_t* cp = base + class_defs_off + i * 32;
        DexClassDef cls;
        cls.class_desc   = type_at(read_u32(cp + 0));
        cls.access_flags = read_u32(cp + 4);
        uint32_t super_idx = read_u32(cp + 8);
        cls.super_desc   = (super_idx == 0xFFFFFFFFu) ? "" : type_at(super_idx);
        uint32_t ifaces_off = read_u32(cp + 12);
        cls.class_data_off = read_u32(cp + 24);
        cls.static_vals_off = read_u32(cp + 28);

        if (ifaces_off != 0 && ifaces_off + 4 <= sz) {
            uint32_t icount = read_u32(base + ifaces_off);
            for (uint32_t k = 0; k < icount && ifaces_off + 4 + (k + 1) * 2 <= sz; ++k) {
                cls.interfaces.push_back(type_at(read_u16(base + ifaces_off + 4 + k * 2)));
            }
        }
        classes_.push_back(std::move(cls));
    }

    OG_LOGI("DexFile", "Indexed DEX (lazy): classes=" + std::to_string(classes_.size()) +
                       " methods=" + std::to_string(methods_.size()) +
                       " strings=" + std::to_string(strings_.size()));
    return true;
}

void DexFile::ensure_class_members(const DexClassDef& cls) const {
    if (cls.members_loaded) return;
    cls.members_loaded = true;
    const uint8_t* base = raw_data_.data();
    const size_t sz = raw_data_.size();

    if (cls.class_data_off != 0 && cls.class_data_off < sz) {
        const uint8_t* p = base + cls.class_data_off;
        const uint8_t* end = base + sz;
        uint32_t sf_cnt = read_uleb128(p, end);
        uint32_t if_cnt = read_uleb128(p, end);
        uint32_t dm_cnt = read_uleb128(p, end);
        uint32_t vm_cnt = read_uleb128(p, end);

        auto read_fields = [&](uint32_t cnt, std::vector<DexEncodedField>& out) {
            uint32_t fidx = 0;
            out.reserve(cnt);
            for (uint32_t k = 0; k < cnt && p < end; ++k) {
                fidx += read_uleb128(p, end);
                uint32_t flags = read_uleb128(p, end);
                DexEncodedField ef;
                ef.field_idx = fidx;
                ef.access_flags = flags;
                ef.name = field_at(fidx).name;
                ef.type_desc = field_at(fidx).type_desc;
                out.push_back(std::move(ef));
            }
        };
        auto read_methods = [&](uint32_t cnt, std::vector<DexEncodedMethod>& out) {
            uint32_t midx = 0;
            out.reserve(cnt);
            for (uint32_t k = 0; k < cnt && p < end; ++k) {
                midx += read_uleb128(p, end);
                uint32_t flags = read_uleb128(p, end);
                uint32_t code_off = read_uleb128(p, end);
                DexEncodedMethod em;
                em.method_idx = midx;
                em.access_flags = flags;
                em.name = method_at(midx).name;
                em.proto_desc = method_at(midx).proto_desc;
                em.code_off = code_off;
                em.has_code = (code_off != 0);
                out.push_back(std::move(em));
            }
        };

        read_fields(sf_cnt, cls.static_fields);
        read_fields(if_cnt, cls.instance_fields);
        read_methods(dm_cnt, cls.direct_methods);
        read_methods(vm_cnt, cls.virtual_methods);
    }

    if (cls.static_vals_off != 0 && cls.static_vals_off < sz) {
        parse_static_values(base, sz, cls.static_vals_off, cls);
    }
}

void DexFile::ensure_method_code(const DexEncodedMethod& method) const {
    if (method.code_loaded || !method.has_code) return;
    method.code_loaded = true;
    parse_code_item(raw_data_.data(), raw_data_.size(), method.code_off, method.code);
}

void DexFile::parse_code_item(const uint8_t* base, size_t size, uint32_t offset, DexCodeItem& out) const {
    if (offset + 16 > size) return;
    const uint8_t* cp = base + offset;
    out.registers_size = read_u16(cp + 0);
    out.ins_size       = read_u16(cp + 2);
    out.outs_size      = read_u16(cp + 4);
    uint16_t tries_sz  = read_u16(cp + 6);
    uint32_t insns_sz  = read_u32(cp + 12);

    size_t insns_off = offset + 16;
    if (insns_off + static_cast<size_t>(insns_sz) * 2 > size) return;
    out.insns.resize(insns_sz);
    for (uint32_t i = 0; i < insns_sz; ++i) {
        out.insns[i] = read_u16(base + insns_off + i * 2);
    }

    if (tries_sz > 0) {
        size_t tries_off = insns_off + static_cast<size_t>(insns_sz) * 2;
        if (insns_sz & 1) tries_off += 2; // 4-byte alignment padding
        size_t handlers_base = tries_off + static_cast<size_t>(tries_sz) * 8;
        if (handlers_base < size) {
            for (uint16_t t = 0; t < tries_sz; ++t) {
                const uint8_t* tp = base + tries_off + t * 8;
                DexTryBlock tb;
                tb.start_addr = read_u32(tp + 0);
                tb.insn_count = read_u16(tp + 4);
                uint16_t h_off = read_u16(tp + 6);
                if (handlers_base + h_off < size) {
                    const uint8_t* hp = base + handlers_base + h_off;
                    const uint8_t* end = base + size;
                    int32_t hcount = read_sleb128(hp, end);
                    int32_t abs_cnt = hcount < 0 ? -hcount : hcount;
                    for (int32_t k = 0; k < abs_cnt && hp < end; ++k) {
                        uint32_t tidx = read_uleb128(hp, end);
                        uint32_t addr = read_uleb128(hp, end);
                        tb.handlers.push_back({type_at(tidx), addr});
                    }
                    if (hcount <= 0 && hp < end) {
                        uint32_t catch_all = read_uleb128(hp, end);
                        tb.handlers.push_back({"", catch_all});
                    }
                }
                out.tries.push_back(std::move(tb));
            }
        }
    }
}

void DexFile::parse_static_values(const uint8_t* base, size_t size, uint32_t offset, const DexClassDef& cls) const {
    const uint8_t* p = base + offset;
    const uint8_t* end = base + size;
    uint32_t count = read_uleb128(p, end);
    auto read_signed = [&](int bytes) -> int64_t {
        uint64_t v = 0;
        for (int i = 0; i < bytes && p < end; ++i) v |= static_cast<uint64_t>(*p++) << (8 * i);
        int shift = (8 - bytes) * 8;
        return static_cast<int64_t>(v << shift) >> shift;
    };
    auto read_unsigned = [&](int bytes) -> uint64_t {
        uint64_t v = 0;
        for (int i = 0; i < bytes && p < end; ++i) v |= static_cast<uint64_t>(*p++) << (8 * i);
        return v;
    };

    for (uint32_t i = 0; i < count && p < end; ++i) {
        uint8_t header = *p++;
        uint8_t vtype = header & 0x1Fu;
        int varg = (header >> 5) & 0x07;
        switch (vtype) {
            case 0x00: cls.static_initial_values.push_back(read_signed(1)); break; // BYTE
            case 0x02: cls.static_initial_values.push_back(read_signed(varg + 1)); break; // SHORT
            case 0x03: cls.static_initial_values.push_back(static_cast<int64_t>(read_unsigned(varg + 1))); break; // CHAR
            case 0x04: cls.static_initial_values.push_back(read_signed(varg + 1)); break; // INT
            case 0x06: cls.static_initial_values.push_back(read_signed(varg + 1)); break; // LONG
            case 0x10: { // FLOAT
                uint32_t raw = static_cast<uint32_t>(read_unsigned(varg + 1)) << ((3 - varg) * 8);
                float f = 0.0f; std::memcpy(&f, &raw, 4);
                cls.static_initial_values.push_back(static_cast<double>(f));
                break;
            }
            case 0x11: { // DOUBLE
                uint64_t raw = read_unsigned(varg + 1) << ((7 - varg) * 8);
                double d = 0.0; std::memcpy(&d, &raw, 8);
                cls.static_initial_values.push_back(d);
                break;
            }
            case 0x17: { // STRING
                uint32_t sidx = static_cast<uint32_t>(read_unsigned(varg + 1));
                cls.static_initial_values.push_back(string_at(sidx));
                break;
            }
            case 0x1e: cls.static_initial_values.push_back(std::monostate{}); break; // NULL
            case 0x1f: cls.static_initial_values.push_back(static_cast<int64_t>(varg != 0 ? 1 : 0)); break; // BOOL
            default:
                // Skip remaining unsupported encoded value bytes safely
                cls.static_initial_values.push_back(std::monostate{});
                return;
        }
    }
}

const std::string& DexFile::string_at(uint32_t idx) const {
    return idx < strings_.size() ? strings_[idx] : EMPTY_STR;
}
const std::string& DexFile::type_at(uint32_t idx) const {
    return idx < types_.size() ? types_[idx] : EMPTY_STR;
}
const DexProtoId& DexFile::proto_at(uint32_t idx) const {
    return idx < protos_.size() ? protos_[idx] : EMPTY_PROTO;
}
const DexFieldId& DexFile::field_at(uint32_t idx) const {
    return idx < fields_.size() ? fields_[idx] : EMPTY_FIELD;
}
const DexMethodId& DexFile::method_at(uint32_t idx) const {
    return idx < methods_.size() ? methods_[idx] : EMPTY_METHOD;
}

} // namespace og
