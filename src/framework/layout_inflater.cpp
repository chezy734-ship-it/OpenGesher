#include "opengesher/framework.h"

namespace og {

ViewType LayoutInflater::tag_to_view_type(const std::string& tag) {
    std::string simple = tag;
    auto dot = simple.rfind('.');
    if (dot != std::string::npos) simple = simple.substr(dot + 1);

    if (simple == "LinearLayout" || simple == "LinearLayoutCompat" ||
        simple == "FitWindowsLinearLayout" || simple == "TableLayout" || simple == "TableRow") return ViewType::LinearLayout;
    if (simple == "FrameLayout" || simple == "CardView" || simple == "MaterialCardView" ||
        simple == "CoordinatorLayout" || simple == "ConstraintLayout") return ViewType::FrameLayout;
    if (simple == "RelativeLayout") return ViewType::RelativeLayout;
    if (simple == "ScrollView" || simple == "NestedScrollView") return ViewType::ScrollView;
    if (simple == "TextView" || simple == "AppCompatTextView" || simple == "MaterialTextView") return ViewType::TextView;
    if (simple == "Button" || simple == "AppCompatButton" || simple == "MaterialButton") return ViewType::Button;
    if (simple == "EditText" || simple == "AppCompatEditText" || simple == "TextInputEditText") return ViewType::EditText;
    if (simple == "ImageView" || simple == "AppCompatImageView") return ViewType::ImageView;
    if (simple == "CheckBox" || simple == "AppCompatCheckBox") return ViewType::CheckBox;
    if (simple == "Switch" || simple == "SwitchCompat" || simple == "MaterialSwitch") return ViewType::Switch;
    if (simple == "ProgressBar") return ViewType::ProgressBar;
    if (simple == "WebView") return ViewType::WebView;
    if (simple == "GLSurfaceView") return ViewType::GLSurfaceView;
    return ViewType::LinearLayout;
}

uint32_t LayoutInflater::parse_color_str(const std::string& s, uint32_t fallback) {
    if (s.empty() || s[0] != '#') return fallback;
    try {
        uint32_t v = static_cast<uint32_t>(std::stoul(s.substr(1), nullptr, 16));
        if (s.size() == 7) return 0xFF000000u | v; // #RRGGBB
        if (s.size() == 9) return v;               // #AARRGGBB
    } catch (...) {}
    return fallback;
}

float LayoutInflater::parse_size(const ApkPackage& apk, const XmlAttribute& attr, float density) {
    if (attr.typed_value.type == ResValue::TYPE_INT_DEC) {
        int32_t v = static_cast<int32_t>(attr.typed_value.data);
        if (v == -1 || v == -2) return static_cast<float>(v);
        return static_cast<float>(v);
    }
    if (attr.typed_value.type == ResValue::TYPE_DIMENSION) {
        return attr.typed_value.as_dimension_px(density, density);
    }
    if (attr.typed_value.type == ResValue::TYPE_REFERENCE) {
        return apk.resources().resolve_dimension(attr.typed_value.data, density, -2.0f);
    }
    std::string s = apk.resolve_attr_string(attr);
    if (s == "match_parent" || s == "fill_parent" || s == "-1") return -1.0f;
    if (s == "wrap_content" || s == "-2") return -2.0f;
    try {
        float val = std::stof(s);
        if (s.find("dp") != std::string::npos || s.find("dip") != std::string::npos || s.find("sp") != std::string::npos) {
            return val * density;
        }
        return val;
    } catch (...) {
        return -2.0f;
    }
}

std::shared_ptr<ViewNode> LayoutInflater::inflate(const ApkPackage& apk,
                                                  const std::shared_ptr<XmlNode>& xml,
                                                  DalvikVM& vm,
                                                  float density) {
    if (!xml) return nullptr;
    return inflate_node(apk, xml, vm, density);
}

std::shared_ptr<ViewNode> LayoutInflater::inflate_node(const ApkPackage& apk,
                                                       const std::shared_ptr<XmlNode>& xml,
                                                       DalvikVM& vm,
                                                       float density) {
    // Support Android <include layout="@layout/..." /> tags (critical for ViewBinding!)
    if (xml->tag == "include") {
        if (auto* lattr = xml->find_attr("layout")) {
            if (lattr->typed_value.type == ResValue::TYPE_REFERENCE) {
                if (auto inc_xml = apk.load_layout(lattr->typed_value.data)) {
                    auto inc_node = inflate_node(apk, inc_xml, vm, density);
                    if (inc_node) {
                        if (auto* id_attr = xml->find_attr("id"); id_attr &&
                            (id_attr->typed_value.type == ResValue::TYPE_REFERENCE ||
                             id_attr->typed_value.type == ResValue::TYPE_INT_HEX)) {
                            inc_node->id = id_attr->typed_value.data;
                        }
                    }
                    return inc_node;
                }
            }
        }
        return nullptr;
    }

    auto v = std::make_shared<ViewNode>();
    v->tag_name = xml->tag;
    v->type = tag_to_view_type(xml->tag);
    if (xml->tag == "TableRow") {
        v->orientation = Orientation::Horizontal;
        v->lp_width = -1.0f;
    }

    // Sensible Android Material defaults
    if (v->type == ViewType::Button) {
        v->bg_color = 0xFF2563EB;
        v->text_color = 0xFFFFFFFF;
        v->corner_radius = 10.0f;
        v->pad_l = v->pad_r = 16.0f * density;
        v->pad_t = v->pad_b = 10.0f * density;
    } else if (v->type == ViewType::EditText) {
        v->bg_color = 0xFFFFFFFF;
        v->text_color = 0xFF111827;
        v->corner_radius = 8.0f;
        v->pad_l = v->pad_r = 12.0f * density;
        v->pad_t = v->pad_b = 10.0f * density;
    }

    // Bind Java VM object representing this View (supports real custom View subclasses!)
    std::string vm_cls = "Landroid/view/View;";
    if (xml->tag.find('.') != std::string::npos) {
        vm_cls = DalvikVM::java_name_to_desc(xml->tag);
        if (vm.is_instance_of(vm_cls, "Landroid/webkit/WebView;")) {
            v->type = ViewType::WebView;
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/EditText;")) {
            v->type = ViewType::EditText;
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/Button;")) {
            v->type = ViewType::Button;
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/TextView;")) {
            v->type = ViewType::TextView;
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/ImageView;")) {
            v->type = ViewType::ImageView;
        }
    } else if (xml->tag == "ViewSwitcher" || xml->tag == "ViewAnimator") {
        vm_cls = "Landroid/widget/ViewSwitcher;";
    } else if (xml->tag == "HorizontalScrollView") {
        vm_cls = "Landroid/widget/HorizontalScrollView;";
    } else if (xml->tag == "ImageButton") {
        vm_cls = "Landroid/widget/ImageButton;";
        v->type = ViewType::ImageView;
    } else if (xml->tag == "Toolbar") {
        vm_cls = "Landroid/widget/Toolbar;";
    } else if (xml->tag == "Space") {
        vm_cls = "Landroid/widget/Space;";
        v->type = ViewType::View;
    } else if (xml->tag == "View" || xml->tag == "view") {
        vm_cls = "Landroid/view/View;";
        v->type = ViewType::View;
    } else if (!xml->tag.empty() && std::isupper(static_cast<unsigned char>(xml->tag[0]))) {
        // Any standard Android widget tag (TableLayout, TableRow, GridLayout, SeekBar, etc.)
        vm_cls = "Landroid/widget/" + xml->tag + ";";
        vm.ensure_class(vm_cls, "Landroid/view/ViewGroup;");
    } else {
        switch (v->type) {
            case ViewType::LinearLayout: vm_cls = "Landroid/widget/LinearLayout;"; break;
            case ViewType::FrameLayout: vm_cls = "Landroid/widget/FrameLayout;"; break;
            case ViewType::RelativeLayout: vm_cls = "Landroid/widget/RelativeLayout;"; break;
            case ViewType::ScrollView: vm_cls = "Landroid/widget/ScrollView;"; break;
            case ViewType::TextView: vm_cls = "Landroid/widget/TextView;"; break;
            case ViewType::Button: vm_cls = "Landroid/widget/Button;"; break;
            case ViewType::EditText: vm_cls = "Landroid/widget/EditText;"; break;
            case ViewType::ImageView: vm_cls = "Landroid/widget/ImageView;"; break;
            case ViewType::CheckBox: vm_cls = "Landroid/widget/CheckBox;"; break;
            case ViewType::Switch: vm_cls = "Landroid/widget/Switch;"; break;
            case ViewType::ProgressBar: vm_cls = "Landroid/widget/ProgressBar;"; break;
            case ViewType::WebView: vm_cls = "Landroid/webkit/WebView;"; break;
            case ViewType::GLSurfaceView: vm_cls = "Landroid/opengl/GLSurfaceView;"; break;
            default: break;
        }
    }
    v->vm_object = vm.new_object(vm_cls);
    v->vm_object->native_peer = v;

    for (const auto& a : xml->attributes) {
        if (a.name == "id") {
            if (a.typed_value.type == ResValue::TYPE_REFERENCE || a.typed_value.type == ResValue::TYPE_INT_HEX) {
                v->id = a.typed_value.data;
            } else {
                v->id_name = a.raw_value;
                // Deterministic hash if string id like "@+id/btn_ok"
                auto slash = v->id_name.rfind('/');
                std::string key = (slash != std::string::npos) ? v->id_name.substr(slash + 1) : v->id_name;
                if (auto* re = apk.resources().get_by_name("id", key)) {
                    v->id = re->id;
                }
            }
        } else if (a.name == "layout_width") {
            v->lp_width = parse_size(apk, a, density);
        } else if (a.name == "layout_height") {
            v->lp_height = parse_size(apk, a, density);
        } else if (a.name == "layout_weight") {
            v->weight = (a.typed_value.type == ResValue::TYPE_FLOAT) ? a.typed_value.as_float()
                                                                      : std::strtof(a.raw_value.c_str(), nullptr);
        } else if (a.name == "orientation") {
            std::string s = apk.resolve_attr_string(a);
            v->orientation = (s == "horizontal" || a.typed_value.data == 0) ? Orientation::Horizontal : Orientation::Vertical;
        } else if (a.name == "gravity") {
            std::string s = apk.resolve_attr_string(a);
            if (s.find("center") != std::string::npos) v->gravity |= 0x11;
            else if (a.typed_value.type == ResValue::TYPE_INT_HEX || a.typed_value.type == ResValue::TYPE_INT_DEC)
                v->gravity = static_cast<int>(a.typed_value.data);
        } else if (a.name == "text") {
            v->text = apk.resolve_attr_string(a);
        } else if (a.name == "hint") {
            v->hint = apk.resolve_attr_string(a);
        } else if (a.name == "textSize") {
            float sz = parse_size(apk, a, density);
            if (sz > 4.0f) v->text_size = sz;
        } else if (a.name == "textStyle") {
            std::string s = apk.resolve_attr_string(a);
            if (s.find("bold") != std::string::npos || (a.typed_value.data & 1)) v->text_bold = true;
        } else if (a.name == "textColor") {
            if (a.typed_value.type == ResValue::TYPE_REFERENCE) {
                v->text_color = apk.resources().resolve_color(a.typed_value.data, v->text_color);
            } else if (a.typed_value.type >= ResValue::TYPE_INT_COLOR_ARGB8) {
                v->text_color = a.typed_value.as_color_argb();
            } else {
                v->text_color = parse_color_str(a.raw_value, v->text_color);
            }
        } else if (a.name == "background") {
            if (a.typed_value.type == ResValue::TYPE_REFERENCE) {
                v->bg_color = apk.resources().resolve_color(a.typed_value.data, v->bg_color);
            } else if (a.typed_value.type >= ResValue::TYPE_INT_COLOR_ARGB8) {
                v->bg_color = a.typed_value.as_color_argb();
            } else {
                v->bg_color = parse_color_str(a.raw_value, v->bg_color);
            }
        } else if (a.name == "padding") {
            float p = parse_size(apk, a, density);
            if (p >= 0) v->pad_l = v->pad_t = v->pad_r = v->pad_b = p;
        } else if (a.name == "paddingLeft" || a.name == "paddingStart") {
            v->pad_l = std::max(0.0f, parse_size(apk, a, density));
        } else if (a.name == "paddingTop") {
            v->pad_t = std::max(0.0f, parse_size(apk, a, density));
        } else if (a.name == "paddingRight" || a.name == "paddingEnd") {
            v->pad_r = std::max(0.0f, parse_size(apk, a, density));
        } else if (a.name == "paddingBottom") {
            v->pad_b = std::max(0.0f, parse_size(apk, a, density));
        } else if (a.name == "layout_margin") {
            float m = parse_size(apk, a, density);
            if (m >= 0) v->mar_l = v->mar_t = v->mar_r = v->mar_b = m;
        } else if (a.name == "layout_marginTop") {
            v->mar_t = std::max(0.0f, parse_size(apk, a, density));
        } else if (a.name == "layout_marginBottom") {
            v->mar_b = std::max(0.0f, parse_size(apk, a, density));
        } else if (a.name == "layout_marginLeft" || a.name == "layout_marginStart") {
            v->mar_l = std::max(0.0f, parse_size(apk, a, density));
        } else if (a.name == "layout_marginRight" || a.name == "layout_marginEnd") {
            v->mar_r = std::max(0.0f, parse_size(apk, a, density));
        } else if (a.name == "src") {
            std::string img = apk.resolve_attr_string(a);
            if (!img.empty()) {
                v->image_path = img;
                apk.read_file(img, v->image_bytes);
            }
        } else if (a.name == "visibility") {
            std::string s = apk.resolve_attr_string(a);
            if (s == "gone" || a.typed_value.data == 2) v->gone = true;
            else if (s == "invisible" || a.typed_value.data == 1) v->visible = false;
        }
    }

    for (const auto& child_xml : xml->children) {
        if (auto child = inflate_node(apk, child_xml, vm, density)) {
            v->add_child(child);
        }
    }
    return v;
}

} // namespace og
