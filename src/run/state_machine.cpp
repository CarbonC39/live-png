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

float lookup_threshold(const std::unordered_map<std::string, ParamThresholds>& t,
                       const char* state, const char* param, float def) {
    auto st = t.find(state);
    if (st == t.end()) return def;
    auto it = st->second.values.find(param);
    if (it == st->second.values.end()) return def;
    return it->second;
}

// Thresholds based on actual user ARKit data ranges:
//   jaw(0.035-0.116), funnel(0.02-0.18), pucker(0.02-0.27)
//   browDown(0.08-0.34), browOuterUp(always 0), browInnerUp(0.04-0.11)
//   eyeWide(0-0.24), eyeSquint(0.18-0.50), eyeBlink(0-0.54)

static constexpr float EYE_CLOSED    = 0.45f;   // blink peak ~0.54
static constexpr float EYE_HALF      = 0.12f;   // below blink range
static constexpr float EYE_SURPRISED = 0.08f;   // eyeWide maximum 0.24
static constexpr float EYE_SMILE     = 0.30f;   // eyeSquint range 0.18-0.50
static constexpr float EYE_SMILE_BLINK_MAX = 0.35f;
static constexpr float EYE_DOWN      = 0.30f;

static constexpr float BROW_ANGRY     = 0.25f;  // resting range 0.16-0.22, peak 0.34
static constexpr float BROW_SURPRISED = 0.08f;  // browOuterUp always 0, use browInnerUp
static constexpr float BROW_SAD       = 0.08f;  // browInnerUp range 0.04-0.11, peak 0.11

static constexpr float SMIRK_SMILE_MAX = 0.15f;
static constexpr float SMIRK_SMILE_MIN = 0.05f;
static constexpr float SMIRK_DIMPLE    = 0.2f;
static constexpr float CURL_ROLL    = 0.05f;
static constexpr float CURL_SHRUG   = 0.05f;
static constexpr float CURL_PUCKER  = 0.10f;
static constexpr float CURL_FROWN   = 0.05f;
static constexpr float MOUTH_FUNNEL = 0.10f;   // funnel range 0.02-0.18
static constexpr float MOUTH_PUCKER = 0.15f;   // pucker range 0.02-0.27
static constexpr float JAW_A        = 0.18f;   // wide
static constexpr float JAW_OPEN     = 0.12f;   // normal expression
static constexpr float JAW_HALF     = 0.08f;   // above resting range (0.035-0.066)
static constexpr float MOUTH_SMILE  = 0.1f;

static constexpr float CHEEK_PUFF   = 0.40f;
static constexpr float FACE_SMILE   = 0.30f;
static constexpr float FACE_JAW_OPEN = 0.15f;   // face less sensitive than mouth (0.12)
static constexpr float FACE_JAW_HALF = 0.10f;   // face less sensitive than mouth (0.08)

static uint32_t HASH_closed, HASH_smile, HASH_half, HASH_surprised, HASH_down, HASH_normal;
static uint32_t HASH_angry, HASH_sad;
static uint32_t HASH_smirk, HASH_curl, HASH_o, HASH_u, HASH_a, HASH_open;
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
    HASH_a         = fnv1a_32("a");
    HASH_open      = fnv1a_32("open");
    HASH_puff      = fnv1a_32("puff");
    hashes_inited = true;
}

// ── Eyes ──
// Priority: closed → half → surprised → smile → down → normal
// smile uses mouthSmileSum + blinkDiff to reject wink false-positives.
uint32_t evaluate_eyes_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "closed", "eyeBlinkLeft", EYE_CLOSED))
        return HASH_closed;
    if (b[IDX_eyeBlinkLeft] > lookup_threshold(t, "half", "eyeBlinkLeft", EYE_HALF))
        return HASH_half;
    // Surprised: primary = eyeWide, secondary = browInnerUp (anatomical proxy)
    if (b[IDX_eyeWideLeft] > lookup_threshold(t, "surprised", "eyeWideLeft", EYE_SURPRISED)
        || (b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", 0.08f)
            && b[IDX_eyeWideLeft] > 0.05f))
        return HASH_surprised;
    // Smile: require mouth involvement + bilateral blink symmetry
    float mouthSmile = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float blinkDiff = std::abs(b[IDX_eyeBlinkLeft] - b[IDX_eyeBlinkRight]);
    if (b[IDX_eyeSquintLeft] > lookup_threshold(t, "smile", "eyeSquintLeft", EYE_SMILE)
        && b[IDX_eyeBlinkLeft] < lookup_threshold(t, "smile", "eyeBlinkLeft", EYE_SMILE_BLINK_MAX)
        && mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", 0.4f)
        && blinkDiff < 0.3f)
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
    if (b[IDX_eyeWideRight] > lookup_threshold(t, "surprised", "eyeWideRight", EYE_SURPRISED)
        || (b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", 0.08f)
            && b[IDX_eyeWideRight] > 0.05f))
        return HASH_surprised;
    float mouthSmile = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float blinkDiff = std::abs(b[IDX_eyeBlinkLeft] - b[IDX_eyeBlinkRight]);
    if (b[IDX_eyeSquintRight] > lookup_threshold(t, "smile", "eyeSquintRight", EYE_SMILE)
        && b[IDX_eyeBlinkRight] < lookup_threshold(t, "smile", "eyeBlinkRight", EYE_SMILE_BLINK_MAX)
        && mouthSmile > lookup_threshold(t, "smile", "mouthSmileSum", 0.4f)
        && blinkDiff < 0.3f)
        return HASH_smile;
    if (b[IDX_eyeLookDownRight] > lookup_threshold(t, "down", "eyeLookDownRight", EYE_DOWN))
        return HASH_down;
    return HASH_normal;
}

// ── Brows ──
uint32_t evaluate_brows_l(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_browDownLeft] > lookup_threshold(t, "angry", "browDownLeft", BROW_ANGRY))
        return HASH_angry;
    // browOuterUp is always 0 for this user — use browInnerUp as proxy
    if (b[IDX_browOuterUpLeft] > lookup_threshold(t, "surprised", "browOuterUpLeft", BROW_SURPRISED)
        || b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", BROW_SURPRISED))
        return HASH_surprised;
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD))
        return HASH_sad;
    return HASH_normal;
}

uint32_t evaluate_brows_r(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_browDownRight] > lookup_threshold(t, "angry", "browDownRight", BROW_ANGRY))
        return HASH_angry;
    if (b[IDX_browOuterUpRight] > lookup_threshold(t, "surprised", "browOuterUpRight", BROW_SURPRISED)
        || b[IDX_browInnerUp] > lookup_threshold(t, "surprised", "browInnerUp", BROW_SURPRISED))
        return HASH_surprised;
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD))
        return HASH_sad;
    return HASH_normal;
}

// ── Mouth ──
// Priority: smirk → curl → A → O → U → Open → Half → Smile → Sad → Closed
uint32_t evaluate_mouth(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    float mouthSmileMax  = std::max(b[IDX_mouthSmileLeft], b[IDX_mouthSmileRight]);
    float mouthSmileMin  = std::min(b[IDX_mouthSmileLeft], b[IDX_mouthSmileRight]);
    float mouthSmileSum  = b[IDX_mouthSmileLeft] + b[IDX_mouthSmileRight];
    float dimpleMax      = std::max(b[IDX_mouthDimpleLeft], b[IDX_mouthDimpleRight]);
    float frownMax       = std::max(b[IDX_mouthFrownLeft], b[IDX_mouthFrownRight]);
    float jaw = b[IDX_jawOpen];

    // Layer 1: Overrides — closed-mouth-only expressions.
    // If jaw is open, speech/expression is not a deliberate smirk/curl.
    bool jaw_closed = jaw < 0.03f;
    if (jaw_closed) {
        if (dimpleMax > lookup_threshold(t, "smirk", "dimple", SMIRK_DIMPLE))
            return HASH_smirk;
        if (b[IDX_mouthRollLower] > lookup_threshold(t, "curl", "roll", CURL_ROLL)
            || b[IDX_mouthShrugLower] > lookup_threshold(t, "curl", "shrug", CURL_SHRUG)
            || (b[IDX_mouthPucker] > lookup_threshold(t, "curl", "pucker", CURL_PUCKER)
                && frownMax > lookup_threshold(t, "curl", "frown", CURL_FROWN)))
            return HASH_curl;
    }

    // Layer 2: A — widest opening (pure jaw)
    if (jaw > lookup_threshold(t, "a", "jawOpen", JAW_A))
        return HASH_a;

    // Layer 3: Shaped vowels
    if (b[IDX_mouthFunnel] > lookup_threshold(t, "o", "funnel", MOUTH_FUNNEL)
        && jaw > lookup_threshold(t, "o", "jawOpen", 0.05f))
        return HASH_o;
    if (b[IDX_mouthPucker] > lookup_threshold(t, "u", "pucker", MOUTH_PUCKER)
        && jaw < lookup_threshold(t, "u", "jawOpen", 0.2f))
        return HASH_u;

    // Layer 4: Pure-size fallbacks
    if (jaw > lookup_threshold(t, "open", "jawOpen", JAW_OPEN))
        return HASH_open;
    if (jaw > lookup_threshold(t, "half", "jawOpen", JAW_HALF))
        return HASH_half;

    // Layer 5: Closed-mouth emotions
    if (mouthSmileSum > lookup_threshold(t, "smile", "smileSum", MOUTH_SMILE))
        return HASH_smile;
    if (b[IDX_browInnerUp] > lookup_threshold(t, "sad", "browInnerUp", BROW_SAD))
        return HASH_sad;

    return HASH_closed;
}

// ── Face ──
uint32_t evaluate_face(const float b[], const std::unordered_map<std::string, ParamThresholds>& t) {
    init_state_hashes();
    if (b[IDX_cheekPuff] > lookup_threshold(t, "puff", "cheekPuff", CHEEK_PUFF))
        return HASH_puff;
    // Face jaw thresholds are higher than mouth's — face should not change
    // with every minor lip movement.
    if (b[IDX_jawOpen] > lookup_threshold(t, "open", "jawOpen", FACE_JAW_OPEN))
        return HASH_open;
    if (b[IDX_jawOpen] > lookup_threshold(t, "half", "jawOpen", FACE_JAW_HALF))
        return HASH_half;
    bool eyes_normal = b[IDX_eyeBlinkLeft] < 0.15f && b[IDX_eyeBlinkRight] < 0.15f
                    && b[IDX_eyeSquintLeft] < 0.3f && b[IDX_eyeSquintRight] < 0.3f;
    if (eyes_normal
        && (b[IDX_cheekSquintLeft] > lookup_threshold(t, "smile", "csL", FACE_SMILE)
            || b[IDX_mouthSmileLeft] > lookup_threshold(t, "smile", "msL", FACE_SMILE)
            || b[IDX_cheekSquintRight] > lookup_threshold(t, "smile", "csR", FACE_SMILE)
            || b[IDX_mouthSmileRight] > lookup_threshold(t, "smile", "msR", FACE_SMILE)))
        return HASH_smile;
    return HASH_normal;
}
