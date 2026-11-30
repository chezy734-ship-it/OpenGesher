#include "opengesher/framework.h"
#include <cmath>

namespace og {

std::shared_ptr<ViewNode> ViewNode::find_by_id(uint32_t target_id) {
    if (id == target_id && target_id != 0) return shared_from_this();
    for (auto& c : children) {
        if (auto found = c->find_by_id(target_id)) return found;
    }
    return nullptr;
}

std::shared_ptr<ViewNode> ViewNode::hit_test(float x, float y) {
    if (gone || !visible) return nullptr;
    if (!bounds.contains(x, y)) return nullptr;

    float cy = y;
    if (type == ViewType::ScrollView) cy += scroll_y;

    for (auto it = children.rbegin(); it != children.rend(); ++it) {
        if (auto hit = (*it)->hit_test(x, cy)) return hit;
    }
    return shared_from_this();
}

void ViewNode::measure(float avail_w, float avail_h) {
    if (gone) {
        measured_w = 0;
        measured_h = 0;
        return;
    }

    float max_w = std::max(0.0f, avail_w - mar_l - mar_r);
    float max_h = std::max(0.0f, avail_h - mar_t - mar_b);

    auto resolve_dim = [](float lp, float avail, float intrinsic) -> float {
        if (lp == -1.0f) return avail;      // match_parent
        if (lp >= 0.0f) return lp;          // explicit px
        return std::min(avail, intrinsic);  // wrap_content
    };

    float inner_w = (lp_width == -1.0f) ? std::max(0.0f, max_w - pad_l - pad_r)
                    : (lp_width >= 0.0f ? std::max(0.0f, lp_width - pad_l - pad_r)
                                        : std::max(0.0f, max_w - pad_l - pad_r));
    float inner_h = (lp_height == -1.0f) ? std::max(0.0f, max_h - pad_t - pad_b)
                    : (lp_height >= 0.0f ? std::max(0.0f, lp_height - pad_t - pad_b)
                                         : std::max(0.0f, max_h - pad_t - pad_b));

    float intrinsic_w = pad_l + pad_r;
    float intrinsic_h = pad_t + pad_b;

    switch (type) {
        case ViewType::TextView: {
            float approx_char_w = text_size * 0.56f;
            float line_h = text_size * 1.45f;
            std::string display = text.empty() ? hint : text;
            float single_w = std::max(40.0f, static_cast<float>(display.size()) * approx_char_w);
            int lines = 1;
            for (char c : display) if (c == '\n') ++lines;
            if (inner_w > 20.0f && single_w > inner_w) {
                lines = std::max(lines, static_cast<int>(std::ceil(single_w / inner_w)));
                single_w = inner_w;
            }
            intrinsic_w += single_w + 8.0f;
            intrinsic_h += static_cast<float>(lines) * line_h + 6.0f;
            break;
        }
        case ViewType::Button: {
            float approx_w = std::max(96.0f, static_cast<float>(text.size()) * text_size * 0.6f + 32.0f);
            intrinsic_w += approx_w;
            intrinsic_h += std::max(44.0f, text_size * 2.2f);
            break;
        }
        case ViewType::EditText: {
            intrinsic_w += std::max(180.0f, inner_w);
            intrinsic_h += std::max(46.0f, text_size * 2.3f);
            break;
        }
        case ViewType::CheckBox:
        case ViewType::Switch: {
            intrinsic_w += 48.0f + static_cast<float>(text.size()) * text_size * 0.58f;
            intrinsic_h += 38.0f;
            break;
        }
        case ViewType::ProgressBar: {
            intrinsic_w += std::max(120.0f, inner_w);
            intrinsic_h += 14.0f;
            break;
        }
        case ViewType::ImageView: {
            intrinsic_w += 96.0f;
            intrinsic_h += 96.0f;
            break;
        }
        case ViewType::WebView:
        case ViewType::GLSurfaceView: {
            intrinsic_w = max_w;
            intrinsic_h = std::max(260.0f, max_h);
            break;
        }
        case ViewType::LinearLayout: {
            float total_w = 0, total_h = 0, max_cw = 0, max_ch = 0;
            float total_weight = 0;
            for (auto& c : children) {
                if (c->gone) continue;
                total_weight += c->weight;
                c->measure(inner_w, inner_h);
                float cw = c->measured_w + c->mar_l + c->mar_r;
                float ch = c->measured_h + c->mar_t + c->mar_b;
                total_w += cw;
                total_h += ch;
                max_cw = std::max(max_cw, cw);
                max_ch = std::max(max_ch, ch);
            }
            if (total_weight > 0.0f) {
                if (orientation == Orientation::Horizontal) {
                    float fixed_w = 0;
                    for (auto& c : children) if (!c->gone && c->weight <= 0) fixed_w += c->measured_w + c->mar_l + c->mar_r;
                    float rem = std::max(0.0f, inner_w - fixed_w);
                    for (auto& c : children) {
                        if (!c->gone && c->weight > 0) {
                            float share = rem * (c->weight / total_weight);
                            c->measure(share, inner_h);
                            c->measured_w = std::max(0.0f, share - c->mar_l - c->mar_r);
                        }
                    }
                    total_w = inner_w;
                } else {
                    float fixed_h = 0;
                    for (auto& c : children) if (!c->gone && c->weight <= 0) fixed_h += c->measured_h + c->mar_t + c->mar_b;
                    float rem = std::max(0.0f, inner_h - fixed_h);
                    for (auto& c : children) {
                        if (!c->gone && c->weight > 0) {
                            float share = rem * (c->weight / total_weight);
                            c->measure(inner_w, share);
                            c->measured_h = std::max(0.0f, share - c->mar_t - c->mar_b);
                        }
                    }
                    total_h = inner_h;
                }
            }
            if (orientation == Orientation::Vertical) {
                intrinsic_w += max_cw;
                intrinsic_h += total_h;
            } else {
                intrinsic_w += total_w;
                intrinsic_h += max_ch;
            }
            break;
        }
        case ViewType::ScrollView: {
            float child_h = 0;
            for (auto& c : children) {
                if (c->gone) continue;
                c->measure(inner_w, 10000.0f);
                child_h = std::max(child_h, c->measured_h + c->mar_t + c->mar_b);
            }
            content_height = child_h + pad_t + pad_b;
            intrinsic_w = max_w;
            intrinsic_h = std::min(max_h, content_height);
            break;
        }
        default: { // FrameLayout / RelativeLayout / View
            float max_cw = 0, max_ch = 0;
            for (auto& c : children) {
                if (c->gone) continue;
                c->measure(inner_w, inner_h);
                max_cw = std::max(max_cw, c->measured_w + c->mar_l + c->mar_r);
                max_ch = std::max(max_ch, c->measured_h + c->mar_t + c->mar_b);
            }
            intrinsic_w += max_cw;
            intrinsic_h += max_ch;
            break;
        }
    }

    measured_w = resolve_dim(lp_width, max_w, intrinsic_w);
    measured_h = resolve_dim(lp_height, max_h, intrinsic_h);
}

void ViewNode::layout(float left, float top, float right, float bottom) {
    bounds = {left, top, right, bottom};
    if (gone) return;

    float cl = left + pad_l;
    float ct = top + pad_t;
    float cr = right - pad_r;
    float cb = bottom - pad_b;
    float cw = std::max(0.0f, cr - cl);
    float ch = std::max(0.0f, cb - ct);

    if (type == ViewType::LinearLayout) {
        if (orientation == Orientation::Vertical) {
            float y = ct;
            for (auto& c : children) {
                if (c->gone) continue;
                float x = cl + c->mar_l;
                if ((gravity & 0x01) != 0) {
                    x = cl + std::max(0.0f, (cw - c->measured_w) * 0.5f);
                } else if ((gravity & 0x05) == 0x05) {
                    x = cr - c->mar_r - c->measured_w;
                }
                y += c->mar_t;
                c->layout(x, y, x + c->measured_w, y + c->measured_h);
                y += c->measured_h + c->mar_b;
            }
        } else {
            float x = cl;
            for (auto& c : children) {
                if (c->gone) continue;
                float y = ct + c->mar_t;
                if ((gravity & 0x10) != 0) {
                    y = ct + std::max(0.0f, (ch - c->measured_h) * 0.5f);
                }
                x += c->mar_l;
                c->layout(x, y, x + c->measured_w, y + c->measured_h);
                x += c->measured_w + c->mar_r;
            }
        }
    } else if (type == ViewType::ScrollView) {
        float y = ct;
        for (auto& c : children) {
            if (c->gone) continue;
            c->layout(cl + c->mar_l, y + c->mar_t,
                      cl + c->mar_l + c->measured_w, y + c->mar_t + c->measured_h);
            y += c->measured_h + c->mar_t + c->mar_b;
        }
        content_height = y - ct + pad_t + pad_b;
        float max_scroll = std::max(0.0f, content_height - bounds.height());
        scroll_y = std::clamp(scroll_y, 0.0f, max_scroll);
    } else {
        for (auto& c : children) {
            if (c->gone) continue;
            float x = cl + c->mar_l;
            float y = ct + c->mar_t;
            if ((gravity & 0x01) != 0) x = cl + std::max(0.0f, (cw - c->measured_w) * 0.5f);
            if ((gravity & 0x10) != 0) y = ct + std::max(0.0f, (ch - c->measured_h) * 0.5f);
            c->layout(x, y, x + c->measured_w, y + c->measured_h);
        }
    }
}

} // namespace og
