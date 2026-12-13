#pragma once

#include "common.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace guibao {

struct UpdateCheckMsg {
    bool ok = false;
    bool has_update = false;
    bool silent = false;
    std::string latest_version;
    std::string download_url;
    uint64_t asset_size = 0;
    std::string error;
};

struct UpdateProgressMsg {
    uint64_t downloaded = 0;
    uint64_t total = 0;
    std::string status_text;
};

struct UpdateReadyMsg {
    bool ok = false;
    std::wstring new_exe_path;
    std::string new_version;
    std::string error;
};

class AppUpdater {
public:
    AppUpdater(HWND notify_hwnd, std::wstring app_dir);
    ~AppUpdater();

    AppUpdater(const AppUpdater&) = delete;
    AppUpdater& operator=(const AppUpdater&) = delete;

    // Remove leftover <exe>.old from a previous seamless self-update
    static void cleanup_old_exe();

    // Atomically swap running exe with downloaded <exe>.new and launch the updated exe.
    // Caller should release single-instance mutex and close SQLite DB before calling this.
    static bool swap_and_restart(const std::wstring& new_exe_path, std::string& err_out);

    // Non-blocking check against GitHub Releases latest API
    void check_for_updates_async(bool silent);

    // Non-blocking download of incremental guibao-x64.exe (~1 MB) with China mirror fallback
    void download_update_async(const std::string& download_url, const std::string& version, uint64_t expected_size);

    bool is_busy() const { return busy_.load(); }
    void cancel();

private:
    static bool is_version_newer(const std::string& latest, const std::string& current);
    static bool validate_pe64_file(const std::wstring& path);

    HWND notify_hwnd_ = nullptr;
    std::wstring app_dir_;
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancel_{false};
    std::thread worker_;
};

}  // namespace guibao
