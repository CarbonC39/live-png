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

uint32_t evaluate_eyes_l(const float b[]) {
    init_state_hashes();
    if (b[IDX_eyeBlinkLeft] > EYE_CLOSED)
        return HASH_closed;
    if (b[IDX_eyeSquintLeft] > EYE_SMILE && b[IDX_eyeBlinkLeft] < EYE_SMILE_BLINK_MAX)
        return HASH_smile;
    if (b[IDX_eyeBlinkLeft] > EYE_HALF)
        return HASH_half;
    if (b[IDX_eyeWideLeft] > EYE_SURPRISED)
        return HASH_surprised;
    if (b[IDX_eyeLookDownLeft] > EYE_DOWN)
        return HASH_down;
    return HASH_normal;
}

uint32_t evaluate_eyes_r(const float b[]) {
    init_state_hashes();
    if (b[IDX_eyeBlinkRight] > EYE_CLOSED)
        return HASH_closed;
    if (b[IDX_eyeSquintRight] > EYE_SMILE && b[IDX_eyeBlinkRight] < EYE_SMILE_BLINK_MAX)
        return HASH_smile;
    if (b[IDX_eyeBlinkRight] > EYE_HALF)
        return HASH_half;
    if (b[IDX_eyeWideRight] > EYE_SURPRISED)
        return HASH_surprised;
    if (b[IDX_eyeLookDownRight] > EYE_DOWN)
        return HASH_down;
    return HASH_normal;
}

// --- Brows (independent per-side) ---
uint32_t evaluate_brows_l(const float b[]) {
    init_state_hashes();
    if (b[IDX_browDownLeft] > 0.5f && b[IDX_browInnerUp] < 0.4f)
        return HASH_angry;
    if (b[IDX_browOuterUpLeft] > 0.6f && b[IDX_browInnerUp] > 0.4f)
        return HASH_surprised;
    if (b[IDX_browInnerUp] > 0.5f && b[IDX_browDownLeft] < 0.3f)
        return HASH_sad;
    return HASH_normal;
}

uint32_t evaluate_brows_r(const float b[]) {
    init_state_hashes();
    if (b[IDX_browDownRight] > 0.5f && b[IDX_browInnerUp] < 0.4f)
        return HASH_angry;
    if (b[IDX_browOuterUpRight] > 0.6f && b[IDX_browInnerUp] > 0.4f)
        return HASH_surprised;
    if (b[IDX_browInnerUp] > 0.5f && b[IDX_browDownRight] < 0.3f)
        return HASH_sad;
    return HASH_normal;
}

// --- Mouth ---
uint32_t evaluate_mouth(const float b[]) {
    init_state_hashes();
    float mouthSmileDiff = std::abs(b[IDX_mouthSmileLeft] - b[IDX_mouthSmileRight]);
    float mouthSmileMax  = std::max(b[IDX_mouthSmileLeft], b[IDX_mouthSmileRight]);
    float mouthSmileSum  = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float mouthFrownSum  = b[IDX_mouthFrownLeft] + b[IDX_mouthFrownRight];
    float jaw = b[IDX_jawOpen];

    // Overrides
    if (mouthSmileDiff > 0.5f && mouthSmileMax > 0.5f)  return HASH_smirk;
    if (b[IDX_mouthRollLower] > 0.5f || b[IDX_mouthShrugLower] > 0.5f) return HASH_curl;

    // Vowels (need jawOpen or lip deformation)
    if (b[IDX_mouthFunnel] > 0.45f && jaw > 0.1f)             return HASH_o;
    if (b[IDX_mouthPucker] > 0.45f && jaw < 0.2f)            return HASH_u;
    if (b[IDX_mouthStretchLeft] > 0.4f && b[IDX_mouthStretchRight] > 0.4f && jaw < 0.2f)
        return HASH_i;
    if (mouthSmileSum > 0.6f && jaw > 0.15f)                  return HASH_e;
    if (jaw > 0.4f && jaw <= 0.5f)                             return HASH_a;

    // Fallbacks
    if (jaw > 0.5f)              return HASH_open;
    if (jaw > 0.15f)             return HASH_half;
    if (mouthSmileSum > 0.6f && jaw < 0.1f) return HASH_smile;
    if (mouthFrownSum > 0.6f)    return HASH_sad;

    return HASH_closed;  // default = closed/normal
}

// --- Face ---
uint32_t evaluate_face(const float b[]) {
    init_state_hashes();
    if (b[IDX_cheekPuff] > 0.4f) return HASH_puff;
    if (b[IDX_jawOpen] > 0.5f)  return HASH_open;
    if (b[IDX_jawOpen] > 0.15f) return HASH_half;
    if (b[IDX_cheekSquintLeft] > 0.5f || b[IDX_mouthSmileLeft] > 0.5f) return HASH_smile;
    return HASH_normal;
}
