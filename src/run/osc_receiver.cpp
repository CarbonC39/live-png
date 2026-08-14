#include "run/osc_receiver.h"
#include "common/logger.h"
#include "common/hash.h"
#include "tinyosc.h"
#include <nlohmann/json.hpp>
#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <windows.h>
    #include <iphlpapi.h>
#else
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <unistd.h>
    #include <ifaddrs.h>
    #include <net/if.h>
#endif
#include <fcntl.h>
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

// --- UDP diagnostic counters ---
static int g_udp_pkt_count = 0;
static int g_vts_parse_count = 0;
static int g_osc_parse_count = 0;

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
// Helpers — platform-appropriate socket operations
// ---------------------------------------------------------------------------
static void ensure_winsock() {
#ifdef _WIN32
    static bool initialized = false;
    if (!initialized) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            LOG_ERROR("WSAStartup failed");
        }
        initialized = true;
    }
#endif
}

static std::string sock_strerror() {
#ifdef _WIN32
    int err = WSAGetLastError();
    char buf[256];
    DWORD len = FormatMessageA(
        FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        buf, sizeof(buf), nullptr);
    if (len > 0) {
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
            buf[--len] = '\0';
        return std::string(buf, len);
    }
    return "Winsock error " + std::to_string(err);
#else
    return std::strerror(errno);
#endif
}

static void close_socket(int fd) {
    if (fd < 0) return;
#ifdef _WIN32
    closesocket(fd);
#else
    close(fd);
#endif
}

static std::string addr_to_string(const sockaddr_storage& ss) {
    char ip[INET6_ADDRSTRLEN];
    uint16_t port = 0;
    if (ss.ss_family == AF_INET) {
        auto* v4 = (const sockaddr_in*)&ss;
        inet_ntop(AF_INET, &v4->sin_addr, ip, sizeof(ip));
        port = ntohs(v4->sin_port);
    } else if (ss.ss_family == AF_INET6) {
        auto* v6 = (const sockaddr_in6*)&ss;
        inet_ntop(AF_INET6, &v6->sin6_addr, ip, sizeof(ip));
        port = ntohs(v6->sin6_port);
    } else {
        return "unknown";
    }
    return std::string(ip) + ":" + std::to_string(port);
}

// Find the local IPv4 address best suited to reach `target_ip`.
// Returns the local IP as a string, or empty if none found.
static std::string find_best_local_ip(const std::string& target_ip) {
    uint32_t target_bin = 0;
    if (inet_pton(AF_INET, target_ip.c_str(), &target_bin) != 1)
        return "";
    target_bin = ntohl(target_bin);

    std::string best;
#ifdef _WIN32
    ULONG buf_len = 15000;
    std::vector<BYTE> buf(buf_len);
    PIP_ADAPTER_ADDRESSES addrs = (PIP_ADAPTER_ADDRESSES)buf.data();
    ULONG flags = GAA_FLAG_INCLUDE_PREFIX | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST;
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, addrs, &buf_len) != NO_ERROR)
        return "";
    for (auto* a = addrs; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        for (auto* ua = a->FirstUnicastAddress; ua; ua = ua->Next) {
            auto* v4 = (sockaddr_in*)ua->Address.lpSockaddr;
            uint32_t local_bin = ntohl(v4->sin_addr.s_addr);
            if (local_bin == 0x7F000001u) continue;  // 127.0.0.1
            ULONG prefix_len = ua->OnLinkPrefixLength;
            if (prefix_len == 0 || prefix_len > 32) continue;
            uint32_t mask = 0xFFFFFFFFu << (32 - prefix_len);
            if ((target_bin & mask) == (local_bin & mask)) {
                char ip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &v4->sin_addr, ip, sizeof(ip));
                return std::string(ip);
            }
        }
    }
#else
    struct ifaddrs* ifa = nullptr;
    if (getifaddrs(&ifa) != 0 || !ifa) return "";
    for (auto* p = ifa; p; p = p->ifa_next) {
        if (!p->ifa_addr || !(p->ifa_flags & IFF_UP)) continue;
        if (p->ifa_addr->sa_family != AF_INET) continue;
        auto* v4 = (sockaddr_in*)p->ifa_addr;
        uint32_t local_bin = ntohl(v4->sin_addr.s_addr);
        if (local_bin == 0x7F000001u) continue;  // 127.0.0.1
        // Use /24 as default netmask since getifaddrs doesn't give prefix length
        uint32_t mask = 0xFFFFFF00u;
        if ((target_bin & mask) == (local_bin & mask)) {
            char ip[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &v4->sin_addr, ip, sizeof(ip));
            best = ip;
            break;
        }
    }
    freeifaddrs(ifa);
#endif
    return best;
}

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
    ensure_winsock();

    int family = vts_ip.empty() ? AF_INET : detect_family(vts_ip);
    if (family == AF_UNSPEC) {
        LOG_ERROR("Invalid IP address: %s", vts_ip.c_str());
        return -1;
    }

    g_sockfd = socket(family, SOCK_DGRAM, 0);
    if (g_sockfd < 0) {
        LOG_ERROR("Failed to create UDP socket: %s", sock_strerror().c_str());
        return -1;
    }

    int reuse = 1;
    #ifdef _WIN32
        u_long mode = 1;
        ioctlsocket(g_sockfd, FIONBIO, &mode);
        setsockopt(g_sockfd, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
    #else
        int flags = fcntl(g_sockfd, F_GETFL, 0);
        fcntl(g_sockfd, F_SETFL, flags | O_NONBLOCK);
        setsockopt(g_sockfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    #endif

    // In VTS mode, try to bind to the local IP on the same subnet as VTS.
    // Binding to INADDR_ANY on a multi-interface Windows machine can cause
    // the handshake to be sent from a wrong interface (e.g. a VMware adapter),
    // and VTS will send tracking data back to an unreachable address.
    std::string bind_ip;
    if (!vts_ip.empty() && family == AF_INET) {
        bind_ip = find_best_local_ip(vts_ip);
    }

    sockaddr_storage bind_addr = {};
    socklen_t bind_len;
    if (family == AF_INET6) {
        auto* v6 = (sockaddr_in6*)&bind_addr;
        v6->sin6_family = AF_INET6;
        v6->sin6_port = htons(static_cast<uint16_t>(port));
        v6->sin6_addr = in6addr_any;
        bind_len = sizeof(sockaddr_in6);
    } else {
        auto* v4 = (sockaddr_in*)&bind_addr;
        v4->sin_family = AF_INET;
        v4->sin_port = htons(static_cast<uint16_t>(port));
        if (!bind_ip.empty()) {
            inet_pton(AF_INET, bind_ip.c_str(), &v4->sin_addr);
        } else {
            v4->sin_addr.s_addr = INADDR_ANY;
        }
        bind_len = sizeof(sockaddr_in);
    }

    if (bind(g_sockfd, (sockaddr*)&bind_addr, bind_len) < 0) {
        LOG_ERROR("Failed to bind UDP port %d: %s", port, sock_strerror().c_str());
        close_socket(g_sockfd);
        return -1;
    }

    LOG_INFO("UDP socket bound to %s:%d (%s), waiting for data",
             bind_ip.empty() ? "0.0.0.0" : bind_ip.c_str(),
             port, family == AF_INET6 ? "IPv6" : "IPv4");

    if (!vts_ip.empty()) {
        g_vts_active = true;
        g_vts_iphone_ip = vts_ip;
        g_vts_data_port = port;
        trigger_vts_handshake(0);
    } else {
    }

    return g_sockfd;
}

static bool g_vts_first_handshake = true;

void trigger_vts_handshake(uint64_t current_ms) {
    if (!g_vts_active || g_sockfd < 0) return;

    json req;
    req["messageType"] = "iOSTrackingDataRequest";
    req["active"] = true;
    req["time"] = 10.0;
    req["sentBy"] = "live-png";
    req["ports"] = {g_vts_data_port};

    std::string payload = req.dump();
    SockAddr target = make_addr(g_vts_iphone_ip, 21412);
    if (target.len == 0) {
        LOG_ERROR("VTS: invalid iPhone IP: %s", g_vts_iphone_ip.c_str());
        return;
    }
    int sent = sendto(g_sockfd, payload.data(), static_cast<int>(payload.size()), 0,
                      (sockaddr*)&target.ss, target.len);
    g_last_handshake_ms = current_ms;

    if (sent < 0) {
        LOG_ERROR("VTS: handshake sendto failed: %s", sock_strerror().c_str());
        return;
    }
    if (g_vts_first_handshake) {
        LOG_INFO("VTS: handshake sent to %s:21412, waiting for tracking data...",
                 g_vts_iphone_ip.c_str());
        g_vts_first_handshake = false;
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
    ++g_osc_parse_count;
}

static void parse_vts_frame(const char* buf, ssize_t len) {
    auto j = json::parse(buf, buf + len, nullptr, false);
    if (j.is_discarded()) {
        if (g_vts_parse_count == 0) {
            char preview[129];
            int plen = len < 128 ? (int)len : 128;
            for (int i = 0; i < plen; ++i)
                preview[i] = (buf[i] >= 32 && buf[i] < 127) ? buf[i] : '.';
            preview[plen] = '\0';
            LOG_INFO("VTS JSON parse failed, raw: %s", preview);
        }
        return;
    }
    if (!j.contains("BlendShapes") || !j["BlendShapes"].is_array()) {
        if (g_vts_parse_count == 0) {
            std::string keys;
            for (auto it = j.begin(); it != j.end(); ++it) {
                if (!keys.empty()) keys += ", ";
                keys += it.key();
            }
            LOG_INFO("VTS JSON keys: [%s] (no BlendShapes array)", keys.c_str());
        }
        return;
    }

    int parsed = 0;
    for (const auto& item : j["BlendShapes"]) {
        if (!item.contains("k") || !item["k"].is_string() ||
            !item.contains("v") || !item["v"].is_number()) {
            continue;
        }

        std::string key = item["k"].get<std::string>();
        for (char& c : key) c = static_cast<char>(::tolower(c));
        uint32_t h = fnv1a_32(key.data(), key.size());
        auto* entry = bsearch_local(h);
        if (entry) {
            g_raw_blendshapes[entry->index] = item["v"].get<float>();
            ++parsed;
        }
    }

    ++g_vts_parse_count;
    if (g_vts_parse_count <= 3) {
        LOG_INFO("VTS frame #%d: %d blend shapes updated (jawOpen=%.3f, eyeBlinkLeft=%.3f)",
                 g_vts_parse_count, parsed,
                 g_raw_blendshapes[24], g_raw_blendshapes[8]);
    }
}

void drain_udp(int sockfd, uint64_t current_ms) {
    if (g_vts_active && (current_ms - g_last_handshake_ms) > 4000) {
        trigger_vts_handshake(current_ms);
    }

    char buf[8192];
    while (true) {
        sockaddr_storage from;
        socklen_t from_len = sizeof(from);
        #ifdef _WIN32
            int n = recvfrom(sockfd, buf, sizeof(buf) - 1, 0, (sockaddr*)&from, &from_len);
        #else
            ssize_t n = recvfrom(sockfd, buf, sizeof(buf) - 1, MSG_DONTWAIT, (sockaddr*)&from, &from_len);
        #endif
        if (n < 0) {
#ifdef _WIN32
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK) break;
            if (e == WSAECONNRESET) continue;  // ICMP port unreachable, ignore and keep draining
            LOG_ERROR("recvfrom error: %s (code %d)", sock_strerror().c_str(), e);
#else
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            LOG_ERROR("recvfrom error: %s", sock_strerror().c_str());
#endif
            break;
        }
        if (n <= 0) continue;

        buf[n] = '\0';
        ++g_udp_pkt_count;

        // Diagnostic: log first packet and periodic summaries (with source address)
        if (g_udp_pkt_count == 1) {
            char preview[65];
            int plen = n < 64 ? n : 64;
            for (int i = 0; i < plen; ++i)
                preview[i] = (buf[i] >= 32 && buf[i] < 127) ? buf[i] : '.';
            preview[plen] = '\0';
            LOG_INFO("First UDP packet: %d bytes from %s, preview: %s",
                     n, addr_to_string(from).c_str(), preview);
        }
        if (g_udp_pkt_count % 60 == 0) {
            LOG_INFO("UDP packets received: %d (last from %s), VTS parsed: %d, OSC parsed: %d",
                     g_udp_pkt_count, addr_to_string(from).c_str(),
                     g_vts_parse_count, g_osc_parse_count);
        }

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
