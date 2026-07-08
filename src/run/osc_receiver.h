#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
#include "common/config_types.h"

constexpr size_t MAX_BLEND_PARAMS = 128;

// Global arrays (defined in osc_receiver.cpp)
extern float g_raw_blendshapes[];
extern float g_blendshapes[];
extern size_t g_blend_count;
extern float g_ema_alpha;

int init_osc_socket(int port);
void drain_udp(int sockfd);
void build_blend_hash_table(const std::vector<CustomParamMapping>& custom_params = {});
void apply_ema_filter();
