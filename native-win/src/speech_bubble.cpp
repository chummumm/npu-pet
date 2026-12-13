#include "speech_bubble.h"

#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace guibao {

namespace {
constexpr UINT_PTR kTimerAutoHide = 1;
constexpr wchar_t kBubbleClassName[] = L"GuiBaoSpeechBubbleClass";
constexpr float kMaxBubbleWidth = 316.0f;
constexpr float kMinBubbleWidth = 156.0f;
constexpr float kPadX = 16.0f;
constexpr float kPadTop = 12.0f;
constexpr float kPadBottom = 14.0f;
}  // namespace

SpeechBubbleWindow::~SpeechBubbleWindow() {
    destroy();
}

bool SpeechBubbleWindow::create(HINSTANCE hinst, std::function<void(const std::string&)> on_action_clicked) {
    on_action_clicked_ = std::move(on_action_clicked);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &SpeechBubbleWindow::wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kBubbleClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kBubbleClassName,
        L"硅宝气泡",
        WS_POPUP,
        0, 0, 220, 80,
        nullptr, nullptr, hinst, this);
    if (!hwnd_) return false;

    dpi_scale_ = get_window_dpi_scale(hwnd_);
    badge_fmt_ = D2DContext::instance().make_text_format(11.0f, DWRITE_FONT_WEIGHT_BOLD);
    body_fmt_ = D2DContext::instance().make_text_format(13.0f, DWRITE_FONT_WEIGHT_NORMAL);
    pill_fmt_ = D2DContext::instance().make_text_format(
        11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return true;
}

void SpeechBubbleWindow::destroy() {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerAutoHide);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void SpeechBubbleWindow::set_accent(uint32_t hex_rgb) {
    border_hex_ = hex_rgb;
    if (is_visible()) render();
}

void SpeechBubbleWindow::show_message(
    const std::string& text,
    const std::string& badge,
    bool streaming,
    int duration_ms) {
    if (!hwnd_) return;
    actions_.clear();
    hovered_action_ = -1;
    badge_text_ = badge;
    body_text_ = text;
    is_streaming_ = streaming;

    relayout_and_render();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    if (has_anchor_) follow_anchor(last_anchor_);

    if (streaming) {
        KillTimer(hwnd_, kTimerAutoHide);
    } else {
        int auto_ms = std::max(duration_ms, std::min(18000, 4500 + static_cast<int>(utf8_char_count(text)) * 140));
        SetTimer(hwnd_, kTimerAutoHide, static_cast<UINT>(auto_ms), nullptr);
    }
}

void SpeechBubbleWindow::show_clipboard_prompt(const ClipboardNotice& notice, int duration_ms) {
    if (!hwnd_) return;
    actions_.clear();
    hovered_action_ = -1;
    is_streaming_ = false;
    border_hex_ = 0x22D3EE;

    if (notice.kind == ClipKind::ErrorOrCode) {
        badge_text_ = "📋 刚复制了代码/报错 · 点我一键处理";
        actions_.push_back({"🛠 排错解释", "explain", true, {}});
        actions_.push_back({"🔥 吐槽", "roast", false, {}});
        actions_.push_back({"🌐 翻译", "translate", false, {}});
    } else if (notice.kind == ClipKind::English) {
        badge_text_ = "📋 刚复制了英文 · 点我一键处理";
        actions_.push_back({"🌐 地道翻译", "translate", true, {}});
        actions_.push_back({"📖 解释", "explain", false, {}});
        actions_.push_back({"🔥 吐槽", "roast", false, {}});
    } else {
        badge_text_ = "📋 捕捉到新剪贴板 · 要我干嘛？";
        actions_.push_back({"🔥 吐槽一下", "roast", true, {}});
        actions_.push_back({"📖 解释", "explain", false, {}});
        actions_.push_back({"🌐 翻译", "translate", false, {}});
    }

    body_text_ = "「" + notice.preview + "」";

    relayout_and_render();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    if (has_anchor_) follow_anchor(last_anchor_);
    SetTimer(hwnd_, kTimerAutoHide, static_cast<UINT>(duration_ms), nullptr);
}

void SpeechBubbleWindow::hide() {
    if (!hwnd_) return;
    KillTimer(hwnd_, kTimerAutoHide);
    ShowWindow(hwnd_, SW_HIDE);
}

void SpeechBubbleWindow::relayout_and_render() {
    constexpr float kMaxBodyH = 380.0f;
    float max_text_w = kMaxBubbleWidth - kPadX * 2.0f;
    D2D1_SIZE_F badge_sz = measure_text_utf8(badge_text_, badge_fmt_.Get(), max_text_w, 40.0f);
    D2D1_SIZE_F body_sz = measure_text_utf8(body_text_, body_fmt_.Get(), max_text_w, 2000.0f);

    // Gracefully fit very long replies inside bubble without clipping mid-line
    if (actions_.empty() && body_sz.height > kMaxBodyH) {
        const std::string suffix = is_streaming_ ? "…" : "\n……（双击硅宝打开聊天窗看完整回复）";
        size_t lo = 20;
        size_t hi = utf8_char_count(body_text_);
        std::string fitted = body_text_;
        while (lo <= hi) {
            size_t mid = lo + (hi - lo) / 2;
            std::string cand = truncate_utf8_chars(body_text_, mid, suffix);
            D2D1_SIZE_F sz = measure_text_utf8(cand, body_fmt_.Get(), max_text_w, 2000.0f);
            if (sz.height <= kMaxBodyH) {
                fitted = std::move(cand);
                lo = mid + 1;
            } else {
                if (mid == 0) break;
                hi = mid - 1;
            }
        }
        body_text_ = std::move(fitted);
        body_sz = measure_text_utf8(body_text_, body_fmt_.Get(), max_text_w, kMaxBodyH);
    }
    body_sz.height = std::min(body_sz.height, kMaxBodyH);

    float content_w = std::max(badge_sz.width, body_sz.width);
    float pills_h = 0.0f;
    if (!actions_.empty()) {
        content_w = std::max(content_w, 248.0f);
        pills_h = 34.0f;
    }

    dip_w_ = std::clamp(std::ceil(content_w + kPadX * 2.0f + 4.0f), kMinBubbleWidth, kMaxBubbleWidth);
    dip_h_ = std::ceil(kPadTop + badge_sz.height + 6.0f + body_sz.height + (pills_h > 0 ? 10.0f + pills_h : 0.0f) + kPadBottom);
    dip_h_ = std::max(54.0f, dip_h_);

    // Layout interactive pills along bottom row
    if (!actions_.empty()) {
        float y0 = dip_h_ - kPadBottom - 26.0f;
        float x = kPadX;
        float gap = 6.0f;
        float avail = dip_w_ - kPadX * 2.0f - gap * static_cast<float>(actions_.size() - 1);
        float w_primary = avail * 0.42f;
        float w_other = (avail - w_primary) / std::max(1.0f, static_cast<float>(actions_.size() - 1));
        for (auto& act : actions_) {
            float w = act.primary ? w_primary : w_other;
            act.rect = D2D1::RectF(x, y0, x + w, y0 + 26.0f);
            x += w + gap;
        }
    }

    render();
}

void SpeechBubbleWindow::follow_anchor(RECT pet_body_screen_rect) {
    last_anchor_ = pet_body_screen_rect;
    has_anchor_ = true;
    if (!hwnd_ || !IsWindowVisible(hwnd_)) return;

    POINT center{
        (pet_body_screen_rect.left + pet_body_screen_rect.right) / 2,
        (pet_body_screen_rect.top + pet_body_screen_rect.bottom) / 2,
    };
    RECT work = get_monitor_work_area(center);

    int bw = static_cast<int>(std::ceil(dip_w_ * dpi_scale_));
    int bh = static_cast<int>(std::ceil(dip_h_ * dpi_scale_));
    int margin = static_cast<int>(8.0f * dpi_scale_);

    int x = center.x - bw / 2;
    int y = pet_body_screen_rect.top - bh + static_cast<int>(4.0f * dpi_scale_);

    // Flip below if not enough room above
    if (y < work.top + margin) {
        y = pet_body_screen_rect.bottom - static_cast<int>(4.0f * dpi_scale_);
    }

    x = std::clamp(x, static_cast<int>(work.left) + margin, static_cast<int>(work.right) - bw - margin);
    y = std::clamp(y, static_cast<int>(work.top) + margin, static_cast<int>(work.bottom) - bh - margin);

    screen_x_ = x;
    screen_y_ = y;
    render();
}

void SpeechBubbleWindow::render() {
    if (!hwnd_) return;
    auto* rt = canvas_.begin(dip_w_, dip_h_, dpi_scale_);
    if (!rt) return;

    D2D1_ROUNDED_RECT card = D2D1::RoundedRect(
        D2D1::RectF(1.5f, 1.5f, dip_w_ - 1.5f, dip_h_ - 1.5f), 15.0f, 15.0f);

    // Dark frosted glass gradient background
    D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, D2D1::ColorF(18.0f / 255.0f, 20.0f / 255.0f, 34.0f / 255.0f, 236.0f / 255.0f)},
        {1.0f, D2D1::ColorF(28.0f / 255.0f, 25.0f / 255.0f, 48.0f / 255.0f, 232.0f / 255.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> sc;
    rt->CreateGradientStopCollection(stops, 2, sc.GetAddressOf());
    ComPtr<ID2D1LinearGradientBrush> bg_br;
    rt->CreateLinearGradientBrush(
        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(dip_w_, dip_h_)),
        sc.Get(), bg_br.GetAddressOf());
    if (bg_br) rt->FillRoundedRectangle(card, bg_br.Get());

    // Accent border
    float border_alpha = (is_streaming_ || !actions_.empty()) ? (195.0f / 255.0f) : (125.0f / 255.0f);
    ComPtr<ID2D1SolidColorBrush> border_br;
    rt->CreateSolidColorBrush(hex_d2d(border_hex_, border_alpha), border_br.GetAddressOf());
    if (border_br) rt->DrawRoundedRectangle(card, border_br.Get(), 1.5f);

    // Header badge
    std::wstring wbadge = utf8_to_wide(badge_text_);
    D2D1_SIZE_F badge_sz = measure_text_utf8(badge_text_, badge_fmt_.Get(), dip_w_ - kPadX * 2.0f, 40.0f);
    ComPtr<ID2D1SolidColorBrush> badge_br;
    rt->CreateSolidColorBrush(hex_d2d((is_streaming_ || !actions_.empty()) ? 0x22D3EE : 0xA78BFA), badge_br.GetAddressOf());
    if (badge_br && badge_fmt_) {
        rt->DrawTextW(
            wbadge.c_str(), static_cast<UINT32>(wbadge.size()), badge_fmt_.Get(),
            D2D1::RectF(kPadX, kPadTop, dip_w_ - kPadX, kPadTop + badge_sz.height + 4.0f),
            badge_br.Get());
    }

    // Body text
    std::wstring wbody = utf8_to_wide(body_text_);
    float body_y = kPadTop + badge_sz.height + 6.0f;
    float body_bottom = actions_.empty() ? (dip_h_ - kPadBottom) : (actions_[0].rect.top - 8.0f);
    ComPtr<ID2D1SolidColorBrush> body_br;
    rt->CreateSolidColorBrush(hex_d2d(0xF1F5F9), body_br.GetAddressOf());
    if (body_br && body_fmt_) {
        rt->DrawTextW(
            wbody.c_str(), static_cast<UINT32>(wbody.size()), body_fmt_.Get(),
            D2D1::RectF(kPadX, body_y, dip_w_ - kPadX, std::max(body_y + 18.0f, body_bottom)),
            body_br.Get());
    }

    // Interactive clipboard action pills
    for (int i = 0; i < static_cast<int>(actions_.size()); ++i) {
        const auto& act = actions_[i];
        bool hovered = (i == hovered_action_);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(act.rect, 11.0f, 11.0f);

        uint32_t fill_hex = act.primary ? (hovered ? 0x0891B2 : 0x155E75) : (hovered ? 0x28325A : 0x1B213B);
        uint32_t stroke_hex = act.primary ? 0x22D3EE : (hovered ? 0x818CF8 : 0x334155);
        uint32_t text_hex = act.primary ? 0xFFFFFF : 0xE2E8F0;

        ComPtr<ID2D1SolidColorBrush> fbr, sbr, tbr;
        rt->CreateSolidColorBrush(hex_d2d(fill_hex), fbr.GetAddressOf());
        rt->CreateSolidColorBrush(hex_d2d(stroke_hex), sbr.GetAddressOf());
        rt->CreateSolidColorBrush(hex_d2d(text_hex), tbr.GetAddressOf());
        if (fbr) rt->FillRoundedRectangle(rr, fbr.Get());
        if (sbr) rt->DrawRoundedRectangle(rr, sbr.Get(), 1.0f);
        if (tbr && pill_fmt_) {
            std::wstring wl = utf8_to_wide(act.label);
            rt->DrawTextW(wl.c_str(), static_cast<UINT32>(wl.size()), pill_fmt_.Get(), act.rect, tbr.Get());
        }
    }

    canvas_.end_and_present(hwnd_, screen_x_, screen_y_);
}

LRESULT CALLBACK SpeechBubbleWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    SpeechBubbleWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<SpeechBubbleWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<SpeechBubbleWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->handle_msg(msg, wparam, lparam);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT SpeechBubbleWindow::handle_msg(UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_TIMER:
            if (wparam == kTimerAutoHide) {
                hide();
            }
            return 0;

        case WM_MOUSEMOVE: {
            if (!actions_.empty()) {
                float x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
                float y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
                int hit = -1;
                for (int i = 0; i < static_cast<int>(actions_.size()); ++i) {
                    const auto& r = actions_[i].rect;
                    if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) {
                        hit = i;
                        break;
                    }
                }
                if (hit != hovered_action_) {
                    hovered_action_ = hit;
                    render();
                }
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&tme);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            if (hovered_action_ != -1) {
                hovered_action_ = -1;
                render();
            }
            return 0;

        case WM_SETCURSOR:
            if (hovered_action_ != -1) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            return DefWindowProcW(hwnd_, msg, wparam, lparam);

        case WM_LBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
            float y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
            for (const auto& act : actions_) {
                if (x >= act.rect.left && x <= act.rect.right && y >= act.rect.top && y <= act.rect.bottom) {
                    std::string id = act.action_id;
                    actions_.clear();
                    hovered_action_ = -1;
                    if (on_action_clicked_) on_action_clicked_(id);
                    return 0;
                }
            }
            hide();
            return 0;
        }

        default:
            return DefWindowProcW(hwnd_, msg, wparam, lparam);
    }
}

}  // namespace guibao
