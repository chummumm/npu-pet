#pragma once

#include "common.h"

#include <d2d1.h>
#include <dwrite.h>

namespace guibao {

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }

    ComPtr(const ComPtr& other) : ptr_(other.ptr_) {
        if (ptr_) ptr_->AddRef();
    }
    ComPtr& operator=(const ComPtr& other) {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            if (ptr_) ptr_->AddRef();
        }
        return *this;
    }
    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    T* Get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }

    T** GetAddressOf() {
        Reset();
        return &ptr_;
    }

    void Reset() {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

private:
    T* ptr_ = nullptr;
};

inline D2D1_COLOR_F to_d2d(const ColorF& c) {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

inline D2D1_COLOR_F hex_d2d(uint32_t rgb, float alpha = 1.0f) {
    return to_d2d(ColorF::from_hex(rgb, alpha));
}

// Shared Direct2D & DirectWrite factories (UI thread singleton)
class D2DContext {
public:
    static D2DContext& instance();

    bool init();
    void shutdown();

    ID2D1Factory* d2d() const { return d2d_factory_.Get(); }
    IDWriteFactory* dwrite() const { return dwrite_factory_.Get(); }

    ComPtr<IDWriteTextFormat> make_text_format(
        float font_size,
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
        DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
        const wchar_t* family = L"Microsoft YaHei UI");

private:
    ComPtr<ID2D1Factory> d2d_factory_;
    ComPtr<IDWriteFactory> dwrite_factory_;
};

// Reusable 32-bit premultiplied BGRA DIB + ID2D1DCRenderTarget for crisp per-pixel alpha layered windows
class LayeredCanvas {
public:
    LayeredCanvas() = default;
    ~LayeredCanvas();

    LayeredCanvas(const LayeredCanvas&) = delete;
    LayeredCanvas& operator=(const LayeredCanvas&) = delete;

    // Begin drawing at logical size (dip_w x dip_h) with DPI scale factor
    ID2D1DCRenderTarget* begin(float dip_w, float dip_h, float dpi_scale);

    // Finish drawing and present directly to layered window via UpdateLayeredWindow
    bool end_and_present(HWND hwnd, int screen_x, int screen_y);

    int pixel_width() const { return px_w_; }
    int pixel_height() const { return px_h_; }

private:
    void release_surface();
    bool ensure_surface(int px_w, int px_h, float dpi);

    HDC mem_dc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HBITMAP old_bmp_ = nullptr;
    void* bits_ = nullptr;
    int px_w_ = 0;
    int px_h_ = 0;
    float last_dpi_ = 96.0f;
    ComPtr<ID2D1DCRenderTarget> rt_;
};

// Enable native Windows 10/11 Dark Mode for popup menus & titlebars
void enable_windows_dark_mode();

// Apply Windows 11 rounded corners + dark immersive frame to a popup panel window
void apply_modern_window_chrome(HWND hwnd, int corner_radius_px);

// Measure UTF-8 text block size using DirectWrite
D2D1_SIZE_F measure_text_utf8(
    const std::string& utf8,
    IDWriteTextFormat* fmt,
    float max_width,
    float max_height = 2000.0f);

}  // namespace guibao
