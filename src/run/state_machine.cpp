#include "run/state_machine.h"
#include "common/hash.h"
#include <algorithm>
#include <cmath>

void init_debounce_states(std::vector<DebounceState>& states, size_t count) {
    states.resize(count);
    for (auto& s : states) {
        s.current_hash = 0;
        s.target_hash  = 0;
        s.last_change_ms = 0;
    }
}

// --- Threshold lookup helper ---
float lookup_threshold(
    const std::unordered_map<std::string, ParamThresholds>& thresholds,
    const char* state_name,
    const char* param_name,
    float default_val)
{
    auto st = thresholds.find(state_name);
    if (st == thresholds.end()) return default_val;
    auto it = st->second.values.find(param_name);
    if (it == st->second.values.end()) return default_val;
    return it->second;
}

// Default thresholds
static constexpr float EYE_CLOSED    = 0.8f;
static constexpr float EYE_SMILE     = 0.6f;
static constexpr float EYE_HALF      = 0.4f;
static constexpr float EYE_SURPRISED = 0.5f;
static constexpr float EYE_DOWN      = 0.6f;
static constexpr float EYE_SMILE_BLINK_MAX = 0.6f;

static uint32_t HASH_closed, HASH_smile, HASH_half, HASH_surprised, HASH_down, HASH_normal;
static uint32_t HASH_angry, HASH_sad;
static uint32_t HASH_smirk, HASH_curl, HASH_o, HASH_u, HASH_i, HASH_e, HASH_a, HASH_open;
static uint32_t HASH_puff;

// Called once at startup
static bool hashes_inited = false;
static void init_state_hashes() {
    if (hashes_inited) return;
    HASH_closed    = fnv1a_32("closed");
    HASH_smile     = fnv1a_32("smile");
    HASH_half      = fnv1a_32("half");
    HASH_surprised = fnv1a_32("surprised");
    HASH_down      = fnv1a_32("down");
    HASH_normal    = fnv1a_32("normal");
    HASH_angry     = fnv1a_32("angry");
    HASH_sad       = fnv1a_32("sad");
    HASH_smirk     = fnv1a_32("smirk");
    HASH_curl      = fnv1a_32("curl");
    HASH_o         = fnv1a_32("o");
    HASH_u         = fnv1a_32("u");
    HASH_i         = fnv1a_32("i");
    HASH_e         = fnv1a_32("e");
    HASH_a         = fnv1a_32("a");
    HASH_open      = fnv1a_32("open");
    HASH_puff      = fnv1a_32("puff");
    hashes_inited = true;
}

uint32_t evaluate_eyes_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "closed", "eyeBlinkLeft", EYE_CLOSED))
        return HASH_closed;
    if (b[IDX_eyeSquintLeft] > lookup_threshold(t, "smile", "eyeSquintLeft", EYE_SMILE)
        && b[IDX_eyeBlinkLeft] < lookup_threshold(t, "smile", "eyeBlinkLeft", EYE_SMILE_BLINK_MAX))
        return HASH_smile;
    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "half", "eyeBlinkLeft", EYE_HALF))
        return HASH_half;
    if (b[IDX_eyeWideLeft] > lookup_threshold(t, "surprised", "eyeWideLeft", EYE_SURPRISED))
        return HASH_surprised;
    if (b[IDX_eyeLookDownLeft] > lookup_threshold(t, "down", "eyeLookDownLeft", EYE_DOWN))
        return HASH_down;
    return HASH_normal;
}

uint32_t evaluate_eyes_r(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_eyeBlinkRight] > lookup_threshold(t, "closed", "eyeBlinkRight", EYE_CLOSED))
        return HASH_closed;
    if (b[IDX_eyeSquintRight] > lookup_threshold(t, "smile", "eyeSquintRight", EYE_SMILE)
        && b[IDX_eyeBlinkRight] < lookup_threshold(t, "smile", "eyeBlinkRight", EYE_SMILE_BLINK_MAX))
        return HASH_smile;
    if (b[IDX_eyeBlinkRight] > lookup_threshold(t, "half", "eyeBlinkRight", EYE_HALF))
        return HASH_half;
    if (b[IDX_eyeWideRight] > lookup_threshold(t, "surprised", "eyeWideRight", EYE_SURPRISED))
        return HASH_surprised;
    if (b[IDX_eyeLookDownRight] > lookup_threshold(t, "down", "eyeLookDownRight", EYE_DOWN))
        return HASH_down;
    return HASH_normal;
}

// --- Brows (independent per-side) ---
uint32_t evaluate_brows_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_browDownLeft] > lookup_threshold(t, "angry", "browDownLeft", 0.5f)
        && b[IDX_browInnerUp] < lookup_threshold(t, "angry", "browInnerUp", 0.4f))
        return HASH_angry;
    if (b[IDX_browOuterUpLeft] > lookup_threshold(t, "surprised", "browOuterUpLeft", 0.6f)
        && b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", 0.4f))
        return HASH_surprised;
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", 0.5f)
        && b[IDX_browDownLeft] < lookup_threshold(t, "sad", "browDownLeft", 0.3f))
        return HASH_sad;
    return HASH_normal;
}

uint32_t evaluate_brows_r(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_browDownRight] > lookup_threshold(t, "angry", "browDownRight", 0.5f)
        && b[IDX_browInnerUp] < lookup_threshold(t, "angry", "browInnerUp", 0.4f))
        return HASH_angry;
    if (b[IDX_browOuterUpRight] > lookup_threshold(t, "surprised", "browOuterUpRight", 0.6f)
        && b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", 0.4f))
        return HASH_surprised;
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", 0.5f)
        && b[IDX_browDownRight] < lookup_threshold(t, "sad", "browDownRight", 0.3f))
        return HASH_sad;
    return HASH_normal;
}

// --- Mouth ---
uint32_t evaluate_mouth(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    float mouthSmileDiff = std::abs(b[IDX_mouthSmileLeft] - b[IDX_mouthSmileRight]);
    float mouthSmileMax  = std::max(b[IDX_mouthSmileLeft], b[IDX_mouthSmileRight]);
    float mouthSmileSum  = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float mouthFrownSum  = b[IDX_mouthFrownLeft] + b[IDX_mouthFrownRight];
    float jaw = b[IDX_jawOpen];

    // Overrides
    if (mouthSmileDiff > lookup_threshold(t, "smirk", "mouthSmileDiff", 0.5f)
        && mouthSmileMax > lookup_threshold(t, "smirk", "mouthSmileMax", 0.5f))
        return HASH_smirk;
    if (b[IDX_mouthRollLower] > lookup_threshold(t, "curl", "mouthRollLower", 0.5f)
        || b[IDX_mouthShrugLower] > lookup_threshold(t, "curl", "mouthShrugLower", 0.5f))
        return HASH_curl;

    // Vowels (need jawOpen or lip deformation)
    if (b[IDX_mouthFunnel] > lookup_threshold(t, "o", "mouthFunnel", 0.45f)
        && jaw > lookup_threshold(t, "o", "jawOpen", 0.1f))
        return HASH_o;
    if (b[IDX_mouthPucker] > lookup_threshold(t, "u", "mouthPucker", 0.45f)
        && jaw < lookup_threshold(t, "u", "jawOpen", 0.2f))
        return HASH_u;
    if (b[IDX_mouthStretchLeft] > lookup_threshold(t, "i", "mouthStretchLeft", 0.4f)
        && b[IDX_mouthStretchRight] > lookup_threshold(t, "i", "mouthStretchRight", 0.4f)
        && jaw < lookup_threshold(t, "i", "jawOpen", 0.2f))
        return HASH_i;
    if (mouthSmileSum > lookup_threshold(t, "e", "mouthSmileSum", 0.6f)
        && jaw > lookup_threshold(t, "e", "jawOpen", 0.15f))
        return HASH_e;
    if (jaw > lookup_threshold(t, "a", "jawOpen", 0.4f)
        && jaw <= 0.5f)  // upper bound is structural, not a threshold — allows "open" to be reachable
        return HASH_a;

    // Fallbacks
    if (jaw > lookup_threshold(t, "open", "jawOpen", 0.5f))
        return HASH_open;
    if (jaw > lookup_threshold(t, "half", "jawOpen", 0.15f))
        return HASH_half;
    if (mouthSmileSum > lookup_threshold(t, "smile", "mouthSmileSum", 0.6f)
        && jaw < lookup_threshold(t, "smile", "jawOpen", 0.1f))
        return HASH_smile;
    if (mouthFrownSum > lookup_threshold(t, "sad", "mouthFrownSum", 0.6f))
        return HASH_sad;

    return HASH_closed;  // default = closed/normal
}

// --- Face ---
uint32_t evaluate_face(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_cheekPuff] > lookup_threshold(t, "puff", "cheekPuff", 0.4f))
        return HASH_puff;
    if (b[IDX_jawOpen] > lookup_threshold(t, "open", "jawOpen", 0.5f))
        return HASH_open;
    if (b[IDX_jawOpen] > lookup_threshold(t, "half", "jawOpen", 0.15f))
        return HASH_half;
    if (b[IDX_cheekSquintLeft] > lookup_threshold(t, "smile", "cheekSquintLeft", 0.5f)
        || b[IDX_mouthSmileLeft] > lookup_threshold(t, "smile", "mouthSmileLeft", 0.5f)
        || b[IDX_cheekSquintRight] > lookup_threshold(t, "smile", "cheekSquintRight", 0.5f)
        || b[IDX_mouthSmileRight] > lookup_threshold(t, "smile", "mouthSmileRight", 0.5f))
        return HASH_smile;
    return HASH_normal;
}
