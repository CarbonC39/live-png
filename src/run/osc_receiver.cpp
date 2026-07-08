#include "run/osc_receiver.h"
#include "common/logger.h"
#include "common/hash.h"
#include "tinyosc.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>
#include <cerrno>
#include <cstdlib>
#include <algorithm>
#include <string_view>

// Global state (populated at startup, read-only in hot path)
static BlendHashEntry g_blend_hashes[MAX_BLEND_PARAMS];
float g_raw_blendshapes[MAX_BLEND_PARAMS] = {};
float g_blendshapes[MAX_BLEND_PARAMS] = {};
size_t g_blend_count = 0;
float g_ema_alpha = 0.3f;

// Default ARKit 52 blendshape names (sorted by hash at startup)
static const char* ARKIT_NAMES[52] = {
    "browDownLeft", "browDownRight", "browInnerUp",
    "browOuterUpLeft", "browOuterUpRight",
    "cheekPuff", "cheekSquintLeft", "cheekSquintRight",
    "eyeBlinkLeft", "eyeBlinkRight",
    "eyeLookDownLeft", "eyeLookDownRight",
    "eyeLookInLeft", "eyeLookInRight",
    "eyeLookOutLeft", "eyeLookOutRight",
    "eyeLookUpLeft", "eyeLookUpRight",
    "eyeSquintLeft", "eyeSquintRight",
    "eyeWideLeft", "eyeWideRight",
    "jawForward", "jawLeft", "jawOpen", "jawRight",
    "mouthClose", "mouthDimpleLeft", "mouthDimpleRight",
    "mouthFrownLeft", "mouthFrownRight",
    "mouthFunnel", "mouthLeft",
    "mouthLowerDownLeft", "mouthLowerDownRight",
    "mouthPressLeft", "mouthPressRight",
    "mouthPucker", "mouthRight",
    "mouthRollLower", "mouthRollUpper",
    "mouthShrugLower", "mouthShrugUpper",
    "mouthSmileLeft", "mouthSmileRight",
    "mouthStretchLeft", "mouthStretchRight",
    "mouthUpperUpLeft", "mouthUpperUpRight",
    "noseSneerLeft", "noseSneerRight",
    "tongueOut"
};

int init_osc_socket(int port) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        LOG_ERROR("Failed to create UDP socket: %s", std::strerror(errno));
        return -1;
    }

    // Non-blocking
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    // Reuse address
    int reuse = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        LOG_ERROR("Failed to bind UDP port %d: %s", port, std::strerror(errno));
        close(fd);
        return -1;
    }

    LOG_INFO("OSC receiver listening on port %d", port);
    return fd;
}

static const BlendHashEntry* bsearch_local(uint32_t hash) {
    return bsearch_hash(hash, g_blend_hashes, g_blend_count);
}

void drain_udp(int sockfd) {
    char buf[2048];
    while (true) {
        ssize_t n = recvfrom(sockfd, buf, sizeof(buf), MSG_DONTWAIT, nullptr, nullptr);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }
        if (n <= 0) continue;

        // Parse OSC message
        tosc_message osc;
        if (tosc_parseMessage(&osc, buf, static_cast<int>(n)) != 0) continue;
        if (tosc_getFormat(&osc)[0] != 'f') continue;

        const char* addr = tosc_getAddress(&osc);
        std::string_view key(addr);
        size_t last_slash = key.rfind('/');
        if (last_slash != std::string_view::npos) {
            key = key.substr(last_slash + 1);
        }

        uint32_t h = fnv1a_32(key.data(), key.size());
        auto* entry = bsearch_local(h);
        if (entry) {
            g_raw_blendshapes[entry->index] = tosc_getNextFloat(&osc);
        }
        // Unknown address → silent discard
    }
}

void apply_ema_filter() {
    float alpha = g_ema_alpha;
    float one_minus_alpha = 1.0f - alpha;
    // Use MAX_BLEND_PARAMS, not g_blend_count: custom params may use sparse
    // indices (e.g. index 100), and the loop must cover all registered slots.
    for (size_t i = 0; i < MAX_BLEND_PARAMS; ++i) {
        g_blendshapes[i] = g_blendshapes[i] * one_minus_alpha + g_raw_blendshapes[i] * alpha;
    }
}

void build_blend_hash_table(const std::vector<CustomParamMapping>& custom_params) {
    // Build from ARKit defaults
    for (int i = 0; i < 52; ++i) {
        g_blend_hashes[i] = {fnv1a_32(ARKIT_NAMES[i]), static_cast<uint8_t>(i)};
    }
    g_blend_count = 52;

    // Register custom params from mapping_config.json.
    // Apply same rfind('/') last-segment extraction as drain_udp so hashes match.
    for (const auto& cp : custom_params) {
        if (cp.index >= 52 && cp.index < MAX_BLEND_PARAMS && !cp.osc_address.empty()) {
            if (g_blend_count >= MAX_BLEND_PARAMS) {
                LOG_ERROR("FATAL: Too many blend params (max %zu)", MAX_BLEND_PARAMS);
                std::abort();
            }
            // Extract last segment of OSC address (same logic as drain_udp)
            const char* key = cp.osc_address.c_str();
            std::string_view sv(key);
            size_t slash = sv.rfind('/');
            if (slash != std::string_view::npos) {
                key += slash + 1;
            }
            g_blend_hashes[g_blend_count] = {fnv1a_32(key), cp.index};
            ++g_blend_count;
        }
    }

    // Sort for binary search
    std::sort(g_blend_hashes, g_blend_hashes + g_blend_count,
        [](const BlendHashEntry& a, const BlendHashEntry& b) {
            return a.hash < b.hash;
        });

    // Check collisions
    for (size_t i = 1; i < g_blend_count; ++i) {
        if (g_blend_hashes[i].hash == g_blend_hashes[i-1].hash) {
            LOG_ERROR("FATAL: Blend hash collision at index %zu and %zu (hash=0x%08X)",
                      i-1, i, g_blend_hashes[i].hash);
            std::abort();
        }
    }
}
