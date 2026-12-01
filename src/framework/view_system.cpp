#include "opengesher/framework.h"
#include <cmath>

namespace og {

namespace {

size_t utf8_codepoints(const std::string& s, size_t start, size_t end) {
    size_t n = 0;
    for (size_t i = start; i < end && i < s.size(); ++i) {
        if ((static_cast<uint8_t>(s[i]) & 0xC0u) != 0x80u) ++n;
    }
    return n;
}

} // namespace

std::shared_ptr<ViewNode> ViewNode::find_by_id(uint32_t target_id) {
    if (id == target_id && target_id != 0) return shared_from_this();
    for (auto& c : children) {
        if (auto found = c->find_by_id(target_id)) return found;
    }
    return nullptr;
}

std::shared_ptr<ViewNode> ViewNode::hit_test(float x, float y) {
    if (gone || !visible || is_guideline) return nullptr;
    if (!bounds.contains(x, y)) return nullptr;

    float cy = y;
    if (type == ViewType::ScrollView) cy += scroll_y;

    if (is_view_switcher) {
        if (displayed_child >= 0 && static_cast<size_t>(displayed_child) < children.size()) {
            if (auto hit = children[displayed_child]->hit_test(x, cy)) return hit;
        }
    } else {
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            if (auto hit = (*it)->hit_test(x, cy)) return hit;
        }
    }

    // Only consume the hit if this view itself is interactive; let non-clickable overlay containers pass through!
    bool interactive = (click_listener != nullptr) || static_cast<bool>(native_on_click) ||
                       type == ViewType::Button || type == ViewType::EditText ||
                       type == ViewType::CheckBox || type == ViewType::Switch;
    return interactive ? shared_from_this() : nullptr;
}

void ViewNode::measure(float avail_w, float avail_h) {
    if (gone || is_guideline) {
        measured_w = 0;
        measured_h = 0;
        return;
    }

    float max_w = std::max(0.0f, avail_w - mar_l - mar_r);
    float max_h = std::max(0.0f, avail_h - mar_t - mar_b);

    auto resolve_dim = [](float lp, float avail, float intrinsic) -> float {
        if (lp == -1.0f) return avail;      // match_parent
        if (lp > 0.0f) return lp;           // explicit non-zero px
        if (lp == 0.0f) return avail;       // 0dp (match_constraint / weighted slot)
        return std::min(avail, intrinsic);  // wrap_content (-2)
    };

    float inner_w = (lp_width > 0.0f) ? std::max(0.0f, lp_width - pad_l - pad_r)
                                      : std::max(0.0f, max_w - pad_l - pad_r);
    float inner_h = (lp_height > 0.0f) ? std::max(0.0f, lp_height - pad_t - pad_b)
                                       : std::max(0.0f, max_h - pad_t - pad_b);

    float intrinsic_w = pad_l + pad_r;
    float intrinsic_h = pad_t + pad_b;

    switch (type) {
        case ViewType::TextView: {
            float approx_char_w = text_size * 0.54f;
            float line_h = text_size * 1.42f;
            const std::string& display = text.empty() ? hint : text;
            int total_lines = 0;
            float widest = 24.0f;
            size_t pos = 0;
            while (pos <= display.size()) {
                size_t nl = display.find('\n', pos);
                size_t end = (nl == std::string::npos) ? display.size() : nl;
                size_t cps = utf8_codepoints(display, pos, end);
                float lw = static_cast<float>(cps) * approx_char_w;
                widest = std::max(widest, std::min(inner_w > 20.0f ? inner_w : lw, lw));
                int wrapped = (inner_w > 20.0f && lw > inner_w)
                                  ? static_cast<int>(std::ceil(lw / inner_w))
                                  : 1;
                total_lines += std::max(1, wrapped);
                if (nl == std::string::npos) break;
                pos = nl + 1;
            }
            if (total_lines == 0) total_lines = 1;
            intrinsic_w += widest + 8.0f;
            intrinsic_h += static_cast<float>(total_lines) * line_h + 4.0f;
            break;
        }
        case ViewType::Button: {
            size_t cps = utf8_codepoints(text, 0, text.size());
            float approx_w = std::max(48.0f, static_cast<float>(cps) * text_size * 0.58f + 24.0f);
            intrinsic_w += approx_w;
            intrinsic_h += std::max(42.0f, text_size * 2.1f);
            break;
        }
        case ViewType::EditText: {
            intrinsic_w += std::max(180.0f, inner_w);
            const std::string& display = text.empty() ? hint : text;
            int lines = 1;
            for (char c : display) if (c == '\n') ++lines;
            intrinsic_h += std::max(46.0f, static_cast<float>(lines) * text_size * 1.5f + 20.0f);
            break;
        }
        case ViewType::CheckBox:
        case ViewType::Switch: {
            size_t cps = utf8_codepoints(text, 0, text.size());
            intrinsic_w += 56.0f + static_cast<float>(cps) * text_size * 0.54f;
            float lw = static_cast<float>(cps) * text_size * 0.54f;
            float avail_txt = std::max(60.0f, inner_w - 60.0f);
            int lines = std::max(1, static_cast<int>(std::ceil(lw / avail_txt)));
            intrinsic_h += std::max(34.0f, static_cast<float>(lines) * (text_size * 1.35f) + 10.0f);
            break;
        }
        case ViewType::ProgressBar: {
            intrinsic_w += std::max(120.0f, inner_w);
            intrinsic_h += 14.0f;
            break;
        }
        case ViewType::ImageView: {
            intrinsic_w += 48.0f;
            intrinsic_h += 48.0f;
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
            int visible_count = 0;
            for (auto& c : children) {
                if (c->gone || c->is_guideline) continue;
                ++visible_count;
                total_weight += c->weight;
                // First pass: for 0dp weighted children, don't let them hog 100% before sharing!
                float saved_w = c->lp_width, saved_h = c->lp_height;
                if (c->weight > 0 && orientation == Orientation::Horizontal && c->lp_width == 0.0f) c->lp_width = -2.0f;
                if (c->weight > 0 && orientation == Orientation::Vertical && c->lp_height == 0.0f) c->lp_height = -2.0f;
                // In Android, a match_parent child inside a wrap_content axis measures as wrap_content!
                if (lp_height == -2.0f && c->lp_height == -1.0f) c->lp_height = -2.0f;
                if (lp_width == -2.0f && c->lp_width == -1.0f) c->lp_width = -2.0f;
                c->measure(inner_w, inner_h);
                c->lp_width = saved_w;
                c->lp_height = saved_h;

                float cw = (c->weight > 0 && orientation == Orientation::Horizontal && c->lp_width == 0.0f) ? 0.0f : (c->measured_w + c->mar_l + c->mar_r);
                float ch = (c->weight > 0 && orientation == Orientation::Vertical && c->lp_height == 0.0f) ? 0.0f : (c->measured_h + c->mar_t + c->mar_b);
                total_w += cw;
                total_h += ch;
                max_cw = std::max(max_cw, c->measured_w + c->mar_l + c->mar_r);
                max_ch = std::max(max_ch, c->measured_h + c->mar_t + c->mar_b);
            }

            // TableRow stretches columns equally; TableLayout stretches visible TableRows equally!
            bool is_table_layout = (tag_name == "TableLayout");
            bool equal_table_cols = (is_table_row && total_weight <= 0.0f && visible_count > 0);
            bool equal_table_rows = (is_table_layout && total_weight <= 0.0f && visible_count > 0 && lp_height != -2.0f);
            if (total_weight > 0.0f || equal_table_cols || equal_table_rows) {
                if (orientation == Orientation::Horizontal) {
                    float fixed_w = 0;
                    if (!equal_table_cols) {
                        for (auto& c : children) {
                            if (!c->gone && !c->is_guideline && c->weight <= 0)
                                fixed_w += c->measured_w + c->mar_l + c->mar_r;
                        }
                    }
                    float rem = std::max(0.0f, inner_w - fixed_w);
                    max_ch = 0;
                    for (auto& c : children) {
                        if (c->gone || c->is_guideline) continue;
                        if (equal_table_cols || c->weight > 0) {
                            float frac = equal_table_cols ? (1.0f / visible_count) : (c->weight / total_weight);
                            float share = rem * frac;
                            float saved_w = c->lp_width, saved_h = c->lp_height;
                            c->lp_width = -1.0f;
                            if (lp_height == -2.0f && c->lp_height == -1.0f) c->lp_height = -2.0f;
                            c->measure(share, inner_h);
                            c->lp_width = saved_w;
                            c->lp_height = saved_h;
                            c->measured_w = std::max(0.0f, share - c->mar_l - c->mar_r);
                        }
                        max_ch = std::max(max_ch, c->measured_h + c->mar_t + c->mar_b);
                    }
                    total_w = inner_w;
                } else {
                    float fixed_h = 0;
                    if (!equal_table_rows) {
                        for (auto& c : children) {
                            if (!c->gone && !c->is_guideline && c->weight <= 0)
                                fixed_h += c->measured_h + c->mar_t + c->mar_b;
                        }
                    }
                    float rem = std::max(0.0f, inner_h - fixed_h);
                    max_cw = 0;
                    for (auto& c : children) {
                        if (c->gone || c->is_guideline) continue;
                        if (equal_table_rows || c->weight > 0) {
                            float frac = equal_table_rows ? (1.0f / visible_count) : (c->weight / total_weight);
                            float share = rem * frac;
                            float saved = c->lp_height;
                            c->lp_height = -1.0f;
                            c->measure(inner_w, share);
                            c->lp_height = saved;
                            c->measured_h = std::max(0.0f, share - c->mar_t - c->mar_b);
                        }
                        max_cw = std::max(max_cw, c->measured_w + c->mar_l + c->mar_r);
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
                // If child requests match_parent (-1), measure against viewport inner_h instead of 10000px!
                float ch_avail = (c->lp_height == -1.0f) ? inner_h : 10000.0f;
                c->measure(inner_w, ch_avail);
                child_h = std::max(child_h, c->measured_h + c->mar_t + c->mar_b);
            }
            content_height = child_h + pad_t + pad_b;
            intrinsic_w = max_w;
            intrinsic_h = (lp_height == -1.0f) ? max_h : std::min(max_h, content_height);
            break;
        }
        default: { // FrameLayout / ConstraintLayout / ViewSwitcher / RelativeLayout / View
            float max_cw = 0, max_ch = 0;
            std::unordered_map<uint32_t, float> cl_top, cl_bot;
            for (size_t i = 0; i < children.size(); ++i) {
                auto& c = children[i];
                if (c->gone || c->is_guideline) continue;
                if (is_view_switcher && static_cast<int>(i) != displayed_child) continue;
                c->measure(inner_w, inner_h);
                max_cw = std::max(max_cw, c->measured_w + c->mar_l + c->mar_r);
                max_ch = std::max(max_ch, c->measured_h + c->mar_t + c->mar_b);
            }
            if (is_constraint_layout && lp_height == -2.0f) {
                for (int pass = 0; pass < 2; ++pass) {
                    for (auto& c : children) {
                        if (c->gone || c->is_guideline) continue;
                        float cy1 = c->mar_t;
                        if (c->constraint_top_to_top == 0xFFFFFFFFu) {
                            cy1 = c->mar_t;
                        } else if (auto it = cl_top.find(c->constraint_top_to_top); it != cl_top.end()) {
                            cy1 = it->second + c->mar_t;
                        }
                        if (c->constraint_top_to_bottom != 0) {
                            if (auto it = cl_bot.find(c->constraint_top_to_bottom); it != cl_bot.end()) {
                                cy1 = it->second + c->mar_t;
                            }
                        }
                        float cy2 = cy1 + c->measured_h;
                        if (c->id != 0) {
                            cl_top[c->id] = cy1;
                            cl_bot[c->id] = cy2;
                        }
                        max_ch = std::max(max_ch, cy2 + c->mar_b);
                    }
                }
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
                if (c->gone || c->is_guideline) continue;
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
                if (c->gone || c->is_guideline) continue;
                float y = ct + c->mar_t;
                if ((gravity & 0x10) != 0) {
                    y = ct + std::max(0.0f, (ch - c->measured_h) * 0.5f);
                }
                x += c->mar_l;
                float ch_h = (c->lp_height == -1.0f || c->lp_height == 0.0f) ? std::max(0.0f, ch - c->mar_t - c->mar_b) : c->measured_h;
                c->layout(x, y, x + c->measured_w, y + ch_h);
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
    } else if (is_constraint_layout) {
        // 1. Place Guidelines first (horizontal/vertical percentage anchors)
        std::unordered_map<uint32_t, RectF> id_rects;
        for (auto& c : children) {
            if (c->is_guideline && c->id != 0 && c->guide_percent >= 0.0f) {
                if (c->orientation == Orientation::Horizontal) {
                    float gy = ct + ch * c->guide_percent;
                    c->bounds = {cl, gy, cr, gy};
                } else {
                    float gx = cl + cw * c->guide_percent;
                    c->bounds = {gx, ct, gx, cb};
                }
                id_rects[c->id] = c->bounds;
            }
        }
        // 2. Two-pass constraint resolution for sibling references
        for (int pass = 0; pass < 2; ++pass) {
            for (auto& c : children) {
                if (c->gone || c->is_guideline) continue;
                float x1 = cl + c->mar_l;
                float x2 = x1 + c->measured_w;
                float y1 = ct + c->mar_t;
                float y2 = y1 + c->measured_h;

                bool has_l = false, has_r = false, has_t = false, has_b = false;
                if (c->constraint_start_to_start == 0xFFFFFFFFu) { x1 = cl + c->mar_l; has_l = true; }
                else if (auto it = id_rects.find(c->constraint_start_to_start); it != id_rects.end()) { x1 = it->second.left + c->mar_l; has_l = true; }
                if (c->constraint_start_to_end != 0) {
                    if (auto it = id_rects.find(c->constraint_start_to_end); it != id_rects.end()) { x1 = it->second.right + c->mar_l; has_l = true; }
                }
                if (c->constraint_end_to_end == 0xFFFFFFFFu) { x2 = cr - c->mar_r; has_r = true; }
                else if (auto it = id_rects.find(c->constraint_end_to_end); it != id_rects.end()) { x2 = it->second.right - c->mar_r; has_r = true; }
                if (c->constraint_end_to_start != 0) {
                    if (auto it = id_rects.find(c->constraint_end_to_start); it != id_rects.end()) { x2 = it->second.left - c->mar_r; has_r = true; }
                }

                if (c->constraint_top_to_top == 0xFFFFFFFFu) { y1 = ct + c->mar_t; has_t = true; }
                else if (auto it = id_rects.find(c->constraint_top_to_top); it != id_rects.end()) { y1 = it->second.top + c->mar_t; has_t = true; }
                if (c->constraint_top_to_bottom != 0) {
                    if (auto it = id_rects.find(c->constraint_top_to_bottom); it != id_rects.end()) { y1 = it->second.bottom + c->mar_t; has_t = true; }
                }
                if (c->constraint_bottom_to_bottom == 0xFFFFFFFFu) { y2 = cb - c->mar_b; has_b = true; }
                else if (auto it = id_rects.find(c->constraint_bottom_to_bottom); it != id_rects.end()) { y2 = it->second.bottom - c->mar_b; has_b = true; }
                if (c->constraint_bottom_to_top != 0) {
                    if (auto it = id_rects.find(c->constraint_bottom_to_top); it != id_rects.end()) { y2 = it->second.top - c->mar_b; has_b = true; }
                }

                // Resolve fixed / wrap sizes vs 0dp match_constraint spans
                if (c->lp_width != 0.0f && c->lp_width != -1.0f) {
                    if (has_l && has_r) { float mid = (x1 + x2) * 0.5f; x1 = mid - c->measured_w * 0.5f; x2 = x1 + c->measured_w; }
                    else if (has_r && !has_l) { x1 = x2 - c->measured_w; }
                    else { x2 = x1 + c->measured_w; }
                } else if (!has_r) {
                    x2 = cr - c->mar_r;
                }
                if (c->lp_height != 0.0f && c->lp_height != -1.0f) {
                    bool has_below_dep = false;
                    if (c->id != 0) {
                        for (const auto& s : children) {
                            if (s && !s->gone && s->constraint_top_to_bottom == c->id) {
                                has_below_dep = true;
                                break;
                            }
                        }
                    }
                    if (has_t && has_b && !has_below_dep && y2 > y1 + c->measured_h) {
                        float mid = (y1 + y2) * 0.5f;
                        y1 = mid - c->measured_h * 0.5f;
                        y2 = y1 + c->measured_h;
                    } else if (has_b && !has_t) {
                        y1 = y2 - c->measured_h;
                    } else {
                        y2 = y1 + c->measured_h;
                    }
                } else if (!has_b) {
                    y2 = cb - c->mar_b;
                }

                float fw = std::max(0.0f, x2 - x1);
                float fh = std::max(0.0f, y2 - y1);
                if (pass == 1) {
                    c->measure(fw + c->mar_l + c->mar_r, fh + c->mar_t + c->mar_b);
                    c->layout(x1, y1, x2, y2);
                } else {
                    c->bounds = {x1, y1, x2, y2};
                }
                if (c->id != 0) id_rects[c->id] = c->bounds;
            }
        }
    } else {
        for (size_t i = 0; i < children.size(); ++i) {
            auto& c = children[i];
            if (c->gone || c->is_guideline) continue;
            if (is_view_switcher && static_cast<int>(i) != displayed_child) continue;
            float x = cl + c->mar_l;
            float y = ct + c->mar_t;
            if ((c->gravity & 0x05) == 0x05 || (gravity & 0x05) == 0x05) x = cr - c->mar_r - c->measured_w;
            else if ((c->gravity & 0x01) != 0 || (gravity & 0x01) != 0) x = cl + std::max(0.0f, (cw - c->measured_w) * 0.5f);
            if ((c->gravity & 0x50) == 0x50 || (gravity & 0x50) == 0x50) y = cb - c->mar_b - c->measured_h;
            else if ((c->gravity & 0x10) != 0 || (gravity & 0x10) != 0) y = ct + std::max(0.0f, (ch - c->measured_h) * 0.5f);
            c->layout(x, y, x + c->measured_w, y + c->measured_h);
        }
    }
}

} // namespace og
