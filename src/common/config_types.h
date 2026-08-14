#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>
#include <optional>

struct CanvasConfig {
    int width = 0;
    int height = 0;
    int center_x = 0;
};

struct StateConfig {
    std::string texture;
    int x = 0, y = 0, w = 0, h = 0;
    bool mirror = false;
};

struct GroupConfig {
    std::string type;  // "static" or "dynamic"
    // For static groups: single state stored under key ""
    // For dynamic groups: keyed by state name like "normal_l", "smirk_r"
    std::unordered_map<std::string, StateConfig> states;
};

struct RenderOrderEntry {
    std::string group;
    std::string type;  // "static" or "dynamic"
};

struct ConfigData {
    CanvasConfig canvas;
    std::vector<RenderOrderEntry> render_order;
    std::unordered_map<std::string, GroupConfig> groups;
};

// --- Mapping Override (all optional) ---
struct ParamThresholds {
    std::unordered_map<std::string, float> values; // param_name -> threshold
};

struct GroupMappingOverride {
    std::optional<int> debounce_ms;
    std::optional<bool> force_symmetry;
    std::optional<std::string> symmetry_source;  // "left" or "right"
    std::unordered_map<std::string, ParamThresholds> thresholds; // state_name -> params
};

struct CustomParamMapping {
    std::string osc_address;
    uint8_t index;  // 52..127
};

struct MappingOverride {
    std::optional<int> global_debounce_ms;
    std::optional<float> ema_alpha;
    GroupMappingOverride eyes;
    GroupMappingOverride brows;
    GroupMappingOverride mouth;
    GroupMappingOverride face;
    std::vector<CustomParamMapping> custom_params;
};

// --- CLI Args ---
struct InitArgs {
    std::string psd_path;
    std::string output_dir;
    float scale = 1.0f;
};

struct RunArgs {
    std::string asset_dir;
    int port = 21413;
    std::string vts_ip;   // empty = OSC mode, non-empty = VTS mode
};
