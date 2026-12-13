#include "dashboard_panel.h"

#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace guibao {

namespace {
constexpr wchar_t kDashClassName[] = L"GuiBaoDashboardPanelClass";
}  // namespace

DashboardPanel::DashboardPanel() : spark_samples_(48, 0.0f) {}

DashboardPanel::~DashboardPanel() {
    destroy();
}

bool DashboardPanel::create(HINSTANCE hinst, DashboardCallbacks cb) {
    cb_ = std::move(cb);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &DashboardPanel::wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
    wc.lpszClassName = kDashClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kDashClassName,
        L"NPU 算力仪表盘",
        WS_POPUP,
        240, 160, 412, 602,
        nullptr, nullptr, hinst, this);
    if (!hwnd_) return false;

    dpi_scale_ = get_window_dpi_scale(hwnd_);
    int px_w = static_cast<int>(std::round(kDipW * dpi_scale_));
    int px_h = static_cast<int>(std::round(kDipH * dpi_scale_));
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, px_w, px_h, SWP_NOMOVE | SWP_NOACTIVATE);
    apply_modern_window_chrome(hwnd_, static_cast<int>(16.0f * dpi_scale_));

    title_fmt_ = D2DContext::instance().make_text_format(14.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    muted_fmt_ = D2DContext::instance().make_text_format(11.0f, DWRITE_FONT_WEIGHT_NORMAL);
    section_fmt_ = D2DContext::instance().make_text_format(12.0f, DWRITE_FONT_WEIGHT_BOLD);
    kpi_fmt_ = D2DContext::instance().make_text_format(20.0f, DWRITE_FONT_WEIGHT_EXTRA_BOLD);
    btn_fmt_ = D2DContext::instance().make_text_format(12.0f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    right_fmt_ = D2DContext::instance().make_text_format(11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    body_fmt_ = D2DContext::instance().make_text_format(12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    init_layout();
    return true;
}

void DashboardPanel::destroy() {
    rt_.Reset();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void DashboardPanel::init_layout() {
    items_.clear();
    items_.push_back({"update_app", "🔄 检查更新", D2D1::RectF(kDipW - 146.0f, 13.0f, kDipW - 46.0f, 37.0f), false, false});
    items_.push_back({"close", "✕", D2D1::RectF(kDipW - 40.0f, 12.0f, kDipW - 14.0f, 38.0f), false, false});

    // Model switch button
    items_.push_back({"model_switch", "切换模型 ↻", D2D1::RectF(kDipW - 98.0f, 44.0f, kDipW - 16.0f, 66.0f), false, false});

    // 3 feed buttons (y = 370..400)
    float fx = 16.0f;
    float fw = (kDipW - 32.0f - 12.0f) / 3.0f;
    items_.push_back({"feed_candy", "⚡ 算力软糖", D2D1::RectF(fx, 368.0f, fx + fw, 398.0f), false, false});
    items_.push_back({"feed_coffee", "🧋 续命冰美式", D2D1::RectF(fx + fw + 6.0f, 368.0f, fx + fw * 2.0f + 6.0f, 398.0f), false, false});
    items_.push_back({"feed_cookie", "🍪 Bug饼干", D2D1::RectF(fx + fw * 2.0f + 12.0f, 368.0f, kDipW - 16.0f, 398.0f), false, false});

    // Settings checkboxes (y = 432..536)
    items_.push_back({"cb_clip_watch", "系统通知自动感知剪贴板（复制后弹一键气泡）", D2D1::RectF(16.0f, 430.0f, kDipW - 16.0f, 454.0f), false, true});
    items_.push_back({"cb_clip_auto", "剪贴板变化时直接自动翻译/排错（免点击）", D2D1::RectF(16.0f, 458.0f, kDipW - 16.0f, 482.0f), false, true});
    items_.push_back({"cb_watch", "暗中观察当前窗口并吐槽", D2D1::RectF(16.0f, 486.0f, kDipW - 106.0f, 510.0f), false, true});
    items_.push_back({"interval_cycle", "每 90 秒", D2D1::RectF(kDipW - 98.0f, 486.0f, kDipW - 16.0f, 510.0f), false, false});
    items_.push_back({"cb_gravity", "物理重力弹跳模式（取消则失重悬浮）", D2D1::RectF(16.0f, 514.0f, kDipW - 16.0f, 538.0f), false, true});

    // Bottom 3 quick actions (y = 552..586)
    float aw = (kDipW - 32.0f - 16.0f) / 3.0f;
    items_.push_back({"observe_now", "👀 立刻偷看", D2D1::RectF(16.0f, 552.0f, 16.0f + aw, 586.0f), false, false});
    items_.push_back({"pat_now", "💆 摸摸头", D2D1::RectF(16.0f + aw + 8.0f, 552.0f, 16.0f + aw * 2.0f + 8.0f, 586.0f), false, false});
    items_.push_back({"benchmark", "🚀 NPU 测速", D2D1::RectF(16.0f + aw * 2.0f + 16.0f, 552.0f, kDipW - 16.0f, 586.0f), true, false});
}

void DashboardPanel::show_near(RECT pet_body_screen_rect) {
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
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void DashboardPanel::hide() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

void DashboardPanel::set_available_models(const std::vector<std::string>& models) {
    models_ = models;
    if (is_visible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void DashboardPanel::set_update_button_state(const std::string& label, bool highlight) {
    update_btn_label_ = label;
    update_btn_highlight_ = highlight;
    if (is_visible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void DashboardPanel::update_telemetry(const BrainTelemetry& t, const PetStats& stats, Mood active_mood) {
    telemetry_ = t;
    stats_ = stats;
    active_mood_ = active_mood;

    float v = t.is_busy ? static_cast<float>(std::max(0.0, t.live_tps)) : 0.0f;
    spark_samples_.push_back(v);
    if (spark_samples_.size() > 48) spark_samples_.pop_front();
    float cur_max = 10.0f;
    for (float s : spark_samples_) cur_max = std::max(cur_max, s);
    spark_peak_ = std::max(15.0f, cur_max * 1.18f);

    if (is_visible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void DashboardPanel::ensure_rt() {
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

void DashboardPanel::render() {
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

    auto draw_text = [&](const std::string& utf8, IDWriteTextFormat* fmt, D2D1_RECT_F rc, uint32_t hex) {
        std::wstring w = utf8_to_wide(utf8);
        rt_->DrawTextW(w.c_str(), static_cast<UINT32>(w.size()), fmt, rc, solid(hex));
    };

    // Border
    rt_->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(0.75f, 0.75f, kDipW - 0.75f, kDipH - 0.75f), 14.0f, 14.0f),
        solid(0x2A2E4D), 1.5f);

    // Header
    draw_text(std::string("⚡ 硅宝 NPU · v") + kAppVersion, title_fmt_.Get(), D2D1::RectF(16.0f, 12.0f, kDipW - 152.0f, 38.0f), 0xF8FAFC);

    // Device & model subtitle
    std::string dev_line = telemetry_.active_device + " · " + truncate_utf8_chars(telemetry_.model_name, 26);
    draw_text(dev_line, muted_fmt_.Get(), D2D1::RectF(16.0f, 47.0f, kDipW - 104.0f, 68.0f), 0x94A3B8);

    // 3 KPI Metric Cards (y = 74..148)
    float card_w = (kDipW - 32.0f - 16.0f) / 3.0f;
    double shown_tps = (telemetry_.is_busy && telemetry_.live_tps > 0.0) ? telemetry_.live_tps : telemetry_.last_tps;
    char tps_buf[32], ttft_buf[32], tot_buf[32];
    std::snprintf(tps_buf, sizeof(tps_buf), "%.1f", shown_tps);
    if (telemetry_.last_ttft_ms > 0.0) std::snprintf(ttft_buf, sizeof(ttft_buf), "%d", static_cast<int>(telemetry_.last_ttft_ms));
    else std::snprintf(ttft_buf, sizeof(ttft_buf), "--");
    std::snprintf(tot_buf, sizeof(tot_buf), "%d", telemetry_.total_tokens);

    struct KpiDef { const char* title; const char* val; const char* unit; uint32_t col; };
    KpiDef kpis[3] = {
        {"生成速度", tps_buf, "tok/s", 0x22D3EE},
        {"首字延迟", ttft_buf, "ms", 0xA78BFA},
        {"累计产出", tot_buf, "tokens", 0x34D399},
    };
    for (int i = 0; i < 3; ++i) {
        float x0 = 16.0f + static_cast<float>(i) * (card_w + 8.0f);
        D2D1_RECT_F cr = D2D1::RectF(x0, 74.0f, x0 + card_w, 146.0f);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(cr, 12.0f, 12.0f), solid(0x161A2E));
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(cr, 12.0f, 12.0f), solid(0x252B48), 1.0f);
        draw_text(kpis[i].title, muted_fmt_.Get(), D2D1::RectF(x0 + 10.0f, 82.0f, cr.right - 8.0f, 98.0f), 0x94A3B8);
        draw_text(kpis[i].val, kpi_fmt_.Get(), D2D1::RectF(x0 + 10.0f, 98.0f, cr.right - 8.0f, 126.0f), kpis[i].col);
        draw_text(kpis[i].unit, muted_fmt_.Get(), D2D1::RectF(x0 + 10.0f, 126.0f, cr.right - 8.0f, 142.0f), 0x94A3B8);
    }

    // Sparkline section (y = 156..242)
    draw_text("实时推理吞吐波形 (tok/s)", section_fmt_.Get(), D2D1::RectF(16.0f, 156.0f, 220.0f, 174.0f), 0xA5B4FC);
    draw_text("● " + telemetry_.status_text, right_fmt_.Get(), D2D1::RectF(210.0f, 155.0f, kDipW - 16.0f, 174.0f),
              telemetry_.is_busy ? 0x22D3EE : 0x34D399);

    D2D1_RECT_F sp_rc = D2D1::RectF(16.0f, 178.0f, kDipW - 16.0f, 240.0f);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(sp_rc, 10.0f, 10.0f), solid(0x111526));
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(sp_rc, 10.0f, 10.0f), solid(0x232946), 1.0f);

    float sp_w = sp_rc.right - sp_rc.left;
    float sp_h = sp_rc.bottom - sp_rc.top;
    rt_->DrawLine(D2D1::Point2F(sp_rc.left + 8, sp_rc.top + sp_h * 0.35f),
                  D2D1::Point2F(sp_rc.right - 8, sp_rc.top + sp_h * 0.35f), solid(0xFFFFFF, 0.08f), 1.0f);
    rt_->DrawLine(D2D1::Point2F(sp_rc.left + 8, sp_rc.top + sp_h * 0.70f),
                  D2D1::Point2F(sp_rc.right - 8, sp_rc.top + sp_h * 0.70f), solid(0xFFFFFF, 0.08f), 1.0f);

    if (spark_samples_.size() >= 2) {
        float pad = 8.0f;
        float uw = sp_w - pad * 2.0f;
        float uh = sp_h - pad * 2.0f;
        size_t n = spark_samples_.size();

        ComPtr<ID2D1PathGeometry> line_g, fill_g;
        D2DContext::instance().d2d()->CreatePathGeometry(line_g.GetAddressOf());
        D2DContext::instance().d2d()->CreatePathGeometry(fill_g.GetAddressOf());

        ComPtr<ID2D1GeometrySink> ls, fs;
        if (line_g && fill_g && SUCCEEDED(line_g->Open(ls.GetAddressOf())) && SUCCEEDED(fill_g->Open(fs.GetAddressOf()))) {
            auto pt_at = [&](size_t idx) {
                float x = sp_rc.left + pad + (static_cast<float>(idx) / static_cast<float>(n - 1)) * uw;
                float ratio = std::min(1.0f, spark_samples_[idx] / spark_peak_);
                float y = (sp_rc.bottom - pad) - ratio * uh;
                return D2D1::Point2F(x, y);
            };
            D2D1_POINT_2F p0 = pt_at(0);
            ls->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
            fs->BeginFigure(D2D1::Point2F(p0.x, sp_rc.bottom - pad), D2D1_FIGURE_BEGIN_FILLED);
            fs->AddLine(p0);
            for (size_t i = 1; i < n; ++i) {
                D2D1_POINT_2F pi = pt_at(i);
                ls->AddLine(pi);
                fs->AddLine(pi);
            }
            D2D1_POINT_2F plast = pt_at(n - 1);
            fs->AddLine(D2D1::Point2F(plast.x, sp_rc.bottom - pad));
            ls->EndFigure(D2D1_FIGURE_END_OPEN);
            fs->EndFigure(D2D1_FIGURE_END_CLOSED);
            ls->Close();
            fs->Close();

            D2D1_GRADIENT_STOP fstops[2] = {
                {0.0f, hex_d2d(0x38BDF8, 0.36f)},
                {1.0f, hex_d2d(0x6366F1, 0.03f)},
            };
            ComPtr<ID2D1GradientStopCollection> fsc;
            rt_->CreateGradientStopCollection(fstops, 2, fsc.GetAddressOf());
            ComPtr<ID2D1LinearGradientBrush> fbr;
            rt_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, sp_rc.top), D2D1::Point2F(0, sp_rc.bottom)),
                fsc.Get(), fbr.GetAddressOf());
            if (fbr) rt_->FillGeometry(fill_g.Get(), fbr.Get());

            D2D1_GRADIENT_STOP lstops[2] = {
                {0.0f, hex_d2d(0x818CF8)},
                {1.0f, hex_d2d(0x22D3EE)},
            };
            ComPtr<ID2D1GradientStopCollection> lsc;
            rt_->CreateGradientStopCollection(lstops, 2, lsc.GetAddressOf());
            ComPtr<ID2D1LinearGradientBrush> lbr;
            rt_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(sp_rc.left, 0), D2D1::Point2F(sp_rc.right, 0)),
                lsc.Get(), lbr.GetAddressOf());
            if (lbr) rt_->DrawGeometry(line_g.Get(), lbr.Get(), 2.0f);
        }
    }

    // Pet Vitals Section (y = 252..360)
    draw_text("🫧 硅宝状态 & 投喂", section_fmt_.Get(), D2D1::RectF(16.0f, 252.0f, 240.0f, 270.0f), 0xA5B4FC);

    auto draw_vital = [&](float y, const char* lbl, double val, uint32_t col, const std::string& rtxt) {
        draw_text(lbl, body_fmt_.Get(), D2D1::RectF(16.0f, y, 52.0f, y + 18.0f), 0xCBD5E1);
        D2D1_RECT_F track = D2D1::RectF(56.0f, y + 5.0f, kDipW - 110.0f, y + 13.0f);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(track, 4.0f, 4.0f), solid(0x1A1F36));
        float pct = static_cast<float>(std::clamp(val, 0.0, 100.0) / 100.0);
        if (pct > 0.01f) {
            D2D1_RECT_F fill = D2D1::RectF(track.left, track.top, track.left + (track.right - track.left) * pct, track.bottom);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(fill, 4.0f, 4.0f), solid(col));
        }
        draw_text(rtxt, right_fmt_.Get(), D2D1::RectF(kDipW - 106.0f, y, kDipW - 16.0f, y + 18.0f), 0x94A3B8);
    };

    draw_vital(276.0f, "心情", stats_.mood, 0xA78BFA,
               std::to_string(static_cast<int>(stats_.mood)) + " · " + mood_palette(active_mood_).label);
    draw_vital(298.0f, "饱食", stats_.hunger, 0x34D399, std::to_string(static_cast<int>(stats_.hunger)) + "%");
    draw_vital(320.0f, "精力", stats_.energy, 0x38BDF8, std::to_string(static_cast<int>(stats_.energy)) + "%");
    draw_vital(342.0f, "好感", stats_.affection, 0xF472B6,
               std::to_string(static_cast<int>(stats_.affection)) + " · " + stats_.affection_title());

    // Settings Section header
    draw_text("⚙ 智能感知 & 互动设置", section_fmt_.Get(), D2D1::RectF(16.0f, 408.0f, 260.0f, 426.0f), 0xA5B4FC);

    // Draw interactive items (buttons + checkboxes)
    for (const auto& item : items_) {
        bool hov = (item.id == hovered_id_);
        if (item.checkbox) {
            bool checked = false;
            if (item.id == "cb_clip_watch") checked = stats_.clipboard_watch_enabled;
            else if (item.id == "cb_clip_auto") checked = stats_.clipboard_auto_reply;
            else if (item.id == "cb_watch") checked = stats_.watcher_enabled;
            else if (item.id == "cb_gravity") checked = stats_.gravity_enabled;

            float cy = (item.rect.top + item.rect.bottom) * 0.5f;
            D2D1_RECT_F box = D2D1::RectF(item.rect.left, cy - 7.5f, item.rect.left + 15.0f, cy + 7.5f);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(box, 4.0f, 4.0f), solid(checked ? 0x4F46E5 : 0x161A2E));
            rt_->DrawRoundedRectangle(D2D1::RoundedRect(box, 4.0f, 4.0f),
                                      solid(checked ? 0x818CF8 : (hov ? 0x6366F1 : 0x334155)), 1.2f);
            if (checked) {
                rt_->DrawLine(D2D1::Point2F(box.left + 3.2f, cy + 0.2f), D2D1::Point2F(box.left + 6.4f, cy + 3.5f), solid(0xFFFFFF), 1.8f);
                rt_->DrawLine(D2D1::Point2F(box.left + 6.4f, cy + 3.5f), D2D1::Point2F(box.right - 3.0f, cy - 3.5f), solid(0xFFFFFF), 1.8f);
            }
            draw_text(item.label, body_fmt_.Get(), D2D1::RectF(item.rect.left + 22.0f, item.rect.top, item.rect.right, item.rect.bottom),
                      hov ? 0xF8FAFC : 0xCBD5E1);
        } else {
            std::string label = item.label;
            bool is_update_hi = (item.id == "update_app" && update_btn_highlight_);
            if (item.id == "update_app") {
                label = update_btn_label_;
            } else if (item.id == "interval_cycle") {
                if (stats_.watcher_interval_sec <= 55) label = "每 50 秒";
                else if (stats_.watcher_interval_sec <= 120) label = "每 90 秒";
                else label = "每 3 分钟";
            } else if (item.id == "model_switch" && models_.size() <= 1) {
                label = "单模型";
            }

            uint32_t bg = is_update_hi ? (hov ? 0x0891B2 : 0x0E7490)
                        : item.primary ? (hov ? 0x6366F1 : 0x4F46E5)
                                       : (hov ? 0x252C4E : 0x1B2038);
            uint32_t bd = is_update_hi ? 0x22D3EE
                        : item.primary ? 0x818CF8
                                       : (hov ? 0x6366F1 : 0x2D3559);
            uint32_t fg = (item.primary || is_update_hi) ? 0xFFFFFF : 0xE2E8F0;

            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(item.rect, 9.0f, 9.0f);
            rt_->FillRoundedRectangle(rr, solid(bg));
            rt_->DrawRoundedRectangle(rr, solid(bd), 1.0f);
            draw_text(label, btn_fmt_.Get(), item.rect, fg);
        }
    }

    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        rt_.Reset();
    }
}

LRESULT CALLBACK DashboardPanel::wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    DashboardPanel* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<DashboardPanel*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<DashboardPanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->handle_msg(msg, wparam, lparam);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT DashboardPanel::handle_msg(UINT msg, WPARAM wparam, LPARAM lparam) {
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
            for (const auto& item : items_) {
                if (x >= item.rect.left && x <= item.rect.right && y >= item.rect.top && y <= item.rect.bottom) {
                    hit = item.id;
                    break;
                }
            }
            if (hit != hovered_id_) {
                hovered_id_ = hit;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (!hovered_id_.empty()) {
                hovered_id_.clear();
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;

        case WM_SETCURSOR:
            if (!hovered_id_.empty()) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            return DefWindowProcW(hwnd_, msg, wparam, lparam);

        case WM_LBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
            float y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
            for (const auto& item : items_) {
                if (x >= item.rect.left && x <= item.rect.right && y >= item.rect.top && y <= item.rect.bottom) {
                    if (item.id == "close") hide();
                    else if (item.id == "update_app" && cb_.on_update_clicked) cb_.on_update_clicked();
                    else if (item.id == "feed_candy" && cb_.on_feed_pet) cb_.on_feed_pet("算力软糖");
                    else if (item.id == "feed_coffee" && cb_.on_feed_pet) cb_.on_feed_pet("续命冰美式");
                    else if (item.id == "feed_cookie" && cb_.on_feed_pet) cb_.on_feed_pet("野生Bug饼干");
                    else if (item.id == "observe_now" && cb_.on_observe_now) cb_.on_observe_now();
                    else if (item.id == "pat_now" && cb_.on_pat_pet) cb_.on_pat_pet();
                    else if (item.id == "benchmark" && cb_.on_run_benchmark) cb_.on_run_benchmark();
                    else if (item.id == "cb_clip_watch") {
                        stats_.clipboard_watch_enabled = !stats_.clipboard_watch_enabled;
                        if (cb_.on_clipboard_watch_toggled) cb_.on_clipboard_watch_toggled(stats_.clipboard_watch_enabled);
                        InvalidateRect(hwnd_, nullptr, FALSE);
                    } else if (item.id == "cb_clip_auto") {
                        stats_.clipboard_auto_reply = !stats_.clipboard_auto_reply;
                        if (cb_.on_clipboard_auto_toggled) cb_.on_clipboard_auto_toggled(stats_.clipboard_auto_reply);
                        InvalidateRect(hwnd_, nullptr, FALSE);
                    } else if (item.id == "cb_watch") {
                        stats_.watcher_enabled = !stats_.watcher_enabled;
                        if (cb_.on_watcher_toggled) cb_.on_watcher_toggled(stats_.watcher_enabled);
                        InvalidateRect(hwnd_, nullptr, FALSE);
                    } else if (item.id == "interval_cycle") {
                        int next_sec = (stats_.watcher_interval_sec <= 55) ? 90
                                     : (stats_.watcher_interval_sec <= 120) ? 180 : 50;
                        stats_.watcher_interval_sec = next_sec;
                        if (cb_.on_watcher_interval_changed) cb_.on_watcher_interval_changed(next_sec);
                        InvalidateRect(hwnd_, nullptr, FALSE);
                    } else if (item.id == "cb_gravity") {
                        stats_.gravity_enabled = !stats_.gravity_enabled;
                        if (cb_.on_gravity_toggled) cb_.on_gravity_toggled(stats_.gravity_enabled);
                        InvalidateRect(hwnd_, nullptr, FALSE);
                    } else if (item.id == "model_switch" && models_.size() > 1 && cb_.on_model_selected) {
                        size_t cur_idx = 0;
                        for (size_t i = 0; i < models_.size(); ++i) {
                            if (models_[i] == telemetry_.model_name) {
                                cur_idx = i;
                                break;
                            }
                        }
                        std::string next_model = models_[(cur_idx + 1) % models_.size()];
                        cb_.on_model_selected(next_model);
                    }
                    return 0;
                }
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
