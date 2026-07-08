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

// --- Default thresholds ---
// Eyes
static constexpr float EYE_CLOSED    = 0.8f;
static constexpr float EYE_SMILE     = 0.6f;
static constexpr float EYE_HALF      = 0.3f;
static constexpr float EYE_SURPRISED = 0.15f;
static constexpr float EYE_DOWN      = 0.6f;
static constexpr float EYE_SMILE_BLINK_MAX = 0.15f;

// Brows
static constexpr float BROW_ANGRY     = 0.35f;
static constexpr float BROW_SURPRISED = 0.35f;
static constexpr float BROW_SAD       = 0.4f;

// Mouth
static constexpr float SMIRK_DIFF      = 0.15f;
static constexpr float SMIRK_MAX       = 0.25f;
static constexpr float CURL_ROLL       = 0.2f;
static constexpr float CURL_PUCKER     = 0.5f;
static constexpr float MOUTH_FUNNEL    = 0.35f;
static constexpr float MOUTH_PUCKER    = 0.35f;
static constexpr float MOUTH_STRETCH   = 0.3f;
static constexpr float MOUTH_E_SMILE   = 0.5f;
static constexpr float JAW_A_LOW       = 0.25f;
static constexpr float JAW_A_HIGH      = 0.5f;
static constexpr float JAW_OPEN        = 0.5f;
static constexpr float JAW_HALF        = 0.12f;
static constexpr float MOUTH_SMILE     = 0.5f;
static constexpr float MOUTH_SAD       = 0.5f;

// Face
static constexpr float CHEEK_PUFF     = 0.3f;
static constexpr float FACE_SMILE     = 0.3f;

static uint32_t HASH_closed, HASH_smile, HASH_half, HASH_surprised, HASH_down, HASH_normal;
static uint32_t HASH_angry, HASH_sad;
static uint32_t HASH_smirk, HASH_curl, HASH_o, HASH_u, HASH_i, HASH_e, HASH_a, HASH_open;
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
    HASH_a         = fnv1a_32("a");
    HASH_open      = fnv1a_32("open");
    HASH_puff      = fnv1a_32("puff");
    hashes_inited = true;
}

// ── Eyes ──
// Priority: closed → half → surprised → smile → down → normal
// smile requires mouth smile too (prevents blink false-positive)
uint32_t evaluate_eyes_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "closed", "eyeBlinkLeft", EYE_CLOSED))
        return HASH_closed;
    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "half", "eyeBlinkLeft", EYE_HALF))
        return HASH_half;
    if (b[IDX_eyeWideLeft] > lookup_threshold(t, "surprised", "eyeWideLeft", EYE_SURPRISED))
        return HASH_surprised;
    // Smile eyes require mouth smile too — prevents blink/squint false positives
    float mouthSmile = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    if (b[IDX_eyeSquintLeft] > lookup_threshold(t, "smile", "eyeSquintLeft", EYE_SMILE)
        && b[IDX_eyeBlinkLeft] < lookup_threshold(t, "smile", "eyeBlinkLeft", EYE_SMILE_BLINK_MAX)
        && mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", MOUTH_E_SMILE))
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
        && mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", MOUTH_E_SMILE))
        return HASH_smile;
    if (b[IDX_eyeLookDownRight] > lookup_threshold(t, "down", "eyeLookDownRight", EYE_DOWN))
        return HASH_down;
    return HASH_normal;
}

// ── Brows (independent per-side) ──
// Removed mutual-exclusion checks: brows are naturally linked, strict
// exclusion causes false negatives. Each state checks only its own
// primary activation parameter.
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
// Priority: smirk → curl → o → u → i → e → a → open → half → smile → sad → closed
uint32_t evaluate_mouth(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    float mouthSmileDiff = std::abs(b[IDX_mouthSmileLeft] - b[IDX_mouthSmileRight]);
    float mouthSmileMax  = std::max(b[IDX_mouthSmileLeft], b[IDX_mouthSmileRight]);
    float mouthSmileSum  = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float mouthFrownSum  = b[IDX_mouthFrownLeft] + b[IDX_mouthFrownRight];
    float jaw = b[IDX_jawOpen];
    float jawNarrow = b[IDX_mouthFunnel] + b[IDX_mouthPucker];

    // Overrides: asymmetric expressions
    if (mouthSmileDiff > lookup_threshold(t, "smirk", "mouthSmileDiff", SMIRK_DIFF)
        && mouthSmileMax > lookup_threshold(t, "smirk", "mouthSmileMax", SMIRK_MAX))
        return HASH_smirk;
    if (b[IDX_mouthRollLower] > lookup_threshold(t, "curl", "mouthRollLower", CURL_ROLL)
        || b[IDX_mouthShrugLower] > lookup_threshold(t, "curl", "mouthShrugLower", CURL_ROLL)
        || b[IDX_mouthPucker] > lookup_threshold(t, "curl", "mouthPucker", CURL_PUCKER))
        return HASH_curl;

    // Vowels — require jaw opening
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
    if (mouthSmileSum > lookup_threshold(t, "e", "mouthSmileSum", MOUTH_E_SMILE)
        && jaw > lookup_threshold(t, "e", "jawOpen", 0.1f))
        return HASH_e;

    // "a" — pure open, no lip deformation
    if (jaw > lookup_threshold(t, "a", "jawOpen", JAW_A_LOW)
        && jaw < lookup_threshold(t, "a_max", "jawOpen", JAW_A_HIGH)
        && jawNarrow < 0.4f)  // not simultaneously funneling/puckering
        return HASH_a;

    // Fallbacks — openness
    if (jaw >= lookup_threshold(t, "open", "jawOpen", JAW_OPEN))
        return HASH_open;
    if (jaw > lookup_threshold(t, "half", "jawOpen", JAW_HALF))
        return HASH_half;

    // Static emotions
    if (mouthSmileSum > lookup_threshold(t, "smile", "mouthSmileSum", MOUTH_SMILE)
        && jaw < lookup_threshold(t, "smile", "jawOpen", 0.1f))
        return HASH_smile;
    if (mouthFrownSum > lookup_threshold(t, "sad", "mouthFrownSum", MOUTH_SAD))
        return HASH_sad;

    return HASH_closed;
}

// ── Face ──
// Face smile only triggers when eyes are open (prevents blink false-positive)
uint32_t evaluate_face(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_cheekPuff] > lookup_threshold(t, "puff", "cheekPuff", CHEEK_PUFF))
        return HASH_puff;
    if (b[IDX_jawOpen] > lookup_threshold(t, "open", "jawOpen", JAW_OPEN))
        return HASH_open;
    if (b[IDX_jawOpen] > lookup_threshold(t, "half", "jawOpen", JAW_HALF))
        return HASH_half;
    bool eyes_open = b[IDX_eyeBlinkLeft] < 0.2f && b[IDX_eyeBlinkRight] < 0.2f;
    if (eyes_open
        && (b[IDX_cheekSquintLeft] > lookup_threshold(t, "smile", "cheekSquintLeft", FACE_SMILE)
            || b[IDX_mouthSmileLeft] > lookup_threshold(t, "smile", "mouthSmileLeft", FACE_SMILE)
            || b[IDX_cheekSquintRight] > lookup_threshold(t, "smile", "cheekSquintRight", FACE_SMILE)
            || b[IDX_mouthSmileRight] > lookup_threshold(t, "smile", "mouthSmileRight", FACE_SMILE)))
        return HASH_smile;
    return HASH_normal;
}
