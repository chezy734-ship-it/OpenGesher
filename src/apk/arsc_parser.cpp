#include "opengesher/apk.h"

namespace og {

bool ArscParser::parse(const std::vector<uint8_t>& data) {
    by_id_.clear();
    by_name_.clear();
    package_name_.clear();

    if (data.size() < 12) return false;
    uint16_t type = read_u16(data.data());
    uint16_t hdr  = read_u16(data.data() + 2);
    if (type != 0x0002u) { // RES_TABLE_TYPE
        OG_LOGW("ArscParser", "Invalid resources.arsc root chunk type");
        return false;
    }

    std::vector<std::string> global_strings;
    size_t pos = hdr;

    while (pos + 8 <= data.size()) {
        uint16_t ctype = read_u16(data.data() + pos);
        uint16_t chdr  = read_u16(data.data() + pos + 2);
        uint32_t csize = read_u32(data.data() + pos + 4);
        if (csize < 8 || pos + csize > data.size()) break;

        const uint8_t* chunk = data.data() + pos;
        if (ctype == 0x0001u) { // RES_STRING_POOL_TYPE
            global_strings = parse_res_string_pool(chunk, csize);
        } else if (ctype == 0x0200u) { // RES_TABLE_PACKAGE_TYPE
            if (chdr < 284 || chdr > csize) { pos += csize; continue; }
            uint32_t pkg_id = read_u32(chunk + 8);
            std::wstring wname;
            for (int i = 0; i < 128; ++i) {
                uint16_t ch = read_u16(chunk + 12 + i * 2);
                if (ch == 0) break;
                wname.push_back(static_cast<wchar_t>(ch));
            }
            if (package_name_.empty()) package_name_ = wide_to_utf8(wname);

            uint32_t type_strings_off = read_u32(chunk + 268);
            uint32_t key_strings_off  = read_u32(chunk + 276);

            std::vector<std::string> type_strings;
            std::vector<std::string> key_strings;
            if (type_strings_off > 0 && type_strings_off + 8 <= csize) {
                uint32_t ts_size = read_u32(chunk + type_strings_off + 4);
                if (type_strings_off + ts_size <= csize) {
                    type_strings = parse_res_string_pool(chunk + type_strings_off, ts_size);
                }
            }
            if (key_strings_off > 0 && key_strings_off + 8 <= csize) {
                uint32_t ks_size = read_u32(chunk + key_strings_off + 4);
                if (key_strings_off + ks_size <= csize) {
                    key_strings = parse_res_string_pool(chunk + key_strings_off, ks_size);
                }
            }

            // Walk child chunks inside package
            size_t ppos = chdr;
            while (ppos + 8 <= csize) {
                uint16_t ptype = read_u16(chunk + ppos);
                uint16_t phdr  = read_u16(chunk + ppos + 2);
                uint32_t psize = read_u32(chunk + ppos + 4);
                if (psize < 8 || ppos + psize > csize) break;

                if (ptype == 0x0201u && static_cast<uint32_t>(phdr) + 4u <= psize) { // RES_TABLE_TYPE_TYPE
                    const uint8_t* tc = chunk + ppos;
                    uint8_t type_id = read_u8(tc + 8);
                    uint8_t flags   = read_u8(tc + 9);
                    uint32_t entry_count   = read_u32(tc + 12);
                    uint32_t entries_start = read_u32(tc + 16);
                    bool is_sparse = (flags & 0x01u) != 0;

                    std::string tname = (type_id >= 1 && type_id <= type_strings.size())
                                            ? type_strings[type_id - 1]
                                            : ("type" + std::to_string(type_id));

                    for (uint32_t i = 0; i < entry_count; ++i) {
                        uint32_t entry_index = i;
                        uint32_t entry_rel_off = 0;
                        if (is_sparse) {
                            if (phdr + (i + 1) * 4 > psize) break;
                            entry_index = read_u16(tc + phdr + i * 4);
                            entry_rel_off = static_cast<uint32_t>(read_u16(tc + phdr + i * 4 + 2)) * 4u;
                        } else {
                            if (phdr + (i + 1) * 4 > psize) break;
                            entry_rel_off = read_u32(tc + phdr + i * 4);
                            if (entry_rel_off == 0xFFFFFFFFu) continue;
                        }

                        size_t epos = static_cast<size_t>(entries_start) + entry_rel_off;
                        if (epos + 8 > psize) continue;

                        uint16_t esize  = read_u16(tc + epos);
                        uint16_t eflags = read_u16(tc + epos + 2);
                        uint32_t key_idx = read_u32(tc + epos + 4);

                        uint32_t res_id = ((pkg_id & 0xFFu) << 24) |
                                          ((static_cast<uint32_t>(type_id) & 0xFFu) << 16) |
                                          (entry_index & 0xFFFFu);

                        ResourceEntry entry;
                        entry.id = res_id;
                        entry.type_name = tname;
                        if (key_idx < key_strings.size()) entry.key_name = key_strings[key_idx];
                        entry.is_complex = (eflags & 0x0001u) != 0;

                        if (!entry.is_complex) {
                            if (epos + esize + 8 <= psize) {
                                const uint8_t* vp = tc + epos + esize;
                                entry.value.type = read_u8(vp + 3);
                                entry.value.data = read_u32(vp + 4);
                                if (entry.value.type == ResValue::TYPE_STRING &&
                                    entry.value.data < global_strings.size()) {
                                    entry.value.str_value = global_strings[entry.value.data];
                                }
                            }
                        } else {
                            if (epos + 16 <= psize) {
                                uint32_t bag_count = read_u32(tc + epos + 12);
                                size_t bpos = epos + 16;
                                for (uint32_t b = 0; b < bag_count && bpos + 12 <= psize; ++b, bpos += 12) {
                                    uint32_t bname = read_u32(tc + bpos);
                                    ResValue bv;
                                    bv.type = read_u8(tc + bpos + 7);
                                    bv.data = read_u32(tc + bpos + 8);
                                    if (bv.type == ResValue::TYPE_STRING && bv.data < global_strings.size()) {
                                        bv.str_value = global_strings[bv.data];
                                    }
                                    entry.bag_values[bname] = std::move(bv);
                                }
                            }
                        }

                        // Keep default / first non-empty config or prefer better density/locale
                        auto existing = by_id_.find(res_id);
                        if (existing == by_id_.end() ||
                            (existing->second.value.str_value.empty() && !entry.value.str_value.empty())) {
                            by_name_[entry.type_name + "/" + entry.key_name] = res_id;
                            by_id_[res_id] = std::move(entry);
                        }
                    }
                }
                ppos += psize;
            }
        }
        pos += csize;
    }

    OG_LOGI("ArscParser", "Parsed resources.arsc package=" + package_name_ +
                          " entries=" + std::to_string(by_id_.size()));
    return true;
}

const ResourceEntry* ArscParser::get_by_id(uint32_t res_id) const {
    auto it = by_id_.find(res_id);
    return it != by_id_.end() ? &it->second : nullptr;
}

const ResourceEntry* ArscParser::get_by_name(const std::string& type, const std::string& name) const {
    auto it = by_name_.find(type + "/" + name);
    if (it == by_name_.end()) return nullptr;
    return get_by_id(it->second);
}

std::string ArscParser::resolve_string(uint32_t res_id, const std::string& fallback) const {
    for (int depth = 0; depth < 8; ++depth) {
        auto* e = get_by_id(res_id);
        if (!e) return fallback;
        if (e->value.type == ResValue::TYPE_REFERENCE) {
            res_id = e->value.data;
            continue;
        }
        if (e->value.type == ResValue::TYPE_STRING) return e->value.str_value;
        return e->value.to_string();
    }
    return fallback;
}

uint32_t ArscParser::resolve_color(uint32_t res_id, uint32_t fallback) const {
    for (int depth = 0; depth < 8; ++depth) {
        auto* e = get_by_id(res_id);
        if (!e) return fallback;
        if (e->value.type == ResValue::TYPE_REFERENCE) {
            res_id = e->value.data;
            continue;
        }
        if (e->value.type >= ResValue::TYPE_INT_COLOR_ARGB8 &&
            e->value.type <= ResValue::TYPE_INT_COLOR_RGB4) {
            return e->value.as_color_argb();
        }
        return fallback;
    }
    return fallback;
}

float ArscParser::resolve_dimension(uint32_t res_id, float density, float fallback) const {
    auto* e = get_by_id(res_id);
    if (!e || e->value.type != ResValue::TYPE_DIMENSION) return fallback;
    return e->value.as_dimension_px(density, density);
}

std::string ArscParser::resolve_drawable_path(uint32_t res_id) const {
    return resolve_string(res_id, "");
}

} // namespace og
