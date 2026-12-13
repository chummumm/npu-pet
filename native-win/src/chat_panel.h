#pragma once

#include "common.h"
#include "d2d_utils.h"

#include <functional>
#include <string>
#include <vector>

namespace guibao {

struct ChatMessage {
    bool is_user = false;
    std::string tag;
    std::string text;
    std::string meta;
};

struct ChatCallbacks {
    std::function<void(const std::string& text)> on_send_message;
    std::function<void(const std::string& mode)> on_clipboard_action;
    std::function<void()> on_observe_now;
    std::function<void()> on_clear_history;
};

class ChatPanel {
public:
    static constexpr float kDipW = 400.0f;
    static constexpr float kDipH = 500.0f;

    ChatPanel() = default;
    ~ChatPanel();

    bool create(HINSTANCE hinst, ChatCallbacks cb);
    void destroy();

    void show_near(RECT pet_body_screen_rect);
    void hide();
    bool is_visible() const { return hwnd_ && IsWindowVisible(hwnd_); }
    HWND hwnd() const { return hwnd_; }

    void load_history(const std::vector<ChatMessage>& msgs);
    void append_user(const std::string& text);
    void start_pet_stream(const std::string& tag = "硅宝");
    void update_pet_stream(const std::string& full_text);
    void finish_pet_stream(const std::string& final_text, const std::string& meta = "");
    void set_status(const std::string& text, bool busy);

private:
    struct ButtonHit {
        std::string id;
        std::string label;
        D2D1_RECT_F rect{};
        bool primary = false;
        bool chip = false;
    };

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    static LRESULT CALLBACK edit_sub_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
    LRESULT handle_msg(UINT msg, WPARAM wparam, LPARAM lparam);

    void init_layout();
    void position_edit_control();
    void ensure_rt();
    void render();
    void trigger_send();
    void scroll_to_bottom();

    HWND hwnd_ = nullptr;
    HWND edit_hwnd_ = nullptr;
    WNDPROC orig_edit_proc_ = nullptr;
    HFONT edit_font_ = nullptr;
    HBRUSH edit_bg_brush_ = nullptr;
    bool ime_composing_ = false;

    ChatCallbacks cb_;
    float dpi_scale_ = 1.0f;
    ComPtr<ID2D1HwndRenderTarget> rt_;

    ComPtr<IDWriteTextFormat> title_fmt_;
    ComPtr<IDWriteTextFormat> pill_fmt_;
    ComPtr<IDWriteTextFormat> chip_fmt_;
    ComPtr<IDWriteTextFormat> tag_fmt_;
    ComPtr<IDWriteTextFormat> msg_fmt_;
    ComPtr<IDWriteTextFormat> meta_fmt_;

    std::vector<ButtonHit> buttons_;
    std::string hovered_btn_;

    D2D1_RECT_F log_rect_{};
    D2D1_RECT_F input_box_rect_{};

    std::string status_text_ = "NPU 待机";
    bool status_busy_ = false;

    std::vector<ChatMessage> messages_;
    bool streaming_ = false;
    std::string streaming_tag_;
    std::string streaming_text_;

    float scroll_y_ = 0.0f;
    float max_scroll_y_ = 0.0f;
    bool auto_scroll_ = true;

    bool dragging_ = false;
    POINT drag_offset_px_{};
};

}  // namespace guibao
