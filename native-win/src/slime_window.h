#pragma once

#include "common.h"
#include "d2d_utils.h"
#include "pet_state.h"

#include <functional>
#include <random>
#include <string>
#include <vector>

namespace guibao {

struct Particle {
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
    float life = 0.0f;
    float max_life = 1.0f;
    std::string kind;  // "heart", "spark", "zzz", "bolt", "crumb"
    ColorF color;
    float size = 13.0f;
};

struct SlimeCallbacks {
    std::function<void()> on_poked;
    std::function<void()> on_double_clicked;
    std::function<void()> on_head_patted;
    std::function<void(float speed)> on_thrown_hard;
    std::function<void(POINT screen_pos)> on_right_clicked;
    std::function<void(RECT body_screen_rect)> on_position_changed;
};

class SlimeWindow {
public:
    static constexpr float kCanvasDip = 190.0f;
    static constexpr float kBaseRadius = 46.0f;

    SlimeWindow();
    ~SlimeWindow();

    bool create(HINSTANCE hinst, SlimeCallbacks callbacks);
    void destroy();

    HWND hwnd() const { return hwnd_; }
    bool is_visible() const { return hwnd_ && IsWindowVisible(hwnd_); }
    void show();
    void hide();
    void recall_home();

    void set_base_mood(Mood mood);
    void set_temp_mood(Mood mood, double duration_sec = 4.0);
    void set_thinking(bool thinking);
    void set_gravity(bool enabled);
    bool gravity_enabled() const { return gravity_enabled_; }

    Mood active_mood() const;
    uint32_t active_accent_hex() const;

    void trigger_jiggle(float intensity = 0.22f);
    void spawn_particles(const std::string& kind, int count = 5);

    // Physical screen rect of the slime's body (for anchoring SpeechBubble & Panels)
    RECT pet_body_screen_rect() const;

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT handle_msg(UINT msg, WPARAM wparam, LPARAM lparam);

    void tick();
    void render();
    bool hit_body_dip(float x, float y) const;
    void draw_face(ID2D1RenderTarget* rt, float fx, float fy, Mood mood);
    void draw_particles(ID2D1RenderTarget* rt);
    ComPtr<ID2D1PathGeometry> build_fluid_path(float cx, float cy, float rx, float ry) const;

    HWND hwnd_ = nullptr;
    SlimeCallbacks cb_;
    LayeredCanvas canvas_;
    float dpi_scale_ = 1.0f;

    // Mood & smooth color interpolation
    Mood mood_ = Mood::Smug;
    mutable bool has_temp_mood_ = false;
    mutable Mood temp_mood_ = Mood::Smug;
    mutable double temp_mood_until_ = 0.0;
    bool is_thinking_ = false;

    ColorF cur_core_;
    ColorF cur_edge_;
    ColorF cur_glow_;

    // Physics state (physical screen pixels of top-left of window)
    float pos_x_ = 0.0f;
    float pos_y_ = 0.0f;
    float vx_ = 0.0f;
    float vy_ = 0.0f;
    bool gravity_enabled_ = true;

    // Jelly squash/stretch spring state
    float sx_ = 1.0f;
    float sy_ = 1.0f;
    float vsx_ = 0.0f;
    float vsy_ = 0.0f;
    float wobble_amp_ = 0.0f;
    float anim_time_ = 0.0f;
    double last_tick_sec_ = 0.0;

    // Drag / throw / head-pat state
    bool dragging_ = false;
    POINT drag_offset_px_{};
    POINT press_screen_px_{};
    POINT last_drag_screen_px_{};
    double last_drag_sec_ = 0.0;
    float pat_accum_ = 0.0f;
    bool has_last_hover_x_ = false;
    float last_hover_x_ = 0.0f;
    double last_pat_trigger_sec_ = 0.0;

    // Blink & eye tracking
    float blink_timer_ = 2.4f;
    float blink_progress_ = 0.0f;
    float look_x_ = 0.0f;
    float look_y_ = 0.0f;

    std::vector<Particle> particles_;
    std::mt19937 rng_;
    ComPtr<ID2D1StrokeStyle> round_stroke_;
};

}  // namespace guibao
