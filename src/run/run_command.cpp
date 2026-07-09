#include "run/run_command.h"
#include "run/osc_receiver.h"
#include "run/state_machine.h"
#include "run/renderer.h"
#include "common/config_loader.h"
#include "common/hash.h"
#include "common/logger.h"
#include <SDL3/SDL.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

int run_run(const RunArgs& args) {
    // 1. Load configs
    std::string config_path = args.asset_dir + "/config.json";
    ConfigData cfg = load_config_json(config_path);

    std::string mapping_path = args.asset_dir + "/mapping_config.json";
    MappingOverride mapping = load_mapping_json(mapping_path);

    // 2. Hash collision check (per-group: state hashes only need to be
    //    unique within their own group. Cross-group collisions are fine
    //    because the state machine lookup is always group-scoped.)
    std::unordered_set<uint32_t> group_hashes;
    for (const auto& [name, gc] : cfg.groups) {
        uint32_t h = fnv1a_32(name.c_str());
        if (!group_hashes.insert(h).second) {
            LOG_ERROR("FATAL: Hash collision for group '%s' (0x%08X)", name.c_str(), h);
            std::abort();
        }
        std::unordered_set<uint32_t> state_hashes;
        for (const auto& [sname, sc] : gc.states) {
            uint32_t sh = fnv1a_32(sname.c_str());
            if (!state_hashes.insert(sh).second) {
                LOG_ERROR("FATAL: Hash collision for state '%s' in group '%s' (0x%08X)",
                          sname.c_str(), name.c_str(), sh);
                std::abort();
            }
        }
    }

    // 3. Build hash maps
    std::unordered_map<std::string, uint32_t> group_hash_map;
    std::unordered_map<std::string, uint32_t> state_hash_map;
    for (const auto& [name, gc] : cfg.groups) {
        group_hash_map[name] = fnv1a_32(name.c_str());
        for (const auto& [sname, sc] : gc.states) {
            state_hash_map[sname] = fnv1a_32(sname.c_str());
        }
    }

    // 4. Split _l/_r groups (eyes->eyes_l+eyes_r, brows->brows_l+brows_r)
    // This modifies cfg in-place: replaces "eyes"/"brows" with _l and _r variants
    {
        std::vector<std::string> groups_to_split;
        for (const auto& [name, gc] : cfg.groups) {
            if (gc.type == "dynamic" && (name == "eyes" || name == "brows")) {
                groups_to_split.push_back(name);
            }
        }
        for (const auto& gname : groups_to_split) {
            auto& gc = cfg.groups[gname];
            GroupConfig gc_l, gc_r;
            gc_l.type = "dynamic";
            gc_r.type = "dynamic";
            for (const auto& [sname, sc] : gc.states) {
                if (sname.size() >= 2 && sname[sname.size()-2] == '_') {
                    char side = sname.back();
                    std::string base = sname.substr(0, sname.size()-2);
                    if (side == 'l') gc_l.states[base] = sc;
                    else if (side == 'r') gc_r.states[base] = sc;
                }
            }
            cfg.groups[gname + "_l"] = std::move(gc_l);
            cfg.groups[gname + "_r"] = std::move(gc_r);
            cfg.groups.erase(gname);

            // Update render_order -- build new vector to avoid dangling pointers on insert
            std::vector<RenderOrderEntry> new_order;
            for (const auto& roe : cfg.render_order) {
                if (roe.group == gname) {
                    new_order.push_back({gname + "_l", "dynamic"});
                    new_order.push_back({gname + "_r", "dynamic"});
                } else {
                    new_order.push_back(roe);
                }
            }
            cfg.render_order = std::move(new_order);

            // Update hash maps
            group_hash_map[gname + "_l"] = fnv1a_32((gname + "_l").c_str());
            group_hash_map[gname + "_r"] = fnv1a_32((gname + "_r").c_str());
            // Check collisions again
            if (!group_hashes.insert(group_hash_map[gname + "_l"]).second) std::abort();
            if (!group_hashes.insert(group_hash_map[gname + "_r"]).second) std::abort();
        }

        // Register base state names (e.g. "normal", "angry") into
        // state_hash_map so load_textures can look them up for split groups.
        for (const auto& gname : groups_to_split) {
            for (const auto& [base, _] : cfg.groups[gname + "_l"].states)
                state_hash_map[base] = fnv1a_32(base.c_str());
            for (const auto& [base, _] : cfg.groups[gname + "_r"].states)
                state_hash_map[base] = fnv1a_32(base.c_str());
        }
    }

    // 5. Build blend hash table
    build_blend_hash_table(mapping.custom_params);

    // 6. Init OSC socket BEFORE renderer. If port is occupied, fail fast
    //    without leaking SDL textures/renderer/window.
    int sockfd = init_tracking(args.port, args.vts_ip);
    if (sockfd < 0) return 1;

    // 7. Init renderer + load textures
    auto ctx = init_renderer(cfg.canvas.width, cfg.canvas.height);
    auto state_entries = load_textures(ctx.renderer, cfg, args.asset_dir, state_hash_map);
    auto render_items  = build_render_items(cfg, group_hash_map, state_hash_map);

    // 8. Init debounce
    std::vector<DebounceState> debounce_states;
    init_debounce_states(debounce_states, render_items.size());

    // 9. Set debounce / EMA from mapping
    int debounce_default = mapping.global_debounce_ms.value_or(60);
    g_ema_alpha = mapping.ema_alpha.value_or(0.3f);

    // 10. Main loop
    bool running = true;
    int frame_count = 0;
    while (running) {
        uint64_t now_ms = SDL_GetTicks();

        drain_udp(sockfd, now_ms);

        // Force symmetry — must apply to g_raw_blendshapes BEFORE EMA.
        // If applied to g_blendshapes after EMA, the filter's history and
        // the overridden values would mix, causing data oscillation.
        if (mapping.eyes.force_symmetry.value_or(false)) {
            std::string src = mapping.eyes.symmetry_source.value_or("left");
            if (src == "left") {
                g_raw_blendshapes[IDX_eyeBlinkRight]     = g_raw_blendshapes[IDX_eyeBlinkLeft];
                g_raw_blendshapes[IDX_eyeLookDownRight]  = g_raw_blendshapes[IDX_eyeLookDownLeft];
                g_raw_blendshapes[IDX_eyeLookUpRight]    = g_raw_blendshapes[IDX_eyeLookUpLeft];
                g_raw_blendshapes[IDX_eyeLookInRight]    = g_raw_blendshapes[IDX_eyeLookInLeft];
                g_raw_blendshapes[IDX_eyeLookOutRight]   = g_raw_blendshapes[IDX_eyeLookOutLeft];
                g_raw_blendshapes[IDX_eyeSquintRight]    = g_raw_blendshapes[IDX_eyeSquintLeft];
                g_raw_blendshapes[IDX_eyeWideRight]      = g_raw_blendshapes[IDX_eyeWideLeft];
            } else {
                g_raw_blendshapes[IDX_eyeBlinkLeft]      = g_raw_blendshapes[IDX_eyeBlinkRight];
                g_raw_blendshapes[IDX_eyeLookDownLeft]   = g_raw_blendshapes[IDX_eyeLookDownRight];
                g_raw_blendshapes[IDX_eyeLookUpLeft]     = g_raw_blendshapes[IDX_eyeLookUpRight];
                g_raw_blendshapes[IDX_eyeLookInLeft]     = g_raw_blendshapes[IDX_eyeLookInRight];
                g_raw_blendshapes[IDX_eyeLookOutLeft]    = g_raw_blendshapes[IDX_eyeLookOutRight];
                g_raw_blendshapes[IDX_eyeSquintLeft]     = g_raw_blendshapes[IDX_eyeSquintRight];
                g_raw_blendshapes[IDX_eyeWideLeft]       = g_raw_blendshapes[IDX_eyeWideRight];
            }
        }
        if (mapping.brows.force_symmetry.value_or(false)) {
            std::string src = mapping.brows.symmetry_source.value_or("left");
            if (src == "left") {
                g_raw_blendshapes[IDX_browDownRight]     = g_raw_blendshapes[IDX_browDownLeft];
                g_raw_blendshapes[IDX_browOuterUpRight]  = g_raw_blendshapes[IDX_browOuterUpLeft];
            } else {
                g_raw_blendshapes[IDX_browDownLeft]      = g_raw_blendshapes[IDX_browDownRight];
                g_raw_blendshapes[IDX_browOuterUpLeft]   = g_raw_blendshapes[IDX_browOuterUpRight];
            }
        }
        if (mapping.mouth.force_symmetry.value_or(false)) {
            std::string src = mapping.mouth.symmetry_source.value_or("left");
            if (src == "left") {
                g_raw_blendshapes[IDX_mouthSmileRight]    = g_raw_blendshapes[IDX_mouthSmileLeft];
                g_raw_blendshapes[IDX_mouthFrownRight]    = g_raw_blendshapes[IDX_mouthFrownLeft];
                g_raw_blendshapes[IDX_mouthStretchRight]  = g_raw_blendshapes[IDX_mouthStretchLeft];
                g_raw_blendshapes[IDX_mouthDimpleRight]   = g_raw_blendshapes[IDX_mouthDimpleLeft];
                g_raw_blendshapes[IDX_mouthPressRight]    = g_raw_blendshapes[IDX_mouthPressLeft];
                g_raw_blendshapes[IDX_mouthLowerDownRight]= g_raw_blendshapes[IDX_mouthLowerDownLeft];
                g_raw_blendshapes[IDX_mouthUpperUpRight]  = g_raw_blendshapes[IDX_mouthUpperUpLeft];
            } else {
                g_raw_blendshapes[IDX_mouthSmileLeft]     = g_raw_blendshapes[IDX_mouthSmileRight];
                g_raw_blendshapes[IDX_mouthFrownLeft]     = g_raw_blendshapes[IDX_mouthFrownRight];
                g_raw_blendshapes[IDX_mouthStretchLeft]   = g_raw_blendshapes[IDX_mouthStretchRight];
                g_raw_blendshapes[IDX_mouthDimpleLeft]    = g_raw_blendshapes[IDX_mouthDimpleRight];
                g_raw_blendshapes[IDX_mouthPressLeft]     = g_raw_blendshapes[IDX_mouthPressRight];
                g_raw_blendshapes[IDX_mouthLowerDownLeft] = g_raw_blendshapes[IDX_mouthLowerDownRight];
                g_raw_blendshapes[IDX_mouthUpperUpLeft]   = g_raw_blendshapes[IDX_mouthUpperUpRight];
            }
        }

        apply_ema_filter();

        // ── Periodic blendshape debug dump ──
        ++frame_count;
        if (frame_count % 120 == 0) {
            // Print non-zero filtered blendshapes
            char buf[2048];
            int pos = 0;
            pos += snprintf(buf + pos, sizeof(buf) - pos, "[BLEND] filtered (frame=%d):", frame_count);
            for (int i = 0; i < 52 && pos < 1900; ++i) {
                if (g_blendshapes[i] > 0.01f) {
                    pos += snprintf(buf + pos, sizeof(buf) - pos, " %s=%.3f", ARKIT_NAMES[i], g_blendshapes[i]);
                }
            }
            if (pos > 0) LOG_INFO("%s", buf);

            // Also print non-zero raw values
            pos = snprintf(buf, sizeof(buf), "[BLEND] raw:");
            for (int i = 0; i < 52 && pos < 1900; ++i) {
                if (g_raw_blendshapes[i] > 0.01f) {
                    pos += snprintf(buf + pos, sizeof(buf) - pos, " %s=%.3f", ARKIT_NAMES[i], g_raw_blendshapes[i]);
                }
            }
            if (pos > 0) LOG_INFO("%s", buf);
        }

        // State machine
        for (size_t i = 0; i < render_items.size(); ++i) {
            if (render_items[i].type == 0) continue; // static, no evaluation

            uint32_t target = 0;
            uint32_t gid = render_items[i].group_id_hash;
            // Match group by hash -- dispatch to correct evaluator
            switch (gid) {
                case fnv1a_32("eyes_l", 6):  target = evaluate_eyes_l(g_blendshapes, mapping.eyes.thresholds);  break;
                case fnv1a_32("eyes_r", 6):  target = evaluate_eyes_r(g_blendshapes, mapping.eyes.thresholds);  break;
                case fnv1a_32("brows_l", 7): target = evaluate_brows_l(g_blendshapes, mapping.brows.thresholds); break;
                case fnv1a_32("brows_r", 7): target = evaluate_brows_r(g_blendshapes, mapping.brows.thresholds); break;
                case fnv1a_32("mouth", 5):
                    target = evaluate_mouth(g_blendshapes, mapping.mouth.thresholds);
                    break;
                case fnv1a_32("face", 4):    target = evaluate_face(g_blendshapes, mapping.face.thresholds);    break;
                default: continue;
            }

            auto& db = debounce_states[i];
            if (target != db.target_hash) {
                db.target_hash = target;
                db.last_change_ms = now_ms;
            }
            int db_ms = debounce_default;
            switch (gid) {
                case fnv1a_32("eyes_l", 6): case fnv1a_32("eyes_r", 6):
                    db_ms = mapping.eyes.debounce_ms.value_or(20);
                    break;
                case fnv1a_32("brows_l", 7): case fnv1a_32("brows_r", 7):
                    db_ms = mapping.brows.debounce_ms.value_or(debounce_default);
                    break;
                case fnv1a_32("mouth", 5):
                    // Mouth debounce 0 — speech causes rapid jawOpen changes
                    // that would keep resetting a non-zero timer, freezing the mouth.
                    db_ms = mapping.mouth.debounce_ms.value_or(0);
                    break;
                case fnv1a_32("face", 4):
                    db_ms = mapping.face.debounce_ms.value_or(debounce_default);
                    break;
            }
            // First frame: current_hash is 0, accept target immediately.
            // Otherwise wait for debounce timer to expire.
            if (db.current_hash != db.target_hash &&
                (db.current_hash == 0 ||
                 (now_ms - db.last_change_ms) > static_cast<uint64_t>(db_ms))) {
                db.current_hash = db.target_hash;
            }
        }

        // Render
        SDL_SetRenderDrawColor(ctx.renderer, 0, 0, 0, 0);
        SDL_RenderClear(ctx.renderer);

        for (size_t i = 0; i < render_items.size(); ++i) {
            const auto& ri = render_items[i];
            const StateEntry* found = nullptr;

            if (ri.type == 0) {
                // Static: just render the only state
                if (ri.state_count > 0) found = &state_entries[ri.state_offset];
            } else {
                uint32_t target_hash = debounce_states[i].current_hash;
                // Linear scan
                for (uint32_t j = 0; j < ri.state_count; ++j) {
                    if (state_entries[ri.state_offset + j].state_name_hash == target_hash) {
                        found = &state_entries[ri.state_offset + j];
                        break;
                    }
                }
                if (!found && ri.fallback_state_hash != UINT32_MAX) {
                    for (uint32_t j = 0; j < ri.state_count; ++j) {
                        if (state_entries[ri.state_offset + j].state_name_hash == ri.fallback_state_hash) {
                            found = &state_entries[ri.state_offset + j];
                            break;
                        }
                    }
                }
            }

            if (found && found->texture) {
                SDL_RenderTextureRotated(ctx.renderer, found->texture,
                    nullptr, &found->dst, 0.0, nullptr, found->flip);
            }
        }

        SDL_RenderPresent(ctx.renderer);

        // Events
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = false;
        }
    }

    // Cleanup
    if (sockfd >= 0) close(sockfd);
    for (auto& se : state_entries) {
        if (se.texture) SDL_DestroyTexture(se.texture);
    }
    shutdown_renderer(ctx);
    return 0;
}
