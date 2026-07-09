#include "run/state_machine.h"
#include "common/hash.h"
#include "common/logger.h"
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
static constexpr float EYE_SURPRISED = 0.20f; // Calibrated: eyeWide max 0.038 in data
static constexpr float EYE_SMILE     = 0.25f; // Lowered to allow natural smiles
static constexpr float EYE_DOWN      = 0.30f;

static constexpr float BROW_ANGRY     = 0.25f;
static constexpr float BROW_SURPRISED = 0.20f; // Calibrated: browInnerUp max ~0.115
static constexpr float BROW_SAD       = 0.20f; // Raised to avoid neutral (0.115) false trigger

static constexpr float MOUTH_FUNNEL = 0.10f; // Calibrated: funnel max 0.142 in data
static constexpr float MOUTH_PUCKER = 0.10f; // Calibrated: pucker max 0.211 in data
static constexpr float JAW_HALF     = 0.15f;
static constexpr float JAW_OPEN     = 0.20f;
static constexpr float JAW_A        = 0.40f;
static constexpr float MOUTH_SMILE  = 0.20f;

// ── Eyes ──
static int g_sm_debug_skip = 0; // throttling counter shared across evaluators

uint32_t evaluate_eyes_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    float blink    = b[IDX_eyeBlinkLeft];
    float wide     = b[IDX_eyeWideLeft];
    float squint   = b[IDX_eyeSquintLeft];
    float lookDown = b[IDX_eyeLookDownLeft];
    float mouthSmile = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float browUp   = b[IDX_browInnerUp];
    float jaw      = b[IDX_jawOpen];

    // Check smile before closed/half. Smiling naturally closes eyes slightly.
    if (squint > lookup_threshold(t, "smile", "eyeSquintLeft", EYE_SMILE) &&
        mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", 0.3f)) {
        LOG_DEBUG("[eyes_l] smile (squint=%.3f mouthSmile=%.3f)", squint, mouthSmile);
        return HASH_SMILE;
    }

    if (blink > lookup_threshold(t, "closed", "eyeBlinkLeft", EYE_CLOSED)) {
        LOG_DEBUG("[eyes_l] closed (blink=%.3f)", blink);
        return HASH_CLOSED;
    }

    if (blink > lookup_threshold(t, "half", "eyeBlinkLeft", EYE_HALF)) {
        LOG_DEBUG("[eyes_l] half (blink=%.3f)", blink);
        return HASH_HALF;
    }

    if (wide > lookup_threshold(t, "surprised", "eyeWideLeft", EYE_SURPRISED) ||
        (browUp > 0.08f && jaw > 0.08f) ||
        (browUp > 0.08f && blink < 0.10f)) {
        LOG_DEBUG("[eyes_l] surprised (wide=%.3f browUp=%.3f jaw=%.3f blink=%.3f)", wide, browUp, jaw, blink);
        return HASH_SURPRISED;
    }

    if (lookDown > lookup_threshold(t, "down", "eyeLookDownLeft", EYE_DOWN)) {
        LOG_DEBUG("[eyes_l] down (lookDown=%.3f)", lookDown);
        return HASH_DOWN;
    }

    if (++g_sm_debug_skip % 60 == 0)
        LOG_DEBUG("[eyes_l] normal (blink=%.3f wide=%.3f squint=%.3f lookDown=%.3f browUp=%.3f mouthSmile=%.3f)",
                  blink, wide, squint, lookDown, browUp, mouthSmile);
    return HASH_NORMAL;
}

uint32_t evaluate_eyes_r(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    float blink    = b[IDX_eyeBlinkRight];
    float wide     = b[IDX_eyeWideRight];
    float squint   = b[IDX_eyeSquintRight];
    float lookDown = b[IDX_eyeLookDownRight];
    float mouthSmile = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float browUp   = b[IDX_browInnerUp];
    float jaw      = b[IDX_jawOpen];

    if (squint > lookup_threshold(t, "smile", "eyeSquintRight", EYE_SMILE) &&
        mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", 0.3f)) {
        LOG_DEBUG("[eyes_r] smile (squint=%.3f mouthSmile=%.3f)", squint, mouthSmile);
        return HASH_SMILE;
    }

    if (blink > lookup_threshold(t, "closed", "eyeBlinkRight", EYE_CLOSED)) {
        LOG_DEBUG("[eyes_r] closed (blink=%.3f)", blink);
        return HASH_CLOSED;
    }

    if (blink > lookup_threshold(t, "half", "eyeBlinkRight", EYE_HALF)) {
        LOG_DEBUG("[eyes_r] half (blink=%.3f)", blink);
        return HASH_HALF;
    }

    if (wide > lookup_threshold(t, "surprised", "eyeWideRight", EYE_SURPRISED) ||
        (browUp > 0.08f && jaw > 0.08f) ||
        (browUp > 0.08f && blink < 0.10f)) {
        LOG_DEBUG("[eyes_r] surprised (wide=%.3f browUp=%.3f jaw=%.3f blink=%.3f)", wide, browUp, jaw, blink);
        return HASH_SURPRISED;
    }

    if (lookDown > lookup_threshold(t, "down", "eyeLookDownRight", EYE_DOWN)) {
        LOG_DEBUG("[eyes_r] down (lookDown=%.3f)", lookDown);
        return HASH_DOWN;
    }

    if (++g_sm_debug_skip % 60 == 0)
        LOG_DEBUG("[eyes_r] normal (blink=%.3f wide=%.3f squint=%.3f lookDown=%.3f browUp=%.3f mouthSmile=%.3f)",
                  blink, wide, squint, lookDown, browUp, mouthSmile);
    return HASH_NORMAL;
}

// ── Brows ──
uint32_t evaluate_brows_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    float downL    = b[IDX_browDownLeft];
    float downR    = b[IDX_browDownRight];
    float outerUpL = b[IDX_browOuterUpLeft];
    float innerUp  = b[IDX_browInnerUp];
    float jaw      = b[IDX_jawOpen];
    float blink    = b[IDX_eyeBlinkLeft];

    if (downL > lookup_threshold(t, "angry", "browDownLeft", BROW_ANGRY)) {
        LOG_DEBUG("[brows_l] angry (downL=%.3f downR=%.3f)", downL, downR);
        return HASH_ANGRY;
    }
    if (outerUpL > lookup_threshold(t, "surprised", "browOuterUpLeft", BROW_SURPRISED) ||
        innerUp > lookup_threshold(t, "surprised", "browInnerUp", BROW_SURPRISED) ||
        (jaw > 0.15f && blink < 0.10f)) {
        LOG_DEBUG("[brows_l] surprised (outerUpL=%.3f innerUp=%.3f jaw=%.3f blink=%.3f)", outerUpL, innerUp, jaw, blink);
        return HASH_SURPRISED;
    }
    if (innerUp > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD)) {
        LOG_DEBUG("[brows_l] sad (innerUp=%.3f)", innerUp);
        return HASH_SAD;
    }

    if (++g_sm_debug_skip % 60 == 0)
        LOG_DEBUG("[brows_l] normal (downL=%.3f downR=%.3f outerUpL=%.3f innerUp=%.3f jaw=%.3f blink=%.3f)",
                  downL, downR, outerUpL, innerUp, jaw, blink);
    return HASH_NORMAL;
}

uint32_t evaluate_brows_r(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    float downR    = b[IDX_browDownRight];
    float downL    = b[IDX_browDownLeft];
    float outerUpR = b[IDX_browOuterUpRight];
    float innerUp  = b[IDX_browInnerUp];
    float jaw      = b[IDX_jawOpen];
    float blink    = b[IDX_eyeBlinkRight];

    if (downR > lookup_threshold(t, "angry", "browDownRight", BROW_ANGRY)) {
        LOG_DEBUG("[brows_r] angry (downL=%.3f downR=%.3f)", downL, downR);
        return HASH_ANGRY;
    }
    if (outerUpR > lookup_threshold(t, "surprised", "browOuterUpRight", BROW_SURPRISED) ||
        innerUp > lookup_threshold(t, "surprised", "browInnerUp", BROW_SURPRISED) ||
        (jaw > 0.15f && blink < 0.10f)) {
        LOG_DEBUG("[brows_r] surprised (outerUpR=%.3f innerUp=%.3f jaw=%.3f blink=%.3f)", outerUpR, innerUp, jaw, blink);
        return HASH_SURPRISED;
    }
    if (innerUp > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD)) {
        LOG_DEBUG("[brows_r] sad (innerUp=%.3f)", innerUp);
        return HASH_SAD;
    }

    if (++g_sm_debug_skip % 60 == 0)
        LOG_DEBUG("[brows_r] normal (downL=%.3f downR=%.3f outerUpR=%.3f innerUp=%.3f jaw=%.3f blink=%.3f)",
                  downL, downR, outerUpR, innerUp, jaw, blink);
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
    float browUp         = b[IDX_browInnerUp];

    // 1. Asymmetric overrides (LR) — strongest expression
    float smileMax = std::max(smileL, smileR);
    float smileMin = std::min(smileL, smileR);
    if ((smileMax - smileMin) > 0.12f && smileMax > 0.15f && jaw < 0.25f) {
        bool is_l = smileL > smileR;
        LOG_DEBUG("[mouth] smirk_%c (smileL=%.3f smileR=%.3f jaw=%.3f)", is_l?'l':'r', smileL, smileR, jaw);
        return is_l ? HASH_SMIRK_L : HASH_SMIRK_R;
    }
    if (((frownL > 0.1f && frownR < 0.12f) || (frownR > 0.1f && frownL < 0.1f)) && jaw < 0.25f) {
        bool is_l = frownL > frownR;
        LOG_DEBUG("[mouth] curl_%c (frownL=%.3f frownR=%.3f jaw=%.3f)", is_l?'l':'r', frownL, frownR, jaw);
        return is_l ? HASH_CURL_L : HASH_CURL_R;
    }

    // 2. Z-axis — deep lip shapes (pucker/funnel)
    if (mPucker > lookup_threshold(t, "u", "pucker", MOUTH_PUCKER) && jaw < 0.15f) {
        LOG_DEBUG("[mouth] u (pucker=%.3f jaw=%.3f)", mPucker, jaw);
        return HASH_U;
    }
    if (mStretch > 0.20f && mouthSmileSum < 0.40f) {
        if (jaw < 0.15f) {
            LOG_DEBUG("[mouth] i (stretch=%.3f mouthSmileSum=%.3f jaw=%.3f)", mStretch, mouthSmileSum, jaw);
            return HASH_I;
        }
        if (jaw >= 0.10f && jaw < 0.22f) {
            LOG_DEBUG("[mouth] e (stretch=%.3f mouthSmileSum=%.3f jaw=%.3f)", mStretch, mouthSmileSum, jaw);
            return HASH_E;
        }
    }

    if (mFunnel > lookup_threshold(t, "o", "funnel", MOUTH_FUNNEL) && jaw > 0.05f && jaw < 0.25f) {
        LOG_DEBUG("[mouth] o (funnel=%.3f jaw=%.3f)", mFunnel, jaw);
        return HASH_O;
    }

    if (mouthSmileSum > lookup_threshold(t, "smile", "smileSum", MOUTH_SMILE)) {
        if (jaw < 0.15f) {
            LOG_DEBUG("[mouth] smile (smileSum=%.3f jaw=%.3f)", mouthSmileSum, jaw);
            return HASH_SMILE;
        }
    }

    // 4. Y-axis — pure jaw openness
    if (jaw > lookup_threshold(t, "a", "jawOpen", JAW_A)) {
        LOG_DEBUG("[mouth] a (jaw=%.3f)", jaw);
        return HASH_A;
    }
    if (jaw > lookup_threshold(t, "open", "jawOpen", JAW_OPEN)) {
        LOG_DEBUG("[mouth] open (jaw=%.3f)", jaw);
        return HASH_OPEN;
    }
    if (jaw > lookup_threshold(t, "half", "jawOpen", JAW_HALF) || mStretch > 0.20f) {
        LOG_DEBUG("[mouth] half (jaw=%.3f mStretch=%.3f)", jaw, mStretch);
        return HASH_HALF;
    }

    // 5. Sad / Closed
    if (browUp > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD)) {
        LOG_DEBUG("[mouth] sad (browUp=%.3f)", browUp);
        return HASH_SAD;
    }

    if (++g_sm_debug_skip % 60 == 0)
        LOG_DEBUG("[mouth] closed (jaw=%.3f funnel=%.3f pucker=%.3f stretch=%.3f smileSum=%.3f frownL=%.3f frownR=%.3f)",
                  jaw, mFunnel, mPucker, mStretch, mouthSmileSum, frownL, frownR);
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
