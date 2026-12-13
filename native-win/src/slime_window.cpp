#include "slime_window.h"

#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace guibao {

namespace {

constexpr UINT_PTR kTimerTickId = 1;
constexpr wchar_t kSlimeClassName[] = L"GuiBaoSlimeWindowClass";

double now_seconds() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER cnt{};
    QueryPerformanceCounter(&cnt);
    return static_cast<double>(cnt.QuadPart) / static_cast<double>(freq.QuadPart);
}

float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

}  // namespace

SlimeWindow::SlimeWindow() : rng_(std::random_device{}()) {
    const auto& pal = mood_palette(Mood::Smug);
    cur_core_ = ColorF::from_hex(pal.core_hex);
    cur_edge_ = ColorF::from_hex(pal.edge_hex);
    cur_glow_ = ColorF::from_hex(pal.glow_hex);
}

SlimeWindow::~SlimeWindow() {
    destroy();
}

bool SlimeWindow::create(HINSTANCE hinst, SlimeCallbacks callbacks) {
    cb_ = std::move(callbacks);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &SlimeWindow::wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kSlimeClassName;
    RegisterClassExW(&wc);

    RECT work = get_primary_work_area();
    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kSlimeClassName,
        L"硅宝 NPU 桌宠",
        WS_POPUP,
        work.right - 260,
        work.bottom - 240,
        190,
        190,
        nullptr,
        nullptr,
        hinst,
        this);

    if (!hwnd_) return false;

    dpi_scale_ = get_window_dpi_scale(hwnd_);
    float win_px = kCanvasDip * dpi_scale_;
    pos_x_ = static_cast<float>(work.right) - win_px - 44.0f * dpi_scale_;
    pos_y_ = static_cast<float>(work.bottom) - win_px - 22.0f * dpi_scale_;

    D2D1_STROKE_STYLE_PROPERTIES ssp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_CAP_STYLE_ROUND,
        D2D1_LINE_JOIN_ROUND);
    D2DContext::instance().d2d()->CreateStrokeStyle(ssp, nullptr, 0, round_stroke_.GetAddressOf());

    last_tick_sec_ = now_seconds();
    SetTimer(hwnd_, kTimerTickId, 16, nullptr);
    render();
    return true;
}

void SlimeWindow::destroy() {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerTickId);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void SlimeWindow::show() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    render();
}

void SlimeWindow::hide() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

void SlimeWindow::recall_home() {
    RECT work = get_primary_work_area();
    float win_px = kCanvasDip * dpi_scale_;
    pos_x_ = static_cast<float>(work.right) - win_px - 44.0f * dpi_scale_;
    pos_y_ = static_cast<float>(work.bottom) - win_px - 22.0f * dpi_scale_;
    vx_ = 0.0f;
    vy_ = 0.0f;
    show();
    trigger_jiggle(0.28f);
    if (cb_.on_position_changed) cb_.on_position_changed(pet_body_screen_rect());
}

void SlimeWindow::set_base_mood(Mood mood) {
    mood_ = mood;
}

void SlimeWindow::set_temp_mood(Mood mood, double duration_sec) {
    has_temp_mood_ = true;
    temp_mood_ = mood;
    temp_mood_until_ = now_seconds() + duration_sec;
}

void SlimeWindow::set_thinking(bool thinking) {
    is_thinking_ = thinking;
    if (thinking) trigger_jiggle(0.14f);
}

void SlimeWindow::set_gravity(bool enabled) {
    gravity_enabled_ = enabled;
    trigger_jiggle(0.20f);
}

Mood SlimeWindow::active_mood() const {
    if (is_thinking_) return Mood::Thinking;
    if (has_temp_mood_ && now_seconds() < temp_mood_until_) {
        return temp_mood_;
    }
    has_temp_mood_ = false;
    return mood_;
}

uint32_t SlimeWindow::active_accent_hex() const {
    return mood_palette(active_mood()).glow_hex;
}

void SlimeWindow::trigger_jiggle(float intensity) {
    vsx_ += intensity * 14.0f;
    vsy_ -= intensity * 14.0f;
    wobble_amp_ = std::min(8.5f, wobble_amp_ + intensity * 18.0f);
}

void SlimeWindow::spawn_particles(const std::string& kind, int count) {
    float cx = kCanvasDip * 0.5f;
    float cy = kCanvasDip * 0.5f - 8.0f;

    ColorF base = ColorF::from_hex(0xE2E8F0);
    if (kind == "heart") base = ColorF::from_hex(0xF472B6);
    else if (kind == "spark") base = ColorF::from_hex(0x38BDF8);
    else if (kind == "bolt") base = ColorF::from_hex(0x22D3EE);
    else if (kind == "zzz") base = ColorF::from_hex(0xA5B4FC);
    else if (kind == "crumb") base = ColorF::from_hex(0xFBBF24);

    std::uniform_real_distribution<float> ang_dist(-static_cast<float>(std::numbers::pi) * 0.85f,
                                                   -static_cast<float>(std::numbers::pi) * 0.15f);
    std::uniform_real_distribution<float> spd_dist(28.0f, 68.0f);
    std::uniform_real_distribution<float> ox_dist(-24.0f, 24.0f);
    std::uniform_real_distribution<float> oy_dist(-16.0f, 12.0f);
    std::uniform_real_distribution<float> life_dist(0.85f, 1.45f);
    std::uniform_real_distribution<float> sz_dist(11.0f, 16.0f);

    for (int i = 0; i < count; ++i) {
        float ang = ang_dist(rng_);
        float spd = spd_dist(rng_);
        Particle pt;
        pt.x = cx + ox_dist(rng_);
        pt.y = cy + oy_dist(rng_);
        pt.vx = std::cos(ang) * spd * 0.65f;
        pt.vy = std::sin(ang) * spd;
        pt.life = 0.0f;
        pt.max_life = life_dist(rng_);
        pt.kind = kind;
        pt.color = base;
        pt.size = sz_dist(rng_);
        particles_.push_back(std::move(pt));
    }
}

RECT SlimeWindow::pet_body_screen_rect() const {
    float half = (kCanvasDip * 0.5f) * dpi_scale_;
    float cx = pos_x_ + half;
    float cy = pos_y_ + half;
    float r = (kBaseRadius + 14.0f) * dpi_scale_;
    RECT rc{
        static_cast<LONG>(std::round(cx - r)),
        static_cast<LONG>(std::round(cy - r)),
        static_cast<LONG>(std::round(cx + r)),
        static_cast<LONG>(std::round(cy + r)),
    };
    return rc;
}

bool SlimeWindow::hit_body_dip(float x, float y) const {
    float cx = kCanvasDip * 0.5f;
    float cy = kCanvasDip * 0.5f;
    return std::hypot(x - cx, y - cy) <= (kBaseRadius + 14.0f);
}

LRESULT CALLBACK SlimeWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    SlimeWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<SlimeWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<SlimeWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->handle_msg(msg, wparam, lparam);
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT SlimeWindow::handle_msg(UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_TIMER:
            if (wparam == kTimerTickId) {
                if (IsWindowVisible(hwnd_)) tick();
            }
            return 0;

        case WM_DPICHANGED: {
            UINT new_dpi = HIWORD(wparam);
            if (new_dpi > 0) dpi_scale_ = static_cast<float>(new_dpi) / 96.0f;
            render();
            return 0;
        }

        case WM_RBUTTONUP: {
            POINT pt{};
            GetCursorPos(&pt);
            if (cb_.on_right_clicked) cb_.on_right_clicked(pt);
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            float x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
            float y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
            if (hit_body_dip(x, y)) {
                dragging_ = false;
                ReleaseCapture();
                trigger_jiggle(0.25f);
                if (cb_.on_double_clicked) cb_.on_double_clicked();
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
            float y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
            if (hit_body_dip(x, y)) {
                dragging_ = true;
                SetCapture(hwnd_);
                POINT scr{};
                GetCursorPos(&scr);
                press_screen_px_ = scr;
                last_drag_screen_px_ = scr;
                last_drag_sec_ = now_seconds();
                drag_offset_px_.x = scr.x - static_cast<LONG>(std::round(pos_x_));
                drag_offset_px_.y = scr.y - static_cast<LONG>(std::round(pos_y_));
                vx_ = 0.0f;
                vy_ = 0.0f;
                trigger_jiggle(0.18f);
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (dragging_ && (wparam & MK_LBUTTON)) {
                POINT scr{};
                GetCursorPos(&scr);
                double now = now_seconds();
                float dt = static_cast<float>(std::max(0.008, now - last_drag_sec_));
                float inst_vx = static_cast<float>(scr.x - last_drag_screen_px_.x) / dt;
                float inst_vy = static_cast<float>(scr.y - last_drag_screen_px_.y) / dt;
                vx_ = lerpf(vx_, inst_vx, 0.45f);
                vy_ = lerpf(vy_, inst_vy, 0.45f);
                last_drag_screen_px_ = scr;
                last_drag_sec_ = now;

                float speed = std::hypot(vx_, vy_) / dpi_scale_;
                if (speed > 80.0f) {
                    float stretch = std::min(0.18f, speed / 4500.0f);
                    if (std::fabs(vx_) > std::fabs(vy_)) {
                        sx_ = lerpf(sx_, 1.0f + stretch, 0.25f);
                        sy_ = lerpf(sy_, 1.0f - stretch * 0.7f, 0.25f);
                    } else {
                        sx_ = lerpf(sx_, 1.0f - stretch * 0.7f, 0.25f);
                        sy_ = lerpf(sy_, 1.0f + stretch, 0.25f);
                    }
                }

                pos_x_ = static_cast<float>(scr.x - drag_offset_px_.x);
                pos_y_ = static_cast<float>(scr.y - drag_offset_px_.y);
                render();
                if (cb_.on_position_changed) cb_.on_position_changed(pet_body_screen_rect());
                return 0;
            }

            // Head-pat detection over upper dome
            float x = static_cast<float>(GET_X_LPARAM(lparam)) / dpi_scale_;
            float y = static_cast<float>(GET_Y_LPARAM(lparam)) / dpi_scale_;
            float cx = kCanvasDip * 0.5f;
            float cy = kCanvasDip * 0.5f;
            float dx = x - cx;
            float dy = y - cy;
            if (std::fabs(dx) < kBaseRadius * 0.9f && dy >= (-kBaseRadius - 6.0f) && dy <= -6.0f) {
                if (has_last_hover_x_) {
                    float move_dx = std::fabs(x - last_hover_x_);
                    if (move_dx > 2.0f && move_dx < 40.0f) {
                        pat_accum_ += move_dx;
                        wobble_amp_ = std::min(4.0f, wobble_amp_ + 0.35f);
                        double now = now_seconds();
                        if (pat_accum_ > 155.0f && (now - last_pat_trigger_sec_) > 2.8) {
                            pat_accum_ = 0.0f;
                            last_pat_trigger_sec_ = now;
                            set_temp_mood(Mood::Blush, 3.8);
                            trigger_jiggle(0.20f);
                            spawn_particles("heart", 5);
                            if (cb_.on_head_patted) cb_.on_head_patted();
                        }
                    }
                }
                has_last_hover_x_ = true;
                last_hover_x_ = x;
            } else {
                has_last_hover_x_ = false;
                pat_accum_ = std::max(0.0f, pat_accum_ - 4.0f);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (dragging_) {
                dragging_ = false;
                ReleaseCapture();
                POINT scr{};
                GetCursorPos(&scr);
                float moved = std::hypot(
                    static_cast<float>(scr.x - press_screen_px_.x),
                    static_cast<float>(scr.y - press_screen_px_.y)) / dpi_scale_;
                if (moved < 7.0f) {
                    vx_ = 0.0f;
                    vy_ = 0.0f;
                    trigger_jiggle(0.28f);
                    spawn_particles("spark", 4);
                    if (cb_.on_poked) cb_.on_poked();
                } else {
                    float max_spd = 2100.0f * dpi_scale_;
                    float speed = std::hypot(vx_, vy_);
                    if (speed > max_spd) {
                        float scale = max_spd / speed;
                        vx_ *= scale;
                        vy_ *= scale;
                        speed = max_spd;
                    }
                    float dip_speed = speed / dpi_scale_;
                    if (dip_speed > 900.0f) {
                        set_temp_mood(Mood::Dizzy, 3.2);
                        if (cb_.on_thrown_hard) cb_.on_thrown_hard(dip_speed);
                    }
                }
            }
            return 0;
        }

        default:
            return DefWindowProcW(hwnd_, msg, wparam, lparam);
    }
}

void SlimeWindow::tick() {
    double now = now_seconds();
    float dt = static_cast<float>(std::clamp(now - last_tick_sec_, 0.004, 0.05));
    last_tick_sec_ = now;
    anim_time_ += dt;

    // Smooth mood palette transition
    Mood target_mood = active_mood();
    const auto& pal = mood_palette(target_mood);
    float blend = std::min(1.0f, dt * 6.5f);
    cur_core_ = ColorF::lerp(cur_core_, ColorF::from_hex(pal.core_hex), blend);
    cur_edge_ = ColorF::lerp(cur_edge_, ColorF::from_hex(pal.edge_hex), blend);
    cur_glow_ = ColorF::lerp(cur_glow_, ColorF::from_hex(pal.glow_hex), blend);

    // Physics update when not dragging
    if (!dragging_) {
        float win_px = kCanvasDip * dpi_scale_;
        POINT center_pt{
            static_cast<LONG>(pos_x_ + win_px * 0.5f),
            static_cast<LONG>(pos_y_ + win_px * 0.5f),
        };
        RECT work = get_monitor_work_area(center_pt);
        float margin = ((kCanvasDip * 0.5f) - kBaseRadius - 10.0f) * dpi_scale_;
        float min_x = static_cast<float>(work.left) - margin;
        float max_x = static_cast<float>(work.right) - win_px + margin;
        float min_y = static_cast<float>(work.top) - margin;
        float max_y = static_cast<float>(work.bottom) - win_px + margin;

        if (gravity_enabled_) {
            vy_ += (1550.0f * dpi_scale_) * dt;
        } else {
            float drag = std::exp(-3.5f * dt);
            vx_ *= drag;
            vy_ *= drag;
        }

        float prev_x = pos_x_;
        float prev_y = pos_y_;
        pos_x_ += vx_ * dt;
        pos_y_ += vy_ * dt;

        bool bounced = false;
        if (pos_x_ < min_x) {
            pos_x_ = min_x;
            if (std::fabs(vx_) > 90.0f * dpi_scale_) {
                vsx_ -= 5.0f;
                vsy_ += 5.0f;
                wobble_amp_ = std::min(8.0f, wobble_amp_ + 3.5f);
                bounced = true;
            }
            vx_ = -vx_ * 0.62f;
        } else if (pos_x_ > max_x) {
            pos_x_ = max_x;
            if (std::fabs(vx_) > 90.0f * dpi_scale_) {
                vsx_ -= 5.0f;
                vsy_ += 5.0f;
                wobble_amp_ = std::min(8.0f, wobble_amp_ + 3.5f);
                bounced = true;
            }
            vx_ = -vx_ * 0.62f;
        }

        if (pos_y_ < min_y) {
            pos_y_ = min_y;
            if (std::fabs(vy_) > 90.0f * dpi_scale_) {
                vsx_ += 4.5f;
                vsy_ -= 4.5f;
                bounced = true;
            }
            vy_ = -vy_ * 0.58f;
        } else if (pos_y_ > max_y) {
            pos_y_ = max_y;
            float impact = std::fabs(vy_) / dpi_scale_;
            if (impact > 140.0f) {
                float squash = std::min(0.38f, impact / 1800.0f);
                vsx_ += squash * 22.0f;
                vsy_ -= squash * 22.0f;
                wobble_amp_ = std::min(9.0f, wobble_amp_ + squash * 16.0f);
                bounced = true;
                vy_ = -vy_ * 0.44f;
            } else {
                vy_ = 0.0f;
            }
            vx_ *= std::exp(-6.5f * dt);
            if (std::fabs(vx_) < 8.0f * dpi_scale_) vx_ = 0.0f;
        }

        if (bounced && (std::fabs(vx_) > 420.0f * dpi_scale_ || std::fabs(vy_) > 420.0f * dpi_scale_)) {
            set_temp_mood(Mood::Dizzy, 2.8);
        }

        if ((std::fabs(pos_x_ - prev_x) > 0.25f || std::fabs(pos_y_ - prev_y) > 0.25f) &&
            cb_.on_position_changed) {
            cb_.on_position_changed(pet_body_screen_rect());
        }
    }

    // Spring-damper for jelly squash & stretch
    constexpr float stiffness = 145.0f;
    constexpr float damping = 10.5f;
    float ax = (1.0f - sx_) * stiffness - vsx_ * damping;
    float ay = (1.0f - sy_) * stiffness - vsy_ * damping;
    vsx_ += ax * dt;
    vsy_ += ay * dt;
    sx_ = std::clamp(sx_ + vsx_ * dt, 0.68f, 1.38f);
    sy_ = std::clamp(sy_ + vsy_ * dt, 0.68f, 1.38f);
    wobble_amp_ *= std::exp(-4.2f * dt);

    // Eye tracking toward global mouse cursor
    POINT cursor{};
    GetCursorPos(&cursor);
    float half = (kCanvasDip * 0.5f) * dpi_scale_;
    float dx = static_cast<float>(cursor.x) - (pos_x_ + half);
    float dy = static_cast<float>(cursor.y) - (pos_y_ + half);
    float dist = std::hypot(dx, dy) + 1e-4f;
    float max_shift = 5.5f;
    float strength = std::min(1.0f, dist / (240.0f * dpi_scale_));
    float tx = (dx / dist) * max_shift * strength;
    float ty = (dy / dist) * max_shift * strength;
    look_x_ = lerpf(look_x_, tx, std::min(1.0f, dt * 10.0f));
    look_y_ = lerpf(look_y_, ty, std::min(1.0f, dt * 10.0f));

    // Auto blinking
    blink_timer_ -= dt;
    if (blink_timer_ <= 0.0f) {
        std::uniform_real_distribution<float> blink_dist(2.6f, 5.8f);
        blink_timer_ = blink_dist(rng_);
        blink_progress_ = 1.0f;
    } else if (blink_progress_ > 0.0f) {
        blink_progress_ = std::max(0.0f, blink_progress_ - dt * 7.5f);
    }

    // Occasional ambient particles
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    if (target_mood == Mood::Thinking && u01(rng_) < dt * 3.5f) {
        spawn_particles("bolt", 1);
    } else if (target_mood == Mood::Sleepy && u01(rng_) < dt * 0.9f) {
        spawn_particles("zzz", 1);
    }

    // Update particles
    for (auto it = particles_.begin(); it != particles_.end();) {
        it->life += dt;
        if (it->life >= it->max_life) {
            it = particles_.erase(it);
        } else {
            it->x += it->vx * dt;
            it->y += it->vy * dt;
            it->vy -= 14.0f * dt;
            ++it;
        }
    }

    render();
}

ComPtr<ID2D1PathGeometry> SlimeWindow::build_fluid_path(float cx, float cy, float rx, float ry) const {
    constexpr int n = 16;
    D2D1_POINT_2F pts[n];
    float t = anim_time_;
    float thinking_boost = is_thinking_ ? 1.8f : 1.0f;

    for (int i = 0; i < n; ++i) {
        float theta = (2.0f * static_cast<float>(std::numbers::pi) * static_cast<float>(i)) / static_cast<float>(n);
        float wave1 = std::sin(theta * 3.0f + t * 2.4f * thinking_boost) * 1.45f;
        float wave2 = std::cos(theta * 2.0f - t * 1.7f) * 1.1f;
        float jiggle = std::sin(theta * 4.0f + t * 14.0f) * wobble_amp_ * 0.45f;
        float bottom_flatten = 1.0f + (std::sin(theta) > 0.25f ? 0.06f : -0.02f);
        float r_mod = 1.0f + (wave1 + wave2 + jiggle) / kBaseRadius;
        pts[i] = D2D1::Point2F(
            cx + std::cos(theta) * rx * r_mod * bottom_flatten,
            cy + std::sin(theta) * ry * r_mod);
    }

    ComPtr<ID2D1PathGeometry> geom;
    D2DContext::instance().d2d()->CreatePathGeometry(geom.GetAddressOf());
    if (!geom) return geom;

    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(geom->Open(sink.GetAddressOf())) && sink) {
        D2D1_POINT_2F first_mid = D2D1::Point2F((pts[n - 1].x + pts[0].x) * 0.5f, (pts[n - 1].y + pts[0].y) * 0.5f);
        sink->BeginFigure(first_mid, D2D1_FIGURE_BEGIN_FILLED);
        for (int i = 0; i < n; ++i) {
            const auto& nxt = pts[(i + 1) % n];
            D2D1_POINT_2F mid = D2D1::Point2F((pts[i].x + nxt.x) * 0.5f, (pts[i].y + nxt.y) * 0.5f);
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(pts[i], mid));
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
    }
    return geom;
}

void SlimeWindow::render() {
    if (!hwnd_) return;
    auto* rt = canvas_.begin(kCanvasDip, kCanvasDip, dpi_scale_);
    if (!rt) return;

    float cx = kCanvasDip * 0.5f;
    float cy = kCanvasDip * 0.5f + 4.0f;
    float t = anim_time_;

    float breath = std::sin(t * 2.3f) * 0.032f;
    float float_y = std::sin(t * 1.9f) * (gravity_enabled_ ? 1.4f : 3.5f);
    cy += float_y;

    float rx = kBaseRadius * (sx_ + breath);
    float ry = kBaseRadius * (sy_ - breath * 0.85f);
    Mood mood = active_mood();

    // 1. Ground shadow
    {
        D2D1_GRADIENT_STOP stops[2] = {
            {0.0f, D2D1::ColorF(8.0f / 255.0f, 10.0f / 255.0f, 22.0f / 255.0f, 85.0f / 255.0f)},
            {1.0f, D2D1::ColorF(8.0f / 255.0f, 10.0f / 255.0f, 22.0f / 255.0f, 0.0f)},
        };
        ComPtr<ID2D1GradientStopCollection> sc;
        rt->CreateGradientStopCollection(stops, 2, sc.GetAddressOf());
        ComPtr<ID2D1RadialGradientBrush> br;
        rt->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy + ry + 6.0f), D2D1::Point2F(0, 0), rx * 0.95f, 11.0f),
            sc.Get(), br.GetAddressOf());
        if (br) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + ry + 6.0f), rx * 0.88f, 9.0f), br.Get());
        }
    }

    // 2. Outer ambient neon glow aura
    {
        float glow_r = kBaseRadius * (is_thinking_ ? 1.88f : 1.55f);
        float pulse = 0.5f + 0.5f * std::sin(t * (is_thinking_ ? 7.0f : 2.2f));
        float a_in = (125.0f + pulse * (is_thinking_ ? 70.0f : 28.0f)) / 255.0f;
        float a_mid = (40.0f + pulse * 22.0f) / 255.0f;
        D2D1_GRADIENT_STOP stops[3] = {
            {0.0f, to_d2d(cur_glow_.with_alpha(a_in))},
            {0.55f, to_d2d(cur_glow_.with_alpha(a_mid))},
            {1.0f, to_d2d(cur_glow_.with_alpha(0.0f))},
        };
        ComPtr<ID2D1GradientStopCollection> sc;
        rt->CreateGradientStopCollection(stops, 3, sc.GetAddressOf());
        ComPtr<ID2D1RadialGradientBrush> br;
        rt->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), glow_r, glow_r),
            sc.Get(), br.GetAddressOf());
        if (br) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), glow_r, glow_r), br.Get());
        }
    }

    // 3. Spinning NPU energy ring when inferring
    if (is_thinking_) {
        float ring_r = kBaseRadius + 14.0f;
        float start_rad = std::fmod(t * 3.8f, 2.0f * static_cast<float>(std::numbers::pi));
        auto draw_arc = [&](float a0, float sweep, uint32_t hex, float width) {
            ComPtr<ID2D1PathGeometry> arc_geom;
            D2DContext::instance().d2d()->CreatePathGeometry(arc_geom.GetAddressOf());
            ComPtr<ID2D1GeometrySink> sink;
            if (arc_geom && SUCCEEDED(arc_geom->Open(sink.GetAddressOf())) && sink) {
                D2D1_POINT_2F p0 = D2D1::Point2F(cx + std::cos(a0) * ring_r, cy + std::sin(a0) * ring_r);
                D2D1_POINT_2F p1 = D2D1::Point2F(cx + std::cos(a0 + sweep) * ring_r, cy + std::sin(a0 + sweep) * ring_r);
                sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(
                    p1,
                    D2D1::SizeF(ring_r, ring_r),
                    0.0f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE,
                    D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                ComPtr<ID2D1SolidColorBrush> br;
                rt->CreateSolidColorBrush(hex_d2d(hex), br.GetAddressOf());
                if (br) rt->DrawGeometry(arc_geom.Get(), br.Get(), width, round_stroke_.Get());
            }
        };
        draw_arc(start_rad, 1.92f, 0x22D3EE, 2.4f);
        draw_arc(start_rad + static_cast<float>(std::numbers::pi), 1.65f, 0xA78BFA, 2.0f);
    }

    // 4. Main translucent fluid jelly body
    auto body_path = build_fluid_path(cx, cy, rx, ry);
    if (body_path) {
        ColorF c_hi = cur_core_.lighter(1.32f).with_alpha(242.0f / 255.0f);
        ColorF c_mid = cur_core_.with_alpha(232.0f / 255.0f);
        ColorF c_edge = cur_edge_.with_alpha(246.0f / 255.0f);
        D2D1_GRADIENT_STOP stops[3] = {
            {0.0f, to_d2d(c_hi)},
            {0.45f, to_d2d(c_mid)},
            {1.0f, to_d2d(c_edge)},
        };
        ComPtr<ID2D1GradientStopCollection> sc;
        rt->CreateGradientStopCollection(stops, 3, sc.GetAddressOf());
        float grad_r = std::max(rx, ry) * 1.45f;
        ComPtr<ID2D1RadialGradientBrush> body_br;
        rt->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(cx - rx * 0.28f, cy - ry * 0.34f),
                D2D1::Point2F(0, 0), grad_r, grad_r),
            sc.Get(), body_br.GetAddressOf());
        if (body_br) rt->FillGeometry(body_path.Get(), body_br.Get());

        ComPtr<ID2D1SolidColorBrush> rim_br;
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 95.0f / 255.0f), rim_br.GetAddressOf());
        if (rim_br) rt->DrawGeometry(body_path.Get(), rim_br.Get(), 1.4f);

        // 5. Inner bottom bounce light + glossy top-left specular highlight clipped to body
        ComPtr<ID2D1Layer> clip_layer;
        rt->CreateLayer(clip_layer.GetAddressOf());
        if (clip_layer) {
            rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), body_path.Get()), clip_layer.Get());

            // Bottom bounce light
            D2D1_GRADIENT_STOP bstops[2] = {
                {0.0f, to_d2d(cur_core_.lighter(1.5f).with_alpha(115.0f / 255.0f))},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
            };
            ComPtr<ID2D1GradientStopCollection> bsc;
            rt->CreateGradientStopCollection(bstops, 2, bsc.GetAddressOf());
            ComPtr<ID2D1RadialGradientBrush> bbr;
            rt->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(
                    D2D1::Point2F(cx + rx * 0.1f, cy + ry * 0.72f),
                    D2D1::Point2F(0, 0), rx * 0.9f, ry * 0.45f),
                bsc.Get(), bbr.GetAddressOf());
            if (bbr) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + rx * 0.1f, cy + ry * 0.7f), rx * 0.85f, ry * 0.42f), bbr.Get());
            }

            // Glassy top-left specular highlight
            D2D1_MATRIX_3X2_F saved;
            rt->GetTransform(&saved);
            rt->SetTransform(
                D2D1::Matrix3x2F::Rotation(-26.0f, D2D1::Point2F(0, 0)) *
                D2D1::Matrix3x2F::Translation(cx - rx * 0.33f, cy - ry * 0.42f) *
                saved);

            D2D1_GRADIENT_STOP sstops[2] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 195.0f / 255.0f)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 20.0f / 255.0f)},
            };
            ComPtr<ID2D1GradientStopCollection> ssc;
            rt->CreateGradientStopCollection(sstops, 2, ssc.GetAddressOf());
            ComPtr<ID2D1LinearGradientBrush> sbr;
            rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, -10), D2D1::Point2F(0, 10)),
                ssc.Get(), sbr.GetAddressOf());
            if (sbr) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(0, 0), rx * 0.32f, ry * 0.15f), sbr.Get());
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rx * 0.34f, ry * 0.14f), rx * 0.08f, ry * 0.06f), sbr.Get());
            }
            rt->SetTransform(saved);
            rt->PopLayer();
        }
    }

    // 6. Expressive face
    draw_face(rt, cx + look_x_ * 0.55f, cy + 2.0f + look_y_ * 0.45f, mood);

    // 7. Floating particles
    draw_particles(rt);

    canvas_.end_and_present(hwnd_, static_cast<int>(std::round(pos_x_)), static_cast<int>(std::round(pos_y_)));
}

void SlimeWindow::draw_face(ID2D1RenderTarget* rt, float fx, float fy, Mood mood) {
    float eye_dx = 15.5f;
    float eye_y = fy - 3.5f;

    ComPtr<ID2D1SolidColorBrush> ink_br;
    ComPtr<ID2D1SolidColorBrush> white_br;
    rt->CreateSolidColorBrush(D2D1::ColorF(18.0f / 255.0f, 16.0f / 255.0f, 36.0f / 255.0f, 235.0f / 255.0f), ink_br.GetAddressOf());
    rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 240.0f / 255.0f), white_br.GetAddressOf());
    if (!ink_br || !white_br) return;

    // Cheek blush
    if (mood == Mood::Blush || mood == Mood::Happy || mood == Mood::Smug) {
        float alpha = (mood == Mood::Blush) ? 155.0f / 255.0f : (mood == Mood::Happy ? 95.0f / 255.0f : 48.0f / 255.0f);
        ComPtr<ID2D1SolidColorBrush> blush_br;
        rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 120.0f / 255.0f, 175.0f / 255.0f, alpha), blush_br.GetAddressOf());
        if (blush_br) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fx - 23.0f, fy + 6.5f), 6.5f, 3.6f), blush_br.Get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fx + 23.0f, fy + 6.5f), 6.5f, 3.6f), blush_br.Get());
        }
    }

    bool is_blinking = blink_progress_ > 0.35f &&
                       mood != Mood::Dizzy && mood != Mood::Blush && mood != Mood::Sleepy && mood != Mood::Happy;

    auto draw_quad = [&](D2D1_POINT_2F p0, D2D1_POINT_2F ctrl, D2D1_POINT_2F p1, float width) {
        ComPtr<ID2D1PathGeometry> g;
        D2DContext::instance().d2d()->CreatePathGeometry(g.GetAddressOf());
        ComPtr<ID2D1GeometrySink> s;
        if (g && SUCCEEDED(g->Open(s.GetAddressOf())) && s) {
            s->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
            s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(ctrl, p1));
            s->EndFigure(D2D1_FIGURE_END_OPEN);
            s->Close();
            rt->DrawGeometry(g.Get(), ink_br.Get(), width, round_stroke_.Get());
        }
    };

    // Eyes
    if (is_blinking || mood == Mood::Sleepy) {
        rt->DrawLine(D2D1::Point2F(fx - eye_dx - 5, eye_y), D2D1::Point2F(fx - eye_dx + 5, eye_y), ink_br.Get(), 2.8f, round_stroke_.Get());
        rt->DrawLine(D2D1::Point2F(fx + eye_dx - 5, eye_y), D2D1::Point2F(fx + eye_dx + 5, eye_y), ink_br.Get(), 2.8f, round_stroke_.Get());
    } else if (mood == Mood::Happy) {
        for (int s : {-1, 1}) {
            float ex = fx + static_cast<float>(s) * eye_dx;
            draw_quad(D2D1::Point2F(ex - 6, eye_y + 2), D2D1::Point2F(ex, eye_y - 7), D2D1::Point2F(ex + 6, eye_y + 2), 3.0f);
        }
    } else if (mood == Mood::Blush) {
        // Shy > < eyes
        rt->DrawLine(D2D1::Point2F(fx - eye_dx - 5, eye_y - 4), D2D1::Point2F(fx - eye_dx + 4, eye_y), ink_br.Get(), 2.8f, round_stroke_.Get());
        rt->DrawLine(D2D1::Point2F(fx - eye_dx + 4, eye_y), D2D1::Point2F(fx - eye_dx - 5, eye_y + 4), ink_br.Get(), 2.8f, round_stroke_.Get());
        rt->DrawLine(D2D1::Point2F(fx + eye_dx + 5, eye_y - 4), D2D1::Point2F(fx + eye_dx - 4, eye_y), ink_br.Get(), 2.8f, round_stroke_.Get());
        rt->DrawLine(D2D1::Point2F(fx + eye_dx - 4, eye_y), D2D1::Point2F(fx + eye_dx + 5, eye_y + 4), ink_br.Get(), 2.8f, round_stroke_.Get());
    } else if (mood == Mood::Dizzy) {
        float spin = anim_time_ * 6.0f;
        for (int s : {-1, 1}) {
            float ex = fx + static_cast<float>(s) * eye_dx;
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ex, eye_y), 6.2f, 6.2f), ink_br.Get(), 2.4f);
            rt->DrawEllipse(
                D2D1::Ellipse(D2D1::Point2F(ex + std::cos(spin) * 2.0f, eye_y + std::sin(spin) * 2.0f), 2.5f, 2.5f),
                ink_br.Get(), 2.2f);
        }
    } else if (mood == Mood::Thinking) {
        ComPtr<ID2D1SolidColorBrush> cyan_br;
        rt->CreateSolidColorBrush(hex_d2d(0x38BDF8), cyan_br.GetAddressOf());
        for (int s : {-1, 1}) {
            float ex = fx + static_cast<float>(s) * eye_dx + look_x_ * 0.25f;
            float ey = eye_y + look_y_ * 0.25f;
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex, ey), 5.8f, 6.4f), ink_br.Get());
            if (cyan_br) rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex + 1.5f, ey - 1.8f), 2.5f, 2.5f), cyan_br.Get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex - 1.8f, ey + 1.6f), 1.3f, 1.3f), white_br.Get());
        }
    } else {
        // Round expressive eyes (Smug / Angry / Hungry)
        for (int s : {-1, 1}) {
            float ex = fx + static_cast<float>(s) * eye_dx + look_x_ * 0.35f;
            float ey = eye_y + look_y_ * 0.35f;
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex, ey), 5.6f, 6.3f), ink_br.Get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex - 1.8f, ey - 2.1f), 2.1f, 2.1f), white_br.Get());
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ex + 1.6f, ey + 1.8f), 1.0f, 1.0f), white_br.Get());
        }
        if (mood == Mood::Smug) {
            ComPtr<ID2D1SolidColorBrush> lid_br;
            rt->CreateSolidColorBrush(to_d2d(cur_core_), lid_br.GetAddressOf());
            if (lid_br) {
                rt->FillRectangle(D2D1::RectF(fx - eye_dx - 7, eye_y - 8, fx - eye_dx + 8, eye_y - 2.8f), lid_br.Get());
                rt->FillRectangle(D2D1::RectF(fx + eye_dx - 7, eye_y - 8, fx + eye_dx + 8, eye_y - 2.8f), lid_br.Get());
            }
            rt->DrawLine(D2D1::Point2F(fx - eye_dx - 6.5f, eye_y - 2.6f), D2D1::Point2F(fx - eye_dx + 6.5f, eye_y - 1.8f), ink_br.Get(), 2.3f, round_stroke_.Get());
            rt->DrawLine(D2D1::Point2F(fx + eye_dx - 6.5f, eye_y - 1.8f), D2D1::Point2F(fx + eye_dx + 6.5f, eye_y - 2.6f), ink_br.Get(), 2.3f, round_stroke_.Get());
        } else if (mood == Mood::Angry) {
            rt->DrawLine(D2D1::Point2F(fx - eye_dx - 6, eye_y - 8), D2D1::Point2F(fx - eye_dx + 5, eye_y - 4), ink_br.Get(), 2.8f, round_stroke_.Get());
            rt->DrawLine(D2D1::Point2F(fx + eye_dx + 6, eye_y - 8), D2D1::Point2F(fx + eye_dx - 5, eye_y - 4), ink_br.Get(), 2.8f, round_stroke_.Get());
        }
    }

    // Mouth
    float mouth_y = fy + 9.5f;
    if (mood == Mood::Smug) {
        draw_quad(D2D1::Point2F(fx - 6, mouth_y + 1), D2D1::Point2F(fx + 1, mouth_y + 4.5f), D2D1::Point2F(fx + 7.5f, mouth_y - 2.0f), 2.4f);
    } else if (mood == Mood::Happy || mood == Mood::Blush) {
        draw_quad(D2D1::Point2F(fx - 7, mouth_y - 1), D2D1::Point2F(fx - 3.5f, mouth_y + 4.5f), D2D1::Point2F(fx, mouth_y + 0.5f), 2.4f);
        draw_quad(D2D1::Point2F(fx, mouth_y + 0.5f), D2D1::Point2F(fx + 3.5f, mouth_y + 4.5f), D2D1::Point2F(fx + 7, mouth_y - 1), 2.4f);
    } else if (mood == Mood::Angry) {
        draw_quad(D2D1::Point2F(fx - 6, mouth_y + 3), D2D1::Point2F(fx, mouth_y - 3), D2D1::Point2F(fx + 6, mouth_y + 3), 2.4f);
    } else if (mood == Mood::Dizzy) {
        ComPtr<ID2D1PathGeometry> g;
        D2DContext::instance().d2d()->CreatePathGeometry(g.GetAddressOf());
        ComPtr<ID2D1GeometrySink> s;
        if (g && SUCCEEDED(g->Open(s.GetAddressOf())) && s) {
            s->BeginFigure(D2D1::Point2F(fx - 7, mouth_y), D2D1_FIGURE_BEGIN_HOLLOW);
            s->AddBezier(D2D1::BezierSegment(
                D2D1::Point2F(fx - 3, mouth_y - 4),
                D2D1::Point2F(fx + 3, mouth_y + 4),
                D2D1::Point2F(fx + 7, mouth_y)));
            s->EndFigure(D2D1_FIGURE_END_OPEN);
            s->Close();
            rt->DrawGeometry(g.Get(), ink_br.Get(), 2.4f, round_stroke_.Get());
        }
    } else if (mood == Mood::Hungry || mood == Mood::Thinking) {
        ComPtr<ID2D1SolidColorBrush> mouth_br;
        rt->CreateSolidColorBrush(D2D1::ColorF(18.0f / 255.0f, 16.0f / 255.0f, 36.0f / 255.0f, 175.0f / 255.0f), mouth_br.GetAddressOf());
        if (mouth_br) {
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(fx, mouth_y + 1), 3.4f, mood == Mood::Hungry ? 3.8f : 2.6f), mouth_br.Get());
        }
    } else if (mood == Mood::Sleepy) {
        rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(fx, mouth_y + 1), 2.5f, 2.2f), ink_br.Get(), 2.1f);
    }
}

void SlimeWindow::draw_particles(ID2D1RenderTarget* rt) {
    if (particles_.empty()) return;
    for (const auto& pt : particles_) {
        float ratio = std::clamp(1.0f - (pt.life / pt.max_life), 0.0f, 1.0f);
        ComPtr<ID2D1SolidColorBrush> br;
        rt->CreateSolidColorBrush(to_d2d(pt.color.with_alpha(ratio * 0.94f)), br.GetAddressOf());
        if (!br) continue;

        const wchar_t* glyph = L"✦";
        if (pt.kind == "heart") glyph = L"♥";
        else if (pt.kind == "bolt") glyph = L"⚡";
        else if (pt.kind == "zzz") glyph = L"z";
        else if (pt.kind == "crumb") glyph = L"●";

        float fsz = pt.size * (0.75f + 0.25f * ratio);
        auto fmt = D2DContext::instance().make_text_format(fsz, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, L"Segoe UI Symbol");
        if (fmt) {
            D2D1_RECT_F rc = D2D1::RectF(pt.x - 14.0f, pt.y - 14.0f, pt.x + 14.0f, pt.y + 14.0f);
            rt->DrawTextW(glyph, static_cast<UINT32>(wcslen(glyph)), fmt.Get(), rc, br.Get());
        }
    }
}

}  // namespace guibao
