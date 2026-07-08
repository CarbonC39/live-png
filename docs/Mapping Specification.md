# `live-png` 面部捕捉与状态机映射规范

## 1. 核心机制设计

连续的面捕浮点数据（0.0 ~ 1.0）转化为离散的图层状态，必须经过两个核心阶段：**级联阈值判定**和 **时间防抖滤波**。

### 1.1 状态机防抖滤波

为防止参数在阈值边缘微小波动导致贴图高频闪烁，任何状态的切换必须经过时间确认。

**算法规范：**

- 维护三个变量：`CurrentState` (当前显示状态), `TargetState` (公式计算出的目标状态), `LastChangeTime` (上次目标状态改变的时间戳)。
- 当 `TargetState` 发生变化时，更新 `LastChangeTime`，但**不**立即改变 `CurrentState`。
- 只有当 `TargetState` 维持不变，且持续时间超过 **`DEBOUNCE_DELAY_MS`** (默认值: **60ms**，约 3-4 帧) 时，才将 `CurrentState` 更新为 `TargetState` 并触发渲染更新。
- *特例:* 闭眼（Blink）动作通常极快，可为 `eyes` 组件单独设定较短的防抖时间（如 20ms），防止漏掉快速眨眼。

## 2. 部位映射优先级与默认阈值 (ARKit 52 Blendshapes)

每个组件（组）必须严格按照以下从高到低的优先级进行 `if - else if` 短路求值。只要命中高优先级，立即返回该状态，不再向下执行。*(注：以下给出的数值均为**默认阈值**，可被 JSON 配置覆盖)*

### 2.1 眉毛 (Brows)

受纯情绪参数驱动。默认计算时不区分左右，采用双侧参数的平均值或较低值，以防单边微表情误触。

- **[优先级 1] `angry` (愤怒)**
  - **条件:** `browDownLeft > 0.5 && browDownRight > 0.5`
- **[优先级 2] `surprised` (惊讶)**
  - **条件:** `(browOuterUpLeft + browOuterUpRight) / 2.0 > 0.6 && browInnerUp > 0.4`
- **[优先级 3] `sad` (悲伤 / 八字眉)**
  - **条件:** `browInnerUp > 0.5 && (browDownLeft < 0.3 && browDownRight < 0.3)`
- **[兜底] `normal` (默认)**

### 2.2 眼睛 (Eyes)

眼睛分为左右独立计算。以下逻辑以左眼 (`_l`) 为例，右眼 (`_r`) 替换对应参数即可。

- **[优先级 1] `closed` (全闭)**
  - **条件:** `eyeBlinkLeft > 0.8` (眨眼判定阈值较高，防抖极短)
- **[优先级 2] `smile` (笑眼 / 眯眼)**
  - **条件:** `eyeSquintLeft > 0.6 && eyeBlinkLeft < 0.6`
- **[优先级 3] `half` (半闭 / 惺忪)**
  - **条件:** `eyeBlinkLeft > 0.4`
- **[优先级 4] `surprised` (瞪眼)**
  - **条件:** `eyeWideLeft > 0.5`
- **[优先级 5] `down` (下视)**
  - **条件:** `eyeLookDownLeft > 0.6`
- **[兜底] `normal` (默认睁眼)**

### 2.3 嘴部 (Mouth) - 核心难点

嘴部结合了表情、开口度和发音（Lip Sync）。必须严格遵循 `特殊情绪覆盖 -> 发音特征元音 -> 纯开口度 -> 静态情绪` 的判定链。

**最高优先级：特殊表情 (Overrides)**

- **[优先级 1] `smirk` (歪嘴笑)**
  - **条件:** `abs(mouthSmileLeft - mouthSmileRight) > 0.5 && max(mouthSmileLeft, mouthSmileRight) > 0.5`
- **[优先级 2] `curl` (撇嘴 / 卷唇)**
  - **条件:** `mouthRollLower > 0.5 || mouthShrugLower > 0.5`

**次优先级：发音元音 (Vowel Sync)** 前置条件：必须有发声动作 `jawOpen > 0.05` 或嘴唇有显著形变。

- **[优先级 3] `o` (哦)**: `mouthFunnel > 0.45 && jawOpen > 0.1`
- **[优先级 4] `u` (呜)**: `mouthPucker > 0.45 && jawOpen < 0.2`
- **[优先级 5] `i` (衣)**: `mouthStretchLeft > 0.4 && mouthStretchRight > 0.4 && jawOpen < 0.2`
- **[优先级 6] `e` (哎)**: `(mouthSmileLeft + mouthSmileRight) > 0.6 && jawOpen > 0.15`
- **[优先级 7] `a` (啊)**: `jawOpen > 0.4`

**低优先级：开口度与静态情绪 (Fallbacks)** 前置条件：未被上述特征捕获。

- **[优先级 8] `open` (无特征大张嘴)**: `jawOpen > 0.5`
- **[优先级 9] `half` (微张)**: `jawOpen > 0.15`
- **[优先级 10] `smile` (闭嘴笑)**: `(mouthSmileLeft + mouthSmileRight) > 0.6 && jawOpen < 0.1`
- **[优先级 11] `sad` (闭嘴悲伤)**: `(mouthFrownLeft + mouthFrownRight) > 0.6`
- **[兜底] `closed` / `normal` (默认闭嘴)**

### 2.4 面部附属 (Face)

- **[优先级 1] `puff` (鼓腮)**: `cheekPuff > 0.4`

## 3. 边界划分与自定义配置

### 3.1 零点校准与底层平滑

`live-png` **不负责**面部底层数据的校准（Neutral Offset）和信号滤波。 发送端（iOS App）拥有硬件级深度数据和卡尔曼滤波，接收端直接信任收到的数据。表情偏移问题应通过手机端 APP 的“重置校准”按钮解决，而不是在 C++ 引擎中处理。

### 3.2 阈值与对称性自定义

引擎在启动时会读取 `mapping_config.json`。该文件可以覆盖 C++ 硬编码的触发阈值，也可以通过变量绑定来实现**强制逻辑对称**。如果配置缺失，则静默回退到默认值。

**配置文件设计示例 (`mapping_config.json`):**

```
{
  "global": {
    "debounce_ms": 60
  },
  "eyes": {
    "debounce_ms": 20,
    "force_symmetry": true, 
    "symmetry_source": "left", 
    "thresholds": {
      "closed": { "eyeBlinkLeft": 0.75, "eyeBlinkRight": 0.75 }
    }
  },
  "mouth": {
    "thresholds": {
      "o": { "mouthFunnel": 0.4, "jawOpen": 0.1 },
      "a": { "jawOpen": 0.45 }
    }
  }
}
```

**解析逻辑 (C++):**

1. 如果 `eyes.force_symmetry` 为 `true`，且 `symmetry_source` 为 `left`，引擎在接收到 UDP 包后，会在进入状态机前强行执行：`blendshapes["eyeBlinkRight"] = blendshapes["eyeBlinkLeft"];` 等所有眼部参数的复制覆盖。
2. 状态机求值时，优先查询 `thresholds` 节点下的具体参数（如 `eyes.thresholds.closed.eyeBlinkLeft`），查询不到则使用 C++ 结构体里的默认常数。