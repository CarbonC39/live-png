# Asset Pipeline Specification

## 1. 命名规范与关键词

在解析 PSD 时，统一将图层名转换为小写。工具通过匹配特定的组名和图层名来分类资产。

### 1.1 屏幕左右侧约定

为了直观映射，我们采用“屏幕左右”而非“角色本身的左右”。

- `_l` (Screen Left): 屏幕左侧（即观众视角的左边，角色的右半脸）
- `_r` (Screen Right): 屏幕右侧（即观众视角的右边，角色的左半脸）
- 面捕数据的映射原则是镜像的：你闭上你的右眼，面捕捕获到 `eyeBlinkRight`，驱动屏幕左侧 `_l` 的图层闭合。

### 1.2 组与图层关键词映射

- **未识别的独立图层:** 如 `hat`, `body`, `hair`。直接应用透明像素裁剪，导出为 PNG，标记为静态图层。
- **眼睛组 (`eyes`):** 支持的子图层: `smile`(闭眼笑), `closed`, `half`, `normal`, `down`(上眼皮耷拉), `surprised`
- **眉毛组 (`brows`):** 支持的子图层: `normal`, `surprised`, `sad`, `angry`
- **嘴部组 (`mouth`):** 支持的子图层: `closed`, `half`, `open`, `o`, `e`, `u`, `i`, `a`, `curl`, `smirk`, `sad`, `normal`, `smile`
- **面部组 (`face`):** 支持的子图层: `half`, `open`, `puff`, `smile`(眼下肌肉)

## 2. 预处理自动处理逻辑

### 2.1 警告不报错机制

如果某个必需的表情缺失（例如 `mouth` 组里没有画 `e`），工具会在终端输出 `[WARN] Missing expected mouth shape: 'e'. Will fallback to 'normal'.` 并在 JSON 中将其指针指向 `normal.png`。如果normal也不存在，就为空不渲染。不阻断生成流程。

指针思路(不列出默认指向normal，然后是空)：

- eyes：
  - smile→closed
- mouth：
  - a、o→open
  - i、e、u→half
  - half→open
  - open→normal
  - curl→sad
  - smirk→smile
  - smile、sad→normal

### 2.2 自动中心切分

**触发条件:** `eyes` 或 `brows` 组下的图层没有 `_l` 或 `_r` 后缀。 **操作逻辑:**

1. 计算该图层的非透明包围盒 (Bounding Box: `W`, `H`)。
2. 从中间 `W / 2` 处切开。
3. 左半部分导出为 `{layer_name}_l.png`，右半部分导出为 `{layer_name}_r.png`。
4. JSON 中分别记录两者的 `offsetX, offsetY`。

### 2.3 自动镜像翻转

**触发条件:** `smirk` (歪嘴笑), `curl` (撇嘴) 等非对称表情没有 `_l` 或 `_r` 后缀。 **操作逻辑:**

1. 默认画师画的是偏向屏幕右侧（`_r`）。
2. 只导出一张贴图 `{layer_name}_r.png`（经透明裁剪）。
3. 在生成的 JSON 配置中，构建两个逻辑节点：
   - `smirk_r`: 指向 `smirk_r.png`, `mirror: false`
   - `smirk_l`: 依然指向 `smirk_r.png`，但设置 `mirror: true`。其 `offsetX` 根据角色的中心线对称推算：`new_offsetX = center_x + (center_x - (old_offsetX + width))`。

## 3. 目标输出结构

预处理完成后，目标文件夹内应只有紧凑裁剪过的 PNG 文件，以及一个定义了渲染顺序和状态结构的 `config.json`。C++ 运行时只读取此文件。

```
{
  "canvas": {
    "width": 2000,
    "height": 4000,
    "center_x": 1000
  },
  "render_order": [
    "body",
    "face",
    "mouth",
    "eyes",
    "brows",
    "hair",
    "beret"
  ],
  "layers": {
    "body": {
      "type": "static",
      "file": "body.png",
      "x": 200, "y": 1500, "w": 1600, "h": 2500,
      "mirror": false
    },
    "eyes": {
      "type": "dynamic",
      "states": {
        "normal_l": { "file": "eyes_normal_l.png", "x": 600, "y": 800, "w": 250, "h": 120, "mirror": false },
        "normal_r": { "file": "eyes_normal_r.png", "x": 1150, "y": 800, "w": 250, "h": 120, "mirror": false }
      }
    },
    "mouth": {
      "type": "dynamic",
      "states": {
        "smirk_r": { "file": "mouth_smirk.png", "x": 950, "y": 1200, "w": 180, "h": 80, "mirror": false },
        "smirk_l": { "file": "mouth_smirk.png", "x": 870, "y": 1200, "w": 180, "h": 80, "mirror": true }
      }
    }
  }
}
```

*注：C++ 运行时主循环根据面捕逻辑求出当前嘴部状态为 `smirk_l` 时，便去 JSON 的 `mouth.states["smirk_l"]` 提取贴图指针、坐标，并调用 `SDL_RenderCopyEx` 传入水平翻转标志。*