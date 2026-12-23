# 单模型 MVP 架构与开发规格（Single-Model MVP Spec）

> 本文档是 Wayfinder 规划地图 [游戏引擎向高灵活性高性能渲染器：核心架构与单模型 MVP 规划地图](https://github.com/ZavierYan/toy-renderer-for-game-engine/issues/1) 的收官交付规格，汇总可直接开工的工程边界、模块契约、渲染管线、宿主交互、实施里程碑与验收门禁。
>
> 核心领域术语以 [GLOSSARY.md](../../GLOSSARY.md) 为唯一词汇表；不可逆架构决策与权衡以 `ADR-0001` ~ `ADR-0008` 为单一事实源，本文不再重复展开正文。

## 1. 权威架构索引

| 领域 | 权威文档 | 核心约束摘要 |
| --- | --- | --- |
| 领域词汇 | [GLOSSARY.md](../../GLOSSARY.md) | 统一命名，代码标识符与文档严禁偏离规范术语 |
| 图形 API 与 RHI | [ADR-0001](../adr/0001-vulkan-1-3-thin-handle-based-rhi.md) | Vulkan 1.3+ + 自研薄 `RHI`（强类型代际 `Resource Handle` + 粗粒度虚接口 + `NativeWindowHandle`），上层零 `vulkan.h` 泄漏 |
| 帧内 Pass 调度 | [ADR-0002](../adr/0002-per-frame-declarative-render-graph.md) | 每帧重建声明式 `RenderGraph`（Setup/Compile/Execute + Arena、自动 `Synchronization2` Barrier 与死 Pass 裁剪、`TransientResource`/`ImportedResource` 分离） |
| Shader 与材质 | [ADR-0003](../adr/0003-slang-reflection-driven-material-system.md) | Slang 唯一源码 + `ShaderReflection` 全自动推导 + 频率分级绑定（Set 0/1/2 + Push Constants）+ 三层 `ShaderProgram`/`Material`/`MaterialInstance` + 懒加载 `PipelineCache` + 帧边界热重载 |
| 生命周期与多帧 | [ADR-0004](../adr/0004-frame-timeline-and-resource-lifetime.md) | `FramesInFlight = 2` + 64 位 `FrameTimeline` + `DeferredDeletionQueue` + `LinearUploadBuffer` + `UploadManager` + `MemoryUsage` 三档语义 |
| 场景与提交边界 | [ADR-0005](../adr/0005-retained-render-scene-and-gltf-aligned-submission.md) | Asset/Loader 严格外置；纯几何 `Mesh`/`Submesh` + 扁平保留式 `RenderScene` + 纯数据 `RenderView` + `DrawItem` + `StructuredBuffer<ObjectData>`；右手 Y-Up + `[0, 1]` Reverse-Z + `glm` |
| 管线与特性演进 | [ADR-0006](../adr/0006-render-path-and-modern-gpu-feature-phasing.md) | `ForwardRenderPath` + `FrameBlackboard`；线性 HDR（`R16G16B16A16_SFLOAT`）→ ACES Tone Mapping → sRGB；`descriptorIndexing` 与 `multiDrawIndirect`/`drawIndirectCount` 纳入基线 |
| 可观测性与验证 | [ADR-0007](../adr/0007-observability-profiling-and-validation-tiers.md) | 薄 `QueryPool`/Debug Label + `GpuProfiler` 零停顿回读 + `FrameStats`/`FrameProfileSnapshot` + `Debug`/`Development`/`Release` 三档验证与 `DiagnosticCallback` |
| 并发与线程亲和 | [ADR-0008](../adr/0008-concurrency-model-and-parallel-command-recording.md) | 单线程 Render-Owner 主线（Debug 线程断言）+ 每 Worker `ThreadFrameContext` + 可注入 `TaskScheduler` + 窄并发入口帧边界收口 |

### 明确不在 MVP 范围内（Out of Scope）

- 完整游戏引擎非渲染子系统（ECS、物理、音频、脚本、可视化编辑器）。
- 完整 glTF 2.0 规范（骨骼动画、蒙皮、Morph Targets、KHR 扩展、纹理压缩管线）。
- 大规模场景特性（场景图、视锥/遮挡剔除、LOD、阴影、IBL、完整后处理栈、ImGui UI Overlay）。

---

## 2. 工程目录与 CMake Target 隔离

### 2.1 目录结构

```text
/
├── CMakeLists.txt
├── CMakePresets.json              # Debug / Development / Release 三档构建预设
├── GLOSSARY.md
├── docs/
│   ├── adr/                       # ADR-0001 ~ ADR-0008
│   └── specs/
│       └── single-model-mvp.md    # 本规格文档
├── shaders/                       # Slang Shader 源码与公共模块
│   ├── common/
│   │   ├── FrameData.slang        # Set 0: Camera / DirectionalLight / ObjectData[]
│   │   └── VertexInput.slang      # glTF 对齐标准顶点输入结构
│   ├── forward/
│   │   ├── PbrMetallicRoughness.slang
│   │   ├── StylizedToon.slang
│   │   ├── DebugNormalUv.slang
│   │   └── ErrorFallback.slang    # 内置加载失败回退着色器
│   └── postprocess/
│       └── ToneMapAces.slang      # 全屏三角形 ACES Tone Mapping
├── src/
│   ├── rhi/                       # Target: renderer_rhi
│   │   ├── include/renderer/rhi/  # 纯 API 无关公共头文件（严禁 #include <vulkan/vulkan.h>）
│   │   ├── null/                  # 无头单元测试用 Null Backend
│   │   └── vulkan/                # Vulkan 1.3 Backend（内部封装 volk / VMA）
│   ├── core/                      # Target: renderer_core
│   │   ├── include/renderer/      # 对外公共头文件（Renderer / RenderGraph / Material / RenderScene / RenderView / FrameProfileSnapshot）
│   │   ├── graph/                 # RenderGraph / PassBuilder / FrameBlackboard / FrameArena
│   │   ├── shader/                # Slang 编译器前端 / 磁盘缓存 / ShaderReflection / PipelineCache / Material
│   │   ├── frame/                 # FrameContext / ThreadFrameContext / FrameTimeline / DeferredDeletionQueue / LinearUploadBuffer / UploadManager
│   │   ├── scene/                 # Mesh / RenderScene / DrawItem 提取
│   │   ├── path/                  # RenderPath / ForwardRenderPath
│   │   └── diagnostics/           # GpuProfiler / FrameStats / DiagnosticCallback
│   └── host/                      # Target: mvp_host（示例宿主，非核心库）
│       ├── main.cpp
│       ├── OrbitCamera.hpp/.cpp
│       ├── GltfLoader.hpp/.cpp    # 外置最小 .glb/.gltf 静态加载器 + 程序化 UV 球回退
│       └── HostApp.hpp/.cpp       # GLFW 窗口 / NativeWindowHandle / 快捷键 / 标题栏与控制台诊断
└── tests/                         # Target: renderer_tests（基于 Null Backend + doctest）
    ├── test_handle_pool.cpp
    ├── test_render_graph.cpp
    ├── test_deferred_deletion.cpp
    └── test_shader_reflection.cpp
```

### 2.2 CMake Target 依赖关系（编译期硬隔离）

```text
mvp_host (EXE)
 ├── PRIVATE renderer_core
 ├── PRIVATE glfw
 └── PRIVATE fastgltf + stb_image

renderer_core (STATIC)
 ├── PUBLIC  renderer_rhi
 ├── PUBLIC  glm::glm
 └── PRIVATE VulkanSDK::Slang  (仅限 core 内部编译/反射模块，不向 RHI 或宿主泄漏 Slang 头文件)

renderer_rhi (STATIC)
 ├── PUBLIC  (零外部图形 API 头依赖)
 └── PRIVATE volk + VulkanMemoryAllocator + Vulkan::Headers

renderer_tests (EXE)
 ├── PRIVATE renderer_core
 └── PRIVATE doctest::doctest
```

### 2.3 第三方依赖与构建工具链

- **语言标准**：C++20（禁用编译器非标准扩展）。
- **Windows 首选工具链**：**MSVC + Ninja**（原生匹配 `VULKAN_SDK` 内置的 MSVC ABI `slang.lib`/`slangd.lib`，并兼容 RenderDoc / Nsight 符号）；CMake 配置保留 Linux/macOS Clang/GCC 分支。
- **系统 SDK 依赖**：从环境变量 `VULKAN_SDK` 定位 Vulkan Headers 与捆绑版 Slang（`Include/slang`、`Lib/slang.lib` / `slangd.lib`、`Bin/slang*.dll`）。配置 CMake `POST_BUILD` 步骤自动拷贝对应版本的 `slang*.dll` 至 `mvp_host` 与 `renderer_tests` 输出目录。
- **轻量三方库（`FetchContent` 锁定版本 Tag/Commit）**：
  - `volk`、`VulkanMemoryAllocator (VMA)`、`glm`、`GLFW`、`fastgltf`、`stb`（仅 `stb_image.h`）、`doctest`。
- **三档构建预设（`CMakePresets.json`）**（落实 `ADR-0007` 矩阵）：
  - `Debug`：开启 Vulkan Core + Synchronization Validation（默认 `ValidationMode::EnabledBestEffort`，CI 可切 `Required`）、Debug Utils、GPU/CPU Profiling、线程亲和性断言与退出零泄漏校验。
  - `Development`：优化开启（`RelWithDebInfo`），Validation 默认关闭（支持运行时参数开启），Debug Utils 与 GPU/CPU Profiling 保持开启。
  - `Release`：全优化，Validation 与 Debug Utils 编译期零开销裁剪，轻量 Profiling 默认关闭。

---

## 3. MVP 渲染管线与 Slang Shader 契约

### 3.1 `ForwardRenderPath`（至少 2 个可编排 `GraphPass`）

`ForwardRenderPath` 通过 `FrameBlackboard` 在单帧 `RenderGraph` 内注册并编排以下两条核心 `GraphPass`：

1. **`MainForwardPass`**（`QueueType::Graphics`）
   - **声明资源**：创建/写入 `TransientResource` `SceneColorHDR`（`R16G16B16A16_SFLOAT`）与 `SceneDepth`（`D32_SFLOAT`，清零 `0.0`，Reverse-Z `GreaterOrEqual`），`SampleCount = 1`。
   - **执行行为**：绑定 `Set 0`（`FrameData` + `StructuredBuffer<ObjectData>`）、遍历当前 `RenderView` 提取的 `DrawItem` 列表，按需经 `PipelineCache` 获取管线、绑定 `MaterialInstance` 的 `Set 2` 与 Push Constant `objectIndex`（`uint32`，预留 16B），发起 `DrawIndexed`。
2. **`PostProcessPass`**（`QueueType::Graphics`）
   - **声明资源**：读取 `SceneColorHDR`（`RenderGraph` 自动推导 `ColorAttachmentWrite` → `ShaderRead` 的 `Synchronization2` Barrier 与 Layout 转换），写入 `ImportedResource` `SwapchainBackbuffer`（`B8G8R8A8_SRGB` 硬件编码或着色器 sRGB 回退，终态契约自动转换至 `Present`）。
   - **执行行为**：空顶点输入（`ShaderReflection` 自动推导）绘制全屏三角形，执行 ACES Filmic Tone Mapping 与可配置曝光参数输出至 `Swapchain`。

### 3.2 频率分级绑定约定（落实 `ADR-0003` & `ADR-0005`）

- **`Set 0`（Per-Frame）**：`FrameUniforms`（`viewProj`、`invViewProj`、`cameraPos`、单方向光 `DirectionalLight` 方向/颜色/强度、环境光强度、曝光参数）+ `StructuredBuffer<ObjectData>`（`worldMatrix`、`normalMatrix`，16 字节 `std430` 对齐）。
- **`Set 1`（Per-Pass）**：Pass 级瞬态输入（例如 `PostProcessPass` 采样 `SceneColorHDR` + 预设不可变线性采样器）。
- **`Set 2`（Per-Material）**：每个材质着色器独立的 Slang `ParameterBlock<T>`，由 `ShaderReflection` 自动生成 Descriptor Set Layout 与 CPU 影子缓冲区偏移。
- **`Push Constants`（Per-Draw）**：`struct DrawPushConstants { uint objectIndex; uint _pad[3]; };`（16B ≤ 128B）。

### 3.3 三套可切换 Slang Shader 与热重载契约

所有前向 Shader 均 `import FrameData;` 与 `import VertexInput;` 共享公共模块，验证“低样板扩展”与“自由切换”：

1. **`PbrMetallicRoughness`**（默认主着色器）：基于单方向光 GGX 直接光照 + 环境光的最小金属度/粗糙度 PBR，支持 `baseColorFactor`、`metallicFactor`、`roughnessFactor` 与 `BaseColor`（sRGB）/ `Normal`（Linear）/ `MetallicRoughness`（Linear）贴图。
2. **`StylizedToon`**（第 2 套核心切换着色器）：卡通阶梯光照 + 视角边缘光（Rim Light），通过独立 `ParameterBlock<ToonParams>` 暴露 `baseColor`、`bandCount`、`rimColor`、`rimPower` 等参数，既呈现显著视觉差异，又验证跨不同 `ParameterBlock` 布局的 `MaterialInstance` 绑定与切换。
3. **`DebugNormalUv`**（第 3 套可选诊断着色器）：世界法线 / UV 可视化，验证零样板新增着色器。
4. **`ErrorFallback`**（内置回退着色器）：极简洋红色无光照着色器，用于首次加载失败时的安全兜底；热重载失败时保留上一版有效管线并经 `DiagnosticCallback` 输出编译错误。

---

## 4. 外置资产加载器与回退策略

外置 `GltfLoader` 严格位于 `src/host/`（渲染器核心零格式依赖），仅产出格式无关的 `MeshDesc`、`TextureDesc` 与材质参数映射：

- **输入**：命令行参数 `mvp_host.exe <path/to/model.glb|.gltf>`。
- **无参回退**：若未提供路径，自动生成内置程序化 UV 球体（含完整 `Position` / `Normal` / `Tangent` / `TexCoord0` 与 `AABB`），保证编译后无需外部资产即可直接启动验通。
- **多节点静态展开**：递归遍历 glTF 静态节点层级计算世界矩阵，每个包含 Mesh 的节点注册为一个 `RenderObject` 进 `RenderScene`；每个 glTF `Primitive` 1:1 映射为 `Mesh` 内的一个 `Submesh`（`uint16`/`uint32` 索引）。
- **缺失属性/贴图安全回退**：
  - 缺失 `Normal`：计算平直面法线；
  - 缺失 `Tangent`：基于法线构建正交切线（`w = +1.0`）；
  - 缺失 `TexCoord0`：填充 `(0.0, 0.0)`；
  - 缺失贴图：绑定渲染器内置 1×1 默认纹理（白 sRGB BaseColor、平坦 `(0.5, 0.5, 1.0)` Linear Normal、`(1.0, 1.0, 1.0)` Linear MetallicRoughness）。
- **相机自动对焦**：加载完成后聚合场景整体世界 `AABB`，自动将轨道相机目标居中并按包围盒半径设定初始观察距离。

---

## 5. 极简宿主程序（`mvp_host`）与交互规格

- **窗口与表面**：使用 GLFW 创建无客户端 API 窗口（`GLFW_NO_API`），提取 `HWND`/`HINSTANCE`（及 Linux/macOS 对应句柄）构造 `NativeWindowHandle` 注入渲染器；正确转发 Resize 与最小化（`0x0` 跳过提交）事件。
- **诊断信息呈现（零 ImGui 依赖）**：
  - **窗口标题栏**（每 ~250ms 刷新）：显示 `FPS`、`CPU ms`、`MainForward GPU ms`、`PostProcess GPU ms` 与当前激活 Shader 名称。
  - **控制台输出**：经 `DiagnosticCallback` 输出分级日志与 Shader 编译/热重载结果，并支持按键打印完整 `FrameProfileSnapshot` 与 `RenderGraph` 拓扑诊断。
- **交互按键约定**：

| 输入 | 行为 |
| --- | --- |
| 鼠标左键拖拽 | 轨道相机旋转（Yaw / Pitch） |
| 鼠标滚轮 | 轨道相机缩放（距离钳制，防穿透） |
| 鼠标中键 / 右键拖拽 | 轨道相机平移 |
| `R` | 重置轨道相机对齐模型整体 `AABB` |
| `0` | 清除整物体覆写，恢复模型原始 `PbrMetallicRoughness` 材质 |
| `1` / `2` / `3` | 整物体覆写切换至 `PbrMetallicRoughness` / `StylizedToon` / `DebugNormalUv` |
| `F5` | 手动触发帧边界 Shader 热重载（并支持启动参数开启帧首 `mtime` 自动轮询） |
| `P` | 在控制台打印完整 `FrameProfileSnapshot`（CPU/GPU 耗时与 `FrameStats`） |
| `G` | 在控制台导出当前帧 `RenderGraph` 拓扑与 Barrier 诊断（文本/DOT） |
| `Esc` | 优雅退出（触发 `WaitIdle`、全量 `DeferredDeletionQueue` 排空与零泄漏检查） |

---

## 6. 垂直实施里程碑（M0 ~ M4）

实施阶段按以下 5 个可独立编译、可独立验证的垂直里程碑推进：

| 里程碑 | 核心交付内容 | 阶段出口验证 |
| --- | --- | --- |
| **M0：工程骨架与无头底座** | CMake 4 Target 隔离、`CMakePresets.json` 三档配置、`renderer_rhi` 公共接口 + `Resource Handle` 代际池 + Null `Backend`、`DiagnosticCallback`、`renderer_tests`（`doctest`） | `Debug`/`Development`/`Release` 编译通过；`renderer_core` 头文件静态检查无 `vulkan.h`；句柄代际与 Null `Backend` 单测全绿 |
| **M1：Vulkan 1.3 最小出图闭环** | Vulkan 1.3 `Backend`（`volk`/`VMA`、`dynamicRendering`、`synchronization2`、`timelineSemaphore`、`descriptorIndexing`、`multiDrawIndirect`/`drawIndirectCount`）、`Swapchain`、`FrameContext`/`FrameTimeline`/`DeferredDeletionQueue`、`mvp_host`（GLFW）清屏与硬编码三角形 | 窗口正常渲染、拖拽 Resize 与最小化（`0x0`）无崩溃；`Debug` 档 0 Validation Error、退出 0 泄漏 |
| **M2：RenderGraph、上传与 Slang 材质系统** | `RenderGraph`（Setup/Compile/Execute、Frame Arena、自动 Barrier 与死 Pass 裁剪、自动 `BeginRendering`/`EndRendering`）、`UploadManager` + `LinearUploadBuffer`、Slang 运行时编译/磁盘缓存/`ShaderReflection`、三层 `ShaderProgram`/`Material`/`MaterialInstance` + 懒加载 `PipelineCache` | `renderer_tests` 中 `RenderGraph` 裁剪/Barrier 推导、`DeferredDeletionQueue` 与 `ShaderReflection` 单测全绿；磁盘缓存命中生效 |
| **M3：场景提交、双 Pass 与真实 `.glb` 渲染** | `Mesh`/`Submesh`、`RenderScene`/`RenderView`/`DrawItem` + `StructuredBuffer<ObjectData>`、`ForwardRenderPath`（`MainForwardPass` HDR → `PostProcessPass` ACES Tone Mapping）、外置 `fastgltf` + `stb_image` Loader + 内置 UV 球回退 + 轨道相机 | 无参启动可渲染内置 UV 球；传入 `DamagedHelmet.glb` 无畸变正确渲染（Reverse-Z 深度、线性 HDR→sRGB 正确、轨道相机交互顺滑） |
| **M4：多 Shader 切换、热重载、可观测性与验收收口** | `StylizedToon` 与 `DebugNormalUv` Shader、帧边界安全热重载（`F5` + `mtime` 轮询 + 失败回退）、`GpuProfiler` 零停顿时间戳回读、`FrameStats`/`FrameProfileSnapshot`、标题栏与控制台诊断、RenderGraph 拓扑导出 | 通过第 7 节全部端到端验收门禁 |

---

## 7. MVP 端到端验收清单（Acceptance Checklist）

只有当以下全部门禁在本地实测通过时，单模型 MVP 视为达成：

### 7.1 架构与边界门禁
- [ ] **RHI 隔离**：`src/core/` 与 `src/host/` 中零 `#include <vulkan/vulkan.h>` 或原生 `Vk*` 类型；`src/rhi/` 中零 Slang 与窗口库依赖。
- [ ] **Loader 隔离**：`renderer_core` 零 `fastgltf` / `stb_image` / `GLFW` 依赖。
- [ ] **无头单元测试**：`renderer_tests` 在不依赖 GPU 的 Null `Backend` 下全部通过（代际句柄防悬垂、`RenderGraph` 死 Pass 裁剪与 Barrier 推导、`DeferredDeletionQueue` 按 `FrameTimeline` 精确回收、`ShaderReflection` 布局解析）。

### 7.2 渲染与交互功能门禁
- [ ] **单模型渲染**：无参启动正常渲染内置 UV 球；传入外部 `.glb`（如 `DamagedHelmet.glb`）正确加载并居中对焦，法线/贴图/色彩空间（sRGB vs Linear）与 Reverse-Z 深度无瑕疵。
- [ ] **双 `GraphPass` 编排**：`ForwardRenderPath` 经 `RenderGraph` 正确执行 `MainForwardPass`（`R16G16B16A16_SFLOAT` + `D32_SFLOAT`）→ `PostProcessPass`（ACES Tone Mapping → `Swapchain`），`G` 键导出的拓扑图清晰呈现两 Pass 依赖与自动 Barrier。
- [ ] **相机与窗口鲁棒性**：左键旋转、滚轮缩放、中/右键平移、`R` 重置正常；连续拖拽 Resize 与窗口最小化（`0x0`）后再恢复，无画面撕裂、无死锁、无崩溃。

### 7.3 Shader 扩展与热重载门禁
- [ ] **运行时 Shader 切换**：按 `1` / `2` / `3` / `0` 可实时在 `PbrMetallicRoughness`、`StylizedToon`、`DebugNormalUv` 与原始材质间无卡顿切换，且共享统一光照与 `ObjectData`。
- [ ] **安全热重载**：运行中修改 Slang 源码并按 `F5`（或触发自动轮询），新管线在帧边界无撕裂生效，且同名兼容 `MaterialInstance` 参数得以保留。
- [ ] **错误回退**：故意在 Slang 文件中写入语法错误并触发热重载，控制台输出清晰错误诊断，画面安全维持上一版有效管线不崩溃；修复后再次重载恢复正常。

### 7.4 验证、零泄漏与可观测性门禁
- [ ] **零验证错误**：`Debug` 预设开启 Vulkan Core + Synchronization Validation，完整执行“启动加载 → 相机交互 → 多次切换 Shader → 成功/失败热重载 → Resize & 最小化 → 退出”全流程，**0 Validation Error**。
- [ ] **零资源泄漏**：退出时 `DeferredDeletionQueue` 全量排空，VMA 与 Vulkan 对象存活计数归零（Debug 断言通过）。
- [ ] **可观测性与抓帧**：标题栏与 `P` 键输出的 `FrameProfileSnapshot` 展示非零 `MainForwardPass` / `PostProcessPass` GPU 耗时与准确的 `FrameStats`；使用 RenderDoc 抓帧可见清晰命名的资源与嵌套 `GraphPass` Debug Label 层次。
