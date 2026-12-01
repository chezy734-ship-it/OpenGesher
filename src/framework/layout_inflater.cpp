#include "opengesher/framework.h"

namespace og {

namespace {

void parse_vector_drawable(const ApkPackage& apk, const std::shared_ptr<XmlNode>& xml, ViewNode& v) {
    if (!xml || xml->tag != "vector") return;
    auto parse_dim_num = [&](const char* attr_name, float def) -> float {
        if (auto* a = xml->find_attr(attr_name)) {
            if (a->typed_value.type == ResValue::TYPE_FLOAT) return a->typed_value.as_float();
            if (a->typed_value.type == ResValue::TYPE_DIMENSION) return a->typed_value.as_dimension_px(1.0f, 1.0f);
            std::string s = apk.resolve_attr_string(*a);
            if (!s.empty()) {
                try { return std::stof(s); } catch (...) {}
            }
        }
        return def;
    };
    v.vector_vp_w = std::max(1.0f, parse_dim_num("viewportWidth", 24.0f));
    v.vector_vp_h = std::max(1.0f, parse_dim_num("viewportHeight", 24.0f));

    std::function<void(const std::shared_ptr<XmlNode>&)> walk = [&](const std::shared_ptr<XmlNode>& n) {
        if (!n) return;
        if (n->tag == "path") {
            if (auto* pa = n->find_attr("pathData")) {
                std::string pdata = apk.resolve_attr_string(*pa);
                if (!pdata.empty()) {
                    VectorPathCmd cmd;
                    cmd.path_data = std::move(pdata);
                    cmd.fill_color = 0xFF334155;
                    if (auto* fc = n->find_attr("fillColor")) {
                        if (fc->typed_value.type == ResValue::TYPE_REFERENCE) {
                            cmd.fill_color = apk.resources().resolve_color(fc->typed_value.data, cmd.fill_color);
                        } else if (fc->typed_value.type >= ResValue::TYPE_INT_COLOR_ARGB8) {
                            cmd.fill_color = fc->typed_value.as_color_argb();
                        }
                    }
                    if ((cmd.fill_color >> 24) > 0) {
                        v.vector_paths.push_back(std::move(cmd));
                    }
                }
            }
        }
        for (const auto& ch : n->children) walk(ch);
    };
    walk(xml);
}

uint32_t resolve_constraint_ref(const XmlAttribute& a) {
    if (a.typed_value.type == ResValue::TYPE_INT_DEC && a.typed_value.data == 0) return 0xFFFFFFFFu; // parent
    if (a.typed_value.type == ResValue::TYPE_REFERENCE || a.typed_value.type == ResValue::TYPE_INT_HEX) {
        return a.typed_value.data == 0 ? 0xFFFFFFFFu : a.typed_value.data;
    }
    if (a.raw_value == "parent" || a.raw_value == "0") return 0xFFFFFFFFu;
    return 0;
}

} // namespace

ViewType LayoutInflater::tag_to_view_type(const std::string& tag) {
    std::string simple = tag;
    auto dot = simple.rfind('.');
    if (dot != std::string::npos) simple = simple.substr(dot + 1);

    if (simple == "LinearLayout" || simple == "LinearLayoutCompat" ||
        simple == "FitWindowsLinearLayout" || simple == "TableLayout" || simple == "TableRow" ||
        simple == "AppBarLayout" || simple == "Toolbar") return ViewType::LinearLayout;
    if (simple == "FrameLayout" || simple == "ContentFrameLayout" || simple == "CardView" ||
        simple == "MaterialCardView" || simple == "CoordinatorLayout" || simple == "ConstraintLayout" ||
        simple == "SlidingUpPanelLayout" || simple == "DrawerLayout" ||
        simple == "merge" || simple == "ViewSwitcher" || simple == "ViewAnimator" ||
        simple == "ViewFlipper" || simple == "HorizontalScrollView") return ViewType::FrameLayout;
    if (simple == "RelativeLayout") return ViewType::RelativeLayout;
    if (simple == "ScrollView" || simple == "NestedScrollView") return ViewType::ScrollView;
    if (simple == "TextView" || simple == "AppCompatTextView" || simple == "MaterialTextView" ||
        simple == "OpenSansTextView") return ViewType::TextView;
    if (simple == "Button" || simple == "AppCompatButton" || simple == "MaterialButton" ||
        simple == "ShadowButton") return ViewType::Button;
    if (simple == "EditText" || simple == "AppCompatEditText" || simple == "TextInputEditText") return ViewType::EditText;
    if (simple == "ImageView" || simple == "AppCompatImageView" || simple == "ImageButton" ||
        simple == "AppCompatImageButton" || simple == "FloatingActionButton") return ViewType::ImageView;
    if (simple == "CheckBox" || simple == "AppCompatCheckBox") return ViewType::CheckBox;
    if (simple == "Switch" || simple == "SwitchCompat" || simple == "MaterialSwitch") return ViewType::Switch;
    if (simple == "ProgressBar") return ViewType::ProgressBar;
    if (simple == "WebView") return ViewType::WebView;
    if (simple == "GLSurfaceView") return ViewType::GLSurfaceView;
    if (simple == "Guideline" || simple == "Space" || simple == "View" || simple == "view") return ViewType::View;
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

    std::string simple_tag = xml->tag;
    if (auto d = simple_tag.rfind('.'); d != std::string::npos) simple_tag = simple_tag.substr(d + 1);

    if (simple_tag == "TableRow") {
        v->orientation = Orientation::Horizontal;
        v->lp_width = -1.0f;
        v->is_table_row = true;
    } else if (simple_tag == "ConstraintLayout" || simple_tag == "RelativeLayout") {
        v->is_constraint_layout = true;
    } else if (simple_tag == "Guideline") {
        v->is_guideline = true;
        v->visible = false;
    } else if (simple_tag == "merge") {
        v->lp_width = -1.0f;
        v->lp_height = -1.0f;
    } else if (simple_tag == "HorizontalScrollView") {
        v->lp_width = -1.0f;
    } else if (simple_tag == "ViewSwitcher" || simple_tag == "ViewAnimator" || simple_tag == "ViewFlipper" ||
               simple_tag == "SlidingUpPanelLayout" || simple_tag == "DrawerLayout") {
        v->is_view_switcher = true;
    } else if (simple_tag == "ViewStub" || simple_tag == "ViewStubCompat") {
        v->gone = true;
        v->type = ViewType::View;
    } else if (simple_tag == "Toolbar") {
        v->orientation = Orientation::Horizontal;
        v->lp_width = -1.0f;
        v->lp_height = 52.0f * density;
        v->bg_color = 0xFF1E293B;
        v->pad_l = v->pad_r = 16.0f * density;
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
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/CheckBox;")) {
            v->type = ViewType::CheckBox;
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/Switch;") ||
                   vm.is_instance_of(vm_cls, "Landroidx/appcompat/widget/SwitchCompat;")) {
            v->type = ViewType::Switch;
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/Button;")) {
            v->type = ViewType::Button;
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/TextView;")) {
            v->type = ViewType::TextView;
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/ImageView;")) {
            v->type = ViewType::ImageView;
        } else if (vm.is_instance_of(vm_cls, "Landroid/widget/ScrollView;") ||
                   vm.is_instance_of(vm_cls, "Landroidx/core/widget/NestedScrollView;")) {
            v->type = ViewType::ScrollView;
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
    } else if (xml->tag == "SurfaceView" || xml->tag == "TextureView") {
        vm_cls = "Landroid/view/" + xml->tag + ";";
        vm.ensure_class(vm_cls, "Landroid/view/View;");
        v->type = ViewType::GLSurfaceView;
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
            // Resolve by name first (string-valued attributes carry data == 0 and must not be
            // mistaken for an enum). Then fall back to the compiled enum values:
            //   LinearLayout/other views: 1 = horizontal, 2 = vertical
            //   androidx ConstraintLayout Guideline: 0 = horizontal, 1 = vertical
            if (s == "horizontal") v->orientation = Orientation::Horizontal;
            else if (s == "vertical") v->orientation = Orientation::Vertical;
            else if (a.typed_value.data == 2) v->orientation = Orientation::Vertical;
            else if (a.typed_value.data == 1) v->orientation = Orientation::Horizontal;
            else if (a.typed_value.data == 0 && v->is_guideline)
                v->orientation = Orientation::Horizontal;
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
                uint32_t sentinel = 0x01020304u;
                uint32_t col = apk.resources().resolve_color(a.typed_value.data, sentinel);
                if (col != sentinel) {
                    v->bg_color = col;
                } else {
                    std::string dpath = apk.resources().resolve_drawable_path(a.typed_value.data);
                    if (dpath.ends_with(".xml")) {
                        if (auto sxml = apk.load_xml_resource(dpath)) {
                            std::function<void(const std::shared_ptr<XmlNode>&)> walk_shape = [&](const std::shared_ptr<XmlNode>& sn) {
                                if (!sn) return;
                                if (sn->tag == "solid") {
                                    if (auto* ca = sn->find_attr("color")) {
                                        if (ca->typed_value.type == ResValue::TYPE_REFERENCE)
                                            v->bg_color = apk.resources().resolve_color(ca->typed_value.data, v->bg_color);
                                        else if (ca->typed_value.type >= ResValue::TYPE_INT_COLOR_ARGB8)
                                            v->bg_color = ca->typed_value.as_color_argb();
                                    }
                                } else if (sn->tag == "corners") {
                                    if (auto* ra = sn->find_attr("radius")) {
                                        float rad = parse_size(apk, *ra, density);
                                        if (rad > 0.0f) v->corner_radius = rad;
                                    }
                                }
                                for (const auto& ch : sn->children) walk_shape(ch);
                            };
                            walk_shape(sxml);
                        }
                    }
                }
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
        } else if (a.name == "src" || a.name == "srcCompat") {
            std::string img;
            if (a.typed_value.type == ResValue::TYPE_REFERENCE) {
                img = apk.resources().resolve_drawable_path(a.typed_value.data);
            }
            if (img.empty()) img = apk.resolve_attr_string(a);
            if (!img.empty()) {
                v->image_path = img;
                if (img.size() > 4 && img.substr(img.size() - 4) == ".xml") {
                    if (auto vxml = apk.load_xml_resource(img)) {
                        parse_vector_drawable(apk, vxml, *v);
                    }
                } else {
                    apk.read_file(img, v->image_bytes);
                }
            }
        } else if (a.name == "tint") {
            if (a.typed_value.type == ResValue::TYPE_REFERENCE) {
                v->tint_color = apk.resources().resolve_color(a.typed_value.data, 0);
            } else if (a.typed_value.type >= ResValue::TYPE_INT_COLOR_ARGB8) {
                v->tint_color = a.typed_value.as_color_argb();
            }
        } else if (a.name == "layout_constraintGuide_percent") {
            if (a.typed_value.type == ResValue::TYPE_FLOAT) {
                v->guide_percent = a.typed_value.as_float();
            } else if (a.typed_value.type == ResValue::TYPE_FRACTION) {
                static constexpr float RM[4] = { 1.0f, 1.0f / (1 << 7), 1.0f / (1 << 15), 1.0f / (1 << 23) };
                int32_t m = static_cast<int32_t>(a.typed_value.data) >> 8;
                uint32_t r = (a.typed_value.data >> 4) & 0x3u;
                v->guide_percent = static_cast<float>(m) * RM[r];
            } else {
                v->guide_percent = std::strtof(a.raw_value.c_str(), nullptr);
            }
        } else if (a.name == "layout_constraintTop_toTopOf") {
            v->constraint_top_to_top = resolve_constraint_ref(a);
        } else if (a.name == "layout_constraintTop_toBottomOf") {
            v->constraint_top_to_bottom = resolve_constraint_ref(a);
        } else if (a.name == "layout_constraintBottom_toTopOf") {
            v->constraint_bottom_to_top = resolve_constraint_ref(a);
        } else if (a.name == "layout_constraintBottom_toBottomOf") {
            v->constraint_bottom_to_bottom = resolve_constraint_ref(a);
        } else if (a.name == "layout_constraintStart_toStartOf" || a.name == "layout_constraintLeft_toLeftOf") {
            v->constraint_start_to_start = resolve_constraint_ref(a);
        } else if (a.name == "layout_constraintStart_toEndOf" || a.name == "layout_constraintLeft_toRightOf") {
            v->constraint_start_to_end = resolve_constraint_ref(a);
        } else if (a.name == "layout_constraintEnd_toStartOf" || a.name == "layout_constraintRight_toLeftOf") {
            v->constraint_end_to_start = resolve_constraint_ref(a);
        } else if (a.name == "layout_constraintEnd_toEndOf" || a.name == "layout_constraintRight_toRightOf") {
            v->constraint_end_to_end = resolve_constraint_ref(a);
        } else if (a.name == "layout_below") {
            v->constraint_top_to_bottom = resolve_constraint_ref(a);
        } else if (a.name == "layout_above") {
            v->constraint_bottom_to_top = resolve_constraint_ref(a);
        } else if (a.name == "layout_toRightOf" || a.name == "layout_toEndOf") {
            v->constraint_start_to_end = resolve_constraint_ref(a);
        } else if (a.name == "layout_toLeftOf" || a.name == "layout_toStartOf") {
            v->constraint_end_to_start = resolve_constraint_ref(a);
        } else if ((a.name == "layout_alignParentLeft" || a.name == "layout_alignParentStart") && a.typed_value.data != 0) {
            v->constraint_start_to_start = 0xFFFFFFFFu;
        } else if ((a.name == "layout_alignParentRight" || a.name == "layout_alignParentEnd") && a.typed_value.data != 0) {
            v->constraint_end_to_end = 0xFFFFFFFFu;
            v->gravity |= 0x05;
        } else if (a.name == "layout_alignParentTop" && a.typed_value.data != 0) {
            v->constraint_top_to_top = 0xFFFFFFFFu;
        } else if (a.name == "layout_alignParentBottom" && a.typed_value.data != 0) {
            v->constraint_bottom_to_bottom = 0xFFFFFFFFu;
            v->gravity |= 0x50;
        } else if (a.name == "layout_centerHorizontal" && a.typed_value.data != 0) {
            v->constraint_start_to_start = 0xFFFFFFFFu;
            v->constraint_end_to_end = 0xFFFFFFFFu;
            v->gravity |= 0x01;
        } else if (a.name == "layout_centerVertical" && a.typed_value.data != 0) {
            v->constraint_top_to_top = 0xFFFFFFFFu;
            v->constraint_bottom_to_bottom = 0xFFFFFFFFu;
            v->gravity |= 0x10;
        } else if (a.name == "layout_centerInParent" && a.typed_value.data != 0) {
            v->constraint_start_to_start = 0xFFFFFFFFu;
            v->constraint_end_to_end = 0xFFFFFFFFu;
            v->constraint_top_to_top = 0xFFFFFFFFu;
            v->constraint_bottom_to_bottom = 0xFFFFFFFFu;
            v->gravity |= 0x11;
        } else if (a.name == "tag") {
            std::string t = apk.resolve_attr_string(a);
            if (!t.empty()) {
                v->vm_object->set_field("__tag__", Value::from_obj(vm.new_string(t)));
            }
        } else if (a.name == "onClick") {
            std::string oc = apk.resolve_attr_string(a);
            if (!oc.empty()) {
                v->vm_object->set_field("__xml_onclick__", Value::from_obj(vm.new_string(oc)));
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
