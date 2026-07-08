# Task 5 Report: Config loader (JSON -> structs)

## Status: Complete

## What was done
- Wrote `src/common/config_loader.h` declaring `load_config_json()` and `load_mapping_json()`.
- Wrote `src/common/config_loader.cpp` implementing both functions using nlohmann/json.
  - `load_config_json` parses the main config file and exits on any error (missing file, invalid JSON, missing required keys).
  - `load_mapping_json` parses an optional mapping override file, returning empty defaults on missing/invalid file, and populates per-group overrides (eyes, brows, mouth, face) and custom_params.

## Files changed
- `src/common/config_loader.h` (2 lines -> 4 lines)
- `src/common/config_loader.cpp` (1 line placeholder -> 143 lines)

## Build
- Build passes cleanly: `make -j$(nproc)` succeeds with no errors or warnings.
- The new config_loader.cpp compiles and links into `liblivepng_common.a` and the final `live-png` executable.

## Commit
- `440fcbb` feat: add config.json and mapping_config.json loader

## Self-review
- Implementation matches the brief specification exactly.
- Error handling matches the described contract: `load_config_json` exits on errors, `load_mapping_json` returns empty struct on missing/invalid file.
- Uses existing logger macros and config_types.h structs.
- `nlohmann_json::nlohmann_json` target was already linked via CMake.

---

## Fix: Add config validation guards for nested fields

### Changes made
- **FIX 1**: Extended canvas validation in `load_config_json()` to check all three fields (`width`, `height`, `center_x`) instead of only `width`.
- **FIX 2**: Added `.contains()` guards before accessing nested fields in:
  - Render order entries: validates `group` and `type` exist.
  - Group entries: validates `type` exists.
  - Static groups: validates `texture`, `x`, `y`, `w`, `h` exist.
  - Dynamic groups: validates `states` exists.
- All failures produce `LOG_ERROR` + `std::exit(1)`.

### Build result
- Build passes cleanly: `cmake .. && make -j$(nproc)` succeeds with no errors or warnings.

### Commit
- `7ba62f0` fix: add config validation guards for nested fields

---

## Fix: Add missing contains() guards in dynamic states and custom_params loops

### Changes made
- **FIX 1**: Added `.contains()` guard for `texture`, `x`, `y`, `w`, `h` before `.get<>()` in the dynamic state entries loop (`g["states"]` items). `LOG_ERROR` + `exit(1)` if any are missing.
- **FIX 2**: Added `.contains()` guard for `osc_address` and `index` before `.get<>()` in the `custom_params` loop. `LOG_ERROR` + `exit(1)` if any are missing.

### Build result
- Build passes cleanly: `make -j$(nproc)` succeeds with no errors or warnings.

### Commit
- `db9b1ec` config_loader: add .contains() guards for state entries and custom_params loops
