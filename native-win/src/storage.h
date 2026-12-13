#pragma once

#include "common.h"
#include "pet_state.h"

#include <string>
#include <utility>
#include <vector>

struct sqlite3;

namespace guibao {

struct StoredChatMessage {
    bool is_user = false;
    std::string tag;
    std::string text;
    std::string meta;
    bool remember = false;
};

struct StoredTelemetry {
    int total_tokens = 0;
    int total_requests = 0;
    double last_tps = 0.0;
    double last_ttft_ms = 0.0;
};

// Portable SQLite3 database (guibao.db in app folder) storing pet state, settings, chat history, and telemetry.
class PetStorage {
public:
    PetStorage() = default;
    ~PetStorage();

    PetStorage(const PetStorage&) = delete;
    PetStorage& operator=(const PetStorage&) = delete;

    // Opens <app_dir>/guibao.db, creates schema, and auto-migrates legacy pet_state.json if present.
    bool open(const std::wstring& app_dir);
    void close();
    bool is_open() const { return db_ != nullptr; }

    PetStats load_stats();
    void save_stats(PetStats& stats);

    void append_chat_message(const StoredChatMessage& msg);
    std::vector<StoredChatMessage> load_recent_chat_messages(int limit = 40);
    std::vector<std::pair<std::string, std::string>> load_recent_memory_pairs(int max_pairs = 8);
    void clear_chat_messages();

    StoredTelemetry load_telemetry();
    void save_telemetry(const StoredTelemetry& t);

private:
    bool exec_sql(const char* sql);
    void set_setting(const char* key, const std::string& val);
    std::string get_setting(const char* key, const std::string& def_val = "");
    void migrate_legacy_json(const std::wstring& legacy_json_path);

    sqlite3* db_ = nullptr;
};

}  // namespace guibao
