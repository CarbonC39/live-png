#pragma once
#include "common/config_types.h"
#include <SDL3/SDL.h>
#include <vector>
#include <string>
#include <cstdint>
#include <unordered_map>

struct RenderItem {
    uint32_t  group_id_hash;
    uint8_t   type;          // 0=static, 1=dynamic
    uint8_t   padding[3];
    uint32_t  fallback_state_hash;
    uint32_t  state_offset;
    uint32_t  state_count;
};

struct StateEntry {
    uint32_t         state_name_hash;
    SDL_Texture*     texture;
    SDL_FRect        dst;
    SDL_FlipMode flip;
};

struct RenderContext {
    SDL_Window*   window   = nullptr;
    SDL_Renderer* renderer = nullptr;
};

RenderContext init_renderer(int width, int height);
std::vector<RenderItem> build_render_items(const ConfigData& cfg,
    const std::unordered_map<std::string, uint32_t>& group_hash_map,
    const std::unordered_map<std::string, uint32_t>& state_hash_map);
std::vector<StateEntry> load_textures(SDL_Renderer* renderer,
    const ConfigData& cfg, const std::string& asset_dir,
    const std::unordered_map<std::string, uint32_t>& state_hash_map);
void shutdown_renderer(RenderContext& ctx);
