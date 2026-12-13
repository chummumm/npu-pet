#pragma once

#include "common.h"
#include <optional>
#include <string>

namespace guibao {

struct WindowSnapshot {
    std::string process_name;
    std::string title;
    DWORD pid = 0;
    int hour = 0;

    std::string short_desc() const;
    bool is_late_night() const { return hour >= 23 || hour < 5; }
};

std::optional<WindowSnapshot> get_active_window_snapshot(DWORD own_pid);

}  // namespace guibao
