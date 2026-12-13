#include "chat_panel.h"

#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace guibao {

namespace {
constexpr wchar_t kChatClassName[] = L"GuiBaoChatPanelClass";
constexpr int kEditCtrlId = 1001;
}  // namespace

ChatPanel::~ChatPanel() {
    destroy();
}

bool ChatPanel::create(HINSTANCE hinst, ChatCallbacks cb) {
    cb_ = std::move(cb);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &ChatPanel::wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    wc.lpszClassName = kChatClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kChatClassName,
        L"硅宝 · NPU 聊天室",
        WS_POPUP | WS_CLIPCHILDREN,
        200, 200, 400, 500,
        nullptr, nullptr, hinst, this);
    if (!hwnd_) return false;

    dpi_scale_ = get_window_dpi_scale(hwnd_);
    int px_w = static_cast<int>(std::round(kDipW * dpi_scale_));
    int px_h = static_cast<int>(std::round(kDipH * dpi_scale_));
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, px_w, px_h, SWP_NOMOVE | SWP_NOACTIVATE);
    apply_modern_window_chrome(hwnd_, static_cast<int>(16.0f * dpi_scale_));

    title_fmt_ = D2DContext::instance().make_text_format(14.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    pill_fmt_ = D2DContext::instance().make_text_format(11.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    chip_fmt_ = D2DContext::instance().make_text_format(11.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    tag_fmt_ = D2DContext::instance().make_text_format(11.0f, DWRITE_FONT_WEIGHT_BOLD);
    msg_fmt_ = D2DContext::instance().make_text_format(13.0f, DWRITE_FONT_WEIGHT_NORMAL);
    meta_fmt_ = D2DContext::instance().make_text_format(10.0f, DWRITE_FONT_WEIGHT_NORMAL);

    init_layout();

    // Native Win32 EDIT control for rock-solid Chinese IME input
    edit_bg_brush_ = CreateSolidBrush(RGB(21, 25, 43));
    edit_hwnd_ = CreateWindowExW(
        0,
        L"EDIT",
        L"",
        WS_CHILD | WS_VISIBLE | ES_LEFT | ES_AUTOHSCROLL,
        0, 0, 260, 24,
        hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kEditCtrlId)),
        hinst,
        nullptr);
    if (edit_hwnd_) {
        edit_font_ = CreateFontW(
            -static_cast<int>(std::round(13.5f * dpi_scale_)),
            0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
        SendMessageW(edit_hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(edit_font_), TRUE);
        SendMessageW(edit_hwnd_, 0x1501 /* EM_SETCUEBANNER */, TRUE,
                     reinterpret_cast<LPARAM>(L"跟毒舌硅宝聊两句，回车发送..."));
        SetWindowLongPtrW(edit_hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        orig_edit_proc_ = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(edit_hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ChatPanel::edit_sub_proc)));
        position_edit_control();
    }

    return true;
}

void ChatPanel::destroy() {
    if (edit_hwnd_) {
        if (orig_edit_proc_) {
            SetWindowLongPtrW(edit_hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(orig_edit_proc_));
            orig_edit_proc_ = nullptr;
        }
        DestroyWindow(edit_hwnd_);
        edit_hwnd_ = nullptr;
    }
    if (edit_font_) {
        DeleteObject(edit_font_);
        edit_font_ = nullptr;
    }
    if (edit_bg_brush_) {
        DeleteObject(edit_bg_brush_);
        edit_bg_brush_ = nullptr;
    }
    rt_.Reset();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void ChatPanel::init_layout() {
    buttons_.clear();
    // Header buttons
    buttons_.push_back({"clear", "清屏", D2D1::RectF(kDipW - 86.0f, 13.0f, kDipW - 44.0f, 35.0f), false, true});
    buttons_.push_back({"close", "✕", D2D1::RectF(kDipW - 38.0f, 12.0f, kDipW - 12.0f, 36.0f), false, false});

    // Quick action chips row
    float cx = 14.0f;
    float cy = 46.0f;
    float ch = 26.0f;
    struct ChipDef { const char* id; const char* lbl; float w; };
    ChipDef chips[] = {
        {"clip_roast", "📋 吐槽剪贴板", 95.0f},
        {"clip_explain", "📖 解释剪贴板", 95.0f},
        {"clip_translate", "🌐 翻译剪贴板", 95.0f},
        {"observe", "👀 偷看", 69.0f},
    };
    for (const auto& c : chips) {
        buttons_.push_back({c.id, c.lbl, D2D1::RectF(cx, cy, cx + c.w, cy + ch), false, true});
        cx += c.w + 6.0f;
    }

    // Chat log viewport
    log_rect_ = D2D1::RectF(14.0f, 82.0f, kDipW - 14.0f, kDipH - 60.0f);

    // Input bar
    input_box_rect_ = D2D1::RectF(14.0f, kDipH - 50.0f, kDipW - 88.0f, kDipH - 14.0f);
    buttons_.push_back({"send", "发送", D2D1::RectF(kDipW - 80.0f, kDipH - 50.0f, kDipW - 14.0f, kDipH - 14.0f), true, false});
}

void ChatPanel::position_edit_control() {
    if (!edit_hwnd_) return;
    int x = static_cast<int>(std::round((input_box_rect_.left + 10.0f) * dpi_scale_));
    int y = static_cast<int>(std::round((input_box_rect_.top + 8.0f) * dpi_scale_));
    int w = static_cast<int>(std::round((input_box_rect_.right - input_box_rect_.left - 20.0f) * dpi_scale_));
    int h = static_cast<int>(std::round((input_box_rect_.bottom - input_box_rect_.top - 16.0f) * dpi_scale_));
    MoveWindow(edit_hwnd_, x, y, std::max(40, w), std::max(18, h), TRUE);
}

void ChatPanel::show_near(RECT pet_body_screen_rect) {
    if (!hwnd_) return;
    POINT center{
        (pet_body_screen_rect.left + pet_body_screen_rect.right) / 2,
        (pet_body_screen_rect.top + pet_body_screen_rect.bottom) / 2,
    };
    RECT work = get_monitor_work_area(center);
    int pw = static_cast<int>(std::round(kDipW * dpi_scale_));
    int ph = static_cast<int>(std::round(kDipH * dpi_scale_));
    int gap = static_cast<int>(16.0f * dpi_scale_);
    int margin = static_cast<int>(10.0f * dpi_scale_);

    int x = pet_body_screen_rect.left - pw - gap;
    if (x < work.left + margin) x = pet_body_screen_rect.right + gap;
    x = std::clamp(x, static_cast<int>(work.left) + margin, static_cast<int>(work.right) - pw - margin);

    int y = center.y - ph / 2;
    y = std::clamp(y, static_cast<int>(work.top) + margin, static_cast<int>(work.bottom) - ph - margin);

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, pw, ph, SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd_);
    if (edit_hwnd_) SetFocus(edit_hwnd_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatPanel::hide() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

void ChatPanel::load_history(const std::vector<ChatMessage>& msgs) {
    messages_ = msgs;
    if (messages_.size() > 60) {
        messages_.erase(messages_.begin(), messages_.begin() + static_cast<ptrdiff_t>(messages_.size() - 60));
    }
    auto_scroll_ = true;
    if (is_visible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatPanel::append_user(const std::string& text) {
    messages_.push_back({true, "", text, ""});
    if (messages_.size() > 60) messages_.erase(messages_.begin());
    auto_scroll_ = true;
    if (is_visible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatPanel::start_pet_stream(const std::string& tag) {
    streaming_ = true;
    streaming_tag_ = tag.empty() ? "硅宝" : tag;
    streaming_text_.clear();
    auto_scroll_ = true;
    if (is_visible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatPanel::update_pet_stream(const std::string& full_text) {
    streaming_text_ = full_text;
    auto_scroll_ = true;
    if (is_visible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatPanel::finish_pet_stream(const std::string& final_text, const std::string& meta) {
    std::string tag = streaming_tag_.empty() ? "硅宝" : streaming_tag_;
    messages_.push_back({false, tag, final_text, meta});
    if (messages_.size() > 60) messages_.erase(messages_.begin());
    streaming_ = false;
    streaming_tag_.clear();
    streaming_text_.clear();
    auto_scroll_ = true;
    if (is_visible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatPanel::set_status(const std::string& text, bool busy) {
    status_text_ = text;
    status_busy_ = busy;
    if (is_visible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void ChatPanel::trigger_send() {
    if (!edit_hwnd_) return;
    int len = GetWindowTextLengthW(edit_hwnd_);
    if (len <= 0) return;
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(edit_hwnd_, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(len));
    std::string text = trim_utf8(wide_to_utf8(buf));
    if (text.empty()) return;
    SetWindowTextW(edit_hwnd_, L"");
    if (cb_.on_send_message) cb_.on_send_message(text);
}

void ChatPanel::scroll_to_bottom() {
    scroll_y_ = max_scroll_y_;
}

void ChatPanel::ensure_rt() {
    if (rt_ || !hwnd_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    D2D1_SIZE_U sz = D2D1::SizeU(
        static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
        static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));
    float dpi = 96.0f * dpi_scale_;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi, dpi);
    D2DContext::instance().d2d()->CreateHwndRenderTarget(
        props, D2D1::HwndRenderTargetProperties(hwnd_, sz), rt_.GetAddressOf());
    if (rt_) {
        rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    }
}

void ChatPanel::render() {
    ensure_rt();
    if (!rt_) return;

    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    rt_->Clear(hex_d2d(0x0E101D));

    ComPtr<ID2D1SolidColorBrush> br;
    auto solid = [&](uint32_t hex, float a = 1.0f) -> ID2D1SolidColorBrush* {
        if (!br) rt_->CreateSolidColorBrush(hex_d2d(hex, a), br.GetAddressOf());
        else br->SetColor(hex_d2d(hex, a));
        return br.Get();
    };

    // Outer subtle border
    rt_->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(0.75f, 0.75f, kDipW - 0.75f, kDipH - 0.75f), 14.0f, 14.0f),
        solid(0x2A2E4D), 1.5f);

    // Header title
    {
        std::wstring wt = utf8_to_wide("⚡ 硅宝 · 本地 NPU 对话");
        rt_->DrawTextW(wt.c_str(), static_cast<UINT32>(wt.size()), title_fmt_.Get(),
                       D2D1::RectF(14.0f, 10.0f, 215.0f, 38.0f), solid(0xF8FAFC));
    }

    // Status pill
    {
        std::string short_st = truncate_utf8_chars(status_text_, 11, "..");
        D2D1_RECT_F sp = D2D1::RectF(214.0f, 14.0f, kDipW - 92.0f, 34.0f);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(sp, 9.0f, 9.0f), solid(status_busy_ ? 0x164E63 : 0x172554));
        std::wstring ws = utf8_to_wide(short_st);
        rt_->DrawTextW(ws.c_str(), static_cast<UINT32>(ws.size()), pill_fmt_.Get(), sp,
                       solid(status_busy_ ? 0x22D3EE : 0xA5B4FC));
    }

    // Buttons & chips
    for (const auto& b : buttons_) {
        bool hov = (b.id == hovered_btn_);
        float rad = b.chip ? 11.0f : 9.0f;
        uint32_t bg = b.primary ? (hov ? 0x6366F1 : 0x4F46E5)
                    : b.chip    ? (hov ? 0x1F2744 : 0x161B30)
                                : (hov ? 0x252C4E : 0x1B2038);
        uint32_t bd = b.primary ? 0x818CF8
                    : b.chip    ? (hov ? 0x38BDF8 : 0x293255)
                                : (hov ? 0x6366F1 : 0x2D3559);
        uint32_t fg = b.primary ? 0xFFFFFF : (hov && b.chip ? 0x38BDF8 : 0xCBD5E1);

        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(b.rect, rad, rad);
        rt_->FillRoundedRectangle(rr, solid(bg));
        rt_->DrawRoundedRectangle(rr, solid(bd), 1.0f);
        std::wstring wl = utf8_to_wide(b.label);
        rt_->DrawTextW(wl.c_str(), static_cast<UINT32>(wl.size()), chip_fmt_.Get(), b.rect, solid(fg));
    }

    // Chat log card background
    rt_->FillRoundedRectangle(D2D1::RoundedRect(log_rect_, 12.0f, 12.0f), solid(0x121526));
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(log_rect_, 12.0f, 12.0f), solid(0x232844), 1.0f);

    // Measure & draw chat bubbles inside clipped log viewport
    float view_h = log_rect_.bottom - log_rect_.top;
    float inner_w = (log_rect_.right - log_rect_.left) - 24.0f;
    float max_bubble_w = inner_w * 0.84f;

    struct LaidOutBubble {
        bool is_user = false;
        bool is_stream = false;
        std::string tag;
        std::string text;
        std::string meta;
        float y = 0.0f;
        float tag_h = 0.0f;
        float text_w = 0.0f;
        float text_h = 0.0f;
        float meta_h = 0.0f;
        float total_h = 0.0f;
    };

    std::vector<LaidOutBubble> items;
    items.reserve(messages_.size() + 1);
    float cur_y = 10.0f;

    auto push_layout = [&](bool is_user, bool is_stream, const std::string& tag,
                           const std::string& text, const std::string& meta) {
        LaidOutBubble lb;
        lb.is_user = is_user;
        lb.is_stream = is_stream;
        lb.tag = tag;
        lb.text = text.empty() ? "..." : text;
        lb.meta = meta;
        lb.y = cur_y;
        lb.tag_h = is_user ? 0.0f : 16.0f;
        D2D1_SIZE_F tsz = measure_text_utf8(lb.text, msg_fmt_.Get(), max_bubble_w - 20.0f, 1200.0f);
        lb.text_w = std::max(36.0f, std::min(max_bubble_w - 20.0f, std::ceil(tsz.width)));
        lb.text_h = std::max(18.0f, std::ceil(tsz.height));
        if (!meta.empty()) {
            D2D1_SIZE_F msz = measure_text_utf8(meta, meta_fmt_.Get(), max_bubble_w - 20.0f, 60.0f);
            lb.meta_h = std::ceil(msz.height) + 4.0f;
        }
        lb.total_h = lb.tag_h + lb.text_h + lb.meta_h + 16.0f;
        cur_y += lb.total_h + 10.0f;
        items.push_back(std::move(lb));
    };

    for (const auto& m : messages_) {
        push_layout(m.is_user, false, "⚡ " + m.tag, m.text, m.meta);
    }
    if (streaming_) {
        push_layout(false, true, "⚡ " + streaming_tag_ + " · NPU 思考中...", streaming_text_, "");
    }

    float content_h = cur_y + 6.0f;
    max_scroll_y_ = std::max(0.0f, content_h - view_h);
    if (auto_scroll_) {
        scroll_y_ = max_scroll_y_;
    } else {
        scroll_y_ = std::clamp(scroll_y_, 0.0f, max_scroll_y_);
    }

    rt_->PushAxisAlignedClip(D2D1::RectF(log_rect_.left + 2, log_rect_.top + 2, log_rect_.right - 2, log_rect_.bottom - 2),
                             D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    for (const auto& lb : items) {
        float y = log_rect_.top + lb.y - scroll_y_;
        if (y + lb.total_h < log_rect_.top || y > log_rect_.bottom) continue;

        float bw = lb.text_w + 22.0f;
        if (!lb.meta.empty()) {
            D2D1_SIZE_F msz = measure_text_utf8(lb.meta, meta_fmt_.Get(), max_bubble_w - 20.0f, 60.0f);
            bw = std::max(bw, std::min(max_bubble_w, std::ceil(msz.width) + 22.0f));
        }

        if (lb.is_user) {
            float bx = log_rect_.right - 12.0f - bw;
            D2D1_RECT_F br_rc = D2D1::RectF(bx, y, bx + bw, y + lb.text_h + 14.0f);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(br_rc, 11.0f, 11.0f), solid(0x312E81));
            std::wstring wt = utf8_to_wide(lb.text);
            rt_->DrawTextW(wt.c_str(), static_cast<UINT32>(wt.size()), msg_fmt_.Get(),
                           D2D1::RectF(br_rc.left + 11.0f, br_rc.top + 7.0f, br_rc.right - 9.0f, br_rc.bottom - 5.0f),
                           solid(0xF8FAFC));
        } else {
            float bx = log_rect_.left + 12.0f;
            std::wstring wtag = utf8_to_wide(lb.tag);
            rt_->DrawTextW(wtag.c_str(), static_cast<UINT32>(wtag.size()), tag_fmt_.Get(),
                           D2D1::RectF(bx, y, log_rect_.right - 12.0f, y + 16.0f),
                           solid(lb.is_stream ? 0x22D3EE : 0xA78BFA));

            float by = y + 17.0f;
            float bh = lb.text_h + lb.meta_h + 14.0f;
            D2D1_RECT_F br_rc = D2D1::RectF(bx, by, bx + bw, by + bh);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(br_rc, 11.0f, 11.0f),
                                      solid(lb.is_stream ? 0x18223A : 0x1B2038));

            std::wstring wt = utf8_to_wide(lb.text);
            rt_->DrawTextW(wt.c_str(), static_cast<UINT32>(wt.size()), msg_fmt_.Get(),
                           D2D1::RectF(br_rc.left + 11.0f, br_rc.top + 7.0f, br_rc.right - 9.0f, br_rc.top + 7.0f + lb.text_h + 2.0f),
                           solid(0xE2E8F0));

            if (!lb.meta.empty()) {
                std::wstring wm = utf8_to_wide(lb.meta);
                rt_->DrawTextW(wm.c_str(), static_cast<UINT32>(wm.size()), meta_fmt_.Get(),
                               D2D1::RectF(br_rc.left + 11.0f, br_rc.top + 10.0f + lb.text_h, br_rc.right - 9.0f, br_rc.bottom - 4.0f),
                               solid(0x64748B));
            }
        }
    }

    // Subtle vertical scrollbar thumb
    if (max_scroll_y_ > 1.0f) {
        float thumb_h = std::max(24.0f, view_h * (view_h / content_h));
        float thumb_y = log_rect_.top + 4.0f + (scroll_y_ / max_scroll_y_) * (view_h - thumb_h - 8.0f);
        rt_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(log_rect_.right - 6.0f, thumb_y, log_rect_.right - 2.5f, thumb_y + thumb_h), 2.0f, 2.0f),
            solid(0x475569, 0.7f));
    }

    rt_->PopAxisAlignedClip();

    // Input box dark card frame around native EDIT control
    bool focused = (GetFocus() == edit_hwnd_);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(input_box_rect_, 10.0f, 10.0f), solid(0x15192B));
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(input_box_rect_, 10.0f, 10.0f), solid(focused ? 0x38BDF8 : 0x2C3454), 1.2f);

    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        rt_.Reset();
    }
}

LRESULT CALLBACK ChatPanel::edit_sub_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    auto* self = reinterpret_cast<ChatPanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wparam, lparam);

    switch (msg) {
        case WM_IME_STARTCOMPOSITION:
            self->ime_composing_ = true;
            break;
        case WM_IME_ENDCOMPOSITION:
            self->ime_composing_ = false;
            break;
        case WM_KEYDOWN:
            if (wparam == VK_RETURN && !self->ime_composing_) {
                self->trigger_send();
                return 0;
            }
            if (wparam == VK_ESCAPE) {
                self->hide();
                return 0;
            }
            break;
        case WM_CHAR:
            if (wparam == VK_RETURN && !self->ime_composing_) {
                return 0;  // suppress beep
            }
            break;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            if (self->hwnd_) InvalidateRect(self->hwnd_, nullptr, FALSE);
            break;
    }
    return CallWindowProcW(self->orig_edit_proc_, hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK ChatPanel::wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    ChatPanel* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<ChatPanel*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<ChatPanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->handle_msg(msg, wparam, lparam);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT ChatPanel::handle_msg(UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            render();
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wparam);
            SetTextColor(hdc, RGB(248, 250, 252));
            SetBkColor(hdc, RGB(21, 25, 43));
            return reinterpret_cast<LRESULT>(edit_bg_brush_);
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            scroll_y_ = std::clamp(scroll_y_ - static_cast<float>(delta) * 0.45f, 0.0f, max_scroll_y_);
            auto_scroll_ = (scroll_y_ >= max_scroll_y_ - 4.0f);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (dragging_ && (wparam & MK_LBUTTON)) {
                POINT scr{};
                GetCursorPos(&scr);
                SetWindowPos(hwnd_, nullptr, scr.x - drag_offset_px_.x, scr.y - drag_offset_px_.y, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER);
                return 0;
            }
            float x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
            float y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
            std::string hit;
            for (const auto& b : buttons_) {
                if (x >= b.rect.left && x <= b.rect.right && y >= b.rect.top && y <= b.rect.bottom) {
                    hit = b.id;
                    break;
                }
            }
            if (hit != hovered_btn_) {
                hovered_btn_ = hit;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (!hovered_btn_.empty()) {
                hovered_btn_.clear();
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;

        case WM_SETCURSOR:
            if (!hovered_btn_.empty()) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            return DefWindowProcW(hwnd_, msg, wparam, lparam);

        case WM_LBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
            float y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
            for (const auto& b : buttons_) {
                if (x >= b.rect.left && x <= b.rect.right && y >= b.rect.top && y <= b.rect.bottom) {
                    if (b.id == "close") hide();
                    else if (b.id == "send") trigger_send();
                    else if (b.id == "clear") {
                        messages_.clear();
                        streaming_ = false;
                        scroll_y_ = 0.0f;
                        if (cb_.on_clear_history) cb_.on_clear_history();
                        InvalidateRect(hwnd_, nullptr, FALSE);
                    } else if (b.id == "clip_roast" && cb_.on_clipboard_action) cb_.on_clipboard_action("roast");
                    else if (b.id == "clip_explain" && cb_.on_clipboard_action) cb_.on_clipboard_action("explain");
                    else if (b.id == "clip_translate" && cb_.on_clipboard_action) cb_.on_clipboard_action("translate");
                    else if (b.id == "observe" && cb_.on_observe_now) cb_.on_observe_now();
                    return 0;
                }
            }
            if (x >= input_box_rect_.left && x <= input_box_rect_.right &&
                y >= input_box_rect_.top && y <= input_box_rect_.bottom && edit_hwnd_) {
                SetFocus(edit_hwnd_);
                return 0;
            }
            if (y < 44.0f) {
                dragging_ = true;
                SetCapture(hwnd_);
                POINT scr{};
                GetCursorPos(&scr);
                RECT wr{};
                GetWindowRect(hwnd_, &wr);
                drag_offset_px_.x = scr.x - wr.left;
                drag_offset_px_.y = scr.y - wr.top;
            }
            return 0;
        }

        case WM_LBUTTONUP:
            if (dragging_) {
                dragging_ = false;
                ReleaseCapture();
            }
            return 0;

        case WM_CLOSE:
            hide();
            return 0;

        default:
            return DefWindowProcW(hwnd_, msg, wparam, lparam);
    }
}

}  // namespace guibao
