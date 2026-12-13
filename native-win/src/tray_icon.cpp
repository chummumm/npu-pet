#include "tray_icon.h"

#include <cstring>

namespace guibao {

TrayIcon::~TrayIcon() {
    destroy();
}

bool TrayIcon::create(HWND owner_hwnd, HINSTANCE hinst) {
    icon_ = static_cast<HICON>(LoadImageW(
        hinst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    if (!icon_) {
        icon_ = LoadIconW(nullptr, IDI_APPLICATION);
    }

    ZeroMemory(&nid_, sizeof(nid_));
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = owner_hwnd;
    nid_.uID = 1;
    nid_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid_.uCallbackMessage = WM_APP_TRAY;
    nid_.hIcon = icon_;
    wcsncpy_s(nid_.szTip, L"硅宝 · Intel AI Boost NPU 桌宠", _TRUNCATE);

    added_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    return added_;
}

void TrayIcon::destroy() {
    if (added_) {
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        added_ = false;
    }
    if (icon_) {
        DestroyIcon(icon_);
        icon_ = nullptr;
    }
}

void TrayIcon::set_tooltip(const std::string& utf8_tip) {
    if (!added_) return;
    std::wstring w = utf8_to_wide(utf8_tip);
    nid_.uFlags = NIF_TIP;
    wcsncpy_s(nid_.szTip, w.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void TrayIcon::show_balloon(const std::string& title_utf8, const std::string& body_utf8) {
    if (!added_) return;
    std::wstring wt = utf8_to_wide(title_utf8);
    std::wstring wb = utf8_to_wide(body_utf8);
    nid_.uFlags = NIF_INFO;
    nid_.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(nid_.szInfoTitle, wt.c_str(), _TRUNCATE);
    wcsncpy_s(nid_.szInfo, wb.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void TrayIcon::show_minimal_menu(HWND owner_hwnd, bool pet_visible) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, CMD_OPEN_CHAT, L"打开聊天");
    AppendMenuW(menu, MF_STRING, CMD_OPEN_DASHBOARD, L"仪表盘与设置");
    AppendMenuW(menu, MF_STRING, CMD_TOGGLE_VISIBLE, pet_visible ? L"隐藏硅宝" : L"显示硅宝");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CMD_QUIT, L"退出");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(owner_hwnd);
    TrackPopupMenuEx(menu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_LEFTBUTTON, pt.x, pt.y, owner_hwnd, nullptr);
    PostMessageW(owner_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

}  // namespace guibao
