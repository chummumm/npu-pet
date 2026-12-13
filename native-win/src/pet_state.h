#pragma once

#include "common.h"
#include <string>

namespace guibao {

enum class Mood {
    Smug = 0,
    Happy,
    Thinking,
    Blush,
    Dizzy,
    Angry,
    Hungry,
    Sleepy,
};

struct MoodPalette {
    uint32_t core_hex;
    uint32_t edge_hex;
    uint32_t glow_hex;
    const char* label;
};

const MoodPalette& mood_palette(Mood m);

struct PetStats {
    std::string name = "硅宝";
    double mood = 78.0;
    double hunger = 82.0;
    double energy = 88.0;
    double affection = 25.0;
    int interactions = 0;
    double last_saved = 0.0;

    // Persisted user preferences
    std::string preferred_model;       // e.g., "Qwen3-8B-int4-cw-ov"
    bool watcher_enabled = true;
    int watcher_interval_sec = 90;
    bool gravity_enabled = true;
    bool clipboard_watch_enabled = true;
    bool clipboard_auto_reply = false; // false = smart interactive bubble pills; true = autonomous NPU reply

    void clamp();
    void decay(double elapsed_seconds);
    Mood base_expression() const;
    std::string affection_title() const;
    std::string summary_for_prompt() const;
};

PetStats load_pet_stats(const std::wstring& state_file);
void save_pet_stats(PetStats& stats, const std::wstring& state_file);

}  // namespace guibao
