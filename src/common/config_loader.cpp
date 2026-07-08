#include "common/config_loader.h"
#include "common/logger.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <cstdlib>

using json = nlohmann::json;

ConfigData load_config_json(const std::string& path) {
    std::ifstream f(path);
    if (!f.is_open()) {
        LOG_ERROR("Cannot open config file: %s", path.c_str());
        std::exit(1);
    }
    json j;
    try {
        f >> j;
    } catch (const std::exception& e) {
        LOG_ERROR("Failed to parse config.json: %s", e.what());
        std::exit(1);
    }

    ConfigData cfg;

    // canvas
    if (!j.contains("canvas") || !j["canvas"].contains("width")
        || !j["canvas"].contains("height") || !j["canvas"].contains("center_x")) {
        LOG_ERROR("config.json missing canvas.width/height/center_x");
        std::exit(1);
    }
    cfg.canvas.width    = j["canvas"]["width"].get<int>();
    cfg.canvas.height   = j["canvas"]["height"].get<int>();
    cfg.canvas.center_x = j["canvas"]["center_x"].get<int>();

    // render_order
    if (!j.contains("render_order")) {
        LOG_ERROR("config.json missing render_order");
        std::exit(1);
    }
    for (const auto& entry : j["render_order"]) {
        if (!entry.contains("group") || !entry.contains("type")) {
            LOG_ERROR("config.json render_order entry missing group or type");
            std::exit(1);
        }
        RenderOrderEntry roe;
        roe.group = entry["group"].get<std::string>();
        roe.type  = entry["type"].get<std::string>();
        cfg.render_order.push_back(std::move(roe));
    }

    // groups
    if (!j.contains("groups")) {
        LOG_ERROR("config.json missing groups");
        std::exit(1);
    }
    for (const auto& [name, g] : j["groups"].items()) {
        if (!g.contains("type")) {
            LOG_ERROR("config.json group '%s' missing type", name.c_str());
            std::exit(1);
        }
        GroupConfig gc;
        gc.type = g["type"].get<std::string>();

        if (gc.type == "static") {
            if (!g.contains("texture") || !g.contains("x") || !g.contains("y")
                || !g.contains("w") || !g.contains("h")) {
                LOG_ERROR("config.json group '%s' missing texture/x/y/w/h", name.c_str());
                std::exit(1);
            }
            StateConfig sc;
            sc.texture = g["texture"].get<std::string>();
            sc.x = g["x"].get<int>();
            sc.y = g["y"].get<int>();
            sc.w = g["w"].get<int>();
            sc.h = g["h"].get<int>();
            sc.mirror = g.value("mirror", false);
            gc.states[""] = std::move(sc);
        } else {
            if (!g.contains("states")) {
                LOG_ERROR("config.json group '%s' missing states", name.c_str());
                std::exit(1);
            }
            for (const auto& [state_name, s] : g["states"].items()) {
                if (!s.contains("texture") || !s.contains("x") || !s.contains("y")
                    || !s.contains("w") || !s.contains("h")) {
                    LOG_ERROR("config.json group '%s' state '%s' missing texture/x/y/w/h", name.c_str(), state_name.c_str());
                    std::exit(1);
                }
                StateConfig sc;
                sc.texture = s["texture"].get<std::string>();
                sc.x = s["x"].get<int>();
                sc.y = s["y"].get<int>();
                sc.w = s["w"].get<int>();
                sc.h = s["h"].get<int>();
                sc.mirror = s.value("mirror", false);
                gc.states[state_name] = std::move(sc);
            }
        }
        cfg.groups[name] = std::move(gc);
    }
    return cfg;
}

MappingOverride load_mapping_json(const std::string& path) {
    MappingOverride mo;
    std::ifstream f(path);
    if (!f.is_open()) {
        LOG_INFO("No mapping_config.json found, using defaults.");
        return mo;
    }
    json j;
    try {
        f >> j;
    } catch (const std::exception& e) {
        LOG_WARN("Invalid mapping_config.json, using defaults: %s", e.what());
        return mo;
    }

    if (j.contains("global")) {
        if (j["global"].contains("debounce_ms"))
            mo.global_debounce_ms = j["global"]["debounce_ms"].get<int>();
        if (j["global"].contains("ema_alpha"))
            mo.ema_alpha = j["global"]["ema_alpha"].get<float>();
    }

    // Helper lambda to load per-group overrides
    auto load_group = [](const json& jg) -> GroupMappingOverride {
        GroupMappingOverride gmo;
        if (jg.contains("debounce_ms"))
            gmo.debounce_ms = jg["debounce_ms"].get<int>();
        if (jg.contains("force_symmetry"))
            gmo.force_symmetry = jg["force_symmetry"].get<bool>();
        if (jg.contains("symmetry_source"))
            gmo.symmetry_source = jg["symmetry_source"].get<std::string>();
        if (jg.contains("thresholds")) {
            for (const auto& [state, params] : jg["thresholds"].items()) {
                ParamThresholds pt;
                for (const auto& [pname, pval] : params.items()) {
                    pt.values[pname] = pval.get<float>();
                }
                gmo.thresholds[state] = std::move(pt);
            }
        }
        return gmo;
    };

    if (j.contains("eyes"))   mo.eyes   = load_group(j["eyes"]);
    if (j.contains("brows"))  mo.brows  = load_group(j["brows"]);
    if (j.contains("mouth"))  mo.mouth  = load_group(j["mouth"]);
    if (j.contains("face"))   mo.face   = load_group(j["face"]);

    if (j.contains("custom_params")) {
        for (const auto& cp : j["custom_params"]) {
            if (!cp.contains("osc_address") || !cp.contains("index")) {
                LOG_ERROR("config.json custom_param missing osc_address or index");
                std::exit(1);
            }
            CustomParamMapping cpm;
            cpm.osc_address = cp["osc_address"].get<std::string>();
            cpm.index = cp["index"].get<uint8_t>();
            mo.custom_params.push_back(std::move(cpm));
        }
    }
    return mo;
}
