#include "run/state_machine.h"
#include "common/hash.h"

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
