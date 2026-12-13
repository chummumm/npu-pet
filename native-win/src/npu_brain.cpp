#include "npu_brain.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "openvino/c/openvino.h"
#include "openvino/genai/c/llm_pipeline.h"

namespace fs = std::filesystem;

namespace guibao {

namespace {

static const char* kSystemPrompt =
    "你是“硅宝”，一只住在用户电脑 Intel AI Boost NPU 里的发光史莱姆桌宠。\n"
    "性格：毒舌损友、嘴贱但心软、爱吐槽用户熬夜/摸鱼/写Bug，说话像关系极好的损友，绝不说官话套话。\n"
    "规则：\n"
    "1. 只用自然口语简体中文，每次1到2句（30~90字，解释代码或翻译时可稍微展开），干脆利落，禁用Markdown格式。\n"
    "2. 禁止自称“AI助手”，禁止客套问“请问有什么可以帮您”。\n"
    "说话风格参考：\n"
    "- 用户打招呼 -> 哟，还知道来看我啊？我还以为你忙着制造新Bug把我忘了呢。\n"
    "- 深夜看电脑 -> 都几点了还不睡，96G内存装得下你的黑眼圈吗？赶紧歇会儿吧。";

// Function pointer table loaded dynamically from runtime/openvino_c.dll & runtime/openvino_genai_c.dll
struct OvApi {
    ov_status_e (__cdecl* core_create)(ov_core_t**) = nullptr;
    void (__cdecl* core_free)(ov_core_t*) = nullptr;
    ov_status_e (__cdecl* core_get_available_devices)(const ov_core_t*, ov_available_devices_t*) = nullptr;
    void (__cdecl* available_devices_free)(ov_available_devices_t*) = nullptr;
    ov_status_e (__cdecl* core_get_property)(const ov_core_t*, const char*, const char*, char**) = nullptr;
    void (__cdecl* ov_free_fn)(const char*) = nullptr;
    const char* (__cdecl* get_last_err_msg)() = nullptr;
    const char* (__cdecl* get_error_info)(ov_status_e) = nullptr;

    ov_status_e (__cdecl* pipe_create)(const char*, const char*, const size_t, ov_genai_llm_pipeline**, ...) = nullptr;
    void (__cdecl* pipe_free)(ov_genai_llm_pipeline*) = nullptr;
    ov_status_e (__cdecl* pipe_generate)(
        ov_genai_llm_pipeline*, const char*, const ov_genai_generation_config*,
        const streamer_callback*, ov_genai_decoded_results**) = nullptr;
    ov_status_e (__cdecl* results_get_string)(const ov_genai_decoded_results*, char*, size_t*) = nullptr;
    void (__cdecl* results_free)(ov_genai_decoded_results*) = nullptr;

    ov_status_e (__cdecl* cfg_create)(ov_genai_generation_config**) = nullptr;
    void (__cdecl* cfg_free)(ov_genai_generation_config*) = nullptr;
    ov_status_e (__cdecl* cfg_set_max_new_tokens)(ov_genai_generation_config*, const size_t) = nullptr;
    ov_status_e (__cdecl* cfg_set_do_sample)(ov_genai_generation_config*, const bool) = nullptr;
    ov_status_e (__cdecl* cfg_set_temperature)(ov_genai_generation_config*, const float) = nullptr;
    ov_status_e (__cdecl* cfg_set_top_p)(ov_genai_generation_config*, const float) = nullptr;
    ov_status_e (__cdecl* cfg_set_top_k)(ov_genai_generation_config*, const size_t) = nullptr;
    ov_status_e (__cdecl* cfg_set_repetition_penalty)(ov_genai_generation_config*, const float) = nullptr;
    ov_status_e (__cdecl* cfg_set_stop_strings)(ov_genai_generation_config*, const char**, const size_t) = nullptr;

    bool loaded = false;
};

OvApi g_ov;

template <typename T>
bool load_sym(HMODULE mod, const char* name, T& out) {
    out = reinterpret_cast<T>(GetProcAddress(mod, name));
    return out != nullptr;
}

std::string to_lower_copy(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

int model_priority_score(const std::string& name) {
    std::string low = to_lower_copy(name);
    int score = 0;
    if (low.find("qwen3-8b") != std::string::npos) score += 100;
    else if (low.find("qwen3-4b") != std::string::npos) score += 80;
    else if (low.find("qwen2.5-7b") != std::string::npos) score += 70;
    else if (low.find("qwen3") != std::string::npos) score += 60;
    else if (low.find("qwen2.5-3b") != std::string::npos) score += 40;
    else if (low.find("qwen2.5-1.5b") != std::string::npos) score += 20;
    if (low.find("cw-ov") != std::string::npos) score += 15;  // NPU channel-wise bonus
    return score;
}

bool detect_is_qwen3(const fs::path& model_dir, const std::string& model_name) {
    std::string low = to_lower_copy(model_name);
    if (low.find("qwen3") != std::string::npos) return true;
    std::ifstream ifs(model_dir / L"config.json");
    if (ifs.is_open()) {
        std::ostringstream ss;
        ss << ifs.rdbuf();
        std::string txt = to_lower_copy(ss.str());
        if (txt.find("\"qwen3\"") != std::string::npos) return true;
    }
    return false;
}

}  // namespace

std::vector<std::string> NPUBrain::discover_models(const std::wstring& app_dir) {
    std::vector<std::string> models;
    fs::path models_root = fs::path(app_dir) / L"models";
    std::error_code ec;
    if (!fs::exists(models_root, ec) || !fs::is_directory(models_root, ec)) {
        return models;
    }
    for (const auto& entry : fs::directory_iterator(models_root, ec)) {
        if (!entry.is_directory(ec)) continue;
        fs::path xml = entry.path() / L"openvino_model.xml";
        fs::path bin = entry.path() / L"openvino_model.bin";
        if (fs::exists(xml, ec) && fs::exists(bin, ec)) {
            uint64_t bin_sz = fs::file_size(bin, ec);
            if (!ec && bin_sz >= 10ULL * 1024ULL * 1024ULL) {
                models.push_back(wide_to_utf8(entry.path().filename().wstring()));
            }
        }
    }
    std::sort(models.begin(), models.end(), [](const std::string& a, const std::string& b) {
        int sa = model_priority_score(a);
        int sb = model_priority_score(b);
        if (sa != sb) return sa > sb;
        return a < b;
    });
    return models;
}

NPUBrain::NPUBrain(HWND notify_hwnd, std::wstring app_dir, std::string preferred_model)
    : notify_hwnd_(notify_hwnd),
      app_dir_(std::move(app_dir)),
      target_model_(std::move(preferred_model)) {
    available_models_ = discover_models(app_dir_);
    if (!target_model_.empty()) {
        bool found = std::find(available_models_.begin(), available_models_.end(), target_model_) !=
                     available_models_.end();
        if (!found) target_model_.clear();
    }
    if (target_model_.empty() && !available_models_.empty()) {
        target_model_ = available_models_.front();
    }
    model_name_ = target_model_.empty() ? "未找到模型" : target_model_;
}

NPUBrain::~NPUBrain() {
    stop();
}

void NPUBrain::start() {
    if (worker_.joinable()) return;
    stop_flag_.store(false);
    worker_ = std::thread(&NPUBrain::worker_loop, this);
}

void NPUBrain::stop() {
    stop_flag_.store(true);
    cancel_current_.store(true);
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        queue_.clear();
    }
    queue_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    unload_pipeline();
}

void NPUBrain::clear_memory() {
    std::lock_guard<std::mutex> lk(queue_mu_);
    history_.clear();
}

void NPUBrain::restore_memory(std::vector<std::pair<std::string, std::string>> pairs) {
    std::lock_guard<std::mutex> lk(queue_mu_);
    history_ = std::move(pairs);
    if (history_.size() > 8) {
        history_.erase(history_.begin(), history_.begin() + static_cast<ptrdiff_t>(history_.size() - 8));
    }
}

void NPUBrain::restore_telemetry(int total_tokens, int total_requests, double last_tps, double last_ttft_ms) {
    std::lock_guard<std::mutex> lk(state_mu_);
    total_tokens_ = std::max(0, total_tokens);
    total_requests_ = std::max(0, total_requests);
    last_tps_ = std::max(0.0, last_tps);
    last_ttft_ms_ = std::max(0.0, last_ttft_ms);
}

bool NPUBrain::submit(BrainRequest req) {
    if (!is_ready_.load()) return false;
    std::lock_guard<std::mutex> lk(queue_mu_);
    if ((req.kind == "observe" || req.kind == "event") && (is_busy_.load() || !queue_.empty())) {
        return false;
    }
    queue_.push_back(std::move(req));
    queue_cv_.notify_one();
    return true;
}

void NPUBrain::switch_model(const std::string& model_name) {
    if (model_name.empty()) return;
    if (!worker_.joinable()) {
        target_model_ = model_name;
        {
            std::lock_guard<std::mutex> lk(state_mu_);
            model_name_ = model_name;
        }
        start();
        return;
    }
    {
        std::lock_guard<std::mutex> lk(queue_mu_);
        pending_model_switch_ = model_name;
        queue_.clear();
        history_.clear();
    }
    cancel_current_.store(true);
    queue_cv_.notify_one();
}

std::vector<std::string> NPUBrain::refresh_available_models() {
    auto found = discover_models(app_dir_);
    {
        std::lock_guard<std::mutex> lk(state_mu_);
        available_models_ = found;
    }
    return found;
}

BrainTelemetry NPUBrain::snapshot() const {
    std::lock_guard<std::mutex> lk(state_mu_);
    BrainTelemetry t;
    t.active_device = active_device_;
    t.device_full_name = device_full_name_;
    t.model_name = model_name_;
    t.status_text = status_text_;
    t.is_ready = is_ready_.load();
    t.is_busy = is_busy_.load();
    t.live_tps = live_tps_;
    t.last_tps = last_tps_;
    t.last_ttft_ms = last_ttft_ms_;
    t.total_tokens = total_tokens_;
    t.total_requests = total_requests_;
    return t;
}

std::vector<std::string> NPUBrain::available_models() const {
    std::lock_guard<std::mutex> lk(state_mu_);
    return available_models_;
}

std::string NPUBrain::active_device() const {
    std::lock_guard<std::mutex> lk(state_mu_);
    return active_device_;
}

void NPUBrain::post_status(const std::string& text, bool busy) {
    {
        std::lock_guard<std::mutex> lk(state_mu_);
        status_text_ = text;
    }
    if (notify_hwnd_ && IsWindow(notify_hwnd_)) {
        auto* msg = new BrainStatusMsg{text, busy};
        PostMessageW(notify_hwnd_, WM_APP_BRAIN_STATUS, 0, reinterpret_cast<LPARAM>(msg));
    }
}

bool NPUBrain::ensure_dlls_loaded(std::string& err_out) {
    if (g_ov.loaded) return true;

    std::wstring runtime_dir = app_dir_ + L"\\runtime";
    if (fs::exists(runtime_dir)) {
        SetDllDirectoryW(runtime_dir.c_str());
        // Prepend runtime_dir to PATH so OpenVINO plugin loader finds all sibling DLLs cleanly
        wchar_t old_path[32768]{};
        DWORD len = GetEnvironmentVariableW(L"PATH", old_path, static_cast<DWORD>(std::size(old_path)));
        std::wstring new_path = runtime_dir;
        if (len > 0) {
            new_path += L";";
            new_path.append(old_path, len);
        }
        SetEnvironmentVariableW(L"PATH", new_path.c_str());
    }

    auto try_load = [&](const wchar_t* dll_name) -> HMODULE {
        std::wstring full = runtime_dir + L"\\" + dll_name;
        HMODULE h = LoadLibraryExW(full.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!h) {
            h = LoadLibraryW(dll_name);
        }
        return h;
    };

    h_ov_c_ = try_load(L"openvino_c.dll");
    if (!h_ov_c_) {
        err_out = "无法加载 runtime\\openvino_c.dll (错误码 " + std::to_string(GetLastError()) + ")";
        return false;
    }

    h_ov_genai_c_ = try_load(L"openvino_genai_c.dll");
    if (!h_ov_genai_c_) {
        err_out = "无法加载 runtime\\openvino_genai_c.dll (错误码 " + std::to_string(GetLastError()) + ")";
        return false;
    }

    bool ok = true;
    ok &= load_sym(h_ov_c_, "ov_core_create", g_ov.core_create);
    ok &= load_sym(h_ov_c_, "ov_core_free", g_ov.core_free);
    ok &= load_sym(h_ov_c_, "ov_core_get_available_devices", g_ov.core_get_available_devices);
    ok &= load_sym(h_ov_c_, "ov_available_devices_free", g_ov.available_devices_free);
    ok &= load_sym(h_ov_c_, "ov_core_get_property", g_ov.core_get_property);
    ok &= load_sym(h_ov_c_, "ov_free", g_ov.ov_free_fn);
    ok &= load_sym(h_ov_c_, "ov_get_last_err_msg", g_ov.get_last_err_msg);
    ok &= load_sym(h_ov_c_, "ov_get_error_info", g_ov.get_error_info);

    ok &= load_sym(h_ov_genai_c_, "ov_genai_llm_pipeline_create", g_ov.pipe_create);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_llm_pipeline_free", g_ov.pipe_free);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_llm_pipeline_generate", g_ov.pipe_generate);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_decoded_results_get_string", g_ov.results_get_string);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_decoded_results_free", g_ov.results_free);

    ok &= load_sym(h_ov_genai_c_, "ov_genai_generation_config_create", g_ov.cfg_create);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_generation_config_free", g_ov.cfg_free);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_generation_config_set_max_new_tokens", g_ov.cfg_set_max_new_tokens);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_generation_config_set_do_sample", g_ov.cfg_set_do_sample);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_generation_config_set_temperature", g_ov.cfg_set_temperature);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_generation_config_set_top_p", g_ov.cfg_set_top_p);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_generation_config_set_top_k", g_ov.cfg_set_top_k);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_generation_config_set_repetition_penalty", g_ov.cfg_set_repetition_penalty);
    ok &= load_sym(h_ov_genai_c_, "ov_genai_generation_config_set_stop_strings", g_ov.cfg_set_stop_strings);

    if (!ok) {
        err_out = "OpenVINO GenAI C API 导出符号不完整，请确认 runtime 版本为 2026.5+";
        return false;
    }

    g_ov.loaded = true;
    return true;
}

void NPUBrain::unload_pipeline() {
    if (ov_pipe_ && g_ov.pipe_free) {
        g_ov.pipe_free(static_cast<ov_genai_llm_pipeline*>(ov_pipe_));
        ov_pipe_ = nullptr;
    }
    is_ready_.store(false);
}

bool NPUBrain::load_pipeline(const std::string& model_name, std::string& err_out) {
    unload_pipeline();

    if (!ensure_dlls_loaded(err_out)) {
        return false;
    }

    if (model_name.empty()) {
        err_out = "models/ 目录下没有找到任何 OpenVINO 模型（缺少 openvino_model.xml）";
        return false;
    }

    fs::path model_full = fs::path(app_dir_) / L"models" / utf8_to_wide(model_name);
    if (!fs::exists(model_full / L"openvino_model.xml")) {
        err_out = "找不到模型文件: models/" + model_name + "/openvino_model.xml";
        return false;
    }

    // Create npu_cache dir
    std::error_code ec;
    fs::create_directories(fs::path(app_dir_) / L"npu_cache", ec);

    // Since main() called SetCurrentDirectoryW(app_dir_), relative ASCII paths work even if user path has Chinese!
    std::string rel_model_path = "models/" + model_name;
    std::string rel_cache_dir = "npu_cache";
    is_qwen3_ = detect_is_qwen3(model_full, model_name);

    {
        std::lock_guard<std::mutex> lk(state_mu_);
        model_name_ = model_name;
    }

    // Query available OpenVINO devices
    std::vector<std::string> avail;
    std::vector<std::pair<std::string, std::string>> device_names;

    ov_core_t* core = nullptr;
    if (g_ov.core_create(&core) == OK && core) {
        ov_available_devices_t devs{};
        if (g_ov.core_get_available_devices(core, &devs) == OK) {
            for (size_t i = 0; i < devs.size; ++i) {
                if (devs.devices[i]) {
                    std::string d(devs.devices[i]);
                    avail.push_back(d);
                    char* full = nullptr;
                    std::string full_str = d;
                    if (g_ov.core_get_property(core, d.c_str(), "FULL_DEVICE_NAME", &full) == OK && full) {
                        full_str = full;
                        g_ov.ov_free_fn(full);
                    }
                    device_names.emplace_back(d, full_str);
                }
            }
            g_ov.available_devices_free(&devs);
        }
        g_ov.core_free(core);
    }

    auto find_full_name = [&](const std::string& d) -> std::string {
        for (const auto& kv : device_names) {
            if (kv.first == d) return kv.second;
        }
        return d;
    };

    std::vector<std::string> candidates;
    for (const char* pref : {"NPU", "GPU", "CPU"}) {
        if (std::find(avail.begin(), avail.end(), pref) != avail.end()) {
            candidates.emplace_back(pref);
        }
    }
    if (candidates.empty()) {
        candidates = {"NPU", "GPU", "CPU"};
    }

    std::string last_err;
    for (const auto& dev : candidates) {
        if (stop_flag_.load()) return false;

        std::string full_name = find_full_name(dev);
        post_status("正在加载 " + model_name + " 到 " + dev + "...", true);

        ov_genai_llm_pipeline* pipe = nullptr;
        ov_status_e st = GENERAL_ERROR;
        size_t loaded_max_prompt = 2048;
        size_t loaded_min_resp = 512;

        if (dev == "NPU") {
            // Tier 1: Dynamic chunked prefill + BEST_PERF + 2048/512 context (fast TTFT on short prompts, no truncation on long prompts)
            st = g_ov.pipe_create(
                rel_model_path.c_str(),
                "NPU",
                10,
                &pipe,
                "CACHE_DIR", rel_cache_dir.c_str(),
                "MAX_PROMPT_LEN", "2048",
                "MIN_RESPONSE_LEN", "512",
                "PREFILL_HINT", "DYNAMIC",
                "GENERATE_HINT", "BEST_PERF");

            // Tier 2: Fallback if older NPU driver rejects PREFILL_HINT / GENERATE_HINT
            if (st != OK || !pipe) {
                st = g_ov.pipe_create(
                    rel_model_path.c_str(),
                    "NPU",
                    6,
                    &pipe,
                    "CACHE_DIR", rel_cache_dir.c_str(),
                    "MAX_PROMPT_LEN", "2048",
                    "MIN_RESPONSE_LEN", "512");
            }

            // Tier 3: Conservative NPU window fallback for low-memory environments
            if (st != OK || !pipe) {
                loaded_max_prompt = 1024;
                loaded_min_resp = 256;
                st = g_ov.pipe_create(
                    rel_model_path.c_str(),
                    "NPU",
                    6,
                    &pipe,
                    "CACHE_DIR", rel_cache_dir.c_str(),
                    "MAX_PROMPT_LEN", "1024",
                    "MIN_RESPONSE_LEN", "256");
            }
        } else {
            loaded_max_prompt = 4096;
            loaded_min_resp = 512;
            st = g_ov.pipe_create(
                rel_model_path.c_str(),
                dev.c_str(),
                2,
                &pipe,
                "CACHE_DIR", rel_cache_dir.c_str());
        }

        if (st == OK && pipe) {
            ov_pipe_ = pipe;
            max_prompt_tokens_ = loaded_max_prompt;
            min_response_tokens_ = loaded_min_resp;
            {
                std::lock_guard<std::mutex> lk(state_mu_);
                active_device_ = dev;
                device_full_name_ = full_name;
                model_name_ = model_name;
                status_text_ = dev + " 待机就绪";
            }
            is_ready_.store(true);
            post_status(dev + " 待机就绪", false);

            if (notify_hwnd_ && IsWindow(notify_hwnd_)) {
                auto* msg = new BrainReadyMsg{dev + " · " + full_name, model_name};
                PostMessageW(notify_hwnd_, WM_APP_BRAIN_READY, 0, reinterpret_cast<LPARAM>(msg));
            }
            return true;
        } else {
            const char* detail = g_ov.get_last_err_msg ? g_ov.get_last_err_msg() : nullptr;
            const char* code_str = g_ov.get_error_info ? g_ov.get_error_info(st) : "ERROR";
            last_err = dev + ": " + (detail && *detail ? std::string(detail) : std::string(code_str));
        }
    }

    err_out = last_err.empty() ? "未知模型加载错误" : last_err;
    post_status("模型加载失败", false);
    return false;
}

std::string NPUBrain::build_budgeted_chatml(
    const std::string& user_prompt,
    bool include_history,
    size_t& out_est_tokens) const {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char time_buf[16];
    std::snprintf(time_buf, sizeof(time_buf), "%02d:%02d", st.wHour, st.wMinute);

    std::string sys_part;
    sys_part.reserve(640);
    sys_part += "<|im_start|>system\n";
    sys_part += kSystemPrompt;
    sys_part += "\n当前本机时间：";
    sys_part += time_buf;
    sys_part += "。<|im_end|>\n";

    std::string tail_part = "<|im_start|>assistant\n";
    if (is_qwen3_) {
        // Disable Qwen3 reasoning monologue for instant, crisp desktop pet responses
        tail_part += "<think>\n\n</think>\n\n";
    }

    // Reserve safety headroom below NPU MAX_PROMPT_LEN so tokenizer variance never triggers an NPU overflow
    const size_t prompt_budget = (max_prompt_tokens_ > 192) ? (max_prompt_tokens_ - 160) : max_prompt_tokens_;
    size_t base_tokens = estimate_tokens_utf8(sys_part) + estimate_tokens_utf8(tail_part) + 12;

    // Fit current user prompt first (head+tail preservation if a single huge clipboard paste exceeds window)
    std::string cur_prompt = user_prompt;
    size_t max_user_tokens = (prompt_budget > base_tokens + 64) ? (prompt_budget - base_tokens) : 128;
    size_t cur_tokens = estimate_tokens_utf8(cur_prompt);
    if (cur_tokens > max_user_tokens) {
        size_t total_chars = utf8_char_count(cur_prompt);
        double ratio = static_cast<double>(max_user_tokens) / static_cast<double>(std::max<size_t>(1, cur_tokens));
        size_t keep_chars = std::max<size_t>(120, static_cast<size_t>(static_cast<double>(total_chars) * ratio * 0.88));
        cur_prompt = truncate_head_tail_utf8(cur_prompt, keep_chars);
        cur_tokens = estimate_tokens_utf8(cur_prompt);
    }

    std::string cur_turn = "<|im_start|>user\n" + cur_prompt + "<|im_end|>\n";
    size_t used_tokens = base_tokens + cur_tokens;

    // Sliding-window history: pack from newest turn backward until token budget is reached (max 8 turns)
    std::vector<std::string> selected_turns;
    if (include_history) {
        std::vector<std::pair<std::string, std::string>> hist_copy;
        {
            std::lock_guard<std::mutex> lk(queue_mu_);
            hist_copy = history_;
        }
        size_t count = 0;
        for (auto it = hist_copy.rbegin(); it != hist_copy.rend() && count < 8; ++it, ++count) {
            std::string turn =
                "<|im_start|>user\n" + it->first + "<|im_end|>\n" +
                "<|im_start|>assistant\n" + it->second + "<|im_end|>\n";
            size_t t_tok = estimate_tokens_utf8(turn);
            if (used_tokens + t_tok > prompt_budget) {
                break;
            }
            used_tokens += t_tok;
            selected_turns.push_back(std::move(turn));
        }
    }

    std::string out;
    out.reserve(sys_part.size() + cur_turn.size() + tail_part.size() + selected_turns.size() * 256);
    out += sys_part;
    for (auto it = selected_turns.rbegin(); it != selected_turns.rend(); ++it) {
        out += *it;
    }
    out += cur_turn;
    out += tail_part;

    out_est_tokens = used_tokens;
    return out;
}

std::string NPUBrain::sanitize_output(const std::string& raw) {
    std::string s = raw;
    // Strip any accidental <think>...</think> block
    while (true) {
        auto start = s.find("<think>");
        if (start == std::string::npos) break;
        auto end = s.find("</think>", start);
        if (end == std::string::npos) {
            s.erase(start);
            break;
        }
        s.erase(start, (end - start) + 8);
    }
    // Strip end tokens
    for (const char* tok : {"<|im_end|>", "<|endoftext|>", "</think>"}) {
        size_t pos = 0;
        size_t tlen = std::strlen(tok);
        while ((pos = s.find(tok, pos)) != std::string::npos) {
            s.erase(pos, tlen);
        }
    }
    return trim_utf8(s);
}

struct StreamCtx {
    NPUBrain* brain = nullptr;
    HWND notify_hwnd = nullptr;
    const BrainRequest* req = nullptr;
    std::atomic<bool>* stop_flag = nullptr;
    std::atomic<bool>* cancel_flag = nullptr;
    std::mutex* state_mu = nullptr;
    double* live_tps = nullptr;
    double* last_ttft_ms = nullptr;
    int* total_tokens = nullptr;

    std::chrono::steady_clock::time_point t_start;
    std::chrono::steady_clock::time_point t_first;
    std::chrono::steady_clock::time_point t_last_post;
    bool has_first = false;
    int token_count = 0;
    std::string accumulated;
};

static ov_genai_streaming_status_e __cdecl on_stream_subword(const char* str, void* args) {
    auto* ctx = static_cast<StreamCtx*>(args);
    if (!ctx) return OV_GENAI_STREAMING_STATUS_CANCEL;
    if (ctx->stop_flag->load() || ctx->cancel_flag->load()) {
        return OV_GENAI_STREAMING_STATUS_CANCEL;
    }

    auto now = std::chrono::steady_clock::now();
    if (!ctx->has_first) {
        ctx->has_first = true;
        ctx->t_first = now;
        double ttft = std::chrono::duration<double, std::milli>(now - ctx->t_start).count();
        std::lock_guard<std::mutex> lk(*ctx->state_mu);
        *ctx->last_ttft_ms = ttft;
    }

    ctx->token_count += 1;
    double cur_tps = 0.0;
    {
        double elapsed = std::max(0.001, std::chrono::duration<double>(now - ctx->t_first).count());
        std::lock_guard<std::mutex> lk(*ctx->state_mu);
        *ctx->total_tokens += 1;
        if (ctx->token_count >= 2) {
            cur_tps = static_cast<double>(ctx->token_count - 1) / elapsed;
            *ctx->live_tps = cur_tps;
        }
    }

    if (str && *str) {
        ctx->accumulated += str;
    }

    // Throttle UI updates to ~30 FPS so rapid NPU streaming stays silky smooth
    auto since_post = std::chrono::duration<double, std::milli>(now - ctx->t_last_post).count();
    if (since_post >= 32.0 || ctx->token_count <= 2) {
        ctx->t_last_post = now;
        std::string clean = NPUBrain::sanitize_output(ctx->accumulated);
        if (!clean.empty() && ctx->notify_hwnd && IsWindow(ctx->notify_hwnd)) {
            auto* msg = new TokenStreamedMsg{*ctx->req, std::move(clean), cur_tps};
            PostMessageW(ctx->notify_hwnd, WM_APP_TOKEN_STREAMED, 0, reinterpret_cast<LPARAM>(msg));
        }
    }

    return OV_GENAI_STREAMING_STATUS_RUNNING;
}

void NPUBrain::worker_loop() {
    std::string err;
    if (!load_pipeline(target_model_, err)) {
        if (notify_hwnd_ && IsWindow(notify_hwnd_)) {
            auto* msg = new BrainFailedMsg{err};
            PostMessageW(notify_hwnd_, WM_APP_BRAIN_FAILED, 0, reinterpret_cast<LPARAM>(msg));
        }
    }

    while (!stop_flag_.load()) {
        BrainRequest req;
        std::string switch_to;

        {
            std::unique_lock<std::mutex> lk(queue_mu_);
            queue_cv_.wait(lk, [&] {
                return stop_flag_.load() || !pending_model_switch_.empty() || !queue_.empty();
            });
            if (stop_flag_.load()) break;

            if (!pending_model_switch_.empty()) {
                switch_to = std::move(pending_model_switch_);
                pending_model_switch_.clear();
            } else if (!queue_.empty()) {
                req = std::move(queue_.front());
                queue_.pop_front();
            } else {
                continue;
            }
        }

        if (!switch_to.empty()) {
            cancel_current_.store(false);
            target_model_ = switch_to;
            std::string load_err;
            if (!load_pipeline(switch_to, load_err)) {
                if (notify_hwnd_ && IsWindow(notify_hwnd_)) {
                    auto* msg = new BrainFailedMsg{load_err};
                    PostMessageW(notify_hwnd_, WM_APP_BRAIN_FAILED, 0, reinterpret_cast<LPARAM>(msg));
                }
            }
            continue;
        }

        if (!is_ready_.load() || !ov_pipe_) continue;

        cancel_current_.store(false);
        is_busy_.store(true);
        {
            std::lock_guard<std::mutex> lk(state_mu_);
            live_tps_ = 0.0;
        }
        std::string dev_name = active_device();
        post_status(dev_name + " 推理中...", true);

        if (notify_hwnd_ && IsWindow(notify_hwnd_)) {
            auto* msg = new GenStartedMsg{req};
            PostMessageW(notify_hwnd_, WM_APP_GEN_STARTED, 0, reinterpret_cast<LPARAM>(msg));
        }

        size_t est_prompt_tokens = 0;
        std::string prompt_text = build_budgeted_chatml(req.prompt, req.remember, est_prompt_tokens);

        // Ensure requested max_new_tokens fits comfortably within total KV cache (MAX_PROMPT_LEN + MIN_RESPONSE_LEN)
        size_t total_kv = max_prompt_tokens_ + min_response_tokens_;
        size_t safe_new_tokens = req.max_new_tokens;
        if (dev_name == "NPU" && total_kv > est_prompt_tokens + 64) {
            safe_new_tokens = std::min(safe_new_tokens, total_kv - est_prompt_tokens - 32);
        }
        safe_new_tokens = std::max<size_t>(64, safe_new_tokens);

        ov_genai_generation_config* cfg = nullptr;
        g_ov.cfg_create(&cfg);
        if (cfg) {
            g_ov.cfg_set_max_new_tokens(cfg, safe_new_tokens);
            g_ov.cfg_set_do_sample(cfg, true);
            g_ov.cfg_set_temperature(cfg, req.temperature);
            g_ov.cfg_set_top_p(cfg, 0.90f);
            g_ov.cfg_set_top_k(cfg, 20);
            g_ov.cfg_set_repetition_penalty(cfg, 1.12f);
            const char* stops[] = {"<|im_end|>", "<|endoftext|>"};
            g_ov.cfg_set_stop_strings(cfg, stops, 2);
        }

        StreamCtx sctx;
        sctx.brain = this;
        sctx.notify_hwnd = notify_hwnd_;
        sctx.req = &req;
        sctx.stop_flag = &stop_flag_;
        sctx.cancel_flag = &cancel_current_;
        sctx.state_mu = &state_mu_;
        sctx.live_tps = &live_tps_;
        sctx.last_ttft_ms = &last_ttft_ms_;
        sctx.total_tokens = &total_tokens_;
        sctx.t_start = std::chrono::steady_clock::now();
        sctx.t_last_post = sctx.t_start;

        streamer_callback cb{};
        cb.callback_func = &on_stream_subword;
        cb.args = &sctx;

        ov_genai_decoded_results* results = nullptr;
        ov_status_e st = g_ov.pipe_generate(
            static_cast<ov_genai_llm_pipeline*>(ov_pipe_),
            prompt_text.c_str(),
            cfg,
            &cb,
            &results);

        std::string final_text;
        std::string error_msg;

        if (st == OK) {
            final_text = sanitize_output(sctx.accumulated);
            if (final_text.empty() && results) {
                size_t out_sz = 0;
                if (g_ov.results_get_string(results, nullptr, &out_sz) == OK && out_sz > 1) {
                    std::string buf(out_sz, '\0');
                    if (g_ov.results_get_string(results, buf.data(), &out_sz) == OK) {
                        buf.resize(out_sz > 0 ? out_sz - 1 : 0);
                        final_text = sanitize_output(buf);
                    }
                }
            }
        } else if (!cancel_current_.load() && !stop_flag_.load()) {
            const char* detail = g_ov.get_last_err_msg ? g_ov.get_last_err_msg() : "推理失败";
            error_msg = detail ? detail : "推理失败";
            final_text = "嘶…刚才 NPU 脑子抽了一下（" + truncate_utf8_chars(error_msg, 48) + "）";
        }

        if (results) g_ov.results_free(results);
        if (cfg) g_ov.cfg_free(cfg);

        auto t_end = std::chrono::steady_clock::now();
        double gen_secs = std::max(
            0.001,
            std::chrono::duration<double>(sctx.has_first ? (t_end - sctx.t_first) : (t_end - sctx.t_start)).count());
        double avg_tps = (sctx.token_count > 1)
            ? (static_cast<double>(sctx.token_count - 1) / gen_secs)
            : (static_cast<double>(sctx.token_count) / gen_secs);

        double ttft_snapshot = 0.0;
        {
            std::lock_guard<std::mutex> lk(state_mu_);
            if (sctx.token_count > 0) last_tps_ = avg_tps;
            live_tps_ = 0.0;
            total_requests_ += 1;
            ttft_snapshot = last_ttft_ms_;
        }

        if (req.remember && !final_text.empty() && error_msg.empty() && !cancel_current_.load()) {
            std::lock_guard<std::mutex> lk(queue_mu_);
            history_.emplace_back(req.user_visible_text.empty() ? req.prompt : req.user_visible_text, final_text);
            if (history_.size() > 8) {
                history_.erase(history_.begin(), history_.begin() + static_cast<ptrdiff_t>(history_.size() - 8));
            }
        }

        is_busy_.store(false);
        post_status(dev_name + " 待机就绪", false);

        if (!cancel_current_.load() && !stop_flag_.load() && notify_hwnd_ && IsWindow(notify_hwnd_)) {
            GenerationMetrics m;
            m.device = dev_name;
            m.tps = std::round(avg_tps * 10.0) / 10.0;
            m.ttft_ms = std::round(ttft_snapshot);
            m.tokens = sctx.token_count;
            m.error = error_msg;
            auto* msg = new GenFinishedMsg{std::move(req), std::move(final_text), std::move(m)};
            PostMessageW(notify_hwnd_, WM_APP_GEN_FINISHED, 0, reinterpret_cast<LPARAM>(msg));
        }
    }

    unload_pipeline();
}

}  // namespace guibao
