#include "d2d_utils.h"

#include <dwmapi.h>
#include <cmath>

namespace guibao {

D2DContext& D2DContext::instance() {
    static D2DContext ctx;
    return ctx;
}

bool D2DContext::init() {
    if (!d2d_factory_) {
        HRESULT hr = D2D1CreateFactory(
            D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory),
            nullptr,
            reinterpret_cast<void**>(d2d_factory_.GetAddressOf()));
        if (FAILED(hr)) return false;
    }
    if (!dwrite_factory_) {
        HRESULT hr = DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite_factory_.GetAddressOf()));
        if (FAILED(hr)) return false;
    }
    return true;
}

void D2DContext::shutdown() {
    dwrite_factory_.Reset();
    d2d_factory_.Reset();
}

ComPtr<IDWriteTextFormat> D2DContext::make_text_format(
    float font_size,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT align,
    DWRITE_PARAGRAPH_ALIGNMENT valign,
    const wchar_t* family) {
    ComPtr<IDWriteTextFormat> fmt;
    if (!dwrite_factory_) return fmt;
    HRESULT hr = dwrite_factory_->CreateTextFormat(
        family,
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        font_size,
        L"zh-CN",
        fmt.GetAddressOf());
    if (SUCCEEDED(hr) && fmt) {
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(valign);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    }
    return fmt;
}

LayeredCanvas::~LayeredCanvas() {
    release_surface();
}

void LayeredCanvas::release_surface() {
    rt_.Reset();
    if (mem_dc_) {
        if (old_bmp_) {
            SelectObject(mem_dc_, old_bmp_);
            old_bmp_ = nullptr;
        }
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
    }
    if (dib_) {
        DeleteObject(dib_);
        dib_ = nullptr;
    }
    bits_ = nullptr;
    px_w_ = 0;
    px_h_ = 0;
}

bool LayeredCanvas::ensure_surface(int px_w, int px_h, float dpi) {
    if (px_w <= 0 || px_h <= 0) return false;
    bool need_recreate = (!rt_ || !mem_dc_ || !dib_ || px_w != px_w_ || px_h != px_h_ ||
                          std::fabs(dpi - last_dpi_) > 0.5f);
    if (!need_recreate) return true;

    release_surface();

    HDC screen_dc = GetDC(nullptr);
    mem_dc_ = CreateCompatibleDC(screen_dc);
    ReleaseDC(nullptr, screen_dc);
    if (!mem_dc_) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = px_w;
    bmi.bmiHeader.biHeight = -px_h;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    dib_ = CreateDIBSection(mem_dc_, &bmi, DIB_RGB_COLORS, &bits_, nullptr, 0);
    if (!dib_ || !bits_) {
        release_surface();
        return false;
    }
    old_bmp_ = static_cast<HBITMAP>(SelectObject(mem_dc_, dib_));

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi,
        dpi,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    HRESULT hr = D2DContext::instance().d2d()->CreateDCRenderTarget(&props, rt_.GetAddressOf());
    if (FAILED(hr) || !rt_) {
        release_surface();
        return false;
    }

    rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    px_w_ = px_w;
    px_h_ = px_h;
    last_dpi_ = dpi;
    return true;
}

ID2D1DCRenderTarget* LayeredCanvas::begin(float dip_w, float dip_h, float dpi_scale) {
    float dpi = 96.0f * dpi_scale;
    int px_w = std::max(1, static_cast<int>(std::ceil(dip_w * dpi_scale)));
    int px_h = std::max(1, static_cast<int>(std::ceil(dip_h * dpi_scale)));
    if (!ensure_surface(px_w, px_h, dpi)) return nullptr;

    RECT rc{0, 0, px_w, px_h};
    HRESULT hr = rt_->BindDC(mem_dc_, &rc);
    if (FAILED(hr)) return nullptr;

    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    rt_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    return rt_.Get();
}

bool LayeredCanvas::end_and_present(HWND hwnd, int screen_x, int screen_y) {
    if (!rt_ || !mem_dc_ || !hwnd) return false;
    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        release_surface();
        return false;
    }

    POINT pt_dst{screen_x, screen_y};
    SIZE sz{px_w_, px_h_};
    POINT pt_src{0, 0};
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    HDC screen_dc = GetDC(nullptr);
    BOOL ok = UpdateLayeredWindow(hwnd, screen_dc, &pt_dst, &sz, mem_dc_, &pt_src, 0, &blend, ULW_ALPHA);
    ReleaseDC(nullptr, screen_dc);
    return ok != FALSE;
}

void enable_windows_dark_mode() {
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto set_mode = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
    auto flush_menus = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
    if (set_mode) set_mode(2);  // ForceDark
    if (flush_menus) flush_menus();
}

void apply_modern_window_chrome(HWND hwnd, int corner_radius_px) {
    if (!hwnd) return;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    DWORD corner = 2 /* DWMWCP_ROUND */;
    HRESULT hr = DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
    if (FAILED(hr)) {
        // Fallback rounded region for Windows 10
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HRGN rgn = CreateRoundRectRgn(0, 0, rc.right + 1, rc.bottom + 1, corner_radius_px * 2, corner_radius_px * 2);
        SetWindowRgn(hwnd, rgn, TRUE);
    }
}

D2D1_SIZE_F measure_text_utf8(
    const std::string& utf8,
    IDWriteTextFormat* fmt,
    float max_width,
    float max_height) {
    if (!fmt || utf8.empty()) return {0.0f, 0.0f};
    std::wstring w = utf8_to_wide(utf8);
    ComPtr<IDWriteTextLayout> layout;
    HRESULT hr = D2DContext::instance().dwrite()->CreateTextLayout(
        w.c_str(),
        static_cast<UINT32>(w.size()),
        fmt,
        max_width,
        max_height,
        layout.GetAddressOf());
    if (FAILED(hr) || !layout) return {0.0f, 0.0f};
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    return {m.widthIncludingTrailingWhitespace, m.height};
}

}  // namespace guibao
