#include "opengesher/platform.h"
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

namespace og {

struct D2DRenderer::Impl {
    HWND hwnd = nullptr;
    ID2D1Factory* d2d_factory = nullptr;
    ID2D1HwndRenderTarget* rt = nullptr;
    IDWriteFactory* dw_factory = nullptr;
    IWICImagingFactory* wic_factory = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;

    std::unordered_map<std::string, ID2D1Bitmap*> bitmap_cache;
    std::unordered_map<uint32_t, IDWriteTextFormat*> text_format_cache; // Avoids recreating fonts per frame!
    static constexpr size_t MAX_CACHED_BITMAPS = 32; // Low-RAM guard for weak PCs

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
        if (rt) { rt->Release(); rt = nullptr; }
    }

    bool ensure_device_resources() {
        if (rt) return true;
        if (!hwnd || !d2d_factory) return false;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        D2D1_SIZE_U sz = D2D1::SizeU(std::max<LONG>(1, rc.right - rc.left),
                                     std::max<LONG>(1, rc.bottom - rc.top));
        HRESULT hr = d2d_factory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(hwnd, sz),
            &rt);
        if (FAILED(hr)) return false;
        rt->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &brush);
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
        if (bytes.empty() || !wic_factory || !rt) return nullptr;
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
                rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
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
        if (!dw_factory || !rt || !brush || utf8.empty()) return;
        IDWriteTextFormat* fmt = get_text_format(size, bold, center);
        if (!fmt) return;
        std::wstring w = utf8_to_wide(utf8);
        brush->SetColor(argb_to_d2d(color));
        rt->DrawText(w.c_str(), static_cast<UINT32>(w.size()), fmt, rect, brush);
    }

    void render_node(const std::shared_ptr<ViewNode>& n, float y_offset) {
        if (!n || n->gone || !n->visible) return;
        D2D1_RECT_F rc = D2D1::RectF(n->bounds.left, n->bounds.top - y_offset,
                                     n->bounds.right, n->bounds.bottom - y_offset);

        // Background
        if ((n->bg_color >> 24) > 0) {
            uint32_t bg = n->bg_color;
            if (n->pressed) {
                // Slightly darken on press
                uint32_t a = (bg >> 24) & 0xFF;
                uint32_t r = ((bg >> 16) & 0xFF) * 85 / 100;
                uint32_t g = ((bg >> 8) & 0xFF) * 85 / 100;
                uint32_t b = (bg & 0xFF) * 85 / 100;
                bg = (a << 24) | (r << 16) | (g << 8) | b;
            }
            brush->SetColor(argb_to_d2d(bg));
            if (n->corner_radius > 0.0f) {
                rt->FillRoundedRectangle(D2D1::RoundedRect(rc, n->corner_radius, n->corner_radius), brush);
            } else {
                rt->FillRectangle(rc, brush);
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
                brush->SetColor(argb_to_d2d(n->focused ? 0xFF2563EB : 0xFFCBD5E1));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(rc, 8.0f, 8.0f), brush, n->focused ? 2.0f : 1.0f);
                D2D1_RECT_F tr = D2D1::RectF(rc.left + n->pad_l, rc.top + n->pad_t,
                                             rc.right - n->pad_r, rc.bottom - n->pad_b);
                bool show_hint = n->text.empty();
                std::string disp = show_hint ? n->hint : (n->focused ? (n->text + "|") : n->text);
                draw_text(disp, tr, n->text_size, false, show_hint ? 0xFF94A3B8 : n->text_color, false);
                break;
            }
            case ViewType::CheckBox: {
                float box_sz = 20.0f;
                float cy = (rc.top + rc.bottom) * 0.5f;
                D2D1_RECT_F box = D2D1::RectF(rc.left + 6, cy - box_sz * 0.5f, rc.left + 6 + box_sz, cy + box_sz * 0.5f);
                if (n->checked) {
                    brush->SetColor(argb_to_d2d(0xFF2563EB));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(box, 4, 4), brush);
                    draw_text("✓", box, 14.0f, true, 0xFFFFFFFF, true);
                } else {
                    brush->SetColor(argb_to_d2d(0xFF64748B));
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 4, 4), brush, 2.0f);
                }
                D2D1_RECT_F tr = D2D1::RectF(box.right + 10, rc.top, rc.right, rc.bottom);
                draw_text(n->text, tr, n->text_size, false, n->text_color, false);
                break;
            }
            case ViewType::Switch: {
                float cy = (rc.top + rc.bottom) * 0.5f;
                D2D1_RECT_F track = D2D1::RectF(rc.left + 4, cy - 12, rc.left + 48, cy + 12);
                brush->SetColor(argb_to_d2d(n->checked ? 0xFF2563EB : 0xFFCBD5E1));
                rt->FillRoundedRectangle(D2D1::RoundedRect(track, 12, 12), brush);
                float kx = n->checked ? (track.right - 12) : (track.left + 12);
                brush->SetColor(argb_to_d2d(0xFFFFFFFF));
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, cy), 9.0f, 9.0f), brush);
                D2D1_RECT_F tr = D2D1::RectF(track.right + 12, rc.top, rc.right, rc.bottom);
                draw_text(n->text, tr, n->text_size, false, n->text_color, false);
                break;
            }
            case ViewType::ProgressBar: {
                float cy = (rc.top + rc.bottom) * 0.5f;
                D2D1_RECT_F track = D2D1::RectF(rc.left, cy - 4, rc.right, cy + 4);
                brush->SetColor(argb_to_d2d(0xFFE2E8F0));
                rt->FillRoundedRectangle(D2D1::RoundedRect(track, 4, 4), brush);
                float pct = std::clamp(static_cast<float>(n->progress) / std::max(1, n->max_progress), 0.0f, 1.0f);
                D2D1_RECT_F fill = D2D1::RectF(rc.left, cy - 4, rc.left + (rc.right - rc.left) * pct, cy + 4);
                brush->SetColor(argb_to_d2d(0xFF2563EB));
                rt->FillRoundedRectangle(D2D1::RoundedRect(fill, 4, 4), brush);
                break;
            }
            case ViewType::ImageView: {
                if (auto* bmp = decode_bitmap(n->image_path, n->image_bytes)) {
                    rt->DrawBitmap(bmp, rc);
                } else {
                    brush->SetColor(argb_to_d2d(0xFFE2E8F0));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8, 8), brush);
                    draw_text("[Image]", rc, 13.0f, false, 0xFF64748B, true);
                }
                break;
            }
            case ViewType::WebView: {
                brush->SetColor(argb_to_d2d(0xFFF1F5F9));
                rt->FillRectangle(rc, brush);
                brush->SetColor(argb_to_d2d(0xFFCBD5E1));
                rt->DrawRectangle(rc, brush, 1.0f);
                std::string label = "WebView2: " + (!n->web_url.empty() ? n->web_url : "HTML Content");
                draw_text(label, rc, 14.0f, false, 0xFF334155, true);
                break;
            }
            case ViewType::GLSurfaceView: {
                brush->SetColor(argb_to_d2d(0xFF0F172A));
                rt->FillRectangle(rc, brush);
                draw_text("OpenGL ES Surface", rc, 15.0f, true, 0xFF38BDF8, true);
                break;
            }
            default:
                break;
        }

        if (n->type == ViewType::ScrollView) {
            rt->PushAxisAlignedClip(rc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            for (const auto& c : n->children) render_node(c, y_offset + n->scroll_y);
            rt->PopAxisAlignedClip();
        } else {
            for (const auto& c : n->children) render_node(c, y_offset);
        }
    }
};

D2DRenderer::D2DRenderer() : impl_(std::make_unique<Impl>()) {}
D2DRenderer::~D2DRenderer() = default;

bool D2DRenderer::initialize(void* hwnd) {
    impl_->hwnd = static_cast<HWND>(hwnd);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &impl_->d2d_factory);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(&impl_->dw_factory));
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&impl_->wic_factory));
    return impl_->d2d_factory != nullptr;
}

void D2DRenderer::resize(uint32_t width, uint32_t height) {
    if (impl_->rt && width > 0 && height > 0) {
        impl_->rt->Resize(D2D1::SizeU(width, height));
    }
}

void D2DRenderer::render(const AndroidRuntime& runtime) {
    if (!impl_->ensure_device_resources()) return;
    auto* rt = impl_->rt;
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.97f, 0.98f, 0.99f, 1.0f));

    if (auto root = runtime.root_view()) {
        impl_->render_node(root, 0.0f);
    }

    // Floating Android Toast overlay
    std::string toast = runtime.active_toast();
    if (!toast.empty()) {
        auto sz = rt->GetSize();
        float tw = std::min(sz.width - 40.0f, std::max(180.0f, static_cast<float>(toast.size()) * 9.5f + 36.0f));
        float th = 42.0f;
        D2D1_RECT_F tr = D2D1::RectF((sz.width - tw) * 0.5f, sz.height - th - 28.0f,
                                     (sz.width + tw) * 0.5f, sz.height - 28.0f);
        impl_->brush->SetColor(D2D1::ColorF(0.10f, 0.12f, 0.16f, 0.92f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 21.0f, 21.0f), impl_->brush);
        impl_->draw_text(toast, tr, 14.0f, false, 0xFFFFFFFF, true);
    }

    HRESULT hr = rt->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        impl_->discard_device_resources();
    }
}

} // namespace og
