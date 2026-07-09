#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
#include <string>
#include "common/config_types.h"

constexpr size_t MAX_BLEND_PARAMS = 128;

// Global arrays (defined in osc_receiver.cpp)
extern float g_raw_blendshapes[];
extern float g_blendshapes[];
extern size_t g_blend_count;
extern float g_ema_alpha;
extern const char* ARKIT_NAMES[52];

// Unified tracking init — VTS if vts_ip is set, OSC otherwise
int init_tracking(int port, const std::string& vts_ip);
// Re-send VTS handshake (keep-alive)
void trigger_vts_handshake(uint64_t current_ms);
// Drain all queued UDP packets, dispatch to correct parser
void drain_udp(int sockfd, uint64_t current_ms);
// Build blend shape hash table (ARKit defaults + custom params)
void build_blend_hash_table(const std::vector<CustomParamMapping>& custom_params = {});
// Apply EMA filter once per frame
void apply_ema_filter();
