#pragma once

#include "common.h"
#include <shellapi.h>
#include <functional>
#include <string>

namespace guibao {

// Menu command IDs for minimal 4-item bottom-right tray menu + compact slime menu
enum MenuCmd : UINT {
    CMD_OPEN_CHAT = 40001,
    CMD_OPEN_DASHBOARD = 40002,
    CMD_TOGGLE_VISIBLE = 40003,
    CMD_QUIT = 40004,
    // Compact slime-only extras
    CMD_OBSERVE_NOW = 40010,
    CMD_FEED_CANDY = 40011,
};

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    bool create(HWND owner_hwnd, HINSTANCE hinst);
    void destroy();

    void set_tooltip(const std::string& utf8_tip);
    void show_balloon(const std::string& title_utf8, const std::string& body_utf8);

    // Minimal 4-item bottom-right tray menu
    void show_minimal_menu(HWND owner_hwnd, bool pet_visible);

private:
    NOTIFYICONDATAW nid_{};
    bool added_ = false;
    HICON icon_ = nullptr;
};

}  // namespace guibao
