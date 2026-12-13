#include "window_watcher.h"

#include <algorithm>
#include <cctype>
#include <ctime>

namespace guibao {

std::string WindowSnapshot::short_desc() const {
    std::string clean = trim_utf8(title);
    clean = truncate_utf8_chars(clean, 68, "...");
    return "[" + process_name + "] " + clean;
}

static std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

static std::string get_process_name_by_pid(DWORD pid) {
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

std::optional<WindowSnapshot> get_active_window_snapshot(DWORD own_pid) {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd) return std::nullopt;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == own_pid) return std::nullopt;

    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return std::nullopt;
    std::wstring wtitle(static_cast<size_t>(len) + 1, L'\0');
    int copied = GetWindowTextW(hwnd, wtitle.data(), len + 1);
    if (copied <= 0) return std::nullopt;
    wtitle.resize(static_cast<size_t>(copied));

    std::string title = trim_utf8(wide_to_utf8(wtitle));
    if (title.empty()) return std::nullopt;

    // Ignore our own windows
    if (title.find("硅宝") != std::string::npos ||
        title.find("NPU 桌宠") != std::string::npos ||
        title.find("NPU 算力仪表盘") != std::string::npos) {
        return std::nullopt;
    }

    std::string proc_name = pid ? get_process_name_by_pid(pid) : "unknown.exe";
    std::string low_proc = to_lower_ascii(proc_name);
    std::string low_title = to_lower_ascii(title);

    if ((low_proc == "explorer.exe" || low_proc == "searchhost.exe" ||
         low_proc == "shellexperiencehost.exe" || low_proc == "startmenuexperiencehost.exe" ||
         low_proc == "lockapp.exe" || low_proc == "applicationframehost.exe") &&
        (low_title == "program manager" || low_title == "task switching" || low_title.empty())) {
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

}  // namespace guibao
