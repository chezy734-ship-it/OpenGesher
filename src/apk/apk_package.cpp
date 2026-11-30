#include "opengesher/apk.h"

namespace og {

bool ApkPackage::load(const std::string& apk_path) {
    path_ = apk_path;
    if (!zip_.open(apk_path)) {
        OG_LOGE("ApkPackage", "Cannot open APK archive: " + apk_path);
        return false;
    }

    // 1. Parse resources.arsc if present
    std::vector<uint8_t> arsc_bytes;
    if (zip_.read_entry("resources.arsc", arsc_bytes)) {
        resources_.parse(arsc_bytes);
    }

    // 2. Parse AndroidManifest.xml
    std::vector<uint8_t> manifest_bytes;
    if (!zip_.read_entry("AndroidManifest.xml", manifest_bytes)) {
        OG_LOGE("ApkPackage", "APK missing AndroidManifest.xml");
        return false;
    }
    manifest_xml_ = AxmlParser::parse(manifest_bytes);
    if (!manifest_xml_) {
        OG_LOGE("ApkPackage", "Failed to parse AndroidManifest.xml");
        return false;
    }

    extract_manifest_info();
    OG_LOGI("ApkPackage", "Loaded APK: " + manifest_.package_name +
                          " (" + manifest_.app_label + ") launcher=" + manifest_.launcher_activity);
    return true;
}

std::string ApkPackage::normalize_class_name(const std::string& raw) const {
    if (raw.empty()) return raw;
    if (raw[0] == '.') return manifest_.package_name + raw;
    if (raw.find('.') == std::string::npos && !manifest_.package_name.empty()) {
        return manifest_.package_name + "." + raw;
    }
    return raw;
}

std::string ApkPackage::resolve_attr_string(const XmlAttribute& attr) const {
    if (attr.typed_value.type == ResValue::TYPE_REFERENCE) {
        return resources_.resolve_string(attr.typed_value.data, attr.raw_value);
    }
    if (!attr.typed_value.str_value.empty()) return attr.typed_value.str_value;
    if (!attr.raw_value.empty()) return attr.raw_value;
    return attr.typed_value.to_string();
}

void ApkPackage::extract_manifest_info() {
    manifest_ = ApkManifest{};
    if (!manifest_xml_) return;

    manifest_.package_name = manifest_xml_->attr_string("package");
    manifest_.version_name = manifest_xml_->attr_string("versionName", "1.0");
    if (auto* vc = manifest_xml_->find_attr("versionCode")) {
        if (vc->typed_value.type == ResValue::TYPE_INT_DEC) {
            manifest_.version_code = static_cast<int32_t>(vc->typed_value.data);
        }
    }

    for (const auto& child : manifest_xml_->children) {
        if (child->tag == "uses-sdk") {
            if (auto* ms = child->find_attr("minSdkVersion")) {
                manifest_.min_sdk = static_cast<int32_t>(ms->typed_value.data);
            }
            if (auto* ts = child->find_attr("targetSdkVersion")) {
                manifest_.target_sdk = static_cast<int32_t>(ts->typed_value.data);
            }
        } else if (child->tag == "uses-permission") {
            manifest_.permissions.push_back(child->attr_string("name"));
        } else if (child->tag == "application") {
            if (auto* lbl = child->find_attr("label")) {
                if (lbl->typed_value.type == ResValue::TYPE_REFERENCE) {
                    manifest_.app_label_res = lbl->typed_value.data;
                }
                manifest_.app_label = resolve_attr_string(*lbl);
            }
            if (auto* icn = child->find_attr("icon")) {
                if (icn->typed_value.type == ResValue::TYPE_REFERENCE) {
                    manifest_.app_icon_res = icn->typed_value.data;
                }
                manifest_.app_icon_path = resolve_attr_string(*icn);
            }
            if (auto* cls = child->find_attr("name")) {
                manifest_.application_class = normalize_class_name(resolve_attr_string(*cls));
            }

            for (const auto& comp : child->children) {
                if (comp->tag == "activity" || comp->tag == "activity-alias") {
                    ActivityInfo ai;
                    std::string raw_name = comp->attr_string("targetActivity");
                    if (raw_name.empty()) raw_name = comp->attr_string("name");
                    ai.name = normalize_class_name(raw_name);
                    if (auto* albl = comp->find_attr("label")) {
                        ai.label = resolve_attr_string(*albl);
                    }
                    bool has_main = false, has_launcher = false;
                    for (const auto& sub : comp->children) {
                        if (sub->tag == "intent-filter") {
                            for (const auto& item : sub->children) {
                                std::string iname = item->attr_string("name");
                                if (item->tag == "action") {
                                    ai.actions.push_back(iname);
                                    if (iname == "android.intent.action.MAIN") has_main = true;
                                } else if (item->tag == "category") {
                                    ai.categories.push_back(iname);
                                    if (iname == "android.intent.category.LAUNCHER") has_launcher = true;
                                }
                            }
                        }
                    }
                    ai.is_launcher = has_main && has_launcher;
                    if (ai.is_launcher && manifest_.launcher_activity.empty()) {
                        manifest_.launcher_activity = ai.name;
                    }
                    manifest_.activities.push_back(std::move(ai));
                } else if (comp->tag == "service") {
                    manifest_.services.push_back(normalize_class_name(comp->attr_string("name")));
                } else if (comp->tag == "receiver") {
                    manifest_.receivers.push_back(normalize_class_name(comp->attr_string("name")));
                }
            }
        }
    }

    if (manifest_.launcher_activity.empty() && !manifest_.activities.empty()) {
        manifest_.launcher_activity = manifest_.activities[0].name;
    }
    if (manifest_.app_label.empty()) {
        manifest_.app_label = manifest_.package_name;
    }
}

std::vector<std::string> ApkPackage::dex_entries() const {
    std::vector<std::string> out;
    for (const auto& e : zip_.list_entries()) {
        if (e.size() >= 4 && e.substr(e.size() - 4) == ".dex" && e.find('/') == std::string::npos) {
            out.push_back(e);
        }
    }
    // Ensure classes.dex is first
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        if (a == "classes.dex") return true;
        if (b == "classes.dex") return false;
        return a < b;
    });
    return out;
}

std::vector<std::string> ApkPackage::native_lib_entries(const std::string& abi) const {
    std::string prefix = abi.empty() ? "lib/" : ("lib/" + abi + "/");
    std::vector<std::string> out;
    for (const auto& e : zip_.list_entries(prefix)) {
        if (e.size() >= 3 && e.substr(e.size() - 3) == ".so") {
            out.push_back(e);
        }
    }
    return out;
}

bool ApkPackage::read_file(const std::string& internal_path, std::vector<uint8_t>& out) const {
    return zip_.read_entry(internal_path, out);
}

std::shared_ptr<XmlNode> ApkPackage::load_xml_resource(const std::string& path) const {
    std::vector<uint8_t> bytes;
    if (!zip_.read_entry(path, bytes)) return nullptr;
    return AxmlParser::parse(bytes);
}

std::shared_ptr<XmlNode> ApkPackage::load_layout(uint32_t layout_res_id) const {
    std::string path = resources_.resolve_string(layout_res_id);
    if (path.empty()) return nullptr;
    return load_xml_resource(path);
}

} // namespace og
