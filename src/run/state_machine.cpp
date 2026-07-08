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

// ── Eyes ──
static constexpr float EYE_CLOSED    = 0.65f;
static constexpr float EYE_HALF      = 0.25f;
static constexpr float EYE_SURPRISED = 0.12f;
static constexpr float EYE_SMILE     = 0.4f;
static constexpr float EYE_SMILE_BLINK_MAX = 0.3f;
static constexpr float EYE_DOWN      = 0.5f;

// ── Brows ──
static constexpr float BROW_ANGRY     = 0.25f;
static constexpr float BROW_SURPRISED = 0.25f;
static constexpr float BROW_SAD       = 0.3f;

// ── Mouth ──
static constexpr float SMIRK_DIFF  = 0.08f;
static constexpr float SMIRK_MAX   = 0.15f;
static constexpr float CURL_ROLL   = 0.1f;
static constexpr float CURL_SHRUG  = 0.15f;
static constexpr float CURL_PUCKER = 0.4f;
static constexpr float MOUTH_FUNNEL  = 0.3f;
static constexpr float MOUTH_PUCKER  = 0.3f;
static constexpr float MOUTH_STRETCH = 0.25f;
static constexpr float MOUTH_E_SMILE = 0.4f;
static constexpr float MOUTH_E_JAW   = 0.25f;  // "e" needs real jaw opening
static constexpr float JAW_OPEN      = 0.35f;
static constexpr float JAW_HALF      = 0.1f;
static constexpr float MOUTH_SMILE   = 0.4f;
static constexpr float MOUTH_SMILE_JAW_MAX = 0.15f;
static constexpr float MOUTH_SAD     = 0.35f;

// ── Face ──
static constexpr float CHEEK_PUFF = 0.25f;
static constexpr float FACE_SMILE = 0.25f;

static uint32_t HASH_closed, HASH_smile, HASH_half, HASH_surprised, HASH_down, HASH_normal;
static uint32_t HASH_angry, HASH_sad;
static uint32_t HASH_smirk, HASH_curl, HASH_o, HASH_u, HASH_i, HASH_e, HASH_open;
static uint32_t HASH_puff;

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
    HASH_open      = fnv1a_32("open");
    HASH_puff      = fnv1a_32("puff");
    hashes_inited = true;
}

// ── Eyes ──
// Priority: closed → half → surprised → smile → down → normal
// "Smile" eyes = anime happy-squint (eyes partially closed while genuinely smiling).
// Requires mouth involvement to distinguish from blink-induced squint.
uint32_t evaluate_eyes_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "closed", "eyeBlinkLeft", EYE_CLOSED))
        return HASH_closed;
    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "half", "eyeBlinkLeft", EYE_HALF))
        return HASH_half;
    if (b[IDX_eyeWideLeft] > lookup_threshold(t, "surprised", "eyeWideLeft", EYE_SURPRISED))
        return HASH_surprised;
    float mouthSmile = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    if (b[IDX_eyeSquintLeft] > lookup_threshold(t, "smile", "eyeSquintLeft", EYE_SMILE)
        && b[IDX_eyeBlinkLeft] < lookup_threshold(t, "smile", "eyeBlinkLeft", EYE_SMILE_BLINK_MAX)
        && mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", 0.3f))
        return HASH_smile;
    if (b[IDX_eyeLookDownLeft] > lookup_threshold(t, "down", "eyeLookDownLeft", EYE_DOWN))
        return HASH_down;
    return HASH_normal;
}

uint32_t evaluate_eyes_r(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_eyeBlinkRight] > lookup_threshold(t, "closed", "eyeBlinkRight", EYE_CLOSED))
        return HASH_closed;
    if (b[IDX_eyeBlinkRight] > lookup_threshold(t, "half", "eyeBlinkRight", EYE_HALF))
        return HASH_half;
    if (b[IDX_eyeWideRight] > lookup_threshold(t, "surprised", "eyeWideRight", EYE_SURPRISED))
        return HASH_surprised;
    float mouthSmile = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    if (b[IDX_eyeSquintRight] > lookup_threshold(t, "smile", "eyeSquintRight", EYE_SMILE)
        && b[IDX_eyeBlinkRight] < lookup_threshold(t, "smile", "eyeBlinkRight", EYE_SMILE_BLINK_MAX)
        && mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", 0.3f))
        return HASH_smile;
    if (b[IDX_eyeLookDownRight] > lookup_threshold(t, "down", "eyeLookDownRight", EYE_DOWN))
        return HASH_down;
    return HASH_normal;
}

// ── Brows ──
// Pure single-parameter triggers — no cross-checks.
uint32_t evaluate_brows_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_browDownLeft] > lookup_threshold(t, "angry", "browDownLeft", BROW_ANGRY))
        return HASH_angry;
    if (b[IDX_browOuterUpLeft] > lookup_threshold(t, "surprised", "browOuterUpLeft", BROW_SURPRISED))
        return HASH_surprised;
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD))
        return HASH_sad;
    return HASH_normal;
}

uint32_t evaluate_brows_r(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_browDownRight] > lookup_threshold(t, "angry", "browDownRight", BROW_ANGRY))
        return HASH_angry;
    if (b[IDX_browOuterUpRight] > lookup_threshold(t, "surprised", "browOuterUpRight", BROW_SURPRISED))
        return HASH_surprised;
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD))
        return HASH_sad;
    return HASH_normal;
}

// ── Mouth ──
// Priority chain (divided into layers):
//   1. Overrides (asymmetric): smirk, curl
//   2. Closed-mouth emotions: sad, smile, closed
//   3. Vowels (jaw+lip shape): o, u, i, e
//   4. Open-mouth fallbacks: open, half
// Closed-mouth emotions (sad/smile) come BEFORE open states because
// you can smile or frown with your mouth shut while jawOpen > 0.
uint32_t evaluate_mouth(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    float mouthSmileDiff = std::abs(b[IDX_mouthSmileLeft] - b[IDX_mouthSmileRight]);
    float mouthSmileMax  = std::max(b[IDX_mouthSmileLeft], b[IDX_mouthSmileRight]);
    float mouthSmileSum  = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float mouthFrownSum  = b[IDX_mouthFrownLeft] + b[IDX_mouthFrownRight];
    float jaw = b[IDX_jawOpen];

    // Layer 1: Overrides — asymmetric expressions
    if (mouthSmileDiff > lookup_threshold(t, "smirk", "mouthSmileDiff", SMIRK_DIFF)
        && mouthSmileMax > lookup_threshold(t, "smirk", "mouthSmileMax", SMIRK_MAX))
        return HASH_smirk;
    if (b[IDX_mouthRollLower] > lookup_threshold(t, "curl", "mouthRollLower", CURL_ROLL)
        || b[IDX_mouthShrugLower] > lookup_threshold(t, "curl", "mouthShrugLower", CURL_SHRUG)
        || b[IDX_mouthPucker] > lookup_threshold(t, "curl", "mouthPucker", CURL_PUCKER))
        return HASH_curl;

    // Layer 2: Closed-mouth emotions (independent of jawOpen)
    if (mouthFrownSum > lookup_threshold(t, "sad", "mouthFrownSum", MOUTH_SAD))
        return HASH_sad;
    if (mouthSmileSum > lookup_threshold(t, "smile", "mouthSmileSum", MOUTH_SMILE)
        && jaw < lookup_threshold(t, "smile", "jawOpen", MOUTH_SMILE_JAW_MAX))
        return HASH_smile;

    // Layer 2.5: Vowels with shape + jaw
    if (b[IDX_mouthFunnel] > lookup_threshold(t, "o", "mouthFunnel", MOUTH_FUNNEL)
        && jaw > lookup_threshold(t, "o", "jawOpen", 0.1f))
        return HASH_o;
    if (b[IDX_mouthPucker] > lookup_threshold(t, "u", "mouthPucker", MOUTH_PUCKER)
        && jaw < lookup_threshold(t, "u", "jawOpen", 0.25f))
        return HASH_u;
    if (b[IDX_mouthStretchLeft] > lookup_threshold(t, "i", "mouthStretchLeft", MOUTH_STRETCH)
        && b[IDX_mouthStretchRight] > lookup_threshold(t, "i", "mouthStretchRight", MOUTH_STRETCH)
        && jaw < lookup_threshold(t, "i", "jawOpen", 0.2f))
        return HASH_i;
    // "e" needs real jaw opening (> 0.25) to not intercept closed-mouth smiles
    if (mouthSmileSum > lookup_threshold(t, "e", "mouthSmileSum", MOUTH_E_SMILE)
        && jaw > lookup_threshold(t, "e", "jawOpen", MOUTH_E_JAW))
        return HASH_e;

    // Layer 3: Open-mouth fallbacks (generic size-based)
    if (jaw > lookup_threshold(t, "open", "jawOpen", JAW_OPEN))
        return HASH_open;
    if (jaw > lookup_threshold(t, "half", "jawOpen", JAW_HALF))
        return HASH_half;

    return HASH_closed;
}

// ── Face ──
// puff → open → half → smile (only when eyes fully open)
uint32_t evaluate_face(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_cheekPuff] > lookup_threshold(t, "puff", "cheekPuff", CHEEK_PUFF))
        return HASH_puff;
    if (b[IDX_jawOpen] > lookup_threshold(t, "open", "jawOpen", JAW_OPEN))
        return HASH_open;
    if (b[IDX_jawOpen] > lookup_threshold(t, "half", "jawOpen", JAW_HALF))
        return HASH_half;
    // Face smile only when eyes are fully normal — not blinking AND not squinting.
    // This prevents face smile from showing during eye-smile (happy squint) or eye-closed.
    bool eyes_normal = b[IDX_eyeBlinkLeft] < 0.15f && b[IDX_eyeBlinkRight] < 0.15f
                    && b[IDX_eyeSquintLeft] < 0.3f && b[IDX_eyeSquintRight] < 0.3f;
    if (eyes_normal
        && (b[IDX_cheekSquintLeft] > lookup_threshold(t, "smile", "cheekSquintLeft", FACE_SMILE)
            || b[IDX_mouthSmileLeft] > lookup_threshold(t, "smile", "mouthSmileLeft", FACE_SMILE)
            || b[IDX_cheekSquintRight] > lookup_threshold(t, "smile", "cheekSquintRight", FACE_SMILE)
            || b[IDX_mouthSmileRight] > lookup_threshold(t, "smile", "mouthSmileRight", FACE_SMILE)))
        return HASH_smile;
    return HASH_normal;
}
