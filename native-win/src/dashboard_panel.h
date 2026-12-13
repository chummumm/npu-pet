#pragma once

#include "common.h"
#include "d2d_utils.h"
#include "npu_brain.h"
#include "pet_state.h"

#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace guibao {

struct DashboardCallbacks {
    std::function<void(const std::string& snack)> on_feed_pet;
    std::function<void()> on_pat_pet;
    std::function<void()> on_observe_now;
    std::function<void()> on_run_benchmark;
    std::function<void(bool enabled)> on_watcher_toggled;
    std::function<void(int seconds)> on_watcher_interval_changed;
    std::function<void(bool enabled)> on_gravity_toggled;
    std::function<void(bool enabled)> on_clipboard_watch_toggled;
    std::function<void(bool enabled)> on_clipboard_auto_toggled;
    std::function<void(const std::string& model_name)> on_model_selected;
    std::function<void()> on_update_clicked;
};

class DashboardPanel {
public:
    static constexpr float kDipW = 412.0f;
    static constexpr float kDipH = 602.0f;

    DashboardPanel();
    ~DashboardPanel();

    bool create(HINSTANCE hinst, DashboardCallbacks cb);
    void destroy();

    void show_near(RECT pet_body_screen_rect);
    void hide();
    bool is_visible() const { return hwnd_ && IsWindowVisible(hwnd_); }
    HWND hwnd() const { return hwnd_; }

    void set_available_models(const std::vector<std::string>& models);
    void set_update_button_state(const std::string& label, bool highlight);
    void update_telemetry(const BrainTelemetry& t, const PetStats& stats, Mood active_mood);

private:
    struct HitItem {
        std::string id;
        std::string label;
        D2D1_RECT_F rect{};
        bool primary = false;
        bool checkbox = false;
    };

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT handle_msg(UINT msg, WPARAM wparam, LPARAM lparam);

    void init_layout();
    void ensure_rt();
    void render();

    HWND hwnd_ = nullptr;
    DashboardCallbacks cb_;
    float dpi_scale_ = 1.0f;
    ComPtr<ID2D1HwndRenderTarget> rt_;

    ComPtr<IDWriteTextFormat> title_fmt_;
    ComPtr<IDWriteTextFormat> muted_fmt_;
    ComPtr<IDWriteTextFormat> section_fmt_;
    ComPtr<IDWriteTextFormat> kpi_fmt_;
    ComPtr<IDWriteTextFormat> btn_fmt_;
    ComPtr<IDWriteTextFormat> right_fmt_;
    ComPtr<IDWriteTextFormat> body_fmt_;

    std::vector<HitItem> items_;
    std::string hovered_id_;

    // Snapshot data
    BrainTelemetry telemetry_;
    PetStats stats_;
    Mood active_mood_ = Mood::Smug;
    std::vector<std::string> models_;
    std::string update_btn_label_ = "🔄 检查更新";
    bool update_btn_highlight_ = false;

    std::deque<float> spark_samples_;
    float spark_peak_ = 20.0f;

    bool dragging_ = false;
    POINT drag_offset_px_{};
};

}  // namespace guibao
