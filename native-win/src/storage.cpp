#include "storage.h"
#include "sqlite3.h"

#include <algorithm>
#include <ctime>
#include <filesystem>

namespace fs = std::filesystem;

namespace guibao {

PetStorage::~PetStorage() {
    close();
}

bool PetStorage::exec_sql(const char* sql) {
    if (!db_) return false;
    char* err = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
    if (err) sqlite3_free(err);
    return rc == SQLITE_OK;
}

bool PetStorage::open(const std::wstring& app_dir) {
    close();
    std::wstring db_path_w = app_dir + L"\\guibao.db";
    std::string db_path_utf8 = wide_to_utf8(db_path_w);

    int rc = sqlite3_open_v2(
        db_path_utf8.c_str(),
        &db_,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
        nullptr);
    if (rc != SQLITE_OK || !db_) {
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }

    sqlite3_busy_timeout(db_, 3000);
    exec_sql("PRAGMA journal_mode = WAL;");
    exec_sql("PRAGMA synchronous = NORMAL;");

    const char* kSchema = R"SQL(
        CREATE TABLE IF NOT EXISTS pet_state (
            id           INTEGER PRIMARY KEY CHECK (id = 1),
            name         TEXT    NOT NULL,
            mood         REAL    NOT NULL,
            hunger       REAL    NOT NULL,
            energy       REAL    NOT NULL,
            affection    REAL    NOT NULL,
            interactions INTEGER NOT NULL,
            last_saved   REAL    NOT NULL
        );
        CREATE TABLE IF NOT EXISTS settings (
            key   TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );
        CREATE TABLE IF NOT EXISTS chat_messages (
            id         INTEGER PRIMARY KEY AUTOINCREMENT,
            role       TEXT    NOT NULL,
            tag        TEXT    NOT NULL DEFAULT '',
            content    TEXT    NOT NULL,
            meta       TEXT    NOT NULL DEFAULT '',
            remember   INTEGER NOT NULL DEFAULT 0,
            created_at INTEGER NOT NULL
        );
        CREATE TABLE IF NOT EXISTS telemetry_totals (
            id             INTEGER PRIMARY KEY CHECK (id = 1),
            total_tokens   INTEGER NOT NULL DEFAULT 0,
            total_requests INTEGER NOT NULL DEFAULT 0,
            last_tps       REAL    NOT NULL DEFAULT 0.0,
            last_ttft_ms   REAL    NOT NULL DEFAULT 0.0
        );
    )SQL";

    if (!exec_sql(kSchema)) {
        close();
        return false;
    }

    // One-time seamless migration from legacy pet_state.json if present
    migrate_legacy_json(app_dir + L"\\pet_state.json");
    return true;
}

void PetStorage::close() {
    if (!db_) return;
    // Checkpoint WAL cleanly back into guibao.db so no lingering -wal/-shm files remain
    sqlite3_wal_checkpoint_v2(db_, nullptr, SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr);
    sqlite3_close(db_);
    db_ = nullptr;
}

void PetStorage::migrate_legacy_json(const std::wstring& legacy_json_path) {
    if (!db_) return;
    std::error_code ec;
    if (!fs::exists(legacy_json_path, ec)) return;

    // Only migrate if pet_state table is still empty
    bool has_row = false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM pet_state;", -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            has_row = (sqlite3_column_int(stmt, 0) > 0);
        }
        sqlite3_finalize(stmt);
    }

    if (!has_row) {
        PetStats legacy = load_pet_stats(legacy_json_path);
        save_stats(legacy);
    }
    fs::remove(legacy_json_path, ec);
}

void PetStorage::set_setting(const char* key, const std::string& val) {
    if (!db_) return;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "INSERT INTO settings(key, value) VALUES(?, ?) "
                      "ON CONFLICT(key) DO UPDATE SET value = excluded.value;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, val.c_str(), static_cast<int>(val.size()), SQLITE_TRANSIENT);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

std::string PetStorage::get_setting(const char* key, const std::string& def_val) {
    if (!db_) return def_val;
    sqlite3_stmt* stmt = nullptr;
    std::string out = def_val;
    if (sqlite3_prepare_v2(db_, "SELECT value FROM settings WHERE key = ?;", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* txt = sqlite3_column_text(stmt, 0);
            if (txt) out = reinterpret_cast<const char*>(txt);
        }
        sqlite3_finalize(stmt);
    }
    return out;
}

PetStats PetStorage::load_stats() {
    PetStats stats;
    double now = static_cast<double>(std::time(nullptr));

    if (!db_) {
        stats.last_saved = now;
        return stats;
    }

    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT name, mood, hunger, energy, affection, interactions, last_saved "
                      "FROM pet_state WHERE id = 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            if (const unsigned char* n = sqlite3_column_text(stmt, 0)) {
                stats.name = reinterpret_cast<const char*>(n);
            }
            stats.mood = sqlite3_column_double(stmt, 1);
            stats.hunger = sqlite3_column_double(stmt, 2);
            stats.energy = sqlite3_column_double(stmt, 3);
            stats.affection = sqlite3_column_double(stmt, 4);
            stats.interactions = sqlite3_column_int(stmt, 5);
            stats.last_saved = sqlite3_column_double(stmt, 6);
        }
        sqlite3_finalize(stmt);
    }

    stats.preferred_model = get_setting("preferred_model", "");
    stats.watcher_enabled = (get_setting("watcher_enabled", "1") == "1");
    try {
        stats.watcher_interval_sec = std::stoi(get_setting("watcher_interval_sec", "90"));
    } catch (...) {
        stats.watcher_interval_sec = 90;
    }
    stats.gravity_enabled = (get_setting("gravity_enabled", "1") == "1");
    stats.clipboard_watch_enabled = (get_setting("clipboard_watch_enabled", "1") == "1");
    stats.clipboard_auto_reply = (get_setting("clipboard_auto_reply", "0") == "1");

    if (stats.last_saved > 0.0 && now > stats.last_saved) {
        double elapsed = std::min(now - stats.last_saved, 6.0 * 3600.0);
        stats.decay(elapsed * 0.25);
    }
    stats.last_saved = now;
    stats.clamp();
    return stats;
}

void PetStorage::save_stats(PetStats& stats) {
    stats.clamp();
    stats.last_saved = static_cast<double>(std::time(nullptr));
    if (!db_) return;

    exec_sql("BEGIN IMMEDIATE;");
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT INTO pet_state(id, name, mood, hunger, energy, affection, interactions, last_saved) "
        "VALUES(1, ?, ?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(id) DO UPDATE SET "
        "name=excluded.name, mood=excluded.mood, hunger=excluded.hunger, energy=excluded.energy, "
        "affection=excluded.affection, interactions=excluded.interactions, last_saved=excluded.last_saved;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, stats.name.c_str(), static_cast<int>(stats.name.size()), SQLITE_TRANSIENT);
        sqlite3_bind_double(stmt, 2, stats.mood);
        sqlite3_bind_double(stmt, 3, stats.hunger);
        sqlite3_bind_double(stmt, 4, stats.energy);
        sqlite3_bind_double(stmt, 5, stats.affection);
        sqlite3_bind_int(stmt, 6, stats.interactions);
        sqlite3_bind_double(stmt, 7, stats.last_saved);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }

    set_setting("preferred_model", stats.preferred_model);
    set_setting("watcher_enabled", stats.watcher_enabled ? "1" : "0");
    set_setting("watcher_interval_sec", std::to_string(stats.watcher_interval_sec));
    set_setting("gravity_enabled", stats.gravity_enabled ? "1" : "0");
    set_setting("clipboard_watch_enabled", stats.clipboard_watch_enabled ? "1" : "0");
    set_setting("clipboard_auto_reply", stats.clipboard_auto_reply ? "1" : "0");
    exec_sql("COMMIT;");
}

void PetStorage::append_chat_message(const StoredChatMessage& msg) {
    if (!db_ || msg.text.empty()) return;
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT INTO chat_messages(role, tag, content, meta, remember, created_at) "
        "VALUES(?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        const char* role = msg.is_user ? "user" : "assistant";
        sqlite3_bind_text(stmt, 1, role, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, msg.tag.c_str(), static_cast<int>(msg.tag.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 3, msg.text.c_str(), static_cast<int>(msg.text.size()), SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 4, msg.meta.c_str(), static_cast<int>(msg.meta.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 5, msg.remember ? 1 : 0);
        sqlite3_bind_int64(stmt, 6, static_cast<sqlite3_int64>(std::time(nullptr)));
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }

    // Keep DB compact (retain latest 400 messages)
    exec_sql("DELETE FROM chat_messages WHERE id NOT IN (SELECT id FROM chat_messages ORDER BY id DESC LIMIT 400);");
}

std::vector<StoredChatMessage> PetStorage::load_recent_chat_messages(int limit) {
    std::vector<StoredChatMessage> out;
    if (!db_) return out;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT role, tag, content, meta, remember FROM ("
        "  SELECT id, role, tag, content, meta, remember FROM chat_messages ORDER BY id DESC LIMIT ?"
        ") ORDER BY id ASC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, std::max(1, limit));
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            StoredChatMessage m;
            const unsigned char* r = sqlite3_column_text(stmt, 0);
            const unsigned char* t = sqlite3_column_text(stmt, 1);
            const unsigned char* c = sqlite3_column_text(stmt, 2);
            const unsigned char* mt = sqlite3_column_text(stmt, 3);
            m.is_user = (r && std::string(reinterpret_cast<const char*>(r)) == "user");
            if (t) m.tag = reinterpret_cast<const char*>(t);
            if (c) m.text = reinterpret_cast<const char*>(c);
            if (mt) m.meta = reinterpret_cast<const char*>(mt);
            m.remember = (sqlite3_column_int(stmt, 4) != 0);
            out.push_back(std::move(m));
        }
        sqlite3_finalize(stmt);
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> PetStorage::load_recent_memory_pairs(int max_pairs) {
    std::vector<std::pair<std::string, std::string>> pairs;
    if (!db_) return pairs;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT role, content FROM ("
        "  SELECT id, role, content FROM chat_messages WHERE remember = 1 ORDER BY id DESC LIMIT ?"
        ") ORDER BY id ASC;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, std::max(2, max_pairs * 2 + 4));
        std::string pending_user;
        bool has_user = false;
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* r = sqlite3_column_text(stmt, 0);
            const unsigned char* c = sqlite3_column_text(stmt, 1);
            if (!r || !c) continue;
            std::string role(reinterpret_cast<const char*>(r));
            std::string content(reinterpret_cast<const char*>(c));
            if (role == "user") {
                pending_user = std::move(content);
                has_user = true;
            } else if (role == "assistant" && has_user) {
                pairs.emplace_back(std::move(pending_user), std::move(content));
                has_user = false;
            }
        }
        sqlite3_finalize(stmt);
    }
    if (static_cast<int>(pairs.size()) > max_pairs) {
        pairs.erase(pairs.begin(), pairs.begin() + static_cast<ptrdiff_t>(pairs.size() - max_pairs));
    }
    return pairs;
}

void PetStorage::clear_chat_messages() {
    exec_sql("DELETE FROM chat_messages;");
}

StoredTelemetry PetStorage::load_telemetry() {
    StoredTelemetry t;
    if (!db_) return t;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT total_tokens, total_requests, last_tps, last_ttft_ms FROM telemetry_totals WHERE id = 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            t.total_tokens = sqlite3_column_int(stmt, 0);
            t.total_requests = sqlite3_column_int(stmt, 1);
            t.last_tps = sqlite3_column_double(stmt, 2);
            t.last_ttft_ms = sqlite3_column_double(stmt, 3);
        }
        sqlite3_finalize(stmt);
    }
    return t;
}

void PetStorage::save_telemetry(const StoredTelemetry& t) {
    if (!db_) return;
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT INTO telemetry_totals(id, total_tokens, total_requests, last_tps, last_ttft_ms) "
        "VALUES(1, ?, ?, ?, ?) "
        "ON CONFLICT(id) DO UPDATE SET "
        "total_tokens=excluded.total_tokens, total_requests=excluded.total_requests, "
        "last_tps=excluded.last_tps, last_ttft_ms=excluded.last_ttft_ms;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, t.total_tokens);
        sqlite3_bind_int(stmt, 2, t.total_requests);
        sqlite3_bind_double(stmt, 3, t.last_tps);
        sqlite3_bind_double(stmt, 4, t.last_ttft_ms);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

}  // namespace guibao
