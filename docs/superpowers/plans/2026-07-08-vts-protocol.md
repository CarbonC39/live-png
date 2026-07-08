# VTube Studio Protocol Support — Implementation Plan

> **For agentic workers:** Use superpowers:subagent-driven-development to implement.

**Goal:** Replace the standard OSC receiver with VTube Studio's JSON-over-UDP protocol, so live-png can receive face tracking data from the VTS iOS app.

**Architecture:** A handshake sender + JSON data receiver. On startup, live-png sends a JSON handshake to the iPhone (port 21412) requesting tracking data. The iPhone streams JSON frames back at 60 FPS. Each frame is parsed, blendshape values extracted (0–100 → 0.0–1.0), and written to `g_raw_blendshapes`. The rest of the engine (EMA, force_symmetry, state machine, renderer) is unchanged.

## Global Constraints

- Same as main plan: C++17, no hot-path heap allocations
- JSON parsing per-packet (nlohmann::json) is acceptable — it's once per frame, not per blendshape
- Keep the existing OSC path as fallback (guard with `#ifdef` or runtime protocol detection)
- iPhone IP configurable via `run` CLI or mapping_config.json

---

## VTS Protocol Summary

### Handshake (live-png → iPhone)

Send to iPhone IP, port 21412:

```json
{
  "messageType": "iOSTrackingDataRequest",
  "time": 5.0,
  "sentBy": "live-png",
  "ports": [21413]
}
```

- `time`: seconds to keep streaming (re-send before expiry to keep alive)
- `ports`: UDP ports live-png is listening on for data
- `sentBy`: arbitrary app identifier

### Data Frames (iPhone → live-png)

Sent to port 21413 at 60 FPS. JSON format matching `VTubeStudioRawTrackingData.cs`:

```json
{
  "Timestamp": 1234567890,
  "FaceFound": true,
  "BlendShapes": [
    0.85, 0.32, 0.15, ...  // 52 values, same order as ARKit enum
  ],
  "HeadPosition": {"X": 0.0, "Y": 0.0, "Z": 0.0},
  "HeadRotation": {"X": 0.0, "Y": 0.0, "Z": 0.0},
  "EyeLeftRotation": {"X": 0.0, "Y": 0.0, "Z": 0.0},
  "EyeRightRotation": {"X": 0.0, "Y": 0.0, "Z": 0.0},
  "HotkeyPressed": 0
}
```

Blendshape order matches Apple ARKit `ARFaceAnchor.BlendShapeLocation` — same order as our `ARKIT_NAMES[52]` / `BlendIdx` enum.

Values are already 0.0–1.0 (floats in JSON).

### Keep-alive

Re-send handshake before `time` expires or streaming stops. 5-second interval, re-send every 4 seconds.

---

## Task 1: Protocol abstraction + VTS handshake

**Files:** `src/run/osc_receiver.h`, `src/run/osc_receiver.cpp`

Rename/refactor the OSC receiver into a protocol-agnostic tracking data source:
- `init_osc_socket` → keep for backward compat, rename to `init_tracking()`
- Add `init_vts_handshake(const std::string& iphone_ip, int data_port)` — sends JSON handshake
- Add a keep-alive timer: every 4 seconds, re-send handshake if VTS is active
- iPhone IP read from CLI or mapping_config.json (prefer CLI arg `--vts-ip`)

The VTS handshake function:
```cpp
void init_vts_handshake(int sockfd, const std::string& iphone_ip, int data_port) {
    nlohmann::json req;
    req["messageType"] = "iOSTrackingDataRequest";
    req["time"] = 5.0;
    req["sentBy"] = "live-png";
    req["ports"] = {data_port};

    std::string payload = req.dump();
    sockaddr_in addr = make_addr(iphone_ip, 21412);
    sendto(sockfd, payload.data(), payload.size(), 0, (sockaddr*)&addr, sizeof(addr));
}
```

## Task 2: VTS JSON data parser

**Files:** `src/run/osc_receiver.cpp`

New function `parse_vts_frame(const char* buf, ssize_t len)`:
```cpp
void parse_vts_frame(const char* buf, ssize_t len) {
    auto j = nlohmann::json::parse(buf, buf + len, nullptr, false);
    if (j.is_discarded()) return;
    if (!j.contains("BlendShapes") || !j["BlendShapes"].is_array()) return;

    const auto& bs = j["BlendShapes"];
    size_t count = std::min(bs.size(), (size_t)52);
    for (size_t i = 0; i < count; ++i) {
        if (bs[i].is_number()) {
            g_raw_blendshapes[i] = bs[i].get<float>();
        }
    }
}
```

Values are already 0.0–1.0 floats in VTS JSON — no normalization needed.

Modify `drain_udp` to detect protocol per-packet: if buffer starts with `{`, parse as VTS JSON; otherwise parse as OSC.

## Task 3: CLI + config integration

**Files:** `src/main.cpp`, `src/run/run_command.h`

New CLI option: `live-png run [-p <port>] [--vts-ip <iphone_ip>] [<asset_dir>]`

When `--vts-ip` is provided:
- Create UDP socket on data port (default 21413)
- Send VTS handshake to iPhone:21412
- Start keep-alive timer

Also allow `vts_ip` in mapping_config.json under a new section:
```json
{
  "tracking": {
    "protocol": "vts",     // "osc" or "vts"
    "vts_iphone_ip": "192.168.1.100",
    "vts_data_port": 21413
  }
}
```

## Task 4: Keep-alive timer

**Files:** `src/run/run_command.cpp`

In the main loop, track elapsed time since last handshake. Every 4 seconds, re-send:

```cpp
static uint64_t last_keepalive = 0;
if (g_vts_active && (now_ms - last_keepalive) > 4000) {
    init_vts_handshake(sockfd, g_vts_iphone_ip, g_vts_data_port);
    last_keepalive = now_ms;
}
```

## Task 5: Build, test, cleanup

- Verify build with both OSC and VTS code paths
- Test with actual VTS iOS app
- Remove debug output
- Update README with VTS connection instructions

---

## CLI Usage After Implementation

```bash
# VTS connection
./live-png run --vts-ip 192.168.1.100

# VTS with custom data port
./live-png run --vts-ip 192.168.1.100 -p 21413

# Standard OSC (backward compatible)
./live-png run -p 9000
```
