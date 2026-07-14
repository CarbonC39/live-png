# live-png

轻量级、跨平台的命令行虚拟主播 (VTuber) PNG 渲染工具。

## 系统要求

- **C++17** 编译器 (GCC 8+, Clang 7+)
- **CMake 3.16+**
- **SDL3** (系统安装或手动构建)

## 构建

```bash
# 安装 SDL3 (Ubuntu/Debian)
sudo apt install libsdl3-dev

# 或者从源码构建 SDL3 到本地目录
git clone https://github.com/libsdl-org/SDL.git --branch release-3.2.0
cd SDL && mkdir build && cd build
cmake .. -DCMAKE_INSTALL_PREFIX=$HOME/.local
make -j$(nproc) install

# 构建 live-png
cd live-png
mkdir build && cd build
cmake .. -DCMAKE_PREFIX_PATH=$HOME/.local  # 如果 SDL3 是本地安装
make -j$(nproc)
./live-png --help
```

## 使用

### 资产预处理: `init`

将 Photoshop PSD 文件转换为裁剪后的 PNG 集合和配置文件。

```bash
# 自动检测当前目录的 .psd 文件
./live-png init

# 指定 PSD 文件
./live-png init avatar.psd

# 指定输出目录和缩放
./live-png init avatar.psd -o ./assets --scale 0.5
```

`--scale` 参数对画布和所有图层进行等比缩放 (默认 1.0，范围 0.0 ~ 4.0)。

### 实时渲染: `run`

启动透明窗口，监听面捕数据并实时渲染。

```bash
# 使用默认端口 9000
./live-png run ./assets

# 指定端口
./live-png run ./assets -p 9001
```

## PSD 图层命名规范

工具通过图层名和 Photoshop 组结构来分类资产。所有名称不区分大小写。

### 图层组 (Photoshop Groups)

| 组名 | 类型 | 支持的图层 |
|------|------|-----------|
| `eyes` | 动态 | `normal`, `smile`, `closed`, `half`, `down`, `surprised` |
| `brows` | 动态 | `normal`, `surprised`, `sad`, `angry` |
| `mouth` | 动态 | `normal`, `smile`, `closed`, `half`, `open`, `o`, `e`, `u`, `i`, `a`, `curl`, `smirk`, `sad` |
| `face` | 动态 | `normal`, `half`, `open`, `puff`, `smile` |
| *(无组)* | 静态 | `body`, `hair`, `hat` 等 — 任意名称 |

### 左右侧约定

- `_l`：屏幕左侧（观众视角的左边）
- `_r`：屏幕右侧（观众视角的右边）

**眼睛/眉毛**：如果图层没有 `_l`/`_r` 后缀，工具会自动以画布中线为中心进行切分，生成左右两份。如果已包含后缀则直接使用。

**歪嘴 (smirk) / 撇嘴 (curl)**：如果没有 `_l`/`_r` 后缀，工具默认视为右侧 `_r`，自动生成镜像的 `_l`。两者共享同一张纹理，`_l` 通过水平翻转渲染。

**嘴部/面部**：通常不需要 `_l`/`_r` 后缀，写在组下即可。

### 命名示例

```
PSD 结构:
├── Group: eyes
│   ├── normal          ← 自动切分为 eyes_normal_l.png / eyes_normal_r.png
│   ├── smile           ← 自动切分为 eyes_smile_l.png / eyes_smile_r.png
│   └── closed          ← 同上
├── Group: mouth
│   ├── normal          ← mouth_normal.png
│   ├── open            ← mouth_open.png
│   ├── smirk           ← 自动生成 smirk_r + 镜像 smirk_l
│   └── ...
├── Group: face
│   ├── normal
│   └── puff
├── body                ← body.png (静态)
└── hair                ← hair.png (静态)
```

## 面捕数据源

引擎通过 UDP 接收 OSC 格式的 ARKit 52 Blendshape 数据，默认端口 9000。兼容 VTubeStudio (VTS) 和 FaceMotion3D (FM3D) 等主流面捕软件。

## mapping_config.json (可选)

放在资产目录下，用于覆盖默认阈值和行为：

```json
{
  "global": {
    "debounce_ms": 60,
    "ema_alpha": 0.3
  },
  "eyes": {
    "debounce_ms": 20,
    "force_symmetry": false,
    "symmetry_source": "left",
    "thresholds": {
      "closed": { "eyeBlinkLeft": 0.75 }
    }
  },
  "mouth": {
    "thresholds": {
      "o": { "mouthFunnel": 0.4, "jawOpen": 0.1 }
    }
  },
  "custom_params": [
    { "osc_address": "/avatar/parameters/customParam", "index": 64 }
  ]
}
```

- `ema_alpha`: 0.0 = 完全不响应，1.0 = 无平滑
- `force_symmetry`: 强制左右对称（覆盖网络数据）
- `custom_params`: 映射非标准 OSC 地址到扩展 blendshape 索引 (52-127)

所有字段可选，缺失时使用硬编码默认值。

## 已知限制

- 仅支持 8-bit RGB PSD 文件
- ASCII 路径名（非 ASCII 字符的路径在 Linux 上可能失败）
- 无热重载 — 修改 PSD 后需重新运行 `init`
- 无键盘快捷键退出 run（关闭窗口退出）
