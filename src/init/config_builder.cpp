#include "init/config_builder.h"
#include "init/asset_processor.h"
#include "common/hash.h"
#include "common/logger.h"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>
#include <unordered_set>

// Known group keywords
static const std::unordered_set<std::string> DYNAMIC_GROUPS = {
    "eyes", "brows", "mouth", "face"
};

// Expected states per group
static const std::unordered_map<std::string, std::vector<std::string>> EXPECTED_STATES = {
    {"eyes",  {"normal", "closed", "half", "smile", "down", "surprised"}},
    {"brows", {"normal", "surprised", "sad", "angry"}},
    {"mouth", {"closed", "half", "open", "o", "e", "u", "i", "a", "curl", "smirk", "sad", "normal", "smile"}},
    {"face",  {"half", "open", "puff", "smile", "normal"}},
};

// Fallback chains: state -> fallback
static const std::unordered_map<std::string,
    std::unordered_map<std::string, std::string>> FALLBACKS = {
    {"eyes", {
        {"smile", "closed"}, {"half", "normal"}, {"closed", "normal"},
        {"down", "normal"}, {"surprised", "normal"}
    }},
    {"mouth", {
        {"a", "open"}, {"o", "open"},
        {"i", "half"}, {"e", "half"}, {"u", "half"},
        {"half", "open"}, {"open", "normal"},
        {"curl", "sad"}, {"smirk", "smile"},
        {"smile", "normal"}, {"sad", "normal"}
    }},
    {"brows", {
        {"angry", "normal"}, {"surprised", "normal"}, {"sad", "normal"}
    }},
    {"face", {
        {"puff", "normal"}, {"open", "normal"}, {"half", "normal"}, {"smile", "normal"}
    }},
};

static std::string classify_group(const std::string& name_lower) {
    for (const auto& g : DYNAMIC_GROUPS) {
        if (name_lower.find(g) != std::string::npos) return g;
    }
    return "";
}

static std::string extract_state(const std::string& name_lower, const std::string& group) {
    // name like "eyes_smile_l" or "mouth_open"
    std::string rest = name_lower;
    // Remove group prefix
    size_t pos = rest.find(group);
    if (pos != std::string::npos) rest = rest.substr(pos + group.length());
    // Remove leading underscore
    if (!rest.empty() && rest[0] == '_') rest = rest.substr(1);
    // Remove side suffix
    if (rest.size() >= 2 && rest[rest.size()-2] == '_') {
        char side = rest.back();
        if (side == 'l' || side == 'r') rest = rest.substr(0, rest.size() - 2);
    }
    return rest;
}

static std::string extract_side(const std::string& name_lower) {
    if (name_lower.size() >= 2 && name_lower[name_lower.size()-2] == '_') {
        char c = name_lower.back();
        if (c == 'l' || c == 'r') return std::string(1, c);
    }
    return "";
}

BuildResult build_and_export(const RawLayerTree& tree, float scale, const std::string& output_dir) {
    ConfigData cfg;
    cfg.canvas.width    = static_cast<int>(tree.canvas_width * scale);
    cfg.canvas.height   = static_cast<int>(tree.canvas_height * scale);
    cfg.canvas.center_x = cfg.canvas.width / 2;

    std::set<std::string> seen_groups;
    // Reverse iterate PSD layers (rbegin/rend == bottom-to-top) so that
    // first-encounter of each group/static-layer records its bottom-most
    // position.  This gives render_order in bottom-to-top order, which is
    // correct for painter's algorithm — no reversal needed.

    struct StateEntry {
        std::string group;
        std::string state;
        std::string side;
        CropResult cropped;
    };
    std::vector<StateEntry> entries;

    for (auto it = tree.layers.rbegin(); it != tree.layers.rend(); ++it) {
        const auto& layer = *it;
        std::string name_lower = layer.name;
        std::transform(name_lower.begin(), name_lower.end(), name_lower.begin(), ::tolower);
        name_lower.erase(std::remove_if(name_lower.begin(), name_lower.end(), ::isspace), name_lower.end());

        std::string group = classify_group(name_lower);
        if (!layer.visible && group.empty()) continue;
        CropResult cropped = crop_aabb(layer.rgba.data(), layer.width, layer.height);
        // Make coordinates canvas-absolute by adding the layer's position
        cropped.offset_x += layer.pos_x;
        cropped.offset_y += layer.pos_y;

        if (group.empty()) {
            // Static layer
            if (seen_groups.insert(layer.name).second) {
                cfg.render_order.push_back({layer.name, "static"});
            }
            cropped = scale_layer(cropped, scale);
            StateConfig sc;
            sc.texture = layer.name + ".png";
            sc.x = cropped.offset_x;
            sc.y = cropped.offset_y;
            sc.w = cropped.w;
            sc.h = cropped.h;
            sc.mirror = false;
            cfg.groups[layer.name] = {"static", {{"", std::move(sc)}}};

            // Export static layer PNG
            std::string filepath = output_dir + "/" + layer.name + ".png";
            export_png(filepath, cropped.rgba.data(), cropped.w, cropped.h);
        } else {
            // Dynamic group
            std::string state = extract_state(name_lower, group);
            std::string side  = extract_side(name_lower);

            if (seen_groups.insert(group).second) {
                cfg.render_order.push_back({group, "dynamic"});
            }

            // Center split for eyes/brows without _l/_r
            // Use UNSCALED canvas center — layer data is at original resolution.
            // scale_layer() is applied to the split results below.
            int unscaled_center_x = tree.canvas_width / 2;
            std::vector<StateEntry> out_entries;
            if ((group == "eyes" || group == "brows") && side.empty()) {
                auto split = center_split(layer.rgba.data(), layer.width, layer.height,
                                          layer.pos_x, unscaled_center_x);
                // left (offsets from center_split are relative to layer origin;
                // add pos_x/pos_y BEFORE scale so they get scaled too)
                split.left.offset_x += layer.pos_x;
                split.left.offset_y += layer.pos_y;
                StateEntry se_l;
                se_l.group = group; se_l.state = state; se_l.side = "l";
                se_l.cropped = scale_layer(split.left, scale);
                out_entries.push_back(std::move(se_l));
                // right
                split.right.offset_x += layer.pos_x;
                split.right.offset_y += layer.pos_y;
                StateEntry se_r;
                se_r.group = group; se_r.state = state; se_r.side = "r";
                se_r.cropped = scale_layer(split.right, scale);
                out_entries.push_back(std::move(se_r));
            }
            // Mirror derivation for smirk/curl without _l/_r.
            // Only one PNG is exported — both _r (mirror:false) and _l
            // (mirror:true, symmetric offset) reference the same texture.
            else if ((state == "smirk" || state == "curl") && side.empty()) {
                if (cfg.groups[group].type.empty()) {
                    cfg.groups[group].type = "dynamic";
                }
                CropResult cropped_scaled = scale_layer(cropped, scale);
                std::string tex_name = group + "_" + state + ".png";

                // Export single PNG
                std::string filepath = output_dir + "/" + tex_name;
                export_png(filepath, cropped_scaled.rgba.data(), cropped_scaled.w, cropped_scaled.h);

                // _r: default side, no mirror
                StateConfig sc_r;
                sc_r.texture = tex_name;
                sc_r.x = cropped_scaled.offset_x;
                sc_r.y = cropped_scaled.offset_y;
                sc_r.w = cropped_scaled.w;
                sc_r.h = cropped_scaled.h;
                sc_r.mirror = false;
                cfg.groups[group].states[state + "_r"] = std::move(sc_r);

                // _l: mirrored side, same texture, symmetric offset
                StateConfig sc_l;
                sc_l.texture = tex_name;
                sc_l.x = derive_mirror_offset_x(cfg.canvas.center_x,
                    cropped_scaled.offset_x, cropped_scaled.w);
                sc_l.y = cropped_scaled.offset_y;
                sc_l.w = cropped_scaled.w;
                sc_l.h = cropped_scaled.h;
                sc_l.mirror = true;
                cfg.groups[group].states[state + "_l"] = std::move(sc_l);
            } else {
                StateEntry se;
                se.group = group; se.state = state; se.side = side;
                se.cropped = scale_layer(cropped, scale);
                out_entries.push_back(std::move(se));
            }

            for (auto& se : out_entries) {
                std::string full_state = se.state + (se.side.empty() ? "" : "_" + se.side);
                if (cfg.groups[group].type.empty()) {
                    cfg.groups[group].type = "dynamic";
                }
                StateConfig sc;
                sc.texture = group + "_" + full_state + ".png";
                sc.x = se.cropped.offset_x;
                sc.y = se.cropped.offset_y;
                sc.w = se.cropped.w;
                sc.h = se.cropped.h;
                sc.mirror = (se.side == "l" && (state == "smirk" || state == "curl"));
                cfg.groups[group].states[full_state] = std::move(sc);

                // Export dynamic layer PNG
                std::string filepath = output_dir + "/" + group + "_" + full_state + ".png";
                export_png(filepath, se.cropped.rgba.data(), se.cropped.w, se.cropped.h);
            }
        }
    }

    // Apply fallback chains
    for (const auto& [group, expected] : EXPECTED_STATES) {
        if (cfg.groups.find(group) == cfg.groups.end()) continue;
        auto& states = cfg.groups[group].states;

        for (const auto& state : expected) {
            // Build variant list with _l/_r suffixes where applicable:
            // - eyes/brows: always have _l/_r variants
            // - mouth smirk/curl: have _l/_r variants (asymmetric expressions)
            // - everything else: bare state name
            std::vector<std::string> variants;
            if (group == "eyes" || group == "brows") {
                variants = {state + "_l", state + "_r"};
            } else if ((state == "smirk" || state == "curl") && group == "mouth") {
                variants = {state + "_l", state + "_r"};
            } else {
                variants = {state};
            }

            for (const auto& var : variants) {
                if (states.find(var) != states.end()) continue;
                LOG_WARN("Missing expected %s shape: '%s'. Will fallback.", group.c_str(), var.c_str());

                // Try mirroring from other side first
                std::string other_side;
                if (var.size() >= 2 && var[var.size()-2] == '_') {
                    char side = var.back();
                    other_side = var.substr(0, var.size()-1) + (side == 'l' ? 'r' : 'l');
                }
                if (!other_side.empty() && states.find(other_side) != states.end()) {
                    StateConfig mirrored = states[other_side];
                    mirrored.mirror = !mirrored.mirror;
                    mirrored.x = derive_mirror_offset_x(cfg.canvas.center_x, mirrored.x, mirrored.w);
                    states[var] = std::move(mirrored);
                    continue;
                }

                // Follow fallback chain
                std::string current_state = state;
                bool resolved = false;

                while (true) {
                    auto fit = FALLBACKS.find(group);
                    if (fit == FALLBACKS.end()) break;

                    auto sit = fit->second.find(current_state);
                    if (sit == fit->second.end()) break;

                    std::string fallback_base = sit->second;
                    std::string fallback_var = fallback_base;
                    if (group == "eyes" || group == "brows") {
                        fallback_var += "_" + std::string(1, var.back());
                    }

                    if (states.find(fallback_var) != states.end()) {
                        states[var] = states[fallback_var];
                        resolved = true;
                        LOG_INFO("  -> Resolved '%s' by falling back to '%s'", var.c_str(), fallback_var.c_str());
                        break;
                    }

                    current_state = fallback_base;
                }

                if (!resolved) {
                    LOG_WARN("  -> No fallback available for '%s' - will render empty.", var.c_str());
                }
            }
        }
    }
    return {cfg};
}
