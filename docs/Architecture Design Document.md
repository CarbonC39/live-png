# `live-png` 系统架构设计文档

## 1. 系统概述

`live-png` 是一个轻量级、跨平台的命令行虚拟主播 (VTuber) 渲染工具。采用“离线资产管线”与“实时渲染引擎”完全解耦的架构。

- **开发语言:** C/C++ (C++17)
- **核心依赖:** `SDL2` (渲染/窗口), `psd_sdk` (PSD解析), `tinyosc` (网络通信), `nlohmann/json` (配置管理)

## 2. 命令行接口设计 (CLI)

程序包含两个主要子命令：

### 2.1 `init` (资产预处理)

**指令格式:** `live-png init <input.psd> [-o <output_dir>]` **行为逻辑:**

- 必须显式指定单个 `.psd` 文件。如果用户只输入目录，且目录下有多个 PSD，程序应抛出 `[ERROR] Multiple PSDs found, please specify one.` 并退出。
- 默认行为：在 `input.psd` 同级目录下创建 `input_export/` 文件夹。
- 流程：读取 PSD → 遍历图层树 → 匹配命名规范 → 计算非透明包围盒 (AABB) 裁剪 → (必要时)进行中心切分 → 导出 PNG → 生成 `config.json`。

### 2.2 `run` (运行时引擎)

**指令格式:** `live-png run <asset_dir> [-p <port>]` **行为逻辑:**

- `<asset_dir>` 指向包含 `config.json` 和 PNG 集合的目录。
- `-p` 指定监听面捕数据的 UDP 端口（默认 9000）。
- 流程：加载 JSON → 加载 PNG 到显存 (VRAM) 纹理 → 启动 UDP 监听 → 开启渲染主循环。

## 3. 核心模块实现细节

### 3.1 资产解析模块 (PSD Pipeline)

- **库选型:** [MolecularMatters/psd_sdk](https://github.com/MolecularMatters/psd_sdk) (C++ 生态中最可靠的解析库) 或 `blend2d` 辅助。
- **裁剪逻辑:** 遍历图层的每一个像素，找到最左、最右、最上、最下的非透明像素坐标（Alpha > 0），计算出 Bounding Box，仅将该区域的数据转交 `stb_image_write` 写入 PNG。
- **去重策略:** 仅做 AABB 裁剪优化。

### 3.2 网络通信模块 (OSC Receiver)

- **库选型:** `tinyosc` (单头文件，极度轻量) 或直接调用 POSIX Socket + 手动解析 UDP payload。
- **通信逻辑:**
  1. 创建一个 Non-blocking (非阻塞) 的 UDP Socket。
  2. 绑定本地端口（如 9000）。
  3. 在主循环中不断 `recvfrom`，直到没有数据为止（清空缓冲区，只取最新一帧）。
  4. 使用 `tinyosc` 解析 payload，提取 ARKit 的 52 个 Blendshape 浮点数组。

### 3.3 状态机与防抖机制 (Debounce State Machine)

**防抖算法 (Hysteresis/Debounce):** 为了防止面捕数据的微小波动导致贴图闪烁，采用“基于时间的延迟确认”机制。

```
// 伪代码演示防抖逻辑
struct StateMachine {
    State currentState;
    State targetState;
    uint64_t stateChangeTimestampMs;
    const uint64_t DEBOUNCE_DELAY_MS = 80; // 80毫秒防抖

    void Update(State calculatedState, uint64_t currentMs) {
        if (calculatedState != targetState) {
            // 参数发生变化，开始倒计时
            targetState = calculatedState;
            stateChangeTimestampMs = currentMs;
        }

        // 只有当目标状态维持了足够长的时间，才真正切换
        if (currentState != targetState && (currentMs - stateChangeTimestampMs) > DEBOUNCE_DELAY_MS) {
            currentState = targetState;
        }
    }
};
```

**参数映射逻辑:** 采用**责任链模式**或**带优先级的 if-else 级联**。

1. **部位解耦:** 眼睛、眉毛、嘴巴分别拥有独立的求值函数（如 `EvaluateMouth(blendshapes)`）。
2. **强制覆盖:** 最高优先级，如“smirk”。
3. **特征元音 次优先级，通过 `jawOpen`, `mouthFunnel`, `mouthPucker` 组合判定。
4. **兜底状态:** 默认状态 `normal`。

### 3.4 渲染与窗口管理 (SDL2 Renderer)

- **库选型:** `SDL2` + `SDL2_image`

- **透明窗口创建:**

  ```
  SDL_Window* window = SDL_CreateWindow(
      "live-png",
      SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
      width, height,
      SDL_WINDOW_BORDERLESS | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_ALWAYS_ON_TOP
  );
  // 必须开启 Blend 模式才能正确处理 PNG 的 Alpha 通道和背景透明
  SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
  ```

- **渲染循环 (Painter's Algorithm):** 在每一帧中，首先使用完全透明的颜色清空画布 `SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0); SDL_RenderClear(renderer);`。 然后，严格按照 JSON 文件中 `render_order` 数组的顺序，依次调用 `SDL_RenderCopyEx` 绘制各部位当前激活状态对应的 PNG 纹理。