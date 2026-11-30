#include "opengesher/apk.h"
#include <cmath>

namespace og {

// ============================================================================
// ResValue helpers
// ============================================================================
float ResValue::as_dimension_px(float density, float scaled_density) const {
    if (type != TYPE_DIMENSION) return 0.0f;
    // Android complex float format:
    // bits 31..8: mantissa (signed 24-bit), bits 5..4: radix, bits 3..0: unit
    static constexpr float RADIX_MULTS[4] = {
        1.0f / (1 << 0),
        1.0f / (1 << 7),
        1.0f / (1 << 15),
        1.0f / (1 << 23)
    };
    int32_t mantissa = static_cast<int32_t>(data & 0xFFFFFF00u);
    uint32_t radix = (data >> 4) & 0x3u;
    uint32_t unit = data & 0xFu;
    float value = static_cast<float>(mantissa) * RADIX_MULTS[radix];
    switch (unit) {
        case 0: return value;                        // px
        case 1: return value * density;              // dp / dip
        case 2: return value * scaled_density;       // sp
        case 3: return value * density * (160.0f / 72.0f); // pt
        case 4: return value * density * 160.0f;     // in
        case 5: return value * density * (160.0f / 25.4f); // mm
        default: return value;
    }
}

uint32_t ResValue::as_color_argb() const {
    switch (type) {
        case TYPE_INT_COLOR_ARGB8:
            return data;
        case TYPE_INT_COLOR_RGB8:
            return 0xFF000000u | (data & 0x00FFFFFFu);
        case TYPE_INT_COLOR_ARGB4: {
            uint32_t a = ((data >> 12) & 0xF) * 0x11;
            uint32_t r = ((data >> 8) & 0xF) * 0x11;
            uint32_t g = ((data >> 4) & 0xF) * 0x11;
            uint32_t b = (data & 0xF) * 0x11;
            return (a << 24) | (r << 16) | (g << 8) | b;
        }
        case TYPE_INT_COLOR_RGB4: {
            uint32_t r = ((data >> 8) & 0xF) * 0x11;
            uint32_t g = ((data >> 4) & 0xF) * 0x11;
            uint32_t b = (data & 0xF) * 0x11;
            return 0xFF000000u | (r << 16) | (g << 8) | b;
        }
        default:
            return data;
    }
}

std::string ResValue::to_string() const {
    char buf[64];
    switch (type) {
        case TYPE_STRING: return str_value;
        case TYPE_REFERENCE:
            std::snprintf(buf, sizeof(buf), "@0x%08x", data);
            return buf;
        case TYPE_ATTRIBUTE:
            std::snprintf(buf, sizeof(buf), "?0x%08x", data);
            return buf;
        case TYPE_INT_DEC:
            return std::to_string(static_cast<int32_t>(data));
        case TYPE_INT_HEX:
            std::snprintf(buf, sizeof(buf), "0x%x", data);
            return buf;
        case TYPE_INT_BOOLEAN:
            return data != 0 ? "true" : "false";
        case TYPE_FLOAT:
            std::snprintf(buf, sizeof(buf), "%g", as_float());
            return buf;
        case TYPE_DIMENSION:
            std::snprintf(buf, sizeof(buf), "%.1fpx", as_dimension_px(1.0f, 1.0f));
            return buf;
        case TYPE_INT_COLOR_ARGB8:
        case TYPE_INT_COLOR_RGB8:
        case TYPE_INT_COLOR_ARGB4:
        case TYPE_INT_COLOR_RGB4:
            std::snprintf(buf, sizeof(buf), "#%08x", as_color_argb());
            return buf;
        default:
            return str_value;
    }
}

// ============================================================================
// Shared Android ResStringPool Parser (UTF-8 and UTF-16LE)
// ============================================================================
static uint32_t read_utf8_len(const uint8_t* p, size_t& adv) {
    if ((p[0] & 0x80) != 0) {
        adv = 2;
        return ((p[0] & 0x7Fu) << 8) | p[1];
    }
    adv = 1;
    return p[0];
}

static uint32_t read_utf16_len(const uint8_t* p, size_t& adv) {
    uint16_t first = read_u16(p);
    if ((first & 0x8000) != 0) {
        adv = 4;
        return ((first & 0x7FFFu) << 16) | read_u16(p + 2);
    }
    adv = 2;
    return first;
}

std::vector<std::string> parse_res_string_pool(const uint8_t* chunk, size_t chunk_size) {
    std::vector<std::string> out;
    if (chunk_size < 28) return out;

    uint32_t string_count = read_u32(chunk + 8);
    uint32_t flags        = read_u32(chunk + 16);
    uint32_t strings_start = read_u32(chunk + 20);
    bool is_utf8 = (flags & (1u << 8)) != 0;

    if (28 + static_cast<size_t>(string_count) * 4 > chunk_size) return out;
    out.reserve(string_count);

    for (uint32_t i = 0; i < string_count; ++i) {
        uint32_t str_off = read_u32(chunk + 28 + i * 4);
        size_t pos = static_cast<size_t>(strings_start) + str_off;
        if (pos >= chunk_size) {
            out.emplace_back();
            continue;
        }
        if (is_utf8) {
            size_t adv1 = 0, adv2 = 0;
            if (pos + 2 > chunk_size) { out.emplace_back(); continue; }
            read_utf8_len(chunk + pos, adv1); // char count
            pos += adv1;
            if (pos >= chunk_size) { out.emplace_back(); continue; }
            uint32_t byte_len = read_utf8_len(chunk + pos, adv2);
            pos += adv2;
            if (pos + byte_len > chunk_size) byte_len = static_cast<uint32_t>(chunk_size - pos);
            out.emplace_back(reinterpret_cast<const char*>(chunk + pos), byte_len);
        } else {
            size_t adv = 0;
            if (pos + 2 > chunk_size) { out.emplace_back(); continue; }
            uint32_t char_len = read_utf16_len(chunk + pos, adv);
            pos += adv;
            std::wstring ws;
            ws.reserve(char_len);
            for (uint32_t c = 0; c < char_len && pos + 2 <= chunk_size; ++c, pos += 2) {
                ws.push_back(static_cast<wchar_t>(read_u16(chunk + pos)));
            }
            out.push_back(wide_to_utf8(ws));
        }
    }
    return out;
}

// ============================================================================
// Plain-text XML fallback parser (handy for debug/uncompiled layouts)
// ============================================================================
static std::shared_ptr<XmlNode> parse_plain_xml(const std::string& xml) {
    size_t i = 0, n = xml.size();
    auto skip_ws = [&]() {
        while (i < n && (xml[i] == ' ' || xml[i] == '\t' || xml[i] == '\r' || xml[i] == '\n')) ++i;
    };
    std::vector<std::shared_ptr<XmlNode>> stack;
    std::shared_ptr<XmlNode> root;

    while (i < n) {
        skip_ws();
        if (i >= n) break;
        if (xml[i] != '<') {
            size_t start = i;
            while (i < n && xml[i] != '<') ++i;
            if (!stack.empty()) {
                stack.back()->text += xml.substr(start, i - start);
            }
            continue;
        }
        if (i + 1 < n && (xml[i + 1] == '?' || xml[i + 1] == '!')) {
            if (xml.compare(i, 4, "<!--") == 0) {
                auto end = xml.find("-->", i + 4);
                i = (end == std::string::npos) ? n : end + 3;
            } else {
                auto end = xml.find('>', i + 2);
                i = (end == std::string::npos) ? n : end + 1;
            }
            continue;
        }
        if (i + 1 < n && xml[i + 1] == '/') {
            auto end = xml.find('>', i + 2);
            i = (end == std::string::npos) ? n : end + 1;
            if (!stack.empty()) stack.pop_back();
            continue;
        }
        ++i; // skip '<'
        size_t tag_start = i;
        while (i < n && xml[i] != ' ' && xml[i] != '\t' && xml[i] != '\r' && xml[i] != '\n' && xml[i] != '>' && xml[i] != '/') ++i;
        auto node = std::make_shared<XmlNode>();
        node->tag = xml.substr(tag_start, i - tag_start);

        bool self_close = false;
        while (i < n) {
            skip_ws();
            if (i >= n) break;
            if (xml[i] == '/') {
                self_close = true;
                auto end = xml.find('>', i);
                i = (end == std::string::npos) ? n : end + 1;
                break;
            }
            if (xml[i] == '>') {
                ++i;
                break;
            }
            size_t ak_start = i;
            while (i < n && xml[i] != '=' && xml[i] != ' ' && xml[i] != '>') ++i;
            std::string full_name = xml.substr(ak_start, i - ak_start);
            skip_ws();
            if (i < n && xml[i] == '=') ++i;
            skip_ws();
            std::string val;
            if (i < n && (xml[i] == '"' || xml[i] == '\'')) {
                char q = xml[i++];
                size_t vs = i;
                while (i < n && xml[i] != q) ++i;
                val = xml.substr(vs, i - vs);
                if (i < n) ++i;
            }
            XmlAttribute attr;
            auto colon = full_name.find(':');
            if (colon != std::string::npos) {
                attr.ns = full_name.substr(0, colon);
                attr.name = full_name.substr(colon + 1);
            } else {
                attr.name = full_name;
            }
            attr.raw_value = val;
            attr.typed_value.type = ResValue::TYPE_STRING;
            attr.typed_value.str_value = val;
            node->attributes.push_back(std::move(attr));
        }

        if (!stack.empty()) {
            stack.back()->children.push_back(node);
        } else if (!root) {
            root = node;
        }
        if (!self_close) {
            stack.push_back(node);
        }
    }
    return root;
}

// ============================================================================
// AXML Binary Parser
// ============================================================================
std::shared_ptr<XmlNode> AxmlParser::parse(const std::vector<uint8_t>& data) {
    if (data.size() < 8) return nullptr;

    // Check if plain text XML
    if (data[0] == '<' || (data.size() >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)) {
        std::string txt(reinterpret_cast<const char*>(data.data()), data.size());
        return parse_plain_xml(txt);
    }

    uint16_t root_type = read_u16(data.data());
    uint16_t root_hdr  = read_u16(data.data() + 2);
    if (root_type != 0x0003u) { // RES_XML_TYPE
        OG_LOGW("AxmlParser", "Unexpected chunk type: " + std::to_string(root_type));
        return nullptr;
    }

    std::vector<std::string> strings;
    std::vector<uint32_t> res_map;
    std::vector<std::shared_ptr<XmlNode>> stack;
    std::shared_ptr<XmlNode> root;

    auto get_str = [&](int32_t idx) -> std::string {
        if (idx >= 0 && static_cast<size_t>(idx) < strings.size()) return strings[idx];
        return "";
    };

    size_t pos = root_hdr;
    while (pos + 8 <= data.size()) {
        uint16_t ctype = read_u16(data.data() + pos);
        uint16_t chdr  = read_u16(data.data() + pos + 2);
        uint32_t csize = read_u32(data.data() + pos + 4);
        if (csize < 8 || pos + csize > data.size()) break;

        const uint8_t* chunk = data.data() + pos;
        switch (ctype) {
            case 0x0001u: { // RES_STRING_POOL_TYPE
                strings = parse_res_string_pool(chunk, csize);
                break;
            }
            case 0x0180u: { // RES_XML_RESOURCE_MAP_TYPE
                size_t count = (csize - chdr) / 4;
                res_map.resize(count);
                for (size_t i = 0; i < count; ++i) {
                    res_map[i] = read_u32(chunk + chdr + i * 4);
                }
                break;
            }
            case 0x0102u: { // RES_XML_START_ELEMENT_TYPE
                if (static_cast<uint32_t>(chdr) + 20u > csize) break;
                int32_t ns_idx   = read_i32(chunk + chdr + 0);
                int32_t name_idx = read_i32(chunk + chdr + 4);
                uint16_t attr_start = read_u16(chunk + chdr + 8);
                uint16_t attr_size  = read_u16(chunk + chdr + 10);
                uint16_t attr_count = read_u16(chunk + chdr + 12);

                auto node = std::make_shared<XmlNode>();
                node->ns = get_str(ns_idx);
                node->tag = get_str(name_idx);

                size_t aoff = chdr + attr_start;
                for (uint16_t a = 0; a < attr_count && aoff + attr_size <= csize; ++a, aoff += attr_size) {
                    const uint8_t* ap = chunk + aoff;
                    int32_t a_ns   = read_i32(ap + 0);
                    int32_t a_name = read_i32(ap + 4);
                    int32_t a_raw  = read_i32(ap + 8);
                    uint8_t v_type = read_u8(ap + 15);
                    uint32_t v_data = read_u32(ap + 16);

                    XmlAttribute attr;
                    attr.ns = get_str(a_ns);
                    attr.name = get_str(a_name);
                    if (a_name >= 0 && static_cast<size_t>(a_name) < res_map.size()) {
                        attr.res_id = res_map[a_name];
                    }
                    attr.raw_value = get_str(a_raw);
                    attr.typed_value.type = v_type;
                    attr.typed_value.data = v_data;
                    if (v_type == ResValue::TYPE_STRING) {
                        attr.typed_value.str_value = get_str(static_cast<int32_t>(v_data));
                    }
                    node->attributes.push_back(std::move(attr));
                }

                if (!stack.empty()) {
                    stack.back()->children.push_back(node);
                } else if (!root) {
                    root = node;
                }
                stack.push_back(node);
                break;
            }
            case 0x0103u: { // RES_XML_END_ELEMENT_TYPE
                if (!stack.empty()) stack.pop_back();
                break;
            }
            case 0x0104u: { // RES_XML_CDATA_TYPE
                if (static_cast<uint32_t>(chdr) + 4u <= csize && !stack.empty()) {
                    int32_t data_idx = read_i32(chunk + chdr);
                    stack.back()->text += get_str(data_idx);
                }
                break;
            }
            default:
                break;
        }
        pos += csize;
    }
    return root;
}

} // namespace og
