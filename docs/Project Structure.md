# `live-png` 项目结构与模块规范

本项目采用标准的跨平台 C++ CMake 目录结构。核心设计原则是**严格隔离预处理（Init）与运行时（Run）的依赖与逻辑**。

## 1. 顶层目录结构

```
live-png/
├── CMakeLists.txt         # 全局构建配置，定义可执行文件和依赖链接
├── README.md              # 项目说明
├── docs/                  # 项目文档
├── third_party/           # 第三方依赖库 (Header-only 或 git submodules)
│   ├── nlohmann/          # json.hpp
│   ├── stb/               # stb_image_write.h
│   ├── tinyosc/           # tinyosc.h / tinyosc.c
│   └── psd_sdk/           # PSD 解析库
└── src/                   # 源代码目录
    ├── main.cpp           # 程序主入口 (CLI 路由)
    ├── common/            # 公共基础模块 (被 Init 和 Run 共享)
    ├── init/              # 资产预处理模块 (仅 'live-png init' 使用)
    └── run/               # 实时渲染引擎模块 (仅 'live-png run' 使用)
```

## 2. 模块级文件职责定义

### 2.1 主入口 (`src/`)

- **`main.cpp`**
  - **职责:** 纯粹的 CLI 命令行参数解析。根据用户输入的子命令（`init` 或 `run`），将控制权移交给对应模块的入口函数。**不包含任何业务逻辑。**

### 2.2 公共基础模块 (`src/common/`)

- **`config_types.h`**
  - **职责:** 定义 C++ 结构体（如 `CanvasConfig`, `LayerConfig` 等），用于与 `config.json` 进行序列化/反序列化映射。保证 `init` 生成的数据结构与 `run` 读取的数据结构在内存布局上的统一。
- **`logger.h` / `logger.cpp`**
  - **职责:** 提供轻量级的宏或静态函数（如 `LOG_INFO`, `LOG_WARN`, `LOG_ERROR`），统一控制台输出格式。

### 2.3 资产预处理模块 (`src/init/`)

*此目录下的代码编译时需链接庞大的 `psd_sdk`，但运行时引擎完全不需要这些代码。*

- **`init_command.h` / `init_command.cpp`**
  - **职责:** `init` 流程的顶层控制器。管理“读取 -> 切分 -> 导出 -> 写配置”的工作流。
- **`psd_extractor.h` / `psd_extractor.cpp`**
  - **职责:** 封装底层的 `psd_sdk` 调用。将复杂的 PSD 格式转换为标准的 `RawLayer` 结构（包含原始 RGBA 数据和图层名）。
- **`asset_processor.h` / `asset_processor.cpp`**
  - **职责:** 核心图像处理算法。包含透明像素 AABB 裁剪 (`CropTransparentPixels`)、图层的中心切分逻辑，以及镜像翻转的偏移量推导。
- **`config_builder.h` / `config_builder.cpp`**
  - **职责:** 根据 `asset_pipeline_spec.md` 中的规范，拼装 `config.json` 的 JSON 对象。处理“缺失警告”、“左右图层关联”等 Fallback 逻辑。

### 2.4 实时渲染引擎模块 (`src/run/`)

*此目录下的代码追求极低的 CPU/RAM 开销，需链接 `SDL2` 和 `tinyosc`。*

- **`run_command.h` / `run_command.cpp`**
  - **职责:** `run` 流程的顶层控制器。初始化 SDL 环境，加载配置，开启主循环。
- **`osc_receiver.h` / `osc_receiver.cpp`**
  - **职责:** 封装 UDP Socket 和 `tinyosc`。负责在非阻塞模式下监听特定端口，解析 ARKit 的 Blendshape 数据，向外提供一个更新后的 `std::unordered_map<std::string, float>` 或固定结构体。
- **`state_machine.h` / `state_machine.cpp`**
  - **职责:** 核心映射与防抖逻辑。实现 `live_png_blendshape_mapping.md` 中定义的级联阈值判定树（Cascading Decision Tree）和基于时间的防抖滤镜。接收浮点数据，输出各个部位（组）当前激活的图层 ID。
- **`renderer.h` / `renderer.cpp`**
  - **职责:** 封装 SDL2 的图形 API。管理透明窗口的创建、鼠标拖拽逻辑、纹理（Texture）的显存加载与释放，以及基于画家算法的逐层渲染。