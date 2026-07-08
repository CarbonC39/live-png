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

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static sockaddr_in make_addr(const std::string& ip, int port) {
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    inet_pton(AF_INET, ip.c_str(), &addr.sin_addr);
    return addr;
}

static const BlendHashEntry* bsearch_local(uint32_t hash) {
    return bsearch_hash(hash, g_blend_hashes, g_blend_count);
}

// ---------------------------------------------------------------------------
// Tracking init — VTS or standard OSC
// ---------------------------------------------------------------------------
int init_tracking(int port, const std::string& vts_ip) {
    g_sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_sockfd < 0) {
        LOG_ERROR("Failed to create UDP socket: %s", std::strerror(errno));
        return -1;
    }

    int flags = fcntl(g_sockfd, F_GETFL, 0);
    fcntl(g_sockfd, F_SETFL, flags | O_NONBLOCK);

    int reuse = 1;
    setsockopt(g_sockfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (bind(g_sockfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        LOG_ERROR("Failed to bind UDP port %d: %s", port, std::strerror(errno));
        close(g_sockfd);
        return -1;
    }

    if (!vts_ip.empty()) {
        g_vts_active = true;
        g_vts_iphone_ip = vts_ip;
        g_vts_data_port = port;
        LOG_INFO("Tracking protocol: VTube Studio JSON (port %d, iPhone %s)",
                 port, vts_ip.c_str());
        trigger_vts_handshake(0);
    } else {
        LOG_INFO("Tracking protocol: standard OSC (port %d)", port);
    }

    return g_sockfd;
}

static bool g_vts_first_frame = true;
static uint64_t g_vts_last_waiting_log_ms = 0;

void trigger_vts_handshake(uint64_t current_ms) {
    if (!g_vts_active || g_sockfd < 0) return;

    json req;
    req["messageType"] = "iOSTrackingDataRequest";
    req["time"] = 5.0;
    req["sentBy"] = "live-png";
    req["ports"] = {g_vts_data_port};

    std::string payload = req.dump();
    sockaddr_in target = make_addr(g_vts_iphone_ip, 21412);
    sendto(g_sockfd, payload.data(), payload.size(), 0,
           reinterpret_cast<sockaddr*>(&target), sizeof(target));
    g_last_handshake_ms = current_ms;

    if (g_vts_first_frame) {
        LOG_INFO("VTS: handshake sent to %s:21412, waiting for tracking data...",
                 g_vts_iphone_ip.c_str());
    }
}

// ---------------------------------------------------------------------------
// Per-frame drain + protocol dispatch
// ---------------------------------------------------------------------------
static void parse_osc_frame(char* buf, ssize_t len) {
    tosc_message osc;
    if (tosc_parseMessage(&osc, buf, static_cast<int>(len)) != 0) return;
    if (tosc_getFormat(&osc)[0] != 'f') return;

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
    if (j.is_discarded()) {
        LOG_INFO("VTS: JSON parse failed for %zd bytes", len);
        return;
    }
    if (!j.contains("BlendShapes") || !j["BlendShapes"].is_array()) {
        if (g_vts_first_frame) {
            // Dump available keys once so we know what we're working with
            std::string keys;
            for (auto& [k, v] : j.items()) keys += k + " ";
            LOG_INFO("VTS: no BlendShapes array. FaceFound=%s, keys=[%s]",
                     j.value("FaceFound", false) ? "true" : "false", keys.c_str());
        }
        return;
    }

    if (g_vts_first_frame) {
        LOG_INFO("VTS: first tracking frame received — connection OK, %zu blendshapes",
                 j["BlendShapes"].size());
        g_vts_first_frame = false;
    }

    // BlendShapes is an array of { "k": "EyeBlinkRight", "v": 0.053 } objects.
    int matched = 0, unmatched = 0;
    for (const auto& item : j["BlendShapes"]) {
        if (!item.contains("k") || !item.contains("v")) continue;
        if (!item["v"].is_number()) continue;

        // VTS sends PascalCase names (e.g. "EyeBlinkRight"), but our
        // ARKIT_NAMES hash table uses camelCase ("eyeBlinkRight").
        // Lowercase the key before hashing so they match.
        std::string key = item["k"].get<std::string>();
        for (char& c : key) c = static_cast<char>(::tolower(c));
        uint32_t h = fnv1a_32(key.data(), key.size());
        auto* entry = bsearch_local(h);
        if (entry) {
            g_raw_blendshapes[entry->index] = item["v"].get<float>();
            ++matched;
        } else {
            // Log first unmatched key once for debugging
            static std::unordered_set<std::string> unmatched_keys;
            if (unmatched_keys.size() < 10) {
                unmatched_keys.insert(key);
                if (unmatched_keys.size() <= 10) {
                    LOG_INFO("VTS: unmatched blend key: '%s'", key.c_str());
                }
            }
            ++unmatched;
        }
    }

    // Log stats every 2 seconds
    static uint64_t last_stats_ms = 0;
    static int frame_count = 0;
    static int total_matched = 0, total_unmatched = 0;
    total_matched += matched;
    total_unmatched += unmatched;
    ++frame_count;

    uint64_t now = j.value("Timestamp", 0ULL);
    if (now - last_stats_ms > 2000) {
        LOG_INFO("VTS: %d frames in 2s, avg %d matched/frame, %d unmatched/frame",
                 frame_count, total_matched / std::max(frame_count, 1),
                 total_unmatched / std::max(frame_count, 1));
        // Sample a few raw blendshape values
        LOG_INFO("VTS: sample values — jawOpen=%.3f eyeBlinkLeft=%.3f mouthSmileLeft=%.3f",
                 g_raw_blendshapes[24], g_raw_blendshapes[8], g_raw_blendshapes[43]);
        last_stats_ms = now;
        frame_count = 0;
        total_matched = 0;
        total_unmatched = 0;
    }
}

void drain_udp(int sockfd, uint64_t current_ms) {
    if (g_vts_active && (current_ms - g_last_handshake_ms) > 4000) {
        trigger_vts_handshake(current_ms);
    }
    if (g_vts_active && g_vts_first_frame
        && (current_ms - g_vts_last_waiting_log_ms) > 10000) {
        LOG_INFO("VTS: still waiting for tracking data... (check VTS app is running and sending)");
        g_vts_last_waiting_log_ms = current_ms;
    }

    char buf[8192];
    int pkts = 0;
    while (true) {
        ssize_t n = recvfrom(sockfd, buf, sizeof(buf) - 1, MSG_DONTWAIT, nullptr, nullptr);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }
        if (n <= 0) continue;

        buf[n] = '\0';
        ++pkts;

        // Magic byte routing: '{' = JSON (VTS), '/' = OSC
        if (buf[0] == '{') {
            parse_vts_frame(buf, n);
        } else if (buf[0] == '/') {
            parse_osc_frame(buf, n);
        }
    }

    static uint64_t last_pkt_log_ms = 0;
    static int total_pkts = 0;
    total_pkts += pkts;
    if (pkts > 0 && current_ms - last_pkt_log_ms > 2000) {
        LOG_INFO("VTS: %d UDP packets/2s", total_pkts);
        last_pkt_log_ms = current_ms;
        total_pkts = 0;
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
