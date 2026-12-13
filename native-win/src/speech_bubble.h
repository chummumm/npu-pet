#pragma once

#include "common.h"
#include "d2d_utils.h"

#include <functional>
#include <string>
#include <vector>

namespace guibao {

struct BubbleAction {
    std::string label;
    std::string action_id;  // "roast", "explain", "translate"
    bool primary = false;
    D2D1_RECT_F rect{};
};

class SpeechBubbleWindow {
public:
    SpeechBubbleWindow() = default;
    ~SpeechBubbleWindow();

    bool create(HINSTANCE hinst, std::function<void(const std::string& action_id)> on_action_clicked);
    void destroy();

    void set_accent(uint32_t hex_rgb);

    // Normal text / streaming message bubble
    void show_message(
        const std::string& text,
        const std::string& badge = "⚡ NPU · 硅宝",
        bool streaming = false,
        int duration_ms = 9000);

    // Smart interactive clipboard bubble with 1-click action pills!
    void show_clipboard_prompt(
        const ClipboardNotice& notice,
        int duration_ms = 8500);

    void follow_anchor(RECT pet_body_screen_rect);
    void hide();
    bool is_visible() const { return hwnd_ && IsWindowVisible(hwnd_); }

private:
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT handle_msg(UINT msg, WPARAM wparam, LPARAM lparam);

    void relayout_and_render();
    void render();

    HWND hwnd_ = nullptr;
    LayeredCanvas canvas_;
    float dpi_scale_ = 1.0f;

    std::function<void(const std::string&)> on_action_clicked_;

    std::string badge_text_ = "⚡ NPU · 硅宝";
    std::string body_text_;
    bool is_streaming_ = false;
    uint32_t border_hex_ = 0x8B5CF6;

    std::vector<BubbleAction> actions_;
    int hovered_action_ = -1;

    float dip_w_ = 220.0f;
    float dip_h_ = 80.0f;
    int screen_x_ = 100;
    int screen_y_ = 100;
    RECT last_anchor_{};
    bool has_anchor_ = false;

    ComPtr<IDWriteTextFormat> badge_fmt_;
    ComPtr<IDWriteTextFormat> body_fmt_;
    ComPtr<IDWriteTextFormat> pill_fmt_;
};

}  // namespace guibao
