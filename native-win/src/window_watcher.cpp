#include "window_watcher.h"

#include <dwmapi.h>
#include <algorithm>
#include <cctype>
#include <ctime>

namespace guibao {

std::string WindowSnapshot::short_desc() const {
    std::string clean = trim_utf8(title);
    clean = truncate_utf8_chars(clean, 68, "...");
    return "[" + process_name + "] " + clean;
}

namespace {

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string get_process_name_by_pid(DWORD pid) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return "unknown.exe";
    wchar_t path[MAX_PATH * 4]{};
    DWORD len = static_cast<DWORD>(std::size(path));
    std::string name = "unknown.exe";
    if (QueryFullProcessImageNameW(proc, 0, path, &len) && len > 0) {
        std::wstring full(path, len);
        auto pos = full.find_last_of(L"\\/");
        std::wstring base = (pos != std::wstring::npos) ? full.substr(pos + 1) : full;
        name = wide_to_utf8(base);
    }
    CloseHandle(proc);
    return name;
}

bool is_ignored_class(const std::wstring& cls) {
    static const wchar_t* kIgnoredClasses[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"NotifyIconOverflowWindow",
        L"Windows.UI.Core.CoreWindow",
        L"ForegroundStaging",
        L"MultitaskingViewFrame",
        L"TaskListThumbnailWnd",
        L"EdgeUiInputTopWndClass",
    };
    for (const wchar_t* ig : kIgnoredClasses) {
        if (cls == ig) return true;
    }
    return false;
}

bool is_ignored_shell_process(const std::string& low_proc, const std::string& low_title) {
    if (low_proc == "searchhost.exe" ||
        low_proc == "shellexperiencehost.exe" ||
        low_proc == "startmenuexperiencehost.exe" ||
        low_proc == "lockapp.exe" ||
        low_proc == "textinputhost.exe" ||
        low_proc == "ctfmon.exe") {
        return true;
    }
    if (low_proc == "explorer.exe" &&
        (low_title == "program manager" || low_title == "task switching" ||
         low_title == "windows input experience" || low_title.empty())) {
        return true;
    }
    return false;
}

std::optional<WindowSnapshot> inspect_window(HWND hwnd, DWORD own_pid, bool from_zorder_scan) {
    if (!hwnd || !IsWindow(hwnd)) return std::nullopt;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return std::nullopt;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == own_pid) return std::nullopt;

    // Filter out Windows 10/11 cloaked UWP background windows (e.g., suspended Store/Settings)
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return std::nullopt;
    }

    // Filter out floating toolwindows / non-activatable overlays during Z-order fallback
    LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((ex_style & WS_EX_TOOLWINDOW) != 0) return std::nullopt;
    if (from_zorder_scan && (ex_style & WS_EX_NOACTIVATE) != 0) return std::nullopt;

    // Filter out owned popups/dialogs when scanning Z-order unless it's a real top-level app window
    if (from_zorder_scan && GetWindow(hwnd, GW_OWNER) != nullptr) {
        return std::nullopt;
    }

    // Filter out desktop / taskbar / shell classes
    wchar_t cls_buf[128]{};
    int cls_len = GetClassNameW(hwnd, cls_buf, static_cast<int>(std::size(cls_buf)));
    if (cls_len > 0 && is_ignored_class(std::wstring(cls_buf, static_cast<size_t>(cls_len)))) {
        return std::nullopt;
    }

    // Filter out tiny invisible/helper windows
    RECT rc{};
    if (GetWindowRect(hwnd, &rc)) {
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        if (w < 120 || h < 80) return std::nullopt;
    }

    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return std::nullopt;
    std::wstring wtitle(static_cast<size_t>(len) + 1, L'\0');
    int copied = GetWindowTextW(hwnd, wtitle.data(), len + 1);
    if (copied <= 0) return std::nullopt;
    wtitle.resize(static_cast<size_t>(copied));

    std::string title = trim_utf8(wide_to_utf8(wtitle));
    if (title.empty()) return std::nullopt;

    // Ignore our own windows by title as secondary guard
    if (title.find("硅宝") != std::string::npos ||
        title.find("NPU 桌宠") != std::string::npos ||
        title.find("NPU 算力仪表盘") != std::string::npos) {
        return std::nullopt;
    }

    std::string proc_name = get_process_name_by_pid(pid);
    std::string low_proc = to_lower_ascii(proc_name);
    std::string low_title = to_lower_ascii(title);
    if (is_ignored_shell_process(low_proc, low_title)) {
        return std::nullopt;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    WindowSnapshot snap;
    snap.process_name = proc_name;
    snap.title = title;
    snap.pid = pid;
    snap.hour = st.wHour;
    return snap;
}

struct EnumCtx {
    DWORD own_pid = 0;
    std::optional<WindowSnapshot> found;
};

BOOL CALLBACK enum_zorder_proc(HWND hwnd, LPARAM lparam) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lparam);
    if (!ctx) return FALSE;
    auto snap = inspect_window(hwnd, ctx->own_pid, true);
    if (snap.has_value()) {
        ctx->found = std::move(snap);
        return FALSE;  // Stop at the topmost real application window
    }
    return TRUE;
}

}  // namespace

std::optional<WindowSnapshot> get_active_window_snapshot(DWORD own_pid) {
    // 1. Prefer true foreground window if it's already another user app
    HWND fg = GetForegroundWindow();
    if (auto snap = inspect_window(fg, own_pid, false); snap.has_value()) {
        return snap;
    }

    // 2. When the user clicked our pet/menu/chat/dashboard (so our own process or taskbar became foreground),
    //    walk top-to-bottom Z-order via EnumWindows to grab the real app window right beneath us!
    EnumCtx ctx;
    ctx.own_pid = own_pid;
    EnumWindows(&enum_zorder_proc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

}  // namespace guibao
