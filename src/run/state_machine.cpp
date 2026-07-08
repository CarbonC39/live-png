#include "run/state_machine.h"
#include "common/hash.h"
#include <algorithm>
#include <cmath>
#include <string_view>

// Constexpr FNV-1a hash for compile-time evaluation
constexpr uint32_t fnv1a_32_ct(std::string_view s) {
    uint32_t hash = 2166136261u;
    for (char c : s) {
        hash ^= static_cast<uint32_t>(c);
        hash *= 16777619u;
    }
    return hash;
}

static constexpr uint32_t HASH_CLOSED    = fnv1a_32_ct("closed");
static constexpr uint32_t HASH_SMILE     = fnv1a_32_ct("smile");
static constexpr uint32_t HASH_HALF      = fnv1a_32_ct("half");
static constexpr uint32_t HASH_SURPRISED = fnv1a_32_ct("surprised");
static constexpr uint32_t HASH_DOWN      = fnv1a_32_ct("down");
static constexpr uint32_t HASH_NORMAL    = fnv1a_32_ct("normal");
static constexpr uint32_t HASH_ANGRY     = fnv1a_32_ct("angry");
static constexpr uint32_t HASH_SAD       = fnv1a_32_ct("sad");
static constexpr uint32_t HASH_SMIRK_L   = fnv1a_32_ct("smirk_l");
static constexpr uint32_t HASH_SMIRK_R   = fnv1a_32_ct("smirk_r");
static constexpr uint32_t HASH_CURL_L    = fnv1a_32_ct("curl_l");
static constexpr uint32_t HASH_CURL_R    = fnv1a_32_ct("curl_r");
static constexpr uint32_t HASH_O         = fnv1a_32_ct("o");
static constexpr uint32_t HASH_U         = fnv1a_32_ct("u");
static constexpr uint32_t HASH_I         = fnv1a_32_ct("i");
static constexpr uint32_t HASH_E         = fnv1a_32_ct("e");
static constexpr uint32_t HASH_A         = fnv1a_32_ct("a");
static constexpr uint32_t HASH_OPEN      = fnv1a_32_ct("open");
static constexpr uint32_t HASH_PUFF      = fnv1a_32_ct("puff");

void init_debounce_states(std::vector<DebounceState>& states, size_t count) {
    states.resize(count);
    for (auto& s : states) {
        s.current_hash = 0;
        s.target_hash  = 0;
        s.last_change_ms = 0;
    }
}

float lookup_threshold(const std::unordered_map<std::string, ParamThresholds>& t,
                       const char* state, const char* param, float def) {
    auto st = t.find(state);
    if (st == t.end()) return def;
    auto it = st->second.values.find(param);
    if (it == st->second.values.end()) return def;
    return it->second;
}

// ── Thresholds ──
static constexpr float EYE_CLOSED    = 0.45f;
static constexpr float EYE_HALF      = 0.20f;
static constexpr float EYE_SURPRISED = 0.15f;
static constexpr float EYE_SMILE     = 0.25f; // Lowered to allow natural smiles
static constexpr float EYE_DOWN      = 0.30f;

static constexpr float BROW_ANGRY     = 0.30f;
static constexpr float BROW_SURPRISED = 0.20f;
static constexpr float BROW_SAD       = 0.20f;

static constexpr float MOUTH_FUNNEL = 0.20f;
static constexpr float MOUTH_PUCKER = 0.25f;
static constexpr float JAW_HALF     = 0.15f;
static constexpr float JAW_OPEN     = 0.20f;
static constexpr float JAW_A        = 0.45f;
static constexpr float MOUTH_SMILE  = 0.15f;

// ── Eyes ──
uint32_t evaluate_eyes_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    float mouthSmile = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];

    // Check smile before closed/half. Smiling naturally closes eyes slightly.
    if (b[IDX_eyeSquintLeft] > lookup_threshold(t, "smile", "eyeSquintLeft", EYE_SMILE) &&
        mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", 0.3f)) {
        return HASH_SMILE;
    }

    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "closed", "eyeBlinkLeft", EYE_CLOSED))
        return HASH_CLOSED;

    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "half", "eyeBlinkLeft", EYE_HALF))
        return HASH_HALF;

    if (b[IDX_eyeWideLeft] > lookup_threshold(t, "surprised", "eyeWideLeft", EYE_SURPRISED) ||
        b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", 0.20f) ||
       (b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", 0.10f) && b[IDX_eyeWideLeft] > 0.05f))
        return HASH_SURPRISED;

    if (b[IDX_eyeLookDownLeft] > lookup_threshold(t, "down", "eyeLookDownLeft", EYE_DOWN))
        return HASH_DOWN;

    return HASH_NORMAL;
}

uint32_t evaluate_eyes_r(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    float mouthSmile = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];

    if (b[IDX_eyeSquintRight] > lookup_threshold(t, "smile", "eyeSquintRight", EYE_SMILE) &&
        mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", 0.3f)) {
        return HASH_SMILE;
    }

    if (b[IDX_eyeBlinkRight] > lookup_threshold(t, "closed", "eyeBlinkRight", EYE_CLOSED))
        return HASH_CLOSED;

    if (b[IDX_eyeBlinkRight] > lookup_threshold(t, "half", "eyeBlinkRight", EYE_HALF))
        return HASH_HALF;

    if (b[IDX_eyeWideRight] > lookup_threshold(t, "surprised", "eyeWideRight", EYE_SURPRISED) ||
        b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", 0.20f) ||
       (b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", 0.10f) && b[IDX_eyeWideRight] > 0.05f))
        return HASH_SURPRISED;

    if (b[IDX_eyeLookDownRight] > lookup_threshold(t, "down", "eyeLookDownRight", EYE_DOWN))
        return HASH_DOWN;

    return HASH_NORMAL;
}

// ── Brows ──
uint32_t evaluate_brows_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    if (b[IDX_browDownLeft] > lookup_threshold(t, "angry", "browDownLeft", BROW_ANGRY))
        return HASH_ANGRY;
    if (b[IDX_browOuterUpLeft] > lookup_threshold(t, "surprised", "browOuterUpLeft", BROW_SURPRISED) ||
        b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", BROW_SURPRISED))
        return HASH_SURPRISED;
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD))
        return HASH_SAD;
    return HASH_NORMAL;
}

uint32_t evaluate_brows_r(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    if (b[IDX_browDownRight] > lookup_threshold(t, "angry", "browDownRight", BROW_ANGRY))
        return HASH_ANGRY;
    if (b[IDX_browOuterUpRight] > lookup_threshold(t, "surprised", "browOuterUpRight", BROW_SURPRISED) ||
        b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", BROW_SURPRISED))
        return HASH_SURPRISED;
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD))
        return HASH_SAD;
    return HASH_NORMAL;
}

// ── Mouth ──
// Priority: Smirk/Curl (asym LR) → U/O (Z-axis) → Smile/I/E (X-axis)
//           → A/OPEN/HALF (Y-axis) → Sad → Closed
uint32_t evaluate_mouth(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    float mouthSmileSum  = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float mFunnel        = b[IDX_mouthFunnel];
    float mPucker        = b[IDX_mouthPucker];
    float mStretch       = b[IDX_mouthStretchLeft] + b[IDX_mouthStretchRight];
    float jaw            = b[IDX_jawOpen];
    float smileL         = b[IDX_mouthSmileLeft];
    float smileR         = b[IDX_mouthSmileRight];
    float frownL         = b[IDX_mouthFrownLeft];
    float frownR         = b[IDX_mouthFrownRight];

    // 1. Asymmetric overrides (LR) — strongest expression
    float smileMax = std::max(smileL, smileR);
    float smileMin = std::min(smileL, smileR);
    if ((smileMax - smileMin) > 0.15f && smileMax > 0.20f && jaw < 0.25f)
        return (smileL > smileR) ? HASH_SMIRK_L : HASH_SMIRK_R;
    if ((frownL > 0.08f || frownR > 0.08f) && jaw < 0.25f)
        return (frownL > frownR) ? HASH_CURL_L : HASH_CURL_R;

    // 2. Z-axis — deep lip shapes (pucker/funnel)
    if (mPucker > lookup_threshold(t, "u", "pucker", MOUTH_PUCKER) && jaw < 0.15f)
        return HASH_U;
    if (mFunnel > lookup_threshold(t, "o", "funnel", MOUTH_FUNNEL) && jaw > 0.05f && jaw < 0.25f)
        return HASH_O;

    // 3. X-axis — horizontal stretch (smile, I, E)
    if (mouthSmileSum > lookup_threshold(t, "smile", "smileSum", MOUTH_SMILE)) {
        if (jaw < 0.15f) return HASH_SMILE;
    }
    if (mStretch > 0.25f && mouthSmileSum < 0.20f) {
        if (jaw < 0.10f) return HASH_I;
        if (jaw >= 0.10f && jaw < 0.22f) return HASH_E;
    }

    // 4. Y-axis — pure jaw openness
    if (jaw > lookup_threshold(t, "a", "jawOpen", JAW_A))
        return HASH_A;
    if (jaw > lookup_threshold(t, "open", "jawOpen", JAW_OPEN))
        return HASH_OPEN;
    if (jaw > lookup_threshold(t, "half", "jawOpen", JAW_HALF) || mStretch > 0.20f)
        return HASH_HALF;

    // 5. Sad / Closed
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD))
        return HASH_SAD;
    return HASH_CLOSED;
}

// ── Face ──
uint32_t evaluate_face(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    if (b[IDX_cheekPuff] > lookup_threshold(t, "puff", "cheekPuff", 0.50f))
        return HASH_PUFF;

    if (b[IDX_jawOpen] > lookup_threshold(t, "open", "jawOpen", 0.20f))
        return HASH_OPEN;

    if (b[IDX_jawOpen] > lookup_threshold(t, "half", "jawOpen", 0.12f))
        return HASH_HALF;

    // Face smile only when eyes are fully open (no blink, no squint)
    bool eyes_open = b[IDX_eyeBlinkLeft] < 0.15f && b[IDX_eyeBlinkRight] < 0.15f
                  && b[IDX_eyeSquintLeft] < 0.25f && b[IDX_eyeSquintRight] < 0.25f;
    if (eyes_open &&
        (b[IDX_cheekSquintLeft] > lookup_threshold(t, "smile", "csL", 0.30f) ||
         b[IDX_mouthSmileLeft] > lookup_threshold(t, "smile", "msL", 0.30f) ||
         b[IDX_cheekSquintRight] > lookup_threshold(t, "smile", "csR", 0.30f) ||
         b[IDX_mouthSmileRight] > lookup_threshold(t, "smile", "msR", 0.30f))) {
        return HASH_SMILE;
    }

    return HASH_NORMAL;
}
