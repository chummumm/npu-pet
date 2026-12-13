#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace guibao {

// App metadata & version (used for GitHub 1-click incremental updates)
constexpr const char* kAppVersion = "1.2.0";
constexpr const char* kGithubRepo = "chummumm/npu-pet";
constexpr const char* kUpdateAssetName = "guibao-x64.exe";
constexpr const char* kDefaultModelName = "Qwen3-8B-int4-cw-ov";
constexpr const char* kDefaultModelRepo = "OpenVINO/Qwen3-8B-int4-cw-ov";

// Resource IDs
constexpr UINT IDI_APP_ICON = 101;

// Custom Win32 messages delivered to the controller / main window
constexpr UINT WM_APP_TRAY            = WM_APP + 1;
constexpr UINT WM_APP_BRAIN_READY     = WM_APP + 2;
constexpr UINT WM_APP_BRAIN_FAILED    = WM_APP + 3;
constexpr UINT WM_APP_BRAIN_STATUS    = WM_APP + 4;
constexpr UINT WM_APP_GEN_STARTED     = WM_APP + 5;
constexpr UINT WM_APP_TOKEN_STREAMED  = WM_APP + 6;
constexpr UINT WM_APP_GEN_FINISHED    = WM_APP + 7;
constexpr UINT WM_APP_UPDATE_CHECKED  = WM_APP + 8;
constexpr UINT WM_APP_UPDATE_PROGRESS = WM_APP + 9;
constexpr UINT WM_APP_UPDATE_READY    = WM_APP + 10;
constexpr UINT WM_APP_MODEL_PROGRESS  = WM_APP + 11;
constexpr UINT WM_APP_MODEL_FINISHED  = WM_APP + 12;

// String conversion helpers (UTF-8 <-> UTF-16)
inline std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

inline std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

inline std::string trim_utf8(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return s.substr(start, end - start);
}

// Truncate UTF-8 string safely at codepoint boundary
inline std::string truncate_utf8_chars(const std::string& s, size_t max_chars, const std::string& ellipsis = "...") {
    size_t chars = 0;
    size_t i = 0;
    while (i < s.size()) {
        if (chars == max_chars) {
            return s.substr(0, i) + ellipsis;
        }
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t step = 1;
        if ((c & 0xE0) == 0xC0) step = 2;
        else if ((c & 0xF0) == 0xE0) step = 3;
        else if ((c & 0xF8) == 0xF0) step = 4;
        if (i + step > s.size()) break;
        i += step;
        ++chars;
    }
    return s;
}

inline size_t utf8_char_count(const std::string& s) {
    size_t chars = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) ++chars;
    }
    return chars;
}

// Conservative token estimator for Qwen2.5/Qwen3 BPE tokenizer (safe upper bound for NPU static/dynamic windows).
inline size_t estimate_tokens_utf8(const std::string& s) {
    double est = 0.0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
                est += 0.45;
            } else if (c >= '0' && c <= '9') {
                est += 1.0;  // Qwen splits digits individually
            } else if (c == ' ' || c == '\t') {
                est += 0.25;
            } else {
                est += 0.85; // punctuation, code operators, newlines
            }
            ++i;
        } else {
            size_t step = 1;
            if ((c & 0xE0) == 0xC0) step = 2;
            else if ((c & 0xF0) == 0xE0) step = 3;
            else if ((c & 0xF8) == 0xF0) step = 4;
            i += (i + step <= s.size()) ? step : 1;
            est += 1.0; // conservative for CJK/emoji
        }
    }
    return static_cast<size_t>(est * 1.08) + 4;
}

// Keep head + tail when truncating long logs/code so root-cause error lines at the bottom are preserved.
inline std::string truncate_head_tail_utf8(
    const std::string& s,
    size_t max_chars,
    double head_ratio = 0.45,
    const std::string& marker = "\n...（中间内容已省略）...\n") {
    std::vector<size_t> offsets;
    offsets.reserve(s.size() / 2 + 1);
    for (size_t i = 0; i < s.size();) {
        offsets.push_back(i);
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t step = 1;
        if ((c & 0xE0) == 0xC0) step = 2;
        else if ((c & 0xF0) == 0xE0) step = 3;
        else if ((c & 0xF8) == 0xF0) step = 4;
        if (i + step > s.size()) break;
        i += step;
    }
    if (offsets.size() <= max_chars || max_chars < 20) {
        return offsets.size() <= max_chars ? s : truncate_utf8_chars(s, max_chars);
    }
    size_t head_chars = static_cast<size_t>(static_cast<double>(max_chars) * head_ratio);
    size_t tail_chars = max_chars - head_chars;
    size_t head_end_byte = offsets[head_chars];
    size_t tail_start_byte = offsets[offsets.size() - tail_chars];
    return s.substr(0, head_end_byte) + marker + s.substr(tail_start_byte);
}

inline std::wstring get_exe_dir() {
    wchar_t buf[MAX_PATH * 4]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    std::wstring path(buf, len);
    auto pos = path.find_last_of(L"\\/");
    return (pos != std::wstring::npos) ? path.substr(0, pos) : L".";
}

inline float get_window_dpi_scale(HWND hwnd) {
    UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
    if (dpi == 0) dpi = 96;
    return static_cast<float>(dpi) / 96.0f;
}

inline RECT get_monitor_work_area(POINT pt) {
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        return mi.rcWork;
    }
    RECT rc{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    return rc;
}

inline RECT get_primary_work_area() {
    POINT origin{0, 0};
    return get_monitor_work_area(origin);
}

// Color utility (RGBA 0..1)
struct ColorF {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    static ColorF from_hex(uint32_t rgb, float alpha = 1.0f) {
        return {
            static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
            static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
            static_cast<float>(rgb & 0xFF) / 255.0f,
            alpha
        };
    }

    ColorF with_alpha(float alpha) const { return {r, g, b, alpha}; }

    ColorF lighter(float factor) const {
        auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
        return {clamp01(r * factor), clamp01(g * factor), clamp01(b * factor), a};
    }

    static ColorF lerp(const ColorF& c1, const ColorF& c2, float t) {
        return {
            c1.r + (c2.r - c1.r) * t,
            c1.g + (c2.g - c1.g) * t,
            c1.b + (c2.b - c1.b) * t,
            c1.a + (c2.a - c1.a) * t,
        };
    }
};

enum class ClipKind {
    General,
    ErrorOrCode,
    English,
};

struct ClipboardNotice {
    std::string text;
    std::string preview;
    ClipKind kind = ClipKind::General;
};

struct BrainRequest {
    std::string kind;               // "chat", "observe", "clipboard", "event", "benchmark"
    std::string prompt;
    std::string user_visible_text;
    std::string display_tag = "硅宝";
    bool show_in_chat = false;
    bool show_in_bubble = true;
    size_t max_new_tokens = 128;
    bool remember = false;
    float temperature = 0.72f;
};

struct GenerationMetrics {
    std::string device;
    double tps = 0.0;
    double ttft_ms = 0.0;
    int tokens = 0;
    std::string error;
};

}  // namespace guibao
