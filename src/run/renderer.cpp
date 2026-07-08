#include "run/renderer.h"
#include "common/logger.h"
#include "common/hash.h"
#include "stb_image.h"
#include <cstdlib>
#include <algorithm>
#include <vector>

// ---------------------------------------------------------------------------
//  Helper: load a single PNG via stb_image into an SDL_Texture
// ---------------------------------------------------------------------------
static SDL_Texture* load_sdl_texture(SDL_Renderer* renderer, const std::string& path) {
    int w, h, n;
    stbi_uc* pixels = stbi_load(path.c_str(), &w, &h, &n, 4);
    if (!pixels) {
        LOG_ERROR("Failed to load texture: %s", path.c_str());
        return nullptr;
    }

    SDL_Surface* surface = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, pixels, w * 4);
    if (!surface) {
        LOG_ERROR("SDL_CreateSurfaceFrom failed: %s", SDL_GetError());
        stbi_image_free(pixels);
        return nullptr;
    }

    SDL_Texture* texture = SDL_CreateTextureFromSurface(renderer, surface);
    SDL_DestroySurface(surface);
    stbi_image_free(pixels);

    if (!texture) {
        LOG_ERROR("SDL_CreateTextureFromSurface failed: %s", SDL_GetError());
    }

    return texture;
}

// ---------------------------------------------------------------------------
//  init_renderer
// ---------------------------------------------------------------------------
RenderContext init_renderer(int width, int height) {
    RenderContext ctx;

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        LOG_ERROR("SDL_Init failed: %s", SDL_GetError());
        std::exit(1);
    }

    ctx.window = SDL_CreateWindow("live-png", width, height,
        SDL_WINDOW_BORDERLESS | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_ALWAYS_ON_TOP);
    if (!ctx.window) {
        LOG_ERROR("SDL_CreateWindow failed: %s", SDL_GetError());
        std::exit(1);
    }

    ctx.renderer = SDL_CreateRenderer(ctx.window, nullptr);
    if (!ctx.renderer) {
        LOG_ERROR("SDL_CreateRenderer failed: %s", SDL_GetError());
        std::exit(1);
    }

    SDL_SetRenderVSync(ctx.renderer, 1);
    SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);

    // Hit-test for window dragging
    SDL_SetWindowHitTest(ctx.window,
        [](SDL_Window*, const SDL_Point*, void*) -> SDL_HitTestResult {
            return SDL_HITTEST_DRAGGABLE;
        }, nullptr);

    SDL_SetWindowPosition(ctx.window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);

    LOG_INFO("SDL3 renderer initialized (%dx%d)", width, height);
    return ctx;
}

// ---------------------------------------------------------------------------
//  shutdown_renderer
// ---------------------------------------------------------------------------
void shutdown_renderer(RenderContext& ctx) {
    if (ctx.renderer) SDL_DestroyRenderer(ctx.renderer);
    if (ctx.window)   SDL_DestroyWindow(ctx.window);
    SDL_Quit();
    LOG_INFO("SDL3 renderer shut down");
}

// ---------------------------------------------------------------------------
//  build_render_items  – flatten render_order into a flat RenderItem array
// ---------------------------------------------------------------------------
std::vector<RenderItem> build_render_items(const ConfigData& cfg,
    const std::unordered_map<std::string, uint32_t>& group_hash_map,
    const std::unordered_map<std::string, uint32_t>& state_hash_map)
{
    std::vector<RenderItem> items;
    uint32_t offset = 0;

    for (const auto& entry : cfg.render_order) {
        RenderItem ri{};

        // group_id_hash
        auto gh = group_hash_map.find(entry.group);
        ri.group_id_hash = (gh != group_hash_map.end()) ? gh->second : 0u;

        // type
        ri.type = (entry.type == "dynamic") ? 1u : 0u;

        auto gi = cfg.groups.find(entry.group);
        if (gi != cfg.groups.end()) {
            const auto& group = gi->second;

            if (ri.type == 0) {
                // Static group — exactly one state (empty key "")
                ri.state_count = 1;
                auto si = group.states.find("");
                if (si != group.states.end()) {
                    auto sh = state_hash_map.find("");
                    ri.fallback_state_hash = (sh != state_hash_map.end()) ? sh->second : UINT32_MAX;
                }
            } else {
                // Dynamic group — count non-empty keys
                uint32_t count = 0;
                for (const auto& kv : group.states) {
                    if (!kv.first.empty()) ++count;
                }
                ri.state_count = count;
                // fallback state = "normal"
                auto sh = state_hash_map.find("normal");
                ri.fallback_state_hash = (sh != state_hash_map.end()) ? sh->second : UINT32_MAX;
            }
        } else {
            ri.state_count = 0;
            ri.fallback_state_hash = UINT32_MAX;
        }

        ri.state_offset = offset;
        offset += ri.state_count;
        items.push_back(ri);
    }

    return items;
}

// ---------------------------------------------------------------------------
//  load_textures  – load all PNG textures referenced by the config
// ---------------------------------------------------------------------------
std::vector<StateEntry> load_textures(SDL_Renderer* renderer,
    const ConfigData& cfg, const std::string& asset_dir,
    const std::unordered_map<std::string, uint32_t>& state_hash_map)
{
    std::vector<StateEntry> entries;

    for (const auto& entry : cfg.render_order) {
        auto gi = cfg.groups.find(entry.group);
        if (gi == cfg.groups.end()) continue;

        const auto& group = gi->second;

        if (entry.type == "static") {
            // ---- Static group: single state with key "" ----
            auto si = group.states.find("");
            if (si == group.states.end()) {
                // Push a placeholder entry to keep offsets aligned
                StateEntry se{};
                auto sh = state_hash_map.find("");
                se.state_name_hash = (sh != state_hash_map.end()) ? sh->second : 0u;
                se.texture = nullptr;
                se.dst = {};
                se.flip = SDL_FLIP_NONE;
                entries.push_back(se);
                continue;
            }
            const auto& sc = si->second;
            StateEntry se{};
            auto sh = state_hash_map.find("");
            se.state_name_hash = (sh != state_hash_map.end()) ? sh->second : 0u;
            se.texture = load_sdl_texture(renderer, asset_dir + "/" + sc.texture);
            se.dst = { static_cast<float>(sc.x), static_cast<float>(sc.y),
                       static_cast<float>(sc.w), static_cast<float>(sc.h) };
            se.flip = sc.mirror ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE;
            entries.push_back(se);
        } else {
            // ---- Dynamic group: collect non-empty keys, sort for determinism ----
            std::vector<std::string> state_names;
            for (const auto& kv : group.states) {
                if (!kv.first.empty()) state_names.push_back(kv.first);
            }
            std::sort(state_names.begin(), state_names.end());

            for (const auto& name : state_names) {
                const auto& sc = group.states.at(name);
                StateEntry se{};
                auto sh = state_hash_map.find(name);
                se.state_name_hash = (sh != state_hash_map.end()) ? sh->second : 0u;
                se.texture = load_sdl_texture(renderer, asset_dir + "/" + sc.texture);
                se.dst = { static_cast<float>(sc.x), static_cast<float>(sc.y),
                           static_cast<float>(sc.w), static_cast<float>(sc.h) };
                se.flip = sc.mirror ? SDL_FLIP_HORIZONTAL : SDL_FLIP_NONE;
                entries.push_back(se);
            }
        }
    }

    return entries;
}
