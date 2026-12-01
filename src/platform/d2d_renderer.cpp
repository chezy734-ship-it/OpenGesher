#include "opengesher/platform.h"
#include <cmath>
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <cstdlib>

namespace og {

namespace {

// Lightweight SVG / Android VectorDrawable pathData parser -> ID2D1GeometrySink
void populate_svg_geometry(const std::string& d, float ox, float oy, float sx, float sy, ID2D1GeometrySink* sink) {
    size_t i = 0, n = d.size();
    auto skip_sep = [&]() {
        while (i < n && (std::isspace(static_cast<unsigned char>(d[i])) || d[i] == ',')) ++i;
    };
    auto has_num = [&]() -> bool {
        skip_sep();
        if (i >= n) return false;
        char c = d[i];
        return std::isdigit(static_cast<unsigned char>(c)) || c == '-' || c == '+' || c == '.';
    };
    auto read_num = [&]() -> float {
        skip_sep();
        if (i >= n) return 0.0f;
        const char* start = d.c_str() + i;
        char* end = nullptr;
        float val = std::strtof(start, &end);
        if (end && end > start) i = static_cast<size_t>(end - d.c_str());
        else ++i;
        return val;
    };
    auto pt = [&](float x, float y) -> D2D1_POINT_2F {
        return D2D1::Point2F(ox + x * sx, oy + y * sy);
    };

    float cx = 0, cy = 0, start_x = 0, start_y = 0, last_ctrl_x = 0, last_ctrl_y = 0;
    bool in_fig = false;
    char cmd = 0;

    while (i < n) {
        skip_sep();
        if (i >= n) break;
        if (std::isalpha(static_cast<unsigned char>(d[i]))) {
            cmd = d[i++];
        } else if (!cmd) {
            ++i;
            continue;
        }

        if (cmd == 'Z' || cmd == 'z') {
            if (in_fig) {
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                in_fig = false;
            }
            cx = start_x; cy = start_y;
            cmd = 0;
            continue;
        }

        bool rel = std::islower(static_cast<unsigned char>(cmd)) != 0;
        char u = static_cast<char>(std::toupper(static_cast<unsigned char>(cmd)));

        do {
            if (u == 'M') {
                float x = read_num(), y = read_num();
                if (rel) { x += cx; y += cy; }
                if (in_fig) sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->BeginFigure(pt(x, y), D2D1_FIGURE_BEGIN_FILLED);
                in_fig = true;
                cx = start_x = last_ctrl_x = x;
                cy = start_y = last_ctrl_y = y;
                u = 'L'; // Subsequent coordinate pairs after M/m are implicit L/l
            } else if (u == 'L') {
                float x = read_num(), y = read_num();
                if (rel) { x += cx; y += cy; }
                if (!in_fig) { sink->BeginFigure(pt(cx, cy), D2D1_FIGURE_BEGIN_FILLED); in_fig = true; }
                sink->AddLine(pt(x, y));
                cx = last_ctrl_x = x; cy = last_ctrl_y = y;
            } else if (u == 'H') {
                float x = read_num();
                if (rel) x += cx;
                if (!in_fig) { sink->BeginFigure(pt(cx, cy), D2D1_FIGURE_BEGIN_FILLED); in_fig = true; }
                sink->AddLine(pt(x, cy));
                cx = last_ctrl_x = x; last_ctrl_y = cy;
            } else if (u == 'V') {
                float y = read_num();
                if (rel) y += cy;
                if (!in_fig) { sink->BeginFigure(pt(cx, cy), D2D1_FIGURE_BEGIN_FILLED); in_fig = true; }
                sink->AddLine(pt(cx, y));
                cy = last_ctrl_y = y; last_ctrl_x = cx;
            } else if (u == 'C') {
                float x1 = read_num(), y1 = read_num();
                float x2 = read_num(), y2 = read_num();
                float x = read_num(), y = read_num();
                if (rel) { x1 += cx; y1 += cy; x2 += cx; y2 += cy; x += cx; y += cy; }
                if (!in_fig) { sink->BeginFigure(pt(cx, cy), D2D1_FIGURE_BEGIN_FILLED); in_fig = true; }
                sink->AddBezier(D2D1::BezierSegment(pt(x1, y1), pt(x2, y2), pt(x, y)));
                last_ctrl_x = x2; last_ctrl_y = y2; cx = x; cy = y;
            } else if (u == 'S') {
                float x1 = 2 * cx - last_ctrl_x, y1 = 2 * cy - last_ctrl_y;
                float x2 = read_num(), y2 = read_num();
                float x = read_num(), y = read_num();
                if (rel) { x2 += cx; y2 += cy; x += cx; y += cy; }
                if (!in_fig) { sink->BeginFigure(pt(cx, cy), D2D1_FIGURE_BEGIN_FILLED); in_fig = true; }
                sink->AddBezier(D2D1::BezierSegment(pt(x1, y1), pt(x2, y2), pt(x, y)));
                last_ctrl_x = x2; last_ctrl_y = y2; cx = x; cy = y;
            } else if (u == 'Q') {
                float x1 = read_num(), y1 = read_num();
                float x = read_num(), y = read_num();
                if (rel) { x1 += cx; y1 += cy; x += cx; y += cy; }
                if (!in_fig) { sink->BeginFigure(pt(cx, cy), D2D1_FIGURE_BEGIN_FILLED); in_fig = true; }
                sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pt(x1, y1), pt(x, y)));
                last_ctrl_x = x1; last_ctrl_y = y1; cx = x; cy = y;
            } else if (u == 'A') {
                float rx = std::fabs(read_num()), ry = std::fabs(read_num());
                float rot = read_num();
                float large_f = read_num(), sweep_f = read_num();
                float x = read_num(), y = read_num();
                if (rel) { x += cx; y += cy; }
                if (!in_fig) { sink->BeginFigure(pt(cx, cy), D2D1_FIGURE_BEGIN_FILLED); in_fig = true; }
                sink->AddArc(D2D1::ArcSegment(
                    pt(x, y), D2D1::SizeF(rx * sx, ry * sy), rot,
                    sweep_f != 0.0f ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                    large_f != 0.0f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                cx = last_ctrl_x = x; cy = last_ctrl_y = y;
            } else {
                break;
            }
        } while (has_num());
    }
    if (in_fig) sink->EndFigure(D2D1_FIGURE_END_OPEN);
}

} // namespace

struct D2DRenderer::Impl {
    HWND hwnd = nullptr;
    ID2D1Factory* d2d_factory = nullptr;
    ID2D1RenderTarget* active_rt = nullptr;
    ID2D1HwndRenderTarget* hwnd_rt = nullptr;
    IDWriteFactory* dw_factory = nullptr;
    IWICImagingFactory* wic_factory = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;

    std::unordered_map<std::string, ID2D1Bitmap*> bitmap_cache;
    std::unordered_map<uint32_t, IDWriteTextFormat*> text_format_cache;
    static constexpr size_t MAX_CACHED_BITMAPS = 32;
    float zoom_scale = 1.0f;

    ~Impl() {
        discard_device_resources();
        for (auto& [_, tf] : text_format_cache) if (tf) tf->Release();
        text_format_cache.clear();
        if (wic_factory) wic_factory->Release();
        if (dw_factory) dw_factory->Release();
        if (d2d_factory) d2d_factory->Release();
    }

    void discard_device_resources() {
        for (auto& [_, bm] : bitmap_cache) if (bm) bm->Release();
        bitmap_cache.clear();
        if (brush) { brush->Release(); brush = nullptr; }
        if (hwnd_rt) { hwnd_rt->Release(); hwnd_rt = nullptr; }
        active_rt = nullptr;
    }

    bool ensure_device_resources() {
        if (hwnd_rt) {
            active_rt = hwnd_rt;
            return true;
        }
        if (!hwnd || !d2d_factory) return false;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        D2D1_SIZE_U sz = D2D1::SizeU(std::max<LONG>(1, rc.right - rc.left),
                                     std::max<LONG>(1, rc.bottom - rc.top));
        HDC sdc = GetDC(hwnd);
        float sys_dpi = sdc ? static_cast<float>(GetDeviceCaps(sdc, LOGPIXELSX)) : 96.0f;
        if (sdc) ReleaseDC(hwnd, sdc);
        float eff_dpi = sys_dpi * std::clamp(zoom_scale, 0.50f, 2.50f);

        HRESULT hr = d2d_factory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), eff_dpi, eff_dpi),
            D2D1::HwndRenderTargetProperties(hwnd, sz),
            &hwnd_rt);
        if (FAILED(hr)) return false;
        active_rt = hwnd_rt;
        hwnd_rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &brush);
        return true;
    }

    D2D1_COLOR_F argb_to_d2d(uint32_t argb) const {
        float a = ((argb >> 24) & 0xFF) / 255.0f;
        float r = ((argb >> 16) & 0xFF) / 255.0f;
        float g = ((argb >> 8) & 0xFF) / 255.0f;
        float b = (argb & 0xFF) / 255.0f;
        return D2D1::ColorF(r, g, b, a);
    }

    ID2D1Bitmap* decode_bitmap(const std::string& key, const std::vector<uint8_t>& bytes) {
        if (bytes.empty() || !wic_factory || !active_rt) return nullptr;
        auto it = bitmap_cache.find(key);
        if (it != bitmap_cache.end()) return it->second;

        IWICStream* stream = nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* conv = nullptr;
        ID2D1Bitmap* bmp = nullptr;

        if (SUCCEEDED(wic_factory->CreateStream(&stream))) {
            if (SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) &&
                SUCCEEDED(wic_factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) &&
                SUCCEEDED(decoder->GetFrame(0, &frame)) &&
                SUCCEEDED(wic_factory->CreateFormatConverter(&conv)) &&
                SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                active_rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
            }
        }
        if (conv) conv->Release();
        if (frame) frame->Release();
        if (decoder) decoder->Release();
        if (stream) stream->Release();

        if (bitmap_cache.size() >= MAX_CACHED_BITMAPS) {
            for (auto& [_, old_bm] : bitmap_cache) if (old_bm) old_bm->Release();
            bitmap_cache.clear();
        }
        bitmap_cache[key] = bmp;
        return bmp;
    }

    IDWriteTextFormat* get_text_format(float size, bool bold, bool center) {
        if (!dw_factory) return nullptr;
        uint32_t sz_i = static_cast<uint32_t>(std::clamp(size, 10.0f, 96.0f) + 0.5f);
        uint32_t key = (sz_i << 2) | (bold ? 2u : 0u) | (center ? 1u : 0u);
        auto it = text_format_cache.find(key);
        if (it != text_format_cache.end()) return it->second;

        IDWriteTextFormat* fmt = nullptr;
        HRESULT hr = dw_factory->CreateTextFormat(
            L"Segoe UI", nullptr,
            bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_REGULAR,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            static_cast<float>(sz_i), L"", &fmt);
        if (FAILED(hr) || !fmt) return nullptr;
        if (center) {
            fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        } else {
            fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
        text_format_cache[key] = fmt;
        return fmt;
    }

    void draw_text(const std::string& utf8, const D2D1_RECT_F& rect, float size, bool bold, uint32_t color, bool center) {
        if (!dw_factory || !active_rt || !brush || utf8.empty()) return;
        if (rect.right <= rect.left + 1.0f || rect.bottom <= rect.top + 1.0f) return;
        IDWriteTextFormat* fmt = get_text_format(size, bold, center);
        if (!fmt) return;
        std::wstring w = utf8_to_wide(utf8);
        brush->SetColor(argb_to_d2d(color));
        active_rt->DrawText(w.c_str(), static_cast<UINT32>(w.size()), fmt, rect, brush,
                            D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    void draw_vector_drawable(const ViewNode& n, const D2D1_RECT_F& rc) {
        if (!d2d_factory || !active_rt || !brush || n.vector_paths.empty()) return;
        float box_w = rc.right - rc.left - n.pad_l - n.pad_r;
        float box_h = rc.bottom - rc.top - n.pad_t - n.pad_b;
        float icon_sz = std::min({box_w, box_h, 36.0f});
        if (icon_sz <= 2.0f) return;
        float ox = rc.left + n.pad_l + (box_w - icon_sz) * 0.5f;
        float oy = rc.top + n.pad_t + (box_h - icon_sz) * 0.5f;
        float sx = icon_sz / std::max(1.0f, n.vector_vp_w);
        float sy = icon_sz / std::max(1.0f, n.vector_vp_h);

        for (const auto& vp : n.vector_paths) {
            ID2D1PathGeometry* geom = nullptr;
            if (FAILED(d2d_factory->CreatePathGeometry(&geom)) || !geom) continue;
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(geom->Open(&sink)) && sink) {
                sink->SetFillMode(D2D1_FILL_MODE_WINDING);
                populate_svg_geometry(vp.path_data, ox, oy, sx, sy, sink);
                sink->Close();
                sink->Release();
                uint32_t col = (n.tint_color >> 24) > 0 ? n.tint_color : vp.fill_color;
                brush->SetColor(argb_to_d2d(col));
                active_rt->FillGeometry(geom, brush);
            }
            geom->Release();
        }
    }

    void render_node(const std::shared_ptr<ViewNode>& n, float y_offset) {
        if (!n || n->gone || !n->visible || n->is_guideline) return;
        D2D1_RECT_F rc = D2D1::RectF(n->bounds.left, n->bounds.top - y_offset,
                                     n->bounds.right, n->bounds.bottom - y_offset);
        if (rc.right <= rc.left || rc.bottom <= rc.top) return;

        // Background
        if ((n->bg_color >> 24) > 0) {
            uint32_t bg = n->bg_color;
            if (n->pressed) {
                uint32_t a = (bg >> 24) & 0xFF;
                uint32_t r = ((bg >> 16) & 0xFF) * 85 / 100;
                uint32_t g = ((bg >> 8) & 0xFF) * 85 / 100;
                uint32_t b = (bg & 0xFF) * 85 / 100;
                bg = (a << 24) | (r << 16) | (g << 8) | b;
            }
            brush->SetColor(argb_to_d2d(bg));
            if (n->corner_radius > 0.0f) {
                active_rt->FillRoundedRectangle(D2D1::RoundedRect(rc, n->corner_radius, n->corner_radius), brush);
            } else {
                active_rt->FillRectangle(rc, brush);
            }
        }

        // Widget-specific rendering
        switch (n->type) {
            case ViewType::TextView: {
                D2D1_RECT_F tr = D2D1::RectF(rc.left + n->pad_l, rc.top + n->pad_t,
                                             rc.right - n->pad_r, rc.bottom - n->pad_b);
                draw_text(n->text, tr, n->text_size, n->text_bold, n->text_color, (n->gravity & 0x01) != 0);
                break;
            }
            case ViewType::Button: {
                draw_text(n->text, rc, n->text_size, true, n->text_color, true);
                break;
            }
            case ViewType::EditText: {
                D2D1_RECT_F box = D2D1::RectF(rc.left + 2.0f, rc.top + 2.0f, rc.right - 2.0f, rc.bottom - 2.0f);
                brush->SetColor(argb_to_d2d(n->focused ? 0xFF2563EB : 0xFFCBD5E1));
                active_rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 8.0f, 8.0f), brush, n->focused ? 2.0f : 1.0f);
                D2D1_RECT_F tr = D2D1::RectF(box.left + std::max(10.0f, n->pad_l), box.top + std::max(8.0f, n->pad_t),
                                             box.right - std::max(10.0f, n->pad_r), box.bottom - std::max(8.0f, n->pad_b));
                bool show_hint = n->text.empty();
                std::string disp = show_hint ? (n->focused ? ("| " + n->hint) : n->hint)
                                             : (n->focused ? (n->text + "|") : n->text);
                draw_text(disp, tr, n->text_size, false, show_hint ? 0xFF94A3B8 : n->text_color, false);
                break;
            }
            case ViewType::CheckBox: {
                float box_sz = 20.0f;
                float cy = (rc.top + rc.bottom) * 0.5f;
                D2D1_RECT_F box = D2D1::RectF(rc.left + 6, cy - box_sz * 0.5f, rc.left + 6 + box_sz, cy + box_sz * 0.5f);
                if (n->checked) {
                    brush->SetColor(argb_to_d2d(0xFF2563EB));
                    active_rt->FillRoundedRectangle(D2D1::RoundedRect(box, 4, 4), brush);
                    draw_text("✓", box, 14.0f, true, 0xFFFFFFFF, true);
                } else {
                    brush->SetColor(argb_to_d2d(0xFF64748B));
                    active_rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 4, 4), brush, 2.0f);
                }
                D2D1_RECT_F tr = D2D1::RectF(box.right + 10, rc.top, rc.right, rc.bottom);
                draw_text(n->text, tr, n->text_size, false, n->text_color, false);
                break;
            }
            case ViewType::Switch: {
                float cy = (rc.top + rc.bottom) * 0.5f;
                D2D1_RECT_F track = D2D1::RectF(rc.left + 4, cy - 11, rc.left + 46, cy + 11);
                brush->SetColor(argb_to_d2d(n->checked ? 0xFF2563EB : 0xFFCBD5E1));
                active_rt->FillRoundedRectangle(D2D1::RoundedRect(track, 11, 11), brush);
                float kx = n->checked ? (track.right - 11) : (track.left + 11);
                brush->SetColor(argb_to_d2d(0xFFFFFFFF));
                active_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, cy), 8.5f, 8.5f), brush);
                D2D1_RECT_F tr = D2D1::RectF(track.right + 10, rc.top + 3, rc.right, rc.bottom - 2);
                draw_text(n->text, tr, n->text_size, false, n->text_color, false);
                break;
            }
            case ViewType::ProgressBar: {
                float cy = (rc.top + rc.bottom) * 0.5f;
                D2D1_RECT_F track = D2D1::RectF(rc.left, cy - 4, rc.right, cy + 4);
                brush->SetColor(argb_to_d2d(0xFFE2E8F0));
                active_rt->FillRoundedRectangle(D2D1::RoundedRect(track, 4, 4), brush);
                float pct = std::clamp(static_cast<float>(n->progress) / std::max(1, n->max_progress), 0.0f, 1.0f);
                D2D1_RECT_F fill = D2D1::RectF(rc.left, cy - 4, rc.left + (rc.right - rc.left) * pct, cy + 4);
                brush->SetColor(argb_to_d2d(0xFF2563EB));
                active_rt->FillRoundedRectangle(D2D1::RoundedRect(fill, 4, 4), brush);
                break;
            }
            case ViewType::ImageView: {
                if (!n->vector_paths.empty()) {
                    draw_vector_drawable(*n, rc);
                } else if (auto* bmp = decode_bitmap(n->image_path, n->image_bytes)) {
                    auto bsz = bmp->GetSize();
                    float bw = std::max(1.0f, bsz.width), bh = std::max(1.0f, bsz.height);
                    float rw = rc.right - rc.left, rh = rc.bottom - rc.top;
                    float sc = std::min({rw / bw, rh / bh, 3.0f});
                    float dw = bw * sc, dh = bh * sc;
                    D2D1_RECT_F drc = D2D1::RectF(rc.left + (rw - dw) * 0.5f, rc.top + (rh - dh) * 0.5f,
                                                  rc.left + (rw + dw) * 0.5f, rc.top + (rh + dh) * 0.5f);
                    active_rt->DrawBitmap(bmp, drc);
                } else if (!n->image_path.empty()) {
                    brush->SetColor(argb_to_d2d(0xFFE2E8F0));
                    active_rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8, 8), brush);
                }
                break;
            }
            case ViewType::WebView: {
                brush->SetColor(argb_to_d2d(0xFFF1F5F9));
                active_rt->FillRectangle(rc, brush);
                brush->SetColor(argb_to_d2d(0xFFCBD5E1));
                active_rt->DrawRectangle(rc, brush, 1.0f);
                std::string label = "WebView2: " + (!n->web_url.empty() ? n->web_url : "HTML Content");
                draw_text(label, rc, 14.0f, false, 0xFF334155, true);
                break;
            }
            case ViewType::GLSurfaceView: {
                brush->SetColor(argb_to_d2d(0xFF0F172A));
                active_rt->FillRectangle(rc, brush);
                if (!n->image_bytes.empty()) {
                    if (auto* bmp = decode_bitmap(n->image_path, n->image_bytes)) {
                        float rw = rc.right - rc.left, rh = rc.bottom - rc.top;
                        float sz = std::min({rw, rh, 96.0f});
                        float cx = rc.left + rw * 0.5f, cy = rc.top + rh * 0.34f;
                        active_rt->DrawBitmap(bmp, D2D1::RectF(cx - sz * 0.5f, cy - sz * 0.5f, cx + sz * 0.5f, cy + sz * 0.5f));
                    }
                }
                break;
            }
            default:
                break;
        }

        if (n->type == ViewType::ScrollView) {
            active_rt->PushAxisAlignedClip(rc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (const auto& c : n->children) render_node(c, y_offset + n->scroll_y);
            // Subtle vertical scrollbar thumb if content exceeds viewport
            float vh = rc.bottom - rc.top;
            if (n->content_height > vh + 4.0f) {
                float thumb_h = std::max(28.0f, vh * (vh / n->content_height));
                float max_sc = std::max(1.0f, n->content_height - vh);
                float thumb_y = rc.top + (vh - thumb_h) * std::clamp(n->scroll_y / max_sc, 0.0f, 1.0f);
                D2D1_RECT_F sb = D2D1::RectF(rc.right - 5.5f, thumb_y + 2.0f, rc.right - 1.5f, thumb_y + thumb_h - 2.0f);
                brush->SetColor(D2D1::ColorF(0.39f, 0.45f, 0.55f, 0.45f));
                active_rt->FillRoundedRectangle(D2D1::RoundedRect(sb, 2.0f, 2.0f), brush);
            }
            active_rt->PopAxisAlignedClip();
        } else if (n->is_view_switcher) {
            if (n->displayed_child >= 0 && static_cast<size_t>(n->displayed_child) < n->children.size()) {
                render_node(n->children[n->displayed_child], y_offset);
            }
        } else {
            for (const auto& c : n->children) render_node(c, y_offset);
        }
    }

    void render_scene(const AndroidRuntime& runtime) {
        active_rt->BeginDraw();
        active_rt->Clear(D2D1::ColorF(0.97f, 0.98f, 0.99f, 1.0f));

        if (auto root = runtime.root_view()) {
            render_node(root, 0.0f);
        }

        // Floating Android Toast overlay
        std::string toast = runtime.active_toast();
        if (!toast.empty()) {
            auto sz = active_rt->GetSize();
            float tw = std::min(sz.width - 40.0f, std::max(180.0f, static_cast<float>(toast.size()) * 9.5f + 36.0f));
            float th = 42.0f;
            D2D1_RECT_F tr = D2D1::RectF((sz.width - tw) * 0.5f, sz.height - th - 28.0f,
                                         (sz.width + tw) * 0.5f, sz.height - 28.0f);
            brush->SetColor(D2D1::ColorF(0.10f, 0.12f, 0.16f, 0.92f));
            active_rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 21.0f, 21.0f), brush);
            draw_text(toast, tr, 14.0f, false, 0xFFFFFFFF, true);
        }
    }
};

D2DRenderer::D2DRenderer() : impl_(std::make_unique<Impl>()) {}
D2DRenderer::~D2DRenderer() = default;

bool D2DRenderer::initialize(void* hwnd) {
    impl_->hwnd = static_cast<HWND>(hwnd);
    if (!impl_->d2d_factory) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &impl_->d2d_factory);
    if (!impl_->dw_factory) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                reinterpret_cast<IUnknown**>(&impl_->dw_factory));
    if (!impl_->wic_factory) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                              IID_PPV_ARGS(&impl_->wic_factory));
    return impl_->d2d_factory != nullptr;
}

void D2DRenderer::resize(uint32_t width, uint32_t height) {
    if (impl_->hwnd_rt && width > 0 && height > 0) {
        impl_->hwnd_rt->Resize(D2D1::SizeU(width, height));
    }
}

void D2DRenderer::render(const AndroidRuntime& runtime) {
    if (!impl_->ensure_device_resources()) return;
    impl_->render_scene(runtime);
    HRESULT hr = impl_->active_rt->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        impl_->discard_device_resources();
    }
}

void D2DRenderer::set_zoom_scale(float zoom) {
    impl_->zoom_scale = std::clamp(zoom, 0.50f, 2.50f);
    if (impl_->hwnd_rt) {
        HDC sdc = GetDC(impl_->hwnd);
        float sys_dpi = sdc ? static_cast<float>(GetDeviceCaps(sdc, LOGPIXELSX)) : 96.0f;
        if (sdc) ReleaseDC(impl_->hwnd, sdc);
        float eff_dpi = sys_dpi * impl_->zoom_scale;
        impl_->hwnd_rt->SetDpi(eff_dpi, eff_dpi);
    }
}

float D2DRenderer::zoom_scale() const {
    return impl_->zoom_scale;
}

bool D2DRenderer::render_to_png(const AndroidRuntime& runtime, const std::string& png_path, uint32_t width, uint32_t height) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!initialize(nullptr) || !impl_->wic_factory) return false;

    HDC screen_dc = GetDC(nullptr);
    float sys_dpi = screen_dc ? static_cast<float>(GetDeviceCaps(screen_dc, LOGPIXELSX)) : 96.0f;
    if (screen_dc) ReleaseDC(nullptr, screen_dc);
    float scale = std::max(1.0f, sys_dpi / 96.0f);
    float eff_dpi = sys_dpi * std::clamp(impl_->zoom_scale, 0.50f, 2.50f);
    uint32_t px_w = static_cast<uint32_t>(std::lround(width * scale));
    uint32_t px_h = static_cast<uint32_t>(std::lround(height * scale));

    IWICBitmap* wic_bmp = nullptr;
    if (FAILED(impl_->wic_factory->CreateBitmap(px_w, px_h, GUID_WICPixelFormat32bppPBGRA,
                                                WICBitmapCacheOnDemand, &wic_bmp)) || !wic_bmp) {
        return false;
    }
    wic_bmp->SetResolution(eff_dpi, eff_dpi);

    ID2D1RenderTarget* wic_rt = nullptr;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        eff_dpi, eff_dpi);
    if (FAILED(impl_->d2d_factory->CreateWicBitmapRenderTarget(wic_bmp, props, &wic_rt)) || !wic_rt) {
        wic_bmp->Release();
        return false;
    }

    ID2D1SolidColorBrush* old_brush = impl_->brush;
    ID2D1RenderTarget* old_rt = impl_->active_rt;
    for (auto& [_, bm] : impl_->bitmap_cache) if (bm) bm->Release();
    impl_->bitmap_cache.clear();

    wic_rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &impl_->brush);
    impl_->active_rt = wic_rt;
    impl_->render_scene(runtime);
    HRESULT hr = wic_rt->EndDraw();

    for (auto& [_, bm] : impl_->bitmap_cache) if (bm) bm->Release();
    impl_->bitmap_cache.clear();
    if (impl_->brush) impl_->brush->Release();
    impl_->brush = old_brush;
    impl_->active_rt = old_rt;
    wic_rt->Release();

    if (FAILED(hr)) {
        wic_bmp->Release();
        return false;
    }

    bool saved = false;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    if (SUCCEEDED(impl_->wic_factory->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromFilename(utf8_to_wide(png_path).c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(impl_->wic_factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
        SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
        SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize(px_w, px_h))) {
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        frame->SetPixelFormat(&fmt);
        if (SUCCEEDED(frame->WriteSource(wic_bmp, nullptr)) &&
            SUCCEEDED(frame->Commit()) &&
            SUCCEEDED(encoder->Commit())) {
            saved = true;
        }
    }
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (stream) stream->Release();
    wic_bmp->Release();
    return saved;
}

} // namespace og
