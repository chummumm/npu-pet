#include "clipboard_watcher.h"

#include <algorithm>
#include <cctype>

namespace guibao {

std::string read_clipboard_text_utf8() {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        return {};
    }
    // Brief retry loop because apps sometimes hold clipboard open for ~10-30ms right after Ctrl+C
    bool opened = false;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (OpenClipboard(nullptr)) {
            opened = true;
            break;
        }
        Sleep(12);
    }
    if (!opened) return {};

    std::string result;
    HANDLE hdata = GetClipboardData(CF_UNICODETEXT);
    if (hdata) {
        const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(hdata));
        if (ptr) {
            // Cap read length at 16K wchar_t so huge copies don't stall UI
            size_t len = wcsnlen(ptr, 16384);
            result = wide_to_utf8(std::wstring(ptr, len));
            GlobalUnlock(hdata);
        }
    }
    CloseClipboard();
    return trim_utf8(result);
}

bool ClipboardAnalyzer::looks_sensitive(const std::string& text) {
    if (text.find("BEGIN PRIVATE KEY") != std::string::npos ||
        text.find("BEGIN RSA PRIVATE KEY") != std::string::npos ||
        text.find("BEGIN OPENSSH PRIVATE KEY") != std::string::npos ||
        text.find("Bearer eyJ") != std::string::npos) {
        return true;
    }
    // Common API key / token prefixes
    auto starts_with = [&](const char* pfx) {
        return text.rfind(pfx, 0) == 0;
    };
    if (starts_with("sk-") || starts_with("ghp_") || starts_with("gho_") ||
        starts_with("github_pat_") || starts_with("AIza") || starts_with("AKIA") ||
        starts_with("xoxb-") || starts_with("eyJhbGci")) {
        return true;
    }
    // Single-line high-entropy secret / password / hash (no spaces, >= 28 chars, mixed digits/letters, not a URL/path)
    if (text.size() >= 28 && text.size() <= 160 &&
        text.find(' ') == std::string::npos &&
        text.find('\n') == std::string::npos &&
        text.find("://") == std::string::npos &&
        text.find('\\') == std::string::npos &&
        text.find('/') == std::string::npos) {
        bool has_upper = false, has_lower = false, has_digit = false;
        for (unsigned char c : text) {
            if (c >= 'A' && c <= 'Z') has_upper = true;
            else if (c >= 'a' && c <= 'z') has_lower = true;
            else if (c >= '0' && c <= '9') has_digit = true;
        }
        if (has_upper && has_lower && has_digit) {
            return true;
        }
    }
    return false;
}

static bool contains_ci(const std::string& hay, const char* needle) {
    std::string h = hay;
    std::string n = needle;
    for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}

ClipboardNotice ClipboardAnalyzer::classify_text(const std::string& text) {
    ClipboardNotice notice;
    notice.text = text;

    // Single-line compact preview
    std::string single;
    single.reserve(std::min<size_t>(text.size(), 160));
    bool prev_space = false;
    for (char c : text) {
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prev_space && !single.empty()) {
                single.push_back(' ');
                prev_space = true;
            }
        } else {
            single.push_back(c);
            prev_space = false;
        }
        if (single.size() >= 140) break;
    }
    notice.preview = truncate_utf8_chars(trim_utf8(single), 34, "...");

    // 1. Detect error / stack trace / code
    static const char* kErrorSignals[] = {
        "traceback (most recent", "exception", "error:", "error[", "fatal:",
        "segmentation fault", "nullpointer", "typeerror", "valueerror",
        "syntaxerror", "referenceerror", "undefined reference", "unresolved external",
        "cmake error", "failed with exit code", "panic:", "stack trace",
        "#include ", "import ", "def ", "function ", "const ", "public class ",
        "select ", "std::", "-> ", "=>", "0x", "errno"
    };
    int code_hits = 0;
    for (const char* sig : kErrorSignals) {
        if (contains_ci(text, sig)) {
            ++code_hits;
        }
    }
    bool has_braces = (text.find('{') != std::string::npos && text.find('}') != std::string::npos);
    bool has_semicolons = (std::count(text.begin(), text.end(), ';') >= 2);
    if (code_hits >= 1 || (has_braces && has_semicolons)) {
        notice.kind = ClipKind::ErrorOrCode;
        return notice;
    }

    // 2. Detect English / foreign text
    size_t ascii_letters = 0;
    size_t non_ascii_bytes = 0;
    size_t words = 0;
    bool in_word = false;
    for (unsigned char c : text) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            ++ascii_letters;
            if (!in_word) {
                ++words;
                in_word = true;
            }
        } else {
            in_word = false;
            if (c >= 0x80) ++non_ascii_bytes;
        }
    }
    if (ascii_letters >= 14 && words >= 3 && non_ascii_bytes * 4 < ascii_letters) {
        notice.kind = ClipKind::English;
        return notice;
    }

    notice.kind = ClipKind::General;
    return notice;
}

std::optional<ClipboardNotice> ClipboardAnalyzer::on_clipboard_changed(DWORD own_pid) {
    ULONGLONG now = GetTickCount64();
    // Debounce burst WM_CLIPBOARDUPDATE events within 260ms
    if (now - last_event_ms_ < 260) {
        return std::nullopt;
    }

    // Ignore copies originating from our own process
    HWND owner = GetClipboardOwner();
    if (owner) {
        DWORD owner_pid = 0;
        GetWindowThreadProcessId(owner, &owner_pid);
        if (owner_pid == own_pid) {
            return std::nullopt;
        }
    }

    std::string text = read_clipboard_text_utf8();
    if (text.empty()) return std::nullopt;

    // Deduplicate identical copy
    if (text == last_seen_text_) return std::nullopt;
    last_seen_text_ = text;
    last_event_ms_ = now;

    // Skip tiny fragments (e.g. a single word/number) or gigantic blobs
    size_t char_cnt = utf8_char_count(text);
    if (char_cnt < 6 || char_cnt > 2800) {
        return std::nullopt;
    }

    // Skip pure file paths / bare URLs unless they look like meaningful text
    if (text.find('\n') == std::string::npos && text.find(' ') == std::string::npos) {
        if (text.rfind("http://", 0) == 0 || text.rfind("https://", 0) == 0 ||
            (text.size() >= 3 && text[1] == ':' && (text[2] == '\\' || text[2] == '/'))) {
            return std::nullopt;
        }
    }

    if (looks_sensitive(text)) {
        return std::nullopt;
    }

    return classify_text(text);
}

}  // namespace guibao
