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

    // 1..5: strings / types / protos / fields / methods are parsed lazily (see load_* below).
    // Only the id-table locations are recorded here, so a huge multi-DEX APK does not pay for
    // tables it never touches.
    string_ids_size_ = string_ids_size;
    string_ids_off_ = string_ids_off;
    type_ids_size_ = type_ids_size;
    type_ids_off_ = type_ids_off;
    proto_ids_size_ = proto_ids_size;
    proto_ids_off_ = proto_ids_off;
    field_ids_size_ = field_ids_size;
    field_ids_off_ = field_ids_off;
    method_ids_size_ = method_ids_size;
    method_ids_off_ = method_ids_off;
    string_slot_.assign(string_ids_size, -1);
    type_slot_.assign(type_ids_size, -1);
    proto_slot_.assign(proto_ids_size, -1);
    field_slot_.assign(field_ids_size, -1);
    method_slot_.assign(method_ids_size, -1);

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
        cls.annotations_off = read_u32(cp + 20);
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
                       " methods=" + std::to_string(method_ids_size_) +
                       " strings=" + std::to_string(string_ids_size_));
    return true;
}

const std::string& DexFile::class_signature(const DexClassDef& cls) const {
    if (cls.signature_loaded) return cls.signature;
    cls.signature_loaded = true;

    const uint8_t* base = raw_data_.data();
    const size_t sz = raw_data_.size();
    if (cls.annotations_off == 0 || cls.annotations_off + 16 > sz) return cls.signature;

    // Skip encoded_value payloads generically so unknown annotation elements do not desync us.
    std::function<void(const uint8_t*&, const uint8_t*)> skip_value;
    skip_value = [&](const uint8_t*& p, const uint8_t* end) {
        if (p >= end) return;
        uint8_t header = *p++;
        uint8_t vtype = header & 0x1Fu;
        uint8_t varg = header >> 5;
        switch (vtype) {
            case 0x00: case 0x1f: p = std::min(p + 1, end); break;
            case 0x02: case 0x03: case 0x04: case 0x06: case 0x10: case 0x11:
                p = std::min(p + varg + 1, end); break;
            case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0x1a: case 0x1b:
                read_uleb128(p, end); break;
            case 0x1c: {
                uint32_t n = read_uleb128(p, end);
                for (uint32_t i = 0; i < n; ++i) skip_value(p, end);
                break;
            }
            case 0x1d: {
                read_uleb128(p, end);
                uint32_t n = read_uleb128(p, end);
                for (uint32_t i = 0; i < n; ++i) {
                    read_uleb128(p, end);
                    skip_value(p, end);
                }
                break;
            }
            case 0x1e: break;
            default: break;
        }
    };

    uint32_t set_off = read_u32(base + cls.annotations_off); // class_annotations_off
    if (set_off == 0 || set_off + 4 > sz) return cls.signature;
    uint32_t count = read_u32(base + set_off);
    for (uint32_t i = 0; i < count && set_off + 8 + i * 4 <= sz; ++i) {
        uint32_t item_off = read_u32(base + set_off + 4 + i * 4);
        if (item_off == 0 || item_off + 2 > sz) continue;
        const uint8_t* p = base + item_off + 1; // skip visibility byte
        const uint8_t* end = base + sz;
        uint32_t type_idx = read_uleb128(p, end);
        if (type_at(type_idx) != "Ldalvik/annotation/Signature;") continue;
        uint32_t elems = read_uleb128(p, end);
        for (uint32_t e = 0; e < elems; ++e) {
            uint32_t name_idx = read_uleb128(p, end);
            bool is_value = string_at(name_idx) == "value";
            if (p >= end) break;
            uint8_t header = *p++;
            uint8_t vtype = header & 0x1Fu;
            uint8_t varg = header >> 5;
            if (vtype != 0x1C) { // VALUE_ARRAY
                const uint8_t* dummy_begin = base + (p - base);
                (void)dummy_begin;
                // Re-read this value from its header: step back and skip it.
                --p;
                skip_value(p, end);
                continue;
            }
            uint32_t arr_count = read_uleb128(p, end);
            for (uint32_t k = 0; k < arr_count && p < end; ++k) {
                uint8_t h = *p++;
                uint8_t t = h & 0x1Fu;
                uint8_t a = h >> 5;
                if (t == 0x17) { // VALUE_STRING
                    uint32_t idx = 0;
                    for (int b = 0; b <= static_cast<int>(a); ++b) {
                        if (p >= end) break;
                        idx |= static_cast<uint32_t>(*p++) << (8 * b);
                    }
                    // A signature is split into several strings (dex 64K chunking); the value is
                    // their concatenation, e.g. "LTypeToken<", "Ljava/util/List<", ">;>;".
                    if (is_value && idx < string_ids_size_) cls.signature += string_at(idx);
                } else {
                    --p;
                    skip_value(p, end);
                }
            }
        }
    }
    return cls.signature;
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

const std::string& DexFile::load_string(uint32_t idx) const {
    int32_t slot = string_slot_[idx];
    if (slot >= 0) return string_store_[static_cast<size_t>(slot)];
    std::string value;
    const uint8_t* base = raw_data_.data();
    const size_t sz = raw_data_.size();
    if (string_ids_off_ + (idx + 1) * 4 <= sz) {
        uint32_t data_off = read_u32(base + string_ids_off_ + idx * 4);
        if (data_off < sz) {
            const uint8_t* p = base + data_off;
            const uint8_t* end = base + sz;
            read_uleb128(p, end); // utf16_size
            const uint8_t* start = p;
            while (p < end && *p != 0) ++p;
            value.assign(reinterpret_cast<const char*>(start), p - start);
        }
    }
    string_store_.push_back(std::move(value));
    string_slot_[idx] = static_cast<int32_t>(string_store_.size() - 1);
    return string_store_.back();
}

const std::string& DexFile::load_type(uint32_t idx) const {
    int32_t slot = type_slot_[idx];
    if (slot >= 0) return type_store_[static_cast<size_t>(slot)];
    std::string desc;
    const size_t sz = raw_data_.size();
    if (type_ids_off_ + (idx + 1) * 4 <= sz) {
        desc = string_at(read_u32(raw_data_.data() + type_ids_off_ + idx * 4));
    }
    type_store_.push_back(std::move(desc));
    type_slot_[idx] = static_cast<int32_t>(type_store_.size() - 1);
    return type_store_.back();
}

const DexProtoId& DexFile::load_proto(uint32_t idx) const {
    int32_t slot = proto_slot_[idx];
    if (slot >= 0) return proto_store_[static_cast<size_t>(slot)];
    DexProtoId pr;
    const uint8_t* base = raw_data_.data();
    const size_t sz = raw_data_.size();
    if (proto_ids_off_ + (idx + 1) * 12 <= sz) {
        const uint8_t* pp = base + proto_ids_off_ + idx * 12;
        uint32_t shorty_idx = read_u32(pp + 0);
        uint32_t ret_idx    = read_u32(pp + 4);
        uint32_t params_off = read_u32(pp + 8);
        pr.shorty = string_at(shorty_idx);
        pr.return_type = type_at(ret_idx);
        std::string desc = "(";
        if (params_off != 0 && params_off + 4 <= sz) {
            uint32_t pcount = read_u32(base + params_off);
            for (uint32_t k = 0; k < pcount && params_off + 4 + std::size_t(k + 1) * 2 <= sz; ++k) {
                std::string pt = type_at(read_u16(base + params_off + 4 + k * 2));
                pr.params.push_back(pt);
                desc += pt;
            }
        }
        desc += ")";
        desc += pr.return_type;
        pr.descriptor = std::move(desc);
    }
    proto_store_.push_back(std::move(pr));
    proto_slot_[idx] = static_cast<int32_t>(proto_store_.size() - 1);
    return proto_store_.back();
}

const DexFieldId& DexFile::load_field(uint32_t idx) const {
    int32_t slot = field_slot_[idx];
    if (slot >= 0) return field_store_[static_cast<size_t>(slot)];
    DexFieldId f;
    const uint8_t* base = raw_data_.data();
    const size_t sz = raw_data_.size();
    if (field_ids_off_ + (idx + 1) * 8 <= sz) {
        const uint8_t* fp = base + field_ids_off_ + idx * 8;
        f.class_desc = type_at(read_u16(fp + 0));
        f.type_desc  = type_at(read_u16(fp + 2));
        f.name       = string_at(read_u32(fp + 4));
    }
    field_store_.push_back(std::move(f));
    field_slot_[idx] = static_cast<int32_t>(field_store_.size() - 1);
    return field_store_.back();
}

const DexMethodId& DexFile::load_method(uint32_t idx) const {
    int32_t slot = method_slot_[idx];
    if (slot >= 0) return method_store_[static_cast<size_t>(slot)];
    DexMethodId m;
    const uint8_t* base = raw_data_.data();
    const size_t sz = raw_data_.size();
    if (method_ids_off_ + (idx + 1) * 8 <= sz) {
        const uint8_t* mp = base + method_ids_off_ + idx * 8;
        m.class_desc = type_at(read_u16(mp + 0));
        m.proto_idx  = read_u16(mp + 2);
        m.name       = string_at(read_u32(mp + 4));
        m.proto_desc = proto_at(m.proto_idx).descriptor;
    }
    method_store_.push_back(std::move(m));
    method_slot_[idx] = static_cast<int32_t>(method_store_.size() - 1);
    return method_store_.back();
}

const std::string& DexFile::string_at(uint32_t idx) const {
    return idx < string_ids_size_ ? load_string(idx) : EMPTY_STR;
}
const std::string& DexFile::type_at(uint32_t idx) const {
    return idx < type_ids_size_ ? load_type(idx) : EMPTY_STR;
}
const DexProtoId& DexFile::proto_at(uint32_t idx) const {
    return idx < proto_ids_size_ ? load_proto(idx) : EMPTY_PROTO;
}
const DexFieldId& DexFile::field_at(uint32_t idx) const {
    return idx < field_ids_size_ ? load_field(idx) : EMPTY_FIELD;
}
const DexMethodId& DexFile::method_at(uint32_t idx) const {
    return idx < method_ids_size_ ? load_method(idx) : EMPTY_METHOD;
}

} // namespace og
