#pragma once

#include "common.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace guibao {

// Payloads posted via PostMessageW to the UI thread (owned and deleted by UI handler)
struct BrainReadyMsg {
    std::string device_desc;
    std::string model_name;
};

struct BrainFailedMsg {
    std::string error;
};

struct BrainStatusMsg {
    std::string text;
    bool is_busy = false;
};

struct GenStartedMsg {
    BrainRequest req;
};

struct TokenStreamedMsg {
    BrainRequest req;
    std::string text;
    double live_tps = 0.0;
};

struct GenFinishedMsg {
    BrainRequest req;
    std::string final_text;
    GenerationMetrics metrics;
};

struct BrainTelemetry {
    std::string active_device;
    std::string device_full_name;
    std::string model_name;
    std::string status_text;
    bool is_ready = false;
    bool is_busy = false;
    double live_tps = 0.0;
    double last_tps = 0.0;
    double last_ttft_ms = 0.0;
    int total_tokens = 0;
    int total_requests = 0;
};

class NPUBrain {
public:
    NPUBrain(HWND notify_hwnd, std::wstring app_dir, std::string preferred_model = "");
    ~NPUBrain();

    NPUBrain(const NPUBrain&) = delete;
    NPUBrain& operator=(const NPUBrain&) = delete;

    // Discover all OpenVINO IR model directories under <app_dir>/models/
    static std::vector<std::string> discover_models(const std::wstring& app_dir);
    static std::string sanitize_output(const std::string& raw);

    void start();
    void stop();
    void clear_memory();
    void restore_memory(std::vector<std::pair<std::string, std::string>> pairs);
    void restore_telemetry(int total_tokens, int total_requests, double last_tps, double last_ttft_ms);
    bool submit(BrainRequest req);
    void switch_model(const std::string& model_name);
    std::vector<std::string> refresh_available_models();

    BrainTelemetry snapshot() const;
    std::vector<std::string> available_models() const;
    bool is_ready() const { return is_ready_.load(); }
    bool is_busy() const { return is_busy_.load(); }
    std::string active_device() const;

private:
    void worker_loop();
    bool ensure_dlls_loaded(std::string& err_out);
    bool load_pipeline(const std::string& model_name, std::string& err_out);
    void unload_pipeline();
    std::string build_budgeted_chatml(
        const std::string& user_prompt,
        bool include_history,
        size_t& out_est_tokens) const;
    void post_status(const std::string& text, bool busy);

    HWND notify_hwnd_ = nullptr;
    std::wstring app_dir_;
    std::string target_model_;
    bool is_qwen3_ = true;
    size_t max_prompt_tokens_ = 2048;
    size_t min_response_tokens_ = 512;

    mutable std::mutex state_mu_;
    std::string active_device_ = "NPU";
    std::string device_full_name_ = "Intel(R) AI Boost";
    std::string model_name_;
    std::string status_text_ = "正在预热 NPU 模型...";
    double live_tps_ = 0.0;
    double last_tps_ = 0.0;
    double last_ttft_ms_ = 0.0;
    int total_tokens_ = 0;
    int total_requests_ = 0;
    std::vector<std::string> available_models_;

    std::atomic<bool> is_ready_{false};
    std::atomic<bool> is_busy_{false};
    std::atomic<bool> stop_flag_{false};
    std::atomic<bool> cancel_current_{false};

    mutable std::mutex queue_mu_;
    std::condition_variable queue_cv_;
    std::deque<BrainRequest> queue_;
    std::string pending_model_switch_;

    std::vector<std::pair<std::string, std::string>> history_;
    std::thread worker_;

    // Opaque OpenVINO handles (managed internally by npu_brain.cpp)
    void* ov_pipe_ = nullptr;
    HMODULE h_ov_c_ = nullptr;
    HMODULE h_ov_genai_c_ = nullptr;
};

}  // namespace guibao
