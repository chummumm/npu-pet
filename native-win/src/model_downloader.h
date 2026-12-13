#pragma once

#include "common.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace guibao {

struct ModelDownloadProgressMsg {
    std::string model_name;
    std::string current_file;
    int file_index = 0;
    int total_files = 0;
    uint64_t downloaded_bytes = 0;
    uint64_t total_bytes = 0;
    double speed_mbps = 0.0;
};

struct ModelDownloadFinishedMsg {
    bool ok = false;
    std::string model_name;
    std::string error;
};

// Native 64-bit WinHTTP resumable model downloader (defaults to hf-mirror.com with huggingface.co fallback).
class ModelDownloader {
public:
    ModelDownloader(HWND notify_hwnd, std::wstring app_dir);
    ~ModelDownloader();

    ModelDownloader(const ModelDownloader&) = delete;
    ModelDownloader& operator=(const ModelDownloader&) = delete;

    // Starts downloading OpenVINO/<model_name> into <app_dir>/models/<model_name>/ in background thread.
    void start_download(const std::string& model_name = kDefaultModelName);
    void cancel();
    bool is_busy() const { return busy_.load(); }

private:
    HWND notify_hwnd_ = nullptr;
    std::wstring app_dir_;
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancel_{false};
    std::thread worker_;
};

}  // namespace guibao
