#pragma once

#include "opengesher/common.h"

namespace og {

// ============================================================================
// ZIP Reader (supports Store + Deflate via zlib)
// ============================================================================
struct ZipEntry {
    std::string name;
    uint16_t method = 0;
    uint32_t crc32 = 0;
    uint32_t compressed_size = 0;
    uint32_t uncompressed_size = 0;
    uint32_t local_header_offset = 0;
};

class ZipReader {
public:
    bool open(const std::string& path);
    bool open_memory(std::vector<uint8_t> data);

    bool has_entry(const std::string& name) const;
    std::vector<std::string> list_entries(const std::string& prefix = "") const;
    bool read_entry(const std::string& name, std::vector<uint8_t>& out) const;

private:
    bool parse_central_directory_from_file();
    bool parse_central_directory_from_memory();
    bool parse_cd_buffer(const uint8_t* cd, size_t cd_size, uint16_t total_entries);
    bool read_range(size_t offset, size_t len, std::vector<uint8_t>& out) const;

    std::string file_path_;
    size_t file_size_ = 0;
    std::vector<uint8_t> mem_data_; // Only populated if open_memory() is used
    std::unordered_map<std::string, ZipEntry> entries_;
};

// ============================================================================
// Android Binary XML (AXML) + Plain XML Fallback
// ============================================================================
struct ResValue {
    uint8_t type = 0;
    uint32_t data = 0;
    std::string str_value;

    // Android Res_value::TYPE_* constants
    static constexpr uint8_t TYPE_NULL              = 0x00;
    static constexpr uint8_t TYPE_REFERENCE         = 0x01;
    static constexpr uint8_t TYPE_ATTRIBUTE         = 0x02;
    static constexpr uint8_t TYPE_STRING            = 0x03;
    static constexpr uint8_t TYPE_FLOAT             = 0x04;
    static constexpr uint8_t TYPE_DIMENSION         = 0x05;
    static constexpr uint8_t TYPE_FRACTION          = 0x06;
    static constexpr uint8_t TYPE_INT_DEC           = 0x10;
    static constexpr uint8_t TYPE_INT_HEX           = 0x11;
    static constexpr uint8_t TYPE_INT_BOOLEAN       = 0x12;
    static constexpr uint8_t TYPE_INT_COLOR_ARGB8   = 0x1c;
    static constexpr uint8_t TYPE_INT_COLOR_RGB8    = 0x1d;
    static constexpr uint8_t TYPE_INT_COLOR_ARGB4   = 0x1e;
    static constexpr uint8_t TYPE_INT_COLOR_RGB4    = 0x1f;

    float as_float() const {
        float f = 0.0f;
        std::memcpy(&f, &data, sizeof(float));
        return f;
    }

    float as_dimension_px(float density = 1.0f, float scaled_density = 1.0f) const;
    uint32_t as_color_argb() const;
    std::string to_string() const;
};

struct XmlAttribute {
    std::string ns;
    std::string name;
    uint32_t res_id = 0;
    std::string raw_value;
    ResValue typed_value;
};

struct XmlNode {
    std::string ns;
    std::string tag;
    std::string text;
    std::vector<XmlAttribute> attributes;
    std::vector<std::shared_ptr<XmlNode>> children;

    const XmlAttribute* find_attr(const std::string& name) const {
        for (const auto& a : attributes) {
            if (a.name == name) return &a;
        }
        return nullptr;
    }

    std::string attr_string(const std::string& name, const std::string& def = "") const {
        if (auto* a = find_attr(name)) {
            if (!a->raw_value.empty()) return a->raw_value;
            if (!a->typed_value.str_value.empty()) return a->typed_value.str_value;
            return a->typed_value.to_string();
        }
        return def;
    }
};

// Shared string pool parser used by both AXML and ARSC
std::vector<std::string> parse_res_string_pool(const uint8_t* chunk, size_t chunk_size);

class AxmlParser {
public:
    static std::shared_ptr<XmlNode> parse(const std::vector<uint8_t>& data);
};

// ============================================================================
// Android Resource Table (resources.arsc)
// ============================================================================
struct ResourceEntry {
    uint32_t id = 0;
    std::string type_name;
    std::string key_name;
    ResValue value;
    bool is_complex = false;
    std::unordered_map<uint32_t, ResValue> bag_values;
};

class ArscParser {
public:
    bool parse(const std::vector<uint8_t>& data);

    const ResourceEntry* get_by_id(uint32_t res_id) const;
    const ResourceEntry* get_by_name(const std::string& type, const std::string& name) const;
    std::string resolve_string(uint32_t res_id, const std::string& fallback = "") const;
    uint32_t resolve_color(uint32_t res_id, uint32_t fallback = 0xFF000000) const;
    float resolve_dimension(uint32_t res_id, float density = 1.0f, float fallback = 0.0f) const;
    std::string resolve_drawable_path(uint32_t res_id) const;

    size_t entry_count() const { return by_id_.size(); }
    const std::string& package_name() const { return package_name_; }

private:
    std::string package_name_;
    std::unordered_map<uint32_t, ResourceEntry> by_id_;
    std::unordered_map<std::string, uint32_t> by_name_; // "type/name" -> id
};

// ============================================================================
// APK Package Representation
// ============================================================================
struct ActivityInfo {
    std::string name;
    std::string label;
    bool is_launcher = false;
    std::vector<std::string> actions;
    std::vector<std::string> categories;
};

struct ApkManifest {
    std::string package_name;
    std::string version_name;
    int32_t version_code = 1;
    int32_t min_sdk = 21;
    int32_t target_sdk = 33;
    std::string app_label;
    uint32_t app_label_res = 0;
    std::string app_icon_path;
    uint32_t app_icon_res = 0;
    std::string application_class;
    std::string launcher_activity;
    std::vector<ActivityInfo> activities;
    std::vector<std::string> permissions;
    std::vector<std::string> services;
    std::vector<std::string> receivers;
};

class ApkPackage {
public:
    bool load(const std::string& apk_path);

    const std::string& path() const { return path_; }
    const ZipReader& zip() const { return zip_; }
    const ApkManifest& manifest() const { return manifest_; }
    const ArscParser& resources() const { return resources_; }
    const std::shared_ptr<XmlNode>& manifest_xml() const { return manifest_xml_; }

    std::vector<std::string> dex_entries() const;
    std::vector<std::string> native_lib_entries(const std::string& abi = "") const;
    bool read_file(const std::string& internal_path, std::vector<uint8_t>& out) const;
    std::shared_ptr<XmlNode> load_xml_resource(const std::string& path) const;
    std::shared_ptr<XmlNode> load_layout(uint32_t layout_res_id) const;

    std::string resolve_attr_string(const XmlAttribute& attr) const;

private:
    void extract_manifest_info();
    std::string normalize_class_name(const std::string& raw) const;

    std::string path_;
    ZipReader zip_;
    ArscParser resources_;
    std::shared_ptr<XmlNode> manifest_xml_;
    ApkManifest manifest_;
};

} // namespace og
