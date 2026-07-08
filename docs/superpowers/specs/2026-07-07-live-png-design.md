# live-png 系统设计文档

> 状态: approved | 日期: 2026-07-07 | 基于 docs/ 原始设计文档 + 技术调研修正

## 技术选型总结

| 项目 | 选择 | 理由 |
|------|------|------|
| 语言标准 | C++17 | 广泛兼容；psd_sdk 不强制 C++20 |
| 图形库 | SDL3 (3.2.0+) | `SDL_WINDOW_TRANSPARENT` 跨平台透明窗口；SDL2 无此特性 |
| PSD 解析 | MolecularMatters/psd_sdk | 功能满足需求（仅需读图层）；BSD-2-Clause |
| OSC 通信 | mhroth/tinyosc (C, ISC) | 业界标准；与文档中 `tinyosc.h/tinyosc.c` 一致 |
| JSON | nlohmann/json v3.11.3 | Header-only；C++17 完全兼容 |
| PNG I/O | stb_image.h + stb_image_write.h | Header-only；加载+写入 |
| 构建系统 | CMake 3.16+ + FetchContent | 零外部工具依赖；clone 即编译 |
| SDL3 获取 | find_package(SDL3 REQUIRED) | 系统包管理器安装，不源码编译 |

## 最终确认的设计决策

| 决策点 | 选择 |
|--------|------|
| 防抖默认值 | 60ms (eyes 20ms) |
| Canvas 尺寸 | PSD 尺寸 × 用户指定的 scale |
| render_order | 严格逆序遍历 PSD 顶层节点 + "首次相遇插入" |
| config.json / mapping_config.json 关系 | 完全隔离的两个文件 |
| Face 组映射 | 独立求值树：puff(cheekPuff>0.4), open(jawOpen>0.5), half(jawOpen>0.15), smile(cheekSquintLeft>0.5 或 mouthSmileLeft>0.5) |
| OSC 地址格式 | 取 last_segment (兼容 VTS/FaceMotion3D 等) |
| 缩放时机 | init 时完成 |
| center_x | 缩放后计算: `canvas_width * scale / 2` |
| EMA 滤波 | 方案 A: `g_blendshapes[i] = g_blendshapes[i]*0.7 + raw*0.3`；系数可通过 mapping_config.json 配置 |
| eyes _l/_r 对称 | 始终分别计算；对称由 force_symmetry 在数据源层保证 |
| brows _l/_r 参数源 | 各自只读本侧参数；不取平均值；不交叉读取；对称由 force_symmetry 保证 |
| error 处理 | init: fail-fast；run 启动: fail-fast；run 主循环: 静默降级 |
| stb 编译 | stb_impl.cpp 单文件编译进 livepng_common |
| tinyosc/psd_sdk CMake | 手动 add_library（它们无标准 CMakeLists.txt） |
| Hash 碰撞 | 启动时检测 → abort() |
| Blendshape 数组容量 | 动态 (MAX=128)，不硬编码 52 |
| 二分查找 | 启动时 std::sort 排序 |

---

## §1 整体架构

```
                    ┌─────────────┐
                    │   main.cpp  │  CLI 路由
                    └──┬──────┬───┘
                       │      │
              ┌────────▼──┐ ┌─▼─────────────┐
              │ init 管线  │ │ run 引擎       │
              │ (src/init) │ │ (src/run)      │
              │            │ │                │
              │ psd_sdk    │ │ config.json    │
              │   ↓        │ │   ↓            │
              │ AABB+切分  │ │ mapping_config │
              │   ↓        │ │   ↓            │
              │ stb_write  │ │ UDP/tinyosc    │
              │   ↓        │ │   ↓            │
              │ config.json│ │ 状态机+防抖    │
              │ +PNG集合   │ │   ↓            │
              └────────────┘ │ SDL3 渲染      │
                             └────────────────┘
共用: src/common/ (config_types.h, config_loader, hash, logger, stb_impl)
```

**核心原则：** init 和 run 零代码共享（除 common）；init 链接 psd_sdk，run 不碰；run 链接 SDL3+tinyosc，init 不碰。

---

## §2 资产管线 (init)

### 2.1 处理流程

1. psd_sdk 解析 PSD → RawLayerTree
2. 图层分类：小写匹配组名 (eyes/brows/mouth/face)，其余→static
3. 逐图层: AABB 裁剪 → 中心切分(eyes/brows 无 _l/_r) → 镜像推导(smirk/curl 无 _l/_r) → 缩放 → stb_image_write 导出 PNG
4. 生成 config.json（含 Fallback 链）

### 2.2 render_order 生成

逆序遍历 PSD 顶层节点 + "首次相遇插入"：

```
逆序迭代顶层节点 (从最后向第一个):
  递归展平子树 (同样逆序)
  对每个叶子图层:
    提取 group_name
    若 group_name == null (static): render_order += {group: layer_name, type: static}
    若 group_name in {eyes,brows,mouth,face}:
      向 groups[group_name].states 写入数据
      若 group_name 未在 render_order 中出现过: render_order += {group: group_name, type: dynamic}
```

### 2.3 Fallback 链

eyes: smile→closed, half→normal, closed→normal, down→normal, surprised→normal
mouth: a/o→open, i/e/u→half, half→open, open→normal, curl→sad, smirk→smile, smile/sad→normal
brows: 全部→normal
face: 全部→normal

**多侧降级：** 缺失 _l 侧时，优先取同 state 的 _r 侧镜像；其次才走降级链。

### 2.4 config.json 格式

```json
{
  "canvas": {"width": 1000, "height": 2000, "center_x": 500},
  "render_order": [
    {"group": "body",  "type": "static"},
    {"group": "eyes",  "type": "dynamic"}
  ],
  "groups": {
    "body": {"type": "static", "texture": "body.png", "x": 200, "y": 1500, "w": 800, "h": 1250, "mirror": false},
    "eyes": {"type": "dynamic", "states": {
      "normal_l": {"texture": "eyes_normal_l.png", "x": 300, "y": 400, "w": 125, "h": 60, "mirror": false},
      "normal_r": {"texture": "eyes_normal_r.png", "x": 575, "y": 400, "w": 125, "h": 60, "mirror": false}
    }}
  }
}
```

---

## §3 运行时引擎 (run)

### 3.1 启动序列

1. 读取 config.json → ConfigData
2. 读取 mapping_config.json (可选) → MappingOverride
3. Hash 碰撞检查 (unordered_set, 碰撞→abort)
4. 裂变 _l/_r 为独立逻辑 Group (eyes→eyes_l+eyes_r, 各自只有对应侧 states, 去除方向后缀后存为 state_name)
5. 收集所有被引用的 blendshape 参数名, 去重, fnv1a_32, 构建排序数组
6. 加载所有 PNG (stb_image) → SDL3 Texture (VRAM)
7. 构建 RenderItem[] + StateEntry[] 连续数组
8. 创建 SDL3 透明窗口 + Renderer (SDL_RENDERER_PRESENTVSYNC)
9. 创建非阻塞 UDP socket, bind port
10. 进入主循环

### 3.2 热路径数据结构

```cpp
struct StateEntry {
    uint32_t        state_name_hash;
    SDL_Texture*    texture;
    SDL_FRect       dst;
    SDL_RendererFlip flip;
};

struct RenderItem {
    uint32_t  group_id_hash;
    uint8_t   type;          // 0=static, 1=dynamic
    uint8_t   padding[3];
    uint32_t  fallback_state_hash;
    uint32_t  state_offset;
    uint32_t  state_count;
};

struct BlendHashEntry {
    uint32_t hash;
    uint8_t  index;
};

// 启动时 heap 分配 (大小由 config.json 决定), 运行时只读
static std::vector<RenderItem>   g_render_items;
static std::vector<StateEntry>   g_state_entries;
static BlendHashEntry g_blend_hashes[MAX_BLEND_PARAMS]; // 最大 128, 启动时排序
static float          g_raw_blendshapes[MAX_BLEND_PARAMS];  // drain_udp 写入, 不做滤波
static float          g_blendshapes[MAX_BLEND_PARAMS];      // 每帧一次 EMA 滤波后, 供状态机消费
static size_t         g_blend_count;

### 3.3 OSC 零拷贝解析 + 滤波解耦

**网络接收 (drain_udp):** MSG_DONTWAIT 循环读到 EAGAIN，逐帧覆盖 `g_raw_blendshapes`，不做滤波。

```cpp
void drain_udp(int sockfd) {
    char buf[2048];
    while (true) {
        ssize_t n = recvfrom(sockfd, buf, sizeof(buf), MSG_DONTWAIT, nullptr, nullptr);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }
        if (n == 0) continue;
        parse_osc_message(buf, n);  // 写入 g_raw_blendshapes, 仅保留最新值
    }
}

void parse_osc_message(const char* buf, ssize_t len) {
    tosc_message osc;
    if (!tosc_readMessage(&osc, buf, (int)len)) return;
    if (tosc_getFormat(&osc)[0] != 'f') return;

    // 零拷贝: string_view + rfind('/') 取最后一段
    const char* addr = tosc_getAddress(&osc);
    std::string_view key(addr);
    size_t last_slash = key.rfind('/');
    if (last_slash != std::string_view::npos) key = key.substr(last_slash + 1);

    // hash → 二分查找 → 直接覆盖写入 raw (不做滤波)
    uint32_t h = fnv1a_32(key.data(), key.size());
    auto* entry = bsearch_hash(h);
    if (entry) {
        g_raw_blendshapes[entry->index] = tosc_getNextFloat(&osc);
    }
}
```

**EMA 滤波 (主循环中, 每帧仅执行一次):**

```cpp
// 在 drain_udp 之后、force_symmetry + 状态机之前:
float alpha = g_ema_alpha;  // default 0.3
for (size_t i = 0; i < g_blend_count; ++i) {
    g_blendshapes[i] = g_blendshapes[i] * (1.0f - alpha) + g_raw_blendshapes[i] * alpha;
}
```

**设计要点:**
- `parse_osc_message` 只负责覆盖写入最新 raw 值；即使单帧内同一参数被更新多次，也仅是覆盖，不累积滤波
- EMA 滤波在主循环中每帧精确执行一次，平滑度与网络发包频率解耦
- 如果 `g_raw_blendshapes[i]` 本帧未被更新，它保留上一帧的值 → 表情参数自然保持

全程无 std::string, 无 new, 无 malloc。

### 3.4 Force Symmetry

在 drain_udp 之后、状态机之前:

```
若 mapping_config.eyes.force_symmetry == true:
  src = symmetry_source == "left" ? LEFT : RIGHT
  所有 eye*{other_side} = eye*{src_side}

同理 mouth.force_symmetry
```

### 3.5 状态机

每帧对每个 dynamic RenderItem 独立求值:

```
evaluate_group("eyes_l", blendshapes):
  if eyeBlinkLeft      > t("closed")     → "closed"
  elif eyeSquintLeft   > t("smile")
    && eyeBlinkLeft    < t("smile_eye")  → "smile"
  elif eyeBlinkLeft    > t("half")       → "half"
  elif eyeWideLeft     > t("surprised")  → "surprised"
  elif eyeLookDownLeft > t("down")       → "down"
  else → "normal"

evaluate_group("eyes_r", blendshapes): 同理但用 RIGHT 参数

evaluate_group("brows_l", blendshapes):
  // 只读: browDownLeft, browOuterUpLeft, browInnerUp (完全不交叉 Right 侧)
  // 每个眉毛独立判定，允许不对称表情
  if browDownLeft > 0.5 && browInnerUp < 0.4 → "angry"
  elif browOuterUpLeft > 0.6 && browInnerUp > 0.4 → "surprised"
  elif browInnerUp > 0.5 && browDownLeft < 0.3 → "sad"
  else → "normal"

evaluate_group("brows_r", blendshapes):
  // 只读: browDownRight, browOuterUpRight, browInnerUp (browInnerUp 是单值全局参数, 两侧都读)
  if browDownRight > 0.5 && browInnerUp < 0.4 → "angry"
  elif browOuterUpRight > 0.6 && browInnerUp > 0.4 → "surprised"
  elif browInnerUp > 0.5 && browDownRight < 0.3 → "sad"
  else → "normal"

// 注: 若用户需要对称眉毛，通过 force_symmetry 覆盖 g_blendshapes 中的
// browDownRight/browOuterUpRight 等参数为左侧值即可，状态机内部不做交叉读取。
// browInnerUp 是 ARKit 的单一全局参数 (无 _L/_R 之分)，两侧自然共享。

evaluate_group("mouth", blendshapes):
  优先级链: smirk → curl → o → u → i → e → a → open → half → smile → sad → closed

evaluate_group("face", blendshapes):
  if cheekPuff > 0.4 → "puff"
  elif jawOpen > 0.5 → "open"
  elif jawOpen > 0.15 → "half"
  elif cheekSquintLeft > 0.5 || mouthSmileLeft > 0.5 → "smile"
  else → fallback (normal)
```

阈值 t(state) 优先查 mapping_config.json 覆盖，找不到用硬编码默认值。

**硬编码默认阈值（可被 mapping_config.json 覆盖）：**

| 状态 | 条件 |
|------|------|
| **eyes** | |
| closed | `eyeBlink > 0.8` |
| smile | `eyeSquint > 0.6 && eyeBlink < 0.6` |
| half | `eyeBlink > 0.4` |
| surprised | `eyeWide > 0.5` |
| down | `eyeLookDown > 0.6` |
| **brows** | (独立判定, 各自只读本侧 + 全局 browInnerUp) |
| angry | `browDown > 0.5 && browInnerUp < 0.4` |
| surprised | `browOuterUp > 0.6 && browInnerUp > 0.4` |
| sad | `browInnerUp > 0.5 && browDown < 0.3` |
| **mouth** | |
| smirk | `abs(mouthSmile_L - mouthSmile_R) > 0.5 && max(L,R) > 0.5` |
| curl | `mouthRollLower > 0.5 \|\| mouthShrugLower > 0.5` |
| o | `mouthFunnel > 0.45 && jawOpen > 0.1` |
| u | `mouthPucker > 0.45 && jawOpen < 0.2` |
| i | `mouthStretch_L > 0.4 && mouthStretch_R > 0.4 && jawOpen < 0.2` |
| e | `(mouthSmile_L + mouthSmile_R) > 0.6 && jawOpen > 0.15` |
| a | `jawOpen > 0.4` |
| open | `jawOpen > 0.5` |
| half | `jawOpen > 0.15` |
| smile | `(mouthSmile_L + mouthSmile_R) > 0.6 && jawOpen < 0.1` |
| sad | `(mouthFrown_L + mouthFrown_R) > 0.6` |
| **face** | |
| puff | `cheekPuff > 0.4` |
| open | `jawOpen > 0.5` |
| half | `jawOpen > 0.15` |
| smile | `cheekSquintLeft > 0.5 \|\| mouthSmileLeft > 0.5` |

> 注: `_L`/`_R` 后缀取决于裂变后的 group。eyse_l 读 eyeBlinkLeft，eyes_r 读 eyeBlinkRight，以此类推。brows 的 surprised 和 mouth 的 smirk/curl/e/smile/sad 使用双侧参数组合判定（不受裂变影响，因为这些 group 不裂变）。

**Debounce 默认值:**

| 组件 | debounce_ms |
|------|-------------|
| eyes_l / eyes_r | 20ms (快速眨眼) |
| brows_l / brows_r | 60ms |
| mouth | 60ms |
| face | 60ms |

**防抖 (Debounce):**

```cpp
struct DebounceState { uint32_t current_hash, target_hash; uint64_t last_change_ms; };

// 每帧:
target = evaluate_group(...);
if (target != debounce.target_hash) {
    debounce.target_hash = target;
    debounce.last_change_ms = now_ms;   // 重置计时器
}
if (debounce.current_hash != debounce.target_hash
    && (now_ms - debounce.last_change_ms) > debounce_ms) {
    debounce.current_hash = debounce.target_hash;  // 维持足够久, 切换
}
```

**死锁防护：** EMA 滤波在源头平滑高频噪声（系数默认 0.3），防止阈值边缘抖动导致 last_change_ms 无限重置。EMA 系数可通过 `mapping_config.json` 中 `"ema_alpha"` 覆盖，设为 1.0 关闭平滑。

### 3.6 渲染循环

```cpp
while (running) {
    uint64_t now_ms = SDL_GetTicks();

    drain_udp(sockfd);                  // §3.3 写入 g_raw_blendshapes
    apply_ema_filter();                 // §3.3 每帧一次: raw → blendshapes
    apply_symmetry_overrides();         // §3.4 (可选, 操作 g_blendshapes)
    for (each dynamic RenderItem):      // §3.5
        evaluate + debounce

    SDL_SetRenderDrawColor(renderer, 0,0,0,0);
    SDL_RenderClear(renderer);
    for (each RenderItem in render_order):
        StateEntry* s = find_state(...) ?? find_fallback(...)
        if (s && s->texture)
            SDL_RenderTextureRotated(renderer, s->texture, nullptr,
                                     &s->dst, 0.0, nullptr, s->flip);
    SDL_RenderPresent(renderer);        // VSync 阻塞, 匹配显示器刷新率

    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) running = false;
    }
}
```

---

## §4 错误处理

| 阶段 | 策略 |
|------|------|
| init (离线) | Fail-fast: 任何致命错误 exit(1) + 明确错误信息 |
| run 启动 (一次性) | Fail-fast: 配置/资源问题 exit(1); Hash 碰撞 abort() |
| run 主循环 (热路径) | 静默降级: 丢包跳帧、state 缺失降级到 fallback、纹理空则跳过 |

---

## §5 项目结构与 CMake

### 5.1 目录

```
live-png/
├── CMakeLists.txt
├── README.md
├── docs/
│   └── superpowers/specs/2026-07-07-live-png-design.md
├── src/
│   ├── main.cpp
│   ├── common/
│   │   ├── config_types.h
│   │   ├── config_loader.h / .cpp
│   │   ├── hash.h
│   │   ├── logger.h / .cpp
│   │   └── stb_impl.cpp            # 单文件编译, 含 IMPLEMENTATION 宏
│   ├── init/
│   │   ├── init_command.h / .cpp
│   │   ├── psd_extractor.h / .cpp
│   │   ├── asset_processor.h / .cpp
│   │   └── config_builder.h / .cpp
│   └── run/
│       ├── run_command.h / .cpp
│       ├── osc_receiver.h / .cpp
│       ├── state_machine.h / .cpp
│       └── renderer.h / .cpp
└── third_party/    (空目录, 由 CMake FetchContent 自动填充)
```

### 5.2 CMake 关键点

- FetchContent 获取 nlohmann/json, stb, tinyosc, psd_sdk
- stb_impl.cpp 编译进 livepng_common (唯一 STB_IMAGE_IMPLEMENTATION / STB_IMAGE_WRITE_IMPLEMENTATION)
- tinyosc: FetchContent 后手动 `add_library(tinyosc STATIC ${tinyosc_SOURCE_DIR}/tinyosc.c)`
- psd_sdk: FetchContent 后手动 file(GLOB) 源码 + `add_library(psd_sdk STATIC ...)`
- SDL3: `find_package(SDL3 REQUIRED)`
- livepng_common → livepng_init (links psd_sdk) + livepng_run (links SDL3 tinyosc)
- `add_executable(live-png src/main.cpp)` links livepng_init + livepng_run

### 5.3 CLI

```
live-png init <input.psd> [-o <output_dir>] [--scale <factor>]
live-png run <asset_dir> [-p <port>]
live-png --version
live-png --help
```

---

## §6 实现注意事项

### 6.1 psd_sdk 平台移植

psd_sdk 有 3 个文件需要平台适配：
- `PsdNativeFile.cpp` — 文件 I/O (原为 Windows async I/O, 移植为 POSIX `open/read`)
- `PsdEndianConversion.inl` — 字节序转换 (GCC/Clang 已有 `__builtin_bswap*`)
- `PsdCompilerMacros.h` — 编译器宏抽象

预计移植工作量较小（Linux 上 POSIX 文件 I/O 已经可用）。

### 6.2 Face Group 空状态处理

若 face group 的 `normal` state 也不存在:
- `fallback_state_hash` 设为 `UINT32_MAX` (哨兵值)
- 渲染时若 `fallback_state_hash == UINT32_MAX` 且线性扫描未命中，跳过该 group（不渲染）
- 对 static group，不存在此问题（必须存在对应纹理）
- 哨兵值选用 `UINT32_MAX` 而非 `0`，避免与 FNV-1a 合法哈希值冲突（理论上可能算出 0）

### 6.3 窗口拖拽

使用 SDL3 原生 `SDL_SetWindowHitTest` API，由操作系统窗口管理器接管拖拽，零延迟:

```cpp
// 启动时注册回调
SDL_SetWindowHitTest(window, [](SDL_Window* win, const SDL_Point* area, void* data) {
    // 窗口有像素的区域返回 SDL_HITTEST_DRAGGABLE，透明区域返回 SDL_HITTEST_NORMAL
    return SDL_HITTEST_DRAGGABLE;
}, nullptr);
```

**优势:**
- 操作系统原生拖拽管理，无鼠标-窗口脱节滞后感
- 跨平台一致行为 (Windows DWM / X11 / Wayland 均由系统处理)
- 无需手动跟踪鼠标状态、计算偏移量
- 代码精简：3 行替代 ~15 行手动计算

### 6.4 mapping_config.json 完整格式

```json
{
  "global": {
    "debounce_ms": 60,
    "ema_alpha": 0.3
  },
  "eyes": {
    "debounce_ms": 20,
    "force_symmetry": true,
    "symmetry_source": "left",
    "thresholds": {
      "closed": { "eyeBlinkLeft": 0.75, "eyeBlinkRight": 0.75 }
    }
  },
  "brows": {
    "force_symmetry": false,
    "thresholds": {
      "angry": { "browDownLeft": 0.6 }
    }
  },
  "mouth": {
    "force_symmetry": false,
    "thresholds": {
      "o": { "mouthFunnel": 0.4, "jawOpen": 0.1 }
    }
  },
  "face": {
    "thresholds": {
      "puff": { "cheekPuff": 0.35 }
    }
  },
  "custom_params": [
    { "osc_address": "/avatar/parameters/customBlend", "index": 64 }
  ]
}
```

- 所有字段可选，缺失时静默回退到硬编码默认值
- `custom_params` 允许映射非标准 OSC address 到扩展 blendshape 索引 (52..127)
- `debounce_ms` 在各 group 下覆盖全局值
- `ema_alpha`: 0.0 = 完全平滑(不响应), 1.0 = 无平滑(原始值)
