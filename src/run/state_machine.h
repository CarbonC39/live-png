#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
#include <unordered_map>
#include <string>
#include "common/config_types.h"

struct DebounceState {
    uint32_t current_hash = 0;
    uint32_t target_hash  = 0;
    uint64_t last_change_ms = 0;
};

void init_debounce_states(std::vector<DebounceState>& states, size_t count);

// Threshold lookup: checks MappingOverride thresholds first, falls back to default_val
float lookup_threshold(
    const std::unordered_map<std::string, ParamThresholds>& thresholds,
    const char* state_name,
    const char* param_name,
    float default_val);

// Evaluators return fnv1a_32 hash of the state name
uint32_t evaluate_eyes_l(const float blendshapes[], const std::unordered_map<std::string, ParamThresholds>& thresholds);
uint32_t evaluate_eyes_r(const float blendshapes[], const std::unordered_map<std::string, ParamThresholds>& thresholds);
uint32_t evaluate_brows_l(const float blendshapes[], const std::unordered_map<std::string, ParamThresholds>& thresholds);
uint32_t evaluate_brows_r(const float blendshapes[], const std::unordered_map<std::string, ParamThresholds>& thresholds);
uint32_t evaluate_mouth(const float blendshapes[], const std::unordered_map<std::string, ParamThresholds>& thresholds);
uint32_t evaluate_face(const float blendshapes[], const std::unordered_map<std::string, ParamThresholds>& thresholds);

// ARKit blend array indices (matching ARKIT_NAMES order)
enum BlendIdx : uint8_t {
    IDX_browDownLeft = 0, IDX_browDownRight = 1, IDX_browInnerUp = 2,
    IDX_browOuterUpLeft = 3, IDX_browOuterUpRight = 4,
    IDX_cheekPuff = 5, IDX_cheekSquintLeft = 6, IDX_cheekSquintRight = 7,
    IDX_eyeBlinkLeft = 8, IDX_eyeBlinkRight = 9,
    IDX_eyeLookDownLeft = 10, IDX_eyeLookDownRight = 11,
    IDX_eyeLookInLeft = 12, IDX_eyeLookInRight = 13,
    IDX_eyeLookOutLeft = 14, IDX_eyeLookOutRight = 15,
    IDX_eyeLookUpLeft = 16, IDX_eyeLookUpRight = 17,
    IDX_eyeSquintLeft = 18, IDX_eyeSquintRight = 19,
    IDX_eyeWideLeft = 20, IDX_eyeWideRight = 21,
    IDX_jawForward = 22, IDX_jawLeft = 23, IDX_jawOpen = 24, IDX_jawRight = 25,
    IDX_mouthClose = 26,
    IDX_mouthDimpleLeft = 27, IDX_mouthDimpleRight = 28,
    IDX_mouthFrownLeft = 29, IDX_mouthFrownRight = 30,
    IDX_mouthFunnel = 31, IDX_mouthLeft = 32,
    IDX_mouthLowerDownLeft = 33, IDX_mouthLowerDownRight = 34,
    IDX_mouthPressLeft = 35, IDX_mouthPressRight = 36,
    IDX_mouthPucker = 37, IDX_mouthRight = 38,
    IDX_mouthRollLower = 39, IDX_mouthRollUpper = 40,
    IDX_mouthShrugLower = 41, IDX_mouthShrugUpper = 42,
    IDX_mouthSmileLeft = 43, IDX_mouthSmileRight = 44,
    IDX_mouthStretchLeft = 45, IDX_mouthStretchRight = 46,
    IDX_mouthUpperUpLeft = 47, IDX_mouthUpperUpRight = 48,
    IDX_noseSneerLeft = 49, IDX_noseSneerRight = 50,
    IDX_tongueOut = 51,
};
