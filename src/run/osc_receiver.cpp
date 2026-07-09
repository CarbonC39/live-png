#include "run/osc_receiver.h"
#include "common/logger.h"
#include "common/hash.h"
#include "tinyosc.h"
#include <nlohmann/json.hpp>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>
#include <cctype>
#include <cstdlib>
#include <algorithm>
#include <unordered_set>
#include <string_view>

using json = nlohmann::json;

// --- Global state ---
static BlendHashEntry g_blend_hashes[MAX_BLEND_PARAMS];
float g_raw_blendshapes[MAX_BLEND_PARAMS] = {};
float g_blendshapes[MAX_BLEND_PARAMS] = {};
size_t g_blend_count = 0;
float g_ema_alpha = 0.3f;

// --- VTS-specific state ---
static bool g_vts_active = false;
static std::string g_vts_iphone_ip = "";
static int g_vts_data_port = 21413;
static uint64_t g_last_handshake_ms = 0;
static int g_sockfd = -1;

// Default ARKit 52 blendshape names (same order as Apple ARKit / VTS BlendShapes array)
const char* ARKIT_NAMES[52] = {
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

// ---------------------------------------------------------------------------
// Helpers — dual-stack IPv4/IPv6
// ---------------------------------------------------------------------------
struct SockAddr {
    sockaddr_storage ss;  // large enough for both v4 and v6
    socklen_t len;
};
// Returns initialized SockAddr for given IP:port, or empty if address invalid
static SockAddr make_addr(const std::string& ip, int port) {
    SockAddr result;
    memset(&result.ss, 0, sizeof(result.ss));
    uint16_t nport = htons(static_cast<uint16_t>(port));

    if (inet_pton(AF_INET, ip.c_str(),
                  &((sockaddr_in*)&result.ss)->sin_addr) == 1) {
        auto* v4 = (sockaddr_in*)&result.ss;
        v4->sin_family = AF_INET;
        v4->sin_port = nport;
        result.len = sizeof(sockaddr_in);
    } else if (inet_pton(AF_INET6, ip.c_str(),
                         &((sockaddr_in6*)&result.ss)->sin6_addr) == 1) {
        auto* v6 = (sockaddr_in6*)&result.ss;
        v6->sin6_family = AF_INET6;
        v6->sin6_port = nport;
        result.len = sizeof(sockaddr_in6);
    } else {
        result.len = 0;
    }
    return result;
}
// Detect address family from IP string
static int detect_family(const std::string& ip) {
    sockaddr_storage ss;
    if (inet_pton(AF_INET, ip.c_str(), &((sockaddr_in*)&ss)->sin_addr) == 1)
        return AF_INET;
    if (inet_pton(AF_INET6, ip.c_str(), &((sockaddr_in6*)&ss)->sin6_addr) == 1)
        return AF_INET6;
    return AF_UNSPEC;
}

static const BlendHashEntry* bsearch_local(uint32_t hash) {
    return bsearch_hash(hash, g_blend_hashes, g_blend_count);
}

// ---------------------------------------------------------------------------
// Tracking init — VTS or standard OSC
// ---------------------------------------------------------------------------
int init_tracking(int port, const std::string& vts_ip) {
    int family = vts_ip.empty() ? AF_INET : detect_family(vts_ip);
    if (family == AF_UNSPEC) {
        LOG_ERROR("Invalid IP address: %s", vts_ip.c_str());
        return -1;
    }

    g_sockfd = socket(family, SOCK_DGRAM, 0);
    if (g_sockfd < 0) {
        LOG_ERROR("Failed to create UDP socket: %s", std::strerror(errno));
        return -1;
    }

    int flags = fcntl(g_sockfd, F_GETFL, 0);
    fcntl(g_sockfd, F_SETFL, flags | O_NONBLOCK);

    int reuse = 1;
    setsockopt(g_sockfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    // Bind to ANY with the detected family
    sockaddr_storage bind_addr = {};
    if (family == AF_INET6) {
        auto* v6 = (sockaddr_in6*)&bind_addr;
        v6->sin6_family = AF_INET6;
        v6->sin6_port = htons(static_cast<uint16_t>(port));
        v6->sin6_addr = in6addr_any;
    } else {
        auto* v4 = (sockaddr_in*)&bind_addr;
        v4->sin_family = AF_INET;
        v4->sin_addr.s_addr = INADDR_ANY;
        v4->sin_port = htons(static_cast<uint16_t>(port));
    }

    if (bind(g_sockfd, (sockaddr*)&bind_addr, sizeof(bind_addr)) < 0) {
        LOG_ERROR("Failed to bind UDP port %d: %s", port, std::strerror(errno));
        close(g_sockfd);
        return -1;
    }

    if (!vts_ip.empty()) {
        g_vts_active = true;
        g_vts_iphone_ip = vts_ip;
        g_vts_data_port = port;
        trigger_vts_handshake(0);
    } else {
    }

    return g_sockfd;
}

static bool g_vts_first_frame = true;

void trigger_vts_handshake(uint64_t current_ms) {
    if (!g_vts_active || g_sockfd < 0) return;

    json req;
    req["messageType"] = "iOSTrackingDataRequest";
    req["time"] = 5.0;
    req["sentBy"] = "live-png";
    req["ports"] = {g_vts_data_port};

    std::string payload = req.dump();
    SockAddr target = make_addr(g_vts_iphone_ip, 21412);
    if (target.len == 0) {
        LOG_ERROR("VTS: invalid iPhone IP: %s", g_vts_iphone_ip.c_str());
        return;
    }
    sendto(g_sockfd, payload.data(), payload.size(), 0,
           (sockaddr*)&target.ss, target.len);
    g_last_handshake_ms = current_ms;

    if (g_vts_first_frame) {
        LOG_INFO("VTS: handshake sent to %s:21412, waiting for tracking data...",
                 g_vts_iphone_ip.c_str());
        g_vts_first_frame = false;
    }
}

// ---------------------------------------------------------------------------
// Per-frame drain + protocol dispatch
// ---------------------------------------------------------------------------
static void parse_osc_frame(char* buf, ssize_t len) {
    tosc_message osc;
    if (tosc_parseMessage(&osc, buf, static_cast<int>(len)) != 0) return;
    const char* format = tosc_getFormat(&osc);
    if (!format || format[0] != 'f') return;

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
}

static void parse_vts_frame(const char* buf, ssize_t len) {
    auto j = json::parse(buf, buf + len, nullptr, false);
    if (j.is_discarded()) return;
    if (!j.contains("BlendShapes") || !j["BlendShapes"].is_array()) return;

    for (const auto& item : j["BlendShapes"]) {
        if (!item.contains("k") || !item["k"].is_string() ||
            !item.contains("v") || !item["v"].is_number()) {
            continue;
        }

        // VTS sends PascalCase (e.g. "EyeBlinkRight"), we lowercase
        // to match our ARKIT_NAMES hash table (camelCase).
        std::string key = item["k"].get<std::string>();
        for (char& c : key) c = static_cast<char>(::tolower(c));
        uint32_t h = fnv1a_32(key.data(), key.size());
        auto* entry = bsearch_local(h);
        if (entry) {
            g_raw_blendshapes[entry->index] = item["v"].get<float>();
        }
    }
}

void drain_udp(int sockfd, uint64_t current_ms) {
    if (g_vts_active && (current_ms - g_last_handshake_ms) > 4000) {
        trigger_vts_handshake(current_ms);
    }

    char buf[8192];
    while (true) {
        ssize_t n = recvfrom(sockfd, buf, sizeof(buf) - 1, MSG_DONTWAIT, nullptr, nullptr);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }
        if (n <= 0) continue;

        buf[n] = '\0';

        // Magic byte routing: '{' = JSON (VTS), '/' = OSC
        if (buf[0] == '{') {
            parse_vts_frame(buf, n);
        } else if (buf[0] == '/' || buf[0] == '#') {
            parse_osc_frame(buf, n);
        }
    }
}

// ---------------------------------------------------------------------------
// EMA filter — once per frame, full array
// ---------------------------------------------------------------------------
void apply_ema_filter() {
    float alpha = g_ema_alpha;
    float one_minus_alpha = 1.0f - alpha;
    for (size_t i = 0; i < MAX_BLEND_PARAMS; ++i) {
        g_blendshapes[i] = g_blendshapes[i] * one_minus_alpha + g_raw_blendshapes[i] * alpha;
    }
}

// ---------------------------------------------------------------------------
// Hash table builder — ARKit defaults + custom params
// ---------------------------------------------------------------------------
void build_blend_hash_table(const std::vector<CustomParamMapping>& custom_params) {
    // ARKIT_NAMES uses camelCase; VTS sends PascalCase. We lowercase both
    // sides so the hash lookup works regardless of source casing.
    for (int i = 0; i < 52; ++i) {
        std::string lower = ARKIT_NAMES[i];
        for (char& c : lower) c = static_cast<char>(::tolower(c));
        g_blend_hashes[i] = {fnv1a_32(lower.c_str(), lower.size()), static_cast<uint8_t>(i)};
    }
    g_blend_count = 52;

    for (const auto& cp : custom_params) {
        if (cp.index >= 52 && cp.index < MAX_BLEND_PARAMS && !cp.osc_address.empty()) {
            if (g_blend_count >= MAX_BLEND_PARAMS) {
                LOG_ERROR("FATAL: Too many blend params (max %zu)", MAX_BLEND_PARAMS);
                std::abort();
            }
            const char* raw_key = cp.osc_address.c_str();
            std::string_view sv(raw_key);
            size_t slash = sv.rfind('/');
            if (slash != std::string_view::npos) {
                raw_key += slash + 1;
            }
            std::string key(raw_key);
            for (char& c : key) c = static_cast<char>(::tolower(c));
            g_blend_hashes[g_blend_count] = {fnv1a_32(key.c_str(), key.size()), cp.index};
            ++g_blend_count;
        }
    }

    std::sort(g_blend_hashes, g_blend_hashes + g_blend_count,
        [](const BlendHashEntry& a, const BlendHashEntry& b) {
            return a.hash < b.hash;
        });

    for (size_t i = 1; i < g_blend_count; ++i) {
        if (g_blend_hashes[i].hash == g_blend_hashes[i-1].hash) {
            LOG_ERROR("FATAL: Blend hash collision at index %zu and %zu (hash=0x%08X)",
                      i-1, i, g_blend_hashes[i].hash);
            std::abort();
        }
    }
}
