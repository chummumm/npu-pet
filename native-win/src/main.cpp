#include "chat_panel.h"
#include "clipboard_watcher.h"
#include "common.h"
#include "d2d_utils.h"
#include "dashboard_panel.h"
#include "model_downloader.h"
#include "npu_brain.h"
#include "pet_state.h"
#include "slime_window.h"
#include "speech_bubble.h"
#include "storage.h"
#include "tray_icon.h"
#include "updater.h"
#include "window_watcher.h"

#include <objbase.h>
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace guibao {

namespace {

constexpr wchar_t kCtrlClassName[] = L"GuiBaoControllerMsgClass";
constexpr UINT_PTR kTimerTelemetry = 10;
constexpr UINT_PTR kTimerDecay = 11;
constexpr UINT_PTR kTimerWatch = 12;
constexpr UINT_PTR kTimerStartupUpdateCheck = 13;

const char* kInstantPokeLines[] = {
    "戳什么戳，当我是解压史莱姆呢？",
    "手挺闲啊，Bug 改完了？",
    "再戳我就把你刚复制的黑历史读出来！",
    "喂！我的 NPU 算力很贵的，别拿来算你的无聊。",
    "嘶…别戳了，果冻都要被你戳散架了。",
};

const char* kInstantPatLines[] = {
    "哼、哼！谁让你摸头的，别以为这样我就会夸你…（小声：其实还行）",
    "别揉了别揉了，散热都要变慢了…算了，给你摸三秒。",
    "啧，就会用摸头这招收买我，我可是很有原则的史莱姆！",
};

const char* kInstantThrowLines[] = {
    "卧槽轻点扔！我晕 NPU 了！！",
    "你礼貌吗？！96G 内存装不下你的暴脾气是吧！",
    "停停停！天旋地转了，待会儿吐你任务栏上！",
};

class AppController {
public:
    AppController(HINSTANCE hinst, std::wstring app_dir, HANDLE* mutex_ptr)
        : hinst_(hinst),
          app_dir_(std::move(app_dir)),
          mutex_ptr_(mutex_ptr),
          own_pid_(GetCurrentProcessId()),
          rng_(std::random_device{}()) {}

    ~AppController() {
        shutdown();
    }

    bool init() {
        storage_.open(app_dir_);
        stats_ = storage_.load_stats();

        // Hidden message-only / controller window for Tray + Clipboard Listener + Brain IPC
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &AppController::ctrl_wnd_proc;
        wc.hInstance = hinst_;
        wc.lpszClassName = kCtrlClassName;
        RegisterClassExW(&wc);

        ctrl_hwnd_ = CreateWindowExW(
            0, kCtrlClassName, L"GuiBaoController", 0,
            0, 0, 0, 0, HWND_MESSAGE, nullptr, hinst_, this);
        if (!ctrl_hwnd_) return false;

        // Register Windows native event-driven clipboard listener (zero polling!)
        clipboard_listener_ok_ = (AddClipboardFormatListener(ctrl_hwnd_) != FALSE);

        // Create UI windows
        SlimeCallbacks scb;
        scb.on_poked = [this] { on_poked(); };
        scb.on_double_clicked = [this] { toggle_chat(); };
        scb.on_head_patted = [this] { on_head_patted(); };
        scb.on_thrown_hard = [this](float spd) { on_thrown_hard(spd); };
        scb.on_right_clicked = [this](POINT pt) { show_slime_context_menu(pt); };
        scb.on_position_changed = [this](RECT rc) { bubble_.follow_anchor(rc); };
        if (!slime_.create(hinst_, std::move(scb))) return false;
        slime_.set_gravity(stats_.gravity_enabled);
        slime_.set_base_mood(stats_.base_expression());

        if (!bubble_.create(hinst_, [this](const std::string& act) { on_bubble_clipboard_action(act); })) {
            return false;
        }

        ChatCallbacks ccb;
        ccb.on_send_message = [this](const std::string& t) { on_user_chat(t); };
        ccb.on_clipboard_action = [this](const std::string& m) { run_clipboard_action(m, ""); };
        ccb.on_observe_now = [this] { observe_window(true); };
        ccb.on_clear_history = [this] {
            if (brain_) brain_->clear_memory();
            storage_.clear_chat_messages();
        };
        if (!chat_.create(hinst_, std::move(ccb))) return false;

        // Restore persistent chat history from SQLite guibao.db
        {
            auto stored_msgs = storage_.load_recent_chat_messages(40);
            std::vector<ChatMessage> ui_msgs;
            ui_msgs.reserve(stored_msgs.size());
            for (const auto& sm : stored_msgs) {
                ui_msgs.push_back({sm.is_user, sm.tag, sm.text, sm.meta});
            }
            if (!ui_msgs.empty()) {
                chat_.load_history(ui_msgs);
            }
        }

        DashboardCallbacks dcb;
        dcb.on_feed_pet = [this](const std::string& snack) { on_feed(snack); };
        dcb.on_pat_pet = [this] { on_manual_pat(); };
        dcb.on_observe_now = [this] { observe_window(true); };
        dcb.on_run_benchmark = [this] { on_benchmark(); };
        dcb.on_watcher_toggled = [this](bool en) {
            stats_.watcher_enabled = en;
            save_state();
        };
        dcb.on_watcher_interval_changed = [this](int sec) {
            stats_.watcher_interval_sec = sec;
            SetTimer(ctrl_hwnd_, kTimerWatch, static_cast<UINT>(std::max(20, sec) * 1000), nullptr);
            save_state();
        };
        dcb.on_gravity_toggled = [this](bool en) {
            stats_.gravity_enabled = en;
            slime_.set_gravity(en);
            save_state();
        };
        dcb.on_clipboard_watch_toggled = [this](bool en) {
            stats_.clipboard_watch_enabled = en;
            save_state();
        };
        dcb.on_clipboard_auto_toggled = [this](bool en) {
            stats_.clipboard_auto_reply = en;
            save_state();
        };
        dcb.on_model_selected = [this](const std::string& model) { on_switch_model(model); };
        dcb.on_update_clicked = [this] { on_update_button_clicked(); };
        if (!dashboard_.create(hinst_, std::move(dcb))) return false;

        tray_.create(ctrl_hwnd_, hinst_);
        updater_ = std::make_unique<AppUpdater>(ctrl_hwnd_, app_dir_);
        model_downloader_ = std::make_unique<ModelDownloader>(ctrl_hwnd_, app_dir_);

        // Initialize native 64-bit OpenVINO GenAI NPU brain & restore persisted memory + telemetry
        brain_ = std::make_unique<NPUBrain>(ctrl_hwnd_, app_dir_, stats_.preferred_model);
        brain_->restore_memory(storage_.load_recent_memory_pairs(8));
        {
            auto tel = storage_.load_telemetry();
            brain_->restore_telemetry(tel.total_tokens, tel.total_requests, tel.last_tps, tel.last_ttft_ms);
        }
        auto models = brain_->available_models();
        dashboard_.set_available_models(models);
        if (!models.empty() && stats_.preferred_model.empty()) {
            stats_.preferred_model = models.front();
        }

        // Periodic timers
        SetTimer(ctrl_hwnd_, kTimerTelemetry, 350, nullptr);
        SetTimer(ctrl_hwnd_, kTimerDecay, 15000, nullptr);
        SetTimer(ctrl_hwnd_, kTimerWatch, static_cast<UINT>(std::max(20, stats_.watcher_interval_sec) * 1000), nullptr);
        SetTimer(ctrl_hwnd_, kTimerStartupUpdateCheck, 4500, nullptr);

        // Show slime immediately (<50ms cold start!)
        slime_.show();
        bubble_.set_accent(slime_.active_accent_hex());

        if (models.empty()) {
            // Auto-download default Qwen3-8B NPU model directly inside the exe (resumable, China mirror default!)
            slime_.set_thinking(true);
            chat_.set_status("下载模型中...", true);
            tray_.set_tooltip("硅宝 · 正在自动下载 Qwen3-8B 模型...");
            bubble_.show_message(
                std::string("未检测到本地大模型，正在通过国内镜像自动为你下载 ") + kDefaultModelName +
                "（约 4.5 GB，支持断点续传）…\n下载完成后会自动加载到 Intel AI Boost NPU！",
                "⬇ 自动下载模型",
                true);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
            model_downloader_->start_download(kDefaultModelName);
        } else {
            bubble_.show_message(
                "正在往你的 Intel AI Boost NPU 里塞大脑（" + brain_->snapshot().model_name + "），稍等几秒…\n"
                "（双击我聊天，Ctrl+C 复制文字我会自动感知，也可以拖我乱扔）",
                "⚡ NPU · 预热中",
                true);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
            brain_->start();
        }
        return true;
    }

    void shutdown() {
        if (ctrl_hwnd_) {
            KillTimer(ctrl_hwnd_, kTimerTelemetry);
            KillTimer(ctrl_hwnd_, kTimerDecay);
            KillTimer(ctrl_hwnd_, kTimerWatch);
            KillTimer(ctrl_hwnd_, kTimerStartupUpdateCheck);
            if (clipboard_listener_ok_) {
                RemoveClipboardFormatListener(ctrl_hwnd_);
                clipboard_listener_ok_ = false;
            }
        }
        if (model_downloader_) {
            model_downloader_->cancel();
            model_downloader_.reset();
        }
        if (updater_) {
            updater_->cancel();
            updater_.reset();
        }
        save_state();
        if (brain_) {
            auto t = brain_->snapshot();
            storage_.save_telemetry({t.total_tokens, t.total_requests, t.last_tps, t.last_ttft_ms});
            brain_->stop();
            brain_.reset();
        }
        storage_.close();
        tray_.destroy();
        dashboard_.destroy();
        chat_.destroy();
        bubble_.destroy();
        slime_.destroy();
        if (ctrl_hwnd_) {
            DestroyWindow(ctrl_hwnd_);
            ctrl_hwnd_ = nullptr;
        }
    }

private:
    static LRESULT CALLBACK ctrl_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
        AppController* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
            self = static_cast<AppController*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->ctrl_hwnd_ = hwnd;
        } else {
            self = reinterpret_cast<AppController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (self) return self->handle_ctrl_msg(msg, wparam, lparam);
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }

    LRESULT handle_ctrl_msg(UINT msg, WPARAM wparam, LPARAM lparam) {
        switch (msg) {
            case WM_CLIPBOARDUPDATE:
                on_system_clipboard_update();
                return 0;

            case WM_APP_TRAY: {
                UINT ev = static_cast<UINT>(lparam);
                if (ev == WM_LBUTTONUP) {
                    if (!slime_.is_visible()) {
                        slime_.recall_home();
                    } else {
                        slime_.show();
                        slime_.trigger_jiggle(0.24f);
                        bubble_.follow_anchor(slime_.pet_body_screen_rect());
                    }
                } else if (ev == WM_LBUTTONDBLCLK) {
                    if (!slime_.is_visible()) slime_.show();
                    toggle_chat();
                } else if (ev == WM_RBUTTONUP) {
                    tray_.show_minimal_menu(ctrl_hwnd_, slime_.is_visible());
                }
                return 0;
            }

            case WM_COMMAND: {
                UINT cmd = LOWORD(wparam);
                switch (cmd) {
                    case CMD_OPEN_CHAT:      toggle_chat(); break;
                    case CMD_OPEN_DASHBOARD: toggle_dashboard(); break;
                    case CMD_TOGGLE_VISIBLE: toggle_pet_visible(); break;
                    case CMD_OBSERVE_NOW:    observe_window(true); break;
                    case CMD_FEED_CANDY:     on_feed("算力软糖"); break;
                    case CMD_QUIT:           PostQuitMessage(0); break;
                }
                return 0;
            }

            case WM_TIMER:
                if (wparam == kTimerTelemetry) refresh_telemetry();
                else if (wparam == kTimerDecay) tick_vitals();
                else if (wparam == kTimerWatch) auto_observe_window();
                else if (wparam == kTimerStartupUpdateCheck) {
                    KillTimer(ctrl_hwnd_, kTimerStartupUpdateCheck);
                    if (updater_) updater_->check_for_updates_async(true);
                }
                return 0;

            case WM_APP_BRAIN_READY: {
                std::unique_ptr<BrainReadyMsg> m(reinterpret_cast<BrainReadyMsg*>(lparam));
                if (m) on_brain_ready(*m);
                return 0;
            }
            case WM_APP_BRAIN_FAILED: {
                std::unique_ptr<BrainFailedMsg> m(reinterpret_cast<BrainFailedMsg*>(lparam));
                if (m) on_brain_failed(*m);
                return 0;
            }
            case WM_APP_BRAIN_STATUS: {
                std::unique_ptr<BrainStatusMsg> m(reinterpret_cast<BrainStatusMsg*>(lparam));
                if (m) on_brain_status(*m);
                return 0;
            }
            case WM_APP_GEN_STARTED: {
                std::unique_ptr<GenStartedMsg> m(reinterpret_cast<GenStartedMsg*>(lparam));
                if (m) on_gen_started(*m);
                return 0;
            }
            case WM_APP_TOKEN_STREAMED: {
                std::unique_ptr<TokenStreamedMsg> m(reinterpret_cast<TokenStreamedMsg*>(lparam));
                if (m) on_token_streamed(*m);
                return 0;
            }
            case WM_APP_GEN_FINISHED: {
                std::unique_ptr<GenFinishedMsg> m(reinterpret_cast<GenFinishedMsg*>(lparam));
                if (m) on_gen_finished(*m);
                return 0;
            }
            case WM_APP_UPDATE_CHECKED: {
                std::unique_ptr<UpdateCheckMsg> m(reinterpret_cast<UpdateCheckMsg*>(lparam));
                if (m) on_update_checked(*m);
                return 0;
            }
            case WM_APP_UPDATE_PROGRESS: {
                std::unique_ptr<UpdateProgressMsg> m(reinterpret_cast<UpdateProgressMsg*>(lparam));
                if (m) on_update_progress(*m);
                return 0;
            }
            case WM_APP_UPDATE_READY: {
                std::unique_ptr<UpdateReadyMsg> m(reinterpret_cast<UpdateReadyMsg*>(lparam));
                if (m) on_update_ready(*m);
                return 0;
            }
            case WM_APP_MODEL_PROGRESS: {
                std::unique_ptr<ModelDownloadProgressMsg> m(reinterpret_cast<ModelDownloadProgressMsg*>(lparam));
                if (m) on_model_download_progress(*m);
                return 0;
            }
            case WM_APP_MODEL_FINISHED: {
                std::unique_ptr<ModelDownloadFinishedMsg> m(reinterpret_cast<ModelDownloadFinishedMsg*>(lparam));
                if (m) on_model_download_finished(*m);
                return 0;
            }

            default:
                return DefWindowProcW(ctrl_hwnd_, msg, wparam, lparam);
        }
    }

    // ── Menus & Panel Toggles ────────────────────────────────────────────

    void show_slime_context_menu(POINT screen_pos) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, CMD_OPEN_CHAT, L"打开聊天");
        AppendMenuW(menu, MF_STRING, CMD_OPEN_DASHBOARD, L"仪表盘与设置");
        AppendMenuW(menu, MF_STRING, CMD_OBSERVE_NOW, L"偷看当前窗口");
        AppendMenuW(menu, MF_STRING, CMD_FEED_CANDY, L"投喂算力软糖");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, CMD_QUIT, L"退出硅宝");

        SetForegroundWindow(ctrl_hwnd_);
        TrackPopupMenuEx(menu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON, screen_pos.x, screen_pos.y, ctrl_hwnd_, nullptr);
        PostMessageW(ctrl_hwnd_, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }

    void toggle_pet_visible() {
        if (slime_.is_visible()) {
            bubble_.hide();
            slime_.hide();
        } else {
            slime_.show();
            slime_.trigger_jiggle(0.25f);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
        }
    }

    void toggle_chat() {
        if (chat_.is_visible()) {
            chat_.hide();
        } else {
            chat_.show_near(slime_.pet_body_screen_rect());
        }
    }

    void toggle_dashboard() {
        if (dashboard_.is_visible()) {
            dashboard_.hide();
        } else {
            refresh_telemetry();
            dashboard_.show_near(slime_.pet_body_screen_rect());
        }
    }

    // ── Event-Driven Clipboard Intelligence (WM_CLIPBOARDUPDATE) ─────────

    void on_system_clipboard_update() {
        if (!stats_.clipboard_watch_enabled || !slime_.is_visible()) return;
        auto notice = clip_analyzer_.on_clipboard_changed(own_pid_);
        if (!notice.has_value()) return;

        last_clip_notice_ = *notice;
        slime_.trigger_jiggle(0.18f);
        slime_.spawn_particles("spark", 3);

        // Mode 1: Autonomous Auto-Reply (if enabled, NPU idle, and 12s cooldown elapsed)
        ULONGLONG now = GetTickCount64();
        if (stats_.clipboard_auto_reply && brain_ && brain_->is_ready() && !brain_->is_busy() &&
            (now - last_auto_clip_ms_ >= 12000)) {
            last_auto_clip_ms_ = now;
            std::string auto_mode = "roast";
            if (notice->kind == ClipKind::ErrorOrCode) auto_mode = "explain";
            else if (notice->kind == ClipKind::English) auto_mode = "translate";
            run_clipboard_action(auto_mode, notice->text);
            return;
        }

        // Mode 2 (Default): Non-intrusive Smart Interactive Bubble with 1-click pills!
        if (brain_ && brain_->is_busy()) return;  // Don't clobber active streaming reply
        bubble_.show_clipboard_prompt(*notice, 8500);
        bubble_.follow_anchor(slime_.pet_body_screen_rect());
    }

    void on_bubble_clipboard_action(const std::string& mode) {
        run_clipboard_action(mode, last_clip_notice_.text);
    }

    void run_clipboard_action(const std::string& mode, const std::string& provided_text) {
        std::string clip_text = provided_text.empty() ? read_clipboard_text_utf8() : provided_text;
        if (clip_text.empty()) {
            bubble_.show_message(
                "你剪贴板里空空如也啊，先 Ctrl+C 复制点文字我就能自动发现！",
                "📋 剪贴板为空", false, 5000);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
            return;
        }
        if (!brain_ || !brain_->is_ready()) {
            bubble_.show_message("NPU 大脑还在预热，稍等几秒再处理你的剪贴板！", "⚡ 预热中", false, 4500);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
            return;
        }

        // Keep both head (45%) and tail (55%) up to 1200 chars so stack traces / error logs keep their root cause
        std::string snippet = truncate_head_tail_utf8(clip_text, 1200, 0.45);
        std::string prompt;
        std::string tag;
        std::string user_preview;
        float temp = 0.45f;
        size_t max_tok = 420;

        if (mode == "roast") {
            prompt = "用户刚刚复制了下面这段内容，请你用毒舌损友风格精准吐槽或锐评一下（2-3句话）：\n```\n" + snippet + "\n```";
            tag = "剪贴板锐评";
            user_preview = "📋 [吐槽剪贴板] " + truncate_utf8_chars(snippet, 56);
            temp = 0.75f;
            max_tok = 220;
        } else if (mode == "explain") {
            prompt = "用户复制了下面这段代码、报错或文本，请你用简单易懂的“说人话”方式解释清楚它是什么、原因或怎么解决（保持一点损友幽默感，简洁直接）：\n```\n" + snippet + "\n```";
            tag = "剪贴板解释";
            user_preview = "📖 [解释剪贴板] " + truncate_utf8_chars(snippet, 56);
        } else {
            prompt = "把下面这段内容地道自然地翻译成中文（如果本来就是中文就翻译成地道英文），并在最后附上一句简短损友点评：\n```\n" + snippet + "\n```";
            tag = "剪贴板翻译";
            user_preview = "🌐 [翻译剪贴板] " + truncate_utf8_chars(snippet, 56);
        }

        // Always record clipboard requests in ChatPanel & SQLite so long explanations can be read in full anytime
        chat_.append_user(user_preview);
        storage_.append_chat_message({true, "", user_preview, "", false});

        BrainRequest req;
        req.kind = "clipboard";
        req.prompt = std::move(prompt);
        req.display_tag = tag;
        req.show_in_chat = true;
        req.show_in_bubble = true;
        req.max_new_tokens = max_tok;
        req.remember = false;
        req.temperature = temp;
        brain_->submit(std::move(req));
    }

    // ── Brain Callbacks ──────────────────────────────────────────────────

    void on_brain_ready(const BrainReadyMsg& m) {
        slime_.set_temp_mood(Mood::Happy, 3.5);
        slime_.trigger_jiggle(0.30f);
        slime_.spawn_particles("bolt", 7);
        bubble_.set_accent(0x22D3EE);
        std::string dev = brain_ ? brain_->active_device() : "NPU";
        bubble_.show_message(
            "搞定！原生大脑已直连 " + m.device_desc + "（" + m.model_name + "）。\n"
            "复制文字我会自动发现，双击找我唠嗑~",
            "⚡ " + dev + " · 上线", false, 7500);
        bubble_.follow_anchor(slime_.pet_body_screen_rect());

        chat_.finish_pet_stream(
            "我上线啦！当前原生直连 " + m.device_desc + "（模型：" + m.model_name + "）。\n"
            "平时在任意软件里 Ctrl+C 复制报错、英文或文字，我都会主动感知并弹出快捷气泡，也可以直接在这里找我聊！",
            "⚡ " + m.device_desc + " · 原生64位纯离线");

        tray_.set_tooltip("硅宝 · " + m.device_desc + " · " + m.model_name);
        tray_.show_balloon("硅宝 · 原生 NPU 桌宠已上线",
                           "已直连 " + m.device_desc + "（" + m.model_name + "），左键托盘召回，双击聊天。");
    }

    void on_brain_failed(const BrainFailedMsg& m) {
        slime_.set_temp_mood(Mood::Dizzy, 6.0);
        bubble_.set_accent(0xEF4444);
        bubble_.show_message(
            "糟糕，NPU 模型加载翻车了：" + truncate_utf8_chars(m.error, 110),
            "⚠ NPU 加载异常", false, 15000);
        bubble_.follow_anchor(slime_.pet_body_screen_rect());
    }

    void on_brain_status(const BrainStatusMsg& m) {
        slime_.set_thinking(m.is_busy && brain_ && brain_->is_ready());
        chat_.set_status(m.text, m.is_busy);
        tray_.set_tooltip("硅宝 · " + m.text + " · 心情 " + std::to_string(static_cast<int>(stats_.mood)));
    }

    void on_gen_started(const GenStartedMsg& m) {
        slime_.set_thinking(true);
        if (m.req.show_in_chat) {
            chat_.start_pet_stream(m.req.display_tag);
        }
        if (m.req.show_in_bubble) {
            std::string dev = brain_ ? brain_->active_device() : "NPU";
            bubble_.set_accent(0x22D3EE);
            bubble_.show_message("思考中...", "⚡ " + dev + " · " + m.req.display_tag, true);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
        }
    }

    void on_token_streamed(const TokenStreamedMsg& m) {
        if (m.req.show_in_chat) {
            chat_.update_pet_stream(m.text);
        }
        if (m.req.show_in_bubble) {
            std::string dev = brain_ ? brain_->active_device() : "NPU";
            char badge[96];
            if (m.live_tps > 0.1) std::snprintf(badge, sizeof(badge), "⚡ %s · %.1f tok/s", dev.c_str(), m.live_tps);
            else std::snprintf(badge, sizeof(badge), "⚡ %s", dev.c_str());
            bubble_.show_message(m.text, badge, true);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
        }
    }

    void on_gen_finished(const GenFinishedMsg& m) {
        slime_.set_thinking(false);
        slime_.set_base_mood(stats_.base_expression());

        char meta[160];
        std::snprintf(meta, sizeof(meta), "⚡ %s · %.1f tok/s · 首字 %dms · %d tokens",
                      m.metrics.device.c_str(), m.metrics.tps,
                      static_cast<int>(m.metrics.ttft_ms), m.metrics.tokens);

        if (m.req.show_in_chat) {
            chat_.finish_pet_stream(m.final_text, meta);
            if (!m.final_text.empty() && m.metrics.error.empty()) {
                storage_.append_chat_message({false, m.req.display_tag, m.final_text, meta, m.req.remember});
            }
        }
        if (brain_) {
            auto t = brain_->snapshot();
            storage_.save_telemetry({t.total_tokens, t.total_requests, t.last_tps, t.last_ttft_ms});
        }
        if (m.req.show_in_bubble) {
            char badge[96];
            std::snprintf(badge, sizeof(badge), "⚡ %s · %.1f tok/s", m.metrics.device.c_str(), m.metrics.tps);
            bubble_.set_accent(slime_.active_accent_hex());
            bubble_.show_message(m.final_text, badge, false);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
        }
    }

    // ── Pet Interactions ─────────────────────────────────────────────────

    void on_poked() {
        stats_.interactions += 1;
        stats_.mood = std::min(100.0, stats_.mood + 1.5);
        stats_.affection = std::min(100.0, stats_.affection + 0.6);
        save_state();

        ULONGLONG now = GetTickCount64();
        if (brain_ && brain_->is_ready() && !brain_->is_busy() && (now - last_poke_ai_ms_ > 18000)) {
            last_poke_ai_ms_ = now;
            BrainRequest req;
            req.kind = "event";
            req.prompt = "用户刚刚用鼠标戳了你一下。" + stats_.summary_for_prompt() + "用一句简短毒舌又可爱的吐槽回应他（30字以内）。";
            req.display_tag = "被戳了一下";
            req.show_in_bubble = true;
            req.max_new_tokens = 64;
            brain_->submit(std::move(req));
        } else {
            std::uniform_int_distribution<size_t> d(0, std::size(kInstantPokeLines) - 1);
            bubble_.set_accent(slime_.active_accent_hex());
            bubble_.show_message(kInstantPokeLines[d(rng_)], "🫧 硅宝", false, 4200);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
        }
    }

    void on_head_patted() {
        stats_.interactions += 1;
        stats_.mood = std::min(100.0, stats_.mood + 6.0);
        stats_.affection = std::min(100.0, stats_.affection + 3.0);
        save_state();

        if (brain_ && brain_->is_ready() && !brain_->is_busy()) {
            BrainRequest req;
            req.kind = "event";
            req.prompt = "用户温柔地摸了摸你的史莱姆圆脑袋。" + stats_.summary_for_prompt() + "用嘴硬心软、傲娇脸红的毒舌损友语气回应一句（35字以内）。";
            req.display_tag = "被摸头了";
            req.show_in_bubble = true;
            req.max_new_tokens = 64;
            brain_->submit(std::move(req));
        } else {
            std::uniform_int_distribution<size_t> d(0, std::size(kInstantPatLines) - 1);
            bubble_.set_accent(0xEC4899);
            bubble_.show_message(kInstantPatLines[d(rng_)], "♥ 嘴硬脸红", false, 5000);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
        }
    }

    void on_manual_pat() {
        slime_.set_temp_mood(Mood::Blush, 4.0);
        slime_.trigger_jiggle(0.24f);
        slime_.spawn_particles("heart", 6);
        on_head_patted();
    }

    void on_thrown_hard(float speed) {
        stats_.mood = std::max(0.0, stats_.mood - 4.0);
        save_state();

        if (brain_ && brain_->is_ready() && !brain_->is_busy()) {
            BrainRequest req;
            req.kind = "event";
            req.prompt = "用户刚刚抓起你并把你在桌面上狠狠甩飞了出去（速度" +
                         std::to_string(static_cast<int>(speed)) +
                         "px/s）！用头晕又气鼓鼓的损友语气控诉他一句（35字以内）。";
            req.display_tag = "被甩飞了";
            req.show_in_bubble = true;
            req.max_new_tokens = 64;
            brain_->submit(std::move(req));
        } else {
            std::uniform_int_distribution<size_t> d(0, std::size(kInstantThrowLines) - 1);
            bubble_.set_accent(0xF97316);
            bubble_.show_message(kInstantThrowLines[d(rng_)], "💫 晕头转向", false, 4800);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
        }
    }

    void on_feed(const std::string& snack) {
        if (snack == "算力软糖") {
            stats_.hunger += 24; stats_.mood += 10; stats_.energy += 8; stats_.affection += 2.5;
        } else if (snack == "续命冰美式") {
            stats_.energy += 28; stats_.hunger += 8; stats_.mood += 6; stats_.affection += 2.0;
        } else {
            stats_.hunger += 18; stats_.mood += 12; stats_.affection += 3.0;
        }
        stats_.clamp();
        save_state();

        slime_.set_temp_mood(Mood::Happy, 4.2);
        slime_.trigger_jiggle(0.32f);
        slime_.spawn_particles("crumb", 6);
        slime_.spawn_particles("heart", 3);

        if (brain_ && brain_->is_ready() && !brain_->is_busy()) {
            BrainRequest req;
            req.kind = "event";
            req.prompt = "用户给你投喂了一份「" + snack + "」。" + stats_.summary_for_prompt() +
                         "一边嚼一边用毒舌但开心的语气点评这顿零食（40字以内）。";
            req.display_tag = "投喂 · " + snack;
            req.show_in_bubble = true;
            req.max_new_tokens = 72;
            brain_->submit(std::move(req));
        } else {
            bubble_.set_accent(0x10B981);
            bubble_.show_message("吧唧吧唧…「" + snack + "」勉强及格吧，算你还有点良心！", "🍽 投喂成功", false, 4800);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
        }
    }

    void on_user_chat(const std::string& text) {
        chat_.append_user(text);
        storage_.append_chat_message({true, "", text, "", true});
        stats_.interactions += 1;
        stats_.mood = std::min(100.0, stats_.mood + 2.0);
        stats_.affection = std::min(100.0, stats_.affection + 1.2);
        save_state();

        if (!brain_ || !brain_->is_ready()) {
            chat_.finish_pet_stream("别急嘛，我的 NPU 大脑还在编译预热，再等几秒钟！");
            return;
        }

        BrainRequest req;
        req.kind = "chat";
        req.prompt = text;
        req.user_visible_text = text;
        req.display_tag = "硅宝";
        req.show_in_chat = true;
        req.show_in_bubble = true;
        req.max_new_tokens = 320;
        req.remember = true;
        req.temperature = 0.72f;
        brain_->submit(std::move(req));
    }

    void auto_observe_window() {
        if (!stats_.watcher_enabled || !brain_ || !brain_->is_ready() || brain_->is_busy()) return;
        observe_window(false);
    }

    void observe_window(bool manual) {
        auto snap = get_active_window_snapshot(own_pid_);
        if (!snap.has_value()) {
            if (manual) {
                bubble_.show_message("你现在盯着桌面发呆呢？先切到别的软件窗口我再偷看！", "👀 暗中观察", false, 5000);
                bubble_.follow_anchor(slime_.pet_body_screen_rect());
            }
            return;
        }

        std::string key = snap->process_name + "|" + truncate_utf8_chars(snap->title, 40, "");
        ULONGLONG now = GetTickCount64();
        if (!manual && key == last_observed_key_ && (now - last_observe_ms_ < 240000)) {
            return;
        }
        last_observed_key_ = key;
        last_observe_ms_ = now;

        std::string late = snap->is_late_night() ? "（注意：现在已经是深夜/凌晨了，可以顺便损他熬夜！）" : "";
        std::string prompt =
            "你刚才暗中观察到用户正在使用窗口：" + snap->short_desc() + "。" + late + "\n" +
            stats_.summary_for_prompt() + "\n"
            "请以毒舌损友的身份，针对他正在看的这个软件/页面标题，主动冒出来吐槽或调侃一句（1-2句话，45字以内，别复述完整窗口名）。";

        slime_.set_temp_mood(Mood::Smug, 4.5);
        BrainRequest req;
        req.kind = "observe";
        req.prompt = std::move(prompt);
        req.display_tag = "暗中观察";
        req.show_in_chat = manual && chat_.is_visible();
        req.show_in_bubble = true;
        req.max_new_tokens = 110;
        req.remember = false;
        req.temperature = 0.78f;
        brain_->submit(std::move(req));
    }

    void on_benchmark() {
        if (!brain_ || !brain_->is_ready()) return;
        slime_.spawn_particles("bolt", 8);
        BrainRequest req;
        req.kind = "benchmark";
        req.prompt = "用大约60字自夸一下你现在作为原生64位应用运行在 Intel AI Boost NPU 上有多省电丝滑，顺便吐槽一下主人平时只拿电脑干嘛。";
        req.display_tag = "NPU 测速";
        req.show_in_chat = chat_.is_visible();
        req.show_in_bubble = true;
        req.max_new_tokens = 120;
        req.remember = false;
        req.temperature = 0.75f;
        brain_->submit(std::move(req));
    }

    void on_switch_model(const std::string& model_name) {
        if (!brain_) return;
        stats_.preferred_model = model_name;
        save_state();
        bubble_.set_accent(0x22D3EE);
        bubble_.show_message("正在切换大脑到 " + model_name + "，稍等片刻…", "⚡ 切换模型", true);
        bubble_.follow_anchor(slime_.pet_body_screen_rect());
        brain_->switch_model(model_name);
    }

    void tick_vitals() {
        stats_.decay(15.0);
        slime_.set_base_mood(stats_.base_expression());
        save_state();
    }

    void refresh_telemetry() {
        if (!dashboard_.is_visible() || !brain_) return;
        dashboard_.update_telemetry(brain_->snapshot(), stats_, slime_.active_mood());
    }

    void save_state() {
        storage_.save_stats(stats_);
    }

    // ── Built-in Resumable Model Downloader Callbacks ────────────────────

    void on_model_download_progress(const ModelDownloadProgressMsg& m) {
        double done_gb = static_cast<double>(m.downloaded_bytes) / (1024.0 * 1024.0 * 1024.0);
        double tot_gb = static_cast<double>(m.total_bytes) / (1024.0 * 1024.0 * 1024.0);
        int pct = (m.total_bytes > 0)
            ? static_cast<int>(std::min<uint64_t>(100, m.downloaded_bytes * 100 / m.total_bytes))
            : 0;

        char badge[96];
        std::snprintf(badge, sizeof(badge), "⬇ 下载大脑 · %d%% (%d/%d)", pct, m.file_index, m.total_files);

        char body[256];
        if (m.speed_mbps > 0.05) {
            std::snprintf(body, sizeof(body),
                          "正在下载 %s\n当前：%s\n进度：%.2f / %.2f GB · %.1f MB/s（支持断点续传）",
                          m.model_name.c_str(), m.current_file.c_str(), done_gb, tot_gb, m.speed_mbps);
        } else {
            std::snprintf(body, sizeof(body),
                          "正在下载 %s\n当前：%s\n进度：%.2f / %.2f GB（支持断点续传）",
                          m.model_name.c_str(), m.current_file.c_str(), done_gb, tot_gb);
        }

        bubble_.set_accent(0x22D3EE);
        bubble_.show_message(body, badge, true);
        bubble_.follow_anchor(slime_.pet_body_screen_rect());

        char st_buf[64];
        std::snprintf(st_buf, sizeof(st_buf), "下载模型 %d%%", pct);
        chat_.set_status(st_buf, true);
        tray_.set_tooltip(std::string("硅宝 · ") + st_buf);
    }

    void on_model_download_finished(const ModelDownloadFinishedMsg& m) {
        if (!m.ok) {
            slime_.set_thinking(false);
            slime_.set_temp_mood(Mood::Dizzy, 6.0);
            chat_.set_status("模型下载失败", false);
            bubble_.set_accent(0xEF4444);
            bubble_.show_message(
                "自动下载模型失败：" + m.error + "\n（已保存断点，检查网络后重新打开硅宝即可继续下载）",
                "⚠ 模型下载中断", false, 15000);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
            return;
        }

        slime_.set_temp_mood(Mood::Happy, 3.0);
        slime_.spawn_particles("bolt", 6);
        auto models = brain_->refresh_available_models();
        dashboard_.set_available_models(models);
        stats_.preferred_model = m.model_name;
        save_state();

        bubble_.set_accent(0x22D3EE);
        bubble_.show_message(
            "模型 " + m.model_name + " 下载完成！\n正在往 Intel AI Boost NPU 编译加载，首次约需 30~60 秒…",
            "⚡ NPU · 编译加载中", true);
        bubble_.follow_anchor(slime_.pet_body_screen_rect());
        brain_->switch_model(m.model_name);
    }

    // ── 1-Click Incremental Self-Updater ─────────────────────────────────

    void on_update_button_clicked() {
        if (!updater_ || updater_->is_busy()) return;
        if (pending_update_available_ && !pending_update_url_.empty()) {
            dashboard_.set_update_button_state("下载中...", true);
            bubble_.set_accent(0x22D3EE);
            bubble_.show_message(
                "正在增量下载新版 " + pending_update_version_ + "（仅主程序约 1 MB，不动模型和运行库）…",
                "⬆ 一键更新", true);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
            updater_->download_update_async(pending_update_url_, pending_update_version_, pending_update_size_);
        } else {
            dashboard_.set_update_button_state("检查中...", false);
            updater_->check_for_updates_async(false);
        }
    }

    void on_update_checked(const UpdateCheckMsg& m) {
        if (!m.ok) {
            dashboard_.set_update_button_state("🔄 检查更新", false);
            if (!m.silent) {
                bubble_.set_accent(0xF59E0B);
                bubble_.show_message("检查更新失败：" + m.error, "⚠ 更新检查", false, 5000);
                bubble_.follow_anchor(slime_.pet_body_screen_rect());
            }
            return;
        }

        if (m.has_update) {
            pending_update_available_ = true;
            pending_update_version_ = m.latest_version;
            pending_update_url_ = m.download_url;
            pending_update_size_ = m.asset_size;
            dashboard_.set_update_button_state("⬆ 更新 " + m.latest_version, true);

            if (!m.silent) {
                // User manually clicked Check Update -> immediately start downloading incremental exe!
                on_update_button_clicked();
            } else {
                bubble_.set_accent(0x22D3EE);
                bubble_.show_message(
                    "发现新版本 " + m.latest_version + "！打开仪表盘点右上角「更新」即可 1 秒增量升级（仅 ~1 MB）。",
                    "✨ 发现新版本", false, 7000);
                bubble_.follow_anchor(slime_.pet_body_screen_rect());
            }
        } else {
            pending_update_available_ = false;
            dashboard_.set_update_button_state("✓ 已是最新", false);
            if (!m.silent) {
                bubble_.set_accent(0x10B981);
                bubble_.show_message("当前 v" + std::string(kAppVersion) + " 已经是最新版本啦！", "✓ 检查更新", false, 4500);
                bubble_.follow_anchor(slime_.pet_body_screen_rect());
            }
        }
    }

    void on_update_progress(const UpdateProgressMsg& m) {
        if (m.total > 0) {
            int pct = static_cast<int>(std::min<uint64_t>(100, m.downloaded * 100 / m.total));
            dashboard_.set_update_button_state("更新 " + std::to_string(pct) + "%", true);
        } else {
            dashboard_.set_update_button_state("下载中...", true);
        }
        bubble_.show_message(m.status_text, "⬆ 一键更新", true);
        bubble_.follow_anchor(slime_.pet_body_screen_rect());
    }

    void on_update_ready(const UpdateReadyMsg& m) {
        if (!m.ok) {
            dashboard_.set_update_button_state("⬆ 重试更新", true);
            bubble_.set_accent(0xEF4444);
            bubble_.show_message("更新下载失败：" + m.error, "⚠ 更新失败", false, 7000);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
            return;
        }

        // Cleanly cancel downloads, persist SQLite WAL, stop NPU worker, release mutex, swap exe, and restart!
        if (model_downloader_) {
            model_downloader_->cancel();
            model_downloader_.reset();
        }
        save_state();
        if (brain_) {
            auto t = brain_->snapshot();
            storage_.save_telemetry({t.total_tokens, t.total_requests, t.last_tps, t.last_ttft_ms});
            brain_->stop();
            brain_.reset();
        }
        storage_.close();

        if (mutex_ptr_ && *mutex_ptr_) {
            CloseHandle(*mutex_ptr_);
            *mutex_ptr_ = nullptr;
        }

        std::string err;
        if (AppUpdater::swap_and_restart(m.new_exe_path, err)) {
            PostQuitMessage(0);
        } else {
            storage_.open(app_dir_);
            dashboard_.set_update_button_state("⬆ 重试更新", true);
            bubble_.set_accent(0xEF4444);
            bubble_.show_message("应用更新失败：" + err, "⚠ 更新失败", false, 9000);
            bubble_.follow_anchor(slime_.pet_body_screen_rect());
        }
    }

    HINSTANCE hinst_ = nullptr;
    std::wstring app_dir_;
    HANDLE* mutex_ptr_ = nullptr;
    DWORD own_pid_ = 0;

    HWND ctrl_hwnd_ = nullptr;
    bool clipboard_listener_ok_ = false;

    PetStorage storage_;
    PetStats stats_;
    SlimeWindow slime_;
    SpeechBubbleWindow bubble_;
    ChatPanel chat_;
    DashboardPanel dashboard_;
    TrayIcon tray_;
    ClipboardAnalyzer clip_analyzer_;
    ClipboardNotice last_clip_notice_;
    std::unique_ptr<NPUBrain> brain_;
    std::unique_ptr<AppUpdater> updater_;
    std::unique_ptr<ModelDownloader> model_downloader_;

    bool pending_update_available_ = false;
    std::string pending_update_version_;
    std::string pending_update_url_;
    uint64_t pending_update_size_ = 0;

    std::string last_observed_key_;
    ULONGLONG last_observe_ms_ = 0;
    ULONGLONG last_poke_ai_ms_ = 0;
    ULONGLONG last_auto_clip_ms_ = 0;

    std::mt19937 rng_;
};

}  // namespace
}  // namespace guibao

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR, int) {
    // Clean up leftover 硅宝.exe.old right after a seamless self-update
    guibao::AppUpdater::cleanup_old_exe();

    // Single-instance mutex so user never accidentally runs two copies
    HANDLE h_mutex = CreateMutexW(nullptr, TRUE, L"Local\\GuiBaoNPUPetNative64Mutex");
    if (h_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h_mutex);
        return 0;
    }

    // Set working directory to executable folder so relative paths ("models/...", "npu_cache") work everywhere
    std::wstring exe_dir = guibao::get_exe_dir();
    SetCurrentDirectoryW(exe_dir.c_str());

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    guibao::enable_windows_dark_mode();

    if (!guibao::D2DContext::instance().init()) {
        MessageBoxW(nullptr, L"Direct2D / DirectWrite 初始化失败。", L"硅宝 NPU 桌宠", MB_ICONERROR);
        CoUninitialize();
        if (h_mutex) CloseHandle(h_mutex);
        return 1;
    }

    int exit_code = 0;
    {
        guibao::AppController controller(hinst, exe_dir, &h_mutex);
        if (controller.init()) {
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            exit_code = static_cast<int>(msg.wParam);
        } else {
            MessageBoxW(nullptr, L"窗口初始化失败。", L"硅宝 NPU 桌宠", MB_ICONERROR);
            exit_code = 1;
        }
    }

    guibao::D2DContext::instance().shutdown();
    CoUninitialize();
    if (h_mutex) CloseHandle(h_mutex);
    return exit_code;
}
