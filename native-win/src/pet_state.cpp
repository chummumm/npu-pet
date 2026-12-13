#include "pet_state.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <regex>
#include <sstream>

namespace guibao {

static constexpr MoodPalette kPalettes[] = {
    {0xA78BFA, 0x4F46E5, 0x8B5CF6, "毒舌营业中"},  // Smug
    {0x34D399, 0x059669, 0x10B981, "心情不错"},    // Happy
    {0x38BDF8, 0x6366F1, 0x22D3EE, "NPU 狂算中"},  // Thinking
    {0xF472B6, 0xDB2777, 0xEC4899, "嘴硬脸红"},    // Blush
    {0xFB923C, 0xEA580C, 0xF97316, "晕头转向"},    // Dizzy
    {0xF87171, 0xDC2626, 0xEF4444, "有点炸毛"},    // Angry
    {0xFBBF24, 0xD97706, 0xF59E0B, "饿得发昏"},    // Hungry
    {0x818CF8, 0x3730A3, 0x6366F1, "困成一团"},    // Sleepy
};

const MoodPalette& mood_palette(Mood m) {
    int idx = static_cast<int>(m);
    if (idx < 0 || idx >= static_cast<int>(std::size(kPalettes))) idx = 0;
    return kPalettes[idx];
}

void PetStats::clamp() {
    mood = std::clamp(mood, 0.0, 100.0);
    hunger = std::clamp(hunger, 0.0, 100.0);
    energy = std::clamp(energy, 0.0, 100.0);
    affection = std::clamp(affection, 0.0, 100.0);
    watcher_interval_sec = std::clamp(watcher_interval_sec, 20, 600);
}

void PetStats::decay(double elapsed_seconds) {
    double minutes = std::max(0.0, elapsed_seconds / 60.0);
    hunger -= minutes * 0.25;
    energy -= minutes * 0.12;
    if (hunger < 25.0) {
        mood -= minutes * 0.35;
    }
    clamp();
}

Mood PetStats::base_expression() const {
    if (hunger < 22.0) return Mood::Hungry;
    if (energy < 20.0) return Mood::Sleepy;
    if (mood < 30.0) return Mood::Angry;
    if (mood >= 82.0 && affection >= 45.0) return Mood::Happy;
    return Mood::Smug;
}

std::string PetStats::affection_title() const {
    if (affection >= 85.0) return "嘴硬挚友";
    if (affection >= 60.0) return "欢喜冤家";
    if (affection >= 35.0) return "熟络损友";
    return "嫌弃观察期";
}

std::string PetStats::summary_for_prompt() const {
    char buf[256];
    std::snprintf(
        buf, sizeof(buf),
        "当前状态：心情%d/100，饱食度%d/100，精力%d/100，好感度%d/100（关系：%s）。",
        static_cast<int>(mood),
        static_cast<int>(hunger),
        static_cast<int>(energy),
        static_cast<int>(affection),
        affection_title().c_str());
    return buf;
}

static std::string json_escape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

static bool extract_double(const std::string& json, const char* key, double& out) {
    std::string pat = std::string("\"") + key + "\"\\s*:\\s*(-?[0-9]+(?:\\.[0-9]+)?)";
    std::smatch m;
    if (std::regex_search(json, m, std::regex(pat))) {
        try {
            out = std::stod(m[1].str());
            return true;
        } catch (...) {}
    }
    return false;
}

static bool extract_bool(const std::string& json, const char* key, bool& out) {
    std::string pat = std::string("\"") + key + "\"\\s*:\\s*(true|false)";
    std::smatch m;
    if (std::regex_search(json, m, std::regex(pat))) {
        out = (m[1].str() == "true");
        return true;
    }
    return false;
}

static bool extract_string(const std::string& json, const char* key, std::string& out) {
    std::string pat = std::string("\"") + key + "\"\\s*:\\s*\"((?:[^\"\\\\]|\\\\.)*)\"";
    std::smatch m;
    if (std::regex_search(json, m, std::regex(pat))) {
        std::string raw = m[1].str();
        std::string unesc;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size()) {
                ++i;
                if (raw[i] == 'n') unesc.push_back('\n');
                else if (raw[i] == 'r') unesc.push_back('\r');
                else if (raw[i] == 't') unesc.push_back('\t');
                else unesc.push_back(raw[i]);
            } else {
                unesc.push_back(raw[i]);
            }
        }
        out = unesc;
        return true;
    }
    return false;
}

PetStats load_pet_stats(const std::wstring& state_file) {
    PetStats stats;
    double now = static_cast<double>(std::time(nullptr));

    std::ifstream ifs(state_file.c_str(), std::ios::binary);
    if (ifs.is_open()) {
        std::ostringstream ss;
        ss << ifs.rdbuf();
        std::string content = ss.str();

        double d = 0.0;
        extract_string(content, "name", stats.name);
        if (extract_double(content, "mood", d)) stats.mood = d;
        if (extract_double(content, "hunger", d)) stats.hunger = d;
        if (extract_double(content, "energy", d)) stats.energy = d;
        if (extract_double(content, "affection", d)) stats.affection = d;
        if (extract_double(content, "interactions", d)) stats.interactions = static_cast<int>(d);
        if (extract_double(content, "last_saved", d)) stats.last_saved = d;

        extract_string(content, "preferred_model", stats.preferred_model);
        extract_bool(content, "watcher_enabled", stats.watcher_enabled);
        if (extract_double(content, "watcher_interval_sec", d)) stats.watcher_interval_sec = static_cast<int>(d);
        extract_bool(content, "gravity_enabled", stats.gravity_enabled);
        extract_bool(content, "clipboard_watch_enabled", stats.clipboard_watch_enabled);
        extract_bool(content, "clipboard_auto_reply", stats.clipboard_auto_reply);

        if (stats.last_saved > 0.0 && now > stats.last_saved) {
            double elapsed = std::min(now - stats.last_saved, 6.0 * 3600.0);
            stats.decay(elapsed * 0.25);
        }
    }

    stats.last_saved = now;
    stats.clamp();
    return stats;
}

void save_pet_stats(PetStats& stats, const std::wstring& state_file) {
    stats.clamp();
    stats.last_saved = static_cast<double>(std::time(nullptr));

    std::ostringstream out;
    out << "{\n"
        << "  \"name\": \"" << json_escape(stats.name) << "\",\n"
        << "  \"mood\": " << stats.mood << ",\n"
        << "  \"hunger\": " << stats.hunger << ",\n"
        << "  \"energy\": " << stats.energy << ",\n"
        << "  \"affection\": " << stats.affection << ",\n"
        << "  \"interactions\": " << stats.interactions << ",\n"
        << "  \"last_saved\": " << static_cast<long long>(stats.last_saved) << ",\n"
        << "  \"preferred_model\": \"" << json_escape(stats.preferred_model) << "\",\n"
        << "  \"watcher_enabled\": " << (stats.watcher_enabled ? "true" : "false") << ",\n"
        << "  \"watcher_interval_sec\": " << stats.watcher_interval_sec << ",\n"
        << "  \"gravity_enabled\": " << (stats.gravity_enabled ? "true" : "false") << ",\n"
        << "  \"clipboard_watch_enabled\": " << (stats.clipboard_watch_enabled ? "true" : "false") << ",\n"
        << "  \"clipboard_auto_reply\": " << (stats.clipboard_auto_reply ? "true" : "false") << "\n"
        << "}\n";

    std::ofstream ofs(state_file.c_str(), std::ios::binary | std::ios::trunc);
    if (ofs.is_open()) {
        std::string text = out.str();
        ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
}

}  // namespace guibao
