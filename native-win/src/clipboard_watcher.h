#pragma once

#include "common.h"
#include <optional>
#include <string>

namespace guibao {

// Reads current Unicode text from Windows clipboard (with brief retry if locked by another app).
std::string read_clipboard_text_utf8();

// Smart event-driven clipboard analyzer (paired with AddClipboardFormatListener + WM_CLIPBOARDUPDATE).
class ClipboardAnalyzer {
public:
    // Feed a clipboard update event. Returns a ClipboardNotice if the text is new, safe, and interesting.
    std::optional<ClipboardNotice> on_clipboard_changed(DWORD own_pid);

    // Explicitly classify arbitrary text (used for manual triggers too).
    static ClipboardNotice classify_text(const std::string& text);

    // Returns true if text looks like a sensitive secret/key/password that should never be auto-processed.
    static bool looks_sensitive(const std::string& text);

private:
    std::string last_seen_text_;
    ULONGLONG last_event_ms_ = 0;
};

}  // namespace guibao
