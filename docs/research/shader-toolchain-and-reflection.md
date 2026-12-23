# C++20 现代 Shader 工具链与反射方案调研（Slang vs DXC/HLSL vs GLSL）

> **关联议题**：[#2](https://github.com/ZavierYan/toy-renderer-for-game-engine/issues/2)（所属规划地图：[#1](https://github.com/ZavierYan/toy-renderer-for-game-engine/issues/1)）  
> **调研日期**：2026-12-23  
> **约束前提**：C++20、Windows 优先（保留 Linux / macOS 跨平台演进可能）、核心诉求为 **Shader 易扩展** 与 **高性能**，服务于独立可嵌入的游戏引擎向渲染子系统。

---

## 1. 执行摘要与核心结论

### 1.1 综合对比矩阵

| 评估维度 | **Slang**（Khronos Slang Initiative） | **HLSL + DXC**（+ SPIRV-Reflect） | **GLSL + shaderc/glslang**（+ SPIRV-Reflect/Cross） |
| :--- | :--- | :--- | :--- |
| **多后端输出能力** | **最强**：单一源码直出 SPIR-V（`EmitSpirvDirectly`）、DXIL（经 `dxcompiler.dll`）、MSL、WGSL、GLSL、CUDA/CPU | **中高**：原生输出 DXIL 与 SPIR-V（`-spirv`）；**不直出 MSL**（需串联 Apple Metal Shader Converter 或 SPIRV-Cross） | **较弱**：原生仅输出 SPIR-V；跨 D3D12/Metal 必须经 SPIRV-Cross 反编译（且 D3D12 仍需二次交 DXC 编 DXIL） |
| **自动反射与 C++ API** | **统一跨后端**：内置 `ProgramLayout` / `VariableLayoutReflection` / `ParameterCategory` + `ParameterBlock<T>` 抽象；概念较深但一套代码通吃多后端 | **双后端割裂**：`ID3D12ShaderReflection` 仅支持 DXIL，不支持 SPIR-V；Vulkan 路径必须额外引入 SPIRV-Reflect/Cross | **Vulkan 下极简**：`shaderc` 无反射，配合单文件 `SPIRV-Reflect` 或 `SPIRV-Cross` 可快速生成管线布局，但缺少高级语言级参数分组语义 |
| **模块化与变体管理** | **代差级优势**：原生 `module`/`import`、`.slang-module` 二进制 IR、`interface` + 泛型、**链接期特化**与可选动态派发，大幅削减 `#ifdef` 宏爆炸 | **中等**：HLSL 2021 支持函数/结构体模板与运算符重载，但仍为 `#include` 文本包含，变体仍主要依赖 `#define` 宏组合 | **最弱**：无原生模块/泛型/接口，连 `#include` 也需 `GL_GOOGLE_include_directive` 扩展，变体完全依赖宏拼接 |
| **热重载与编译性能** | 进程内 `IGlobalSession`/`ISession` 支持模块级增量热重载；公共模块可预编为 `.slang-module` 复用，但单次全量编译较 `glslang` 重 | 进程内 `IDxcCompiler3` 支持热重载；基于旧版 LLVM/Clang 3.7，宏变体全量重编开销较高，需依赖磁盘缓存 | 进程内 `shaderc::Compiler` 热重载实现最简单；前端轻量，单次编 SPIR-V 最快，但跨后端转译会抵消速度优势 |
| **Windows + CMake 集成与活跃度** | **极高活跃度**（`v2026.24.2`，已入 Khronos 治理并随 Vulkan SDK 分发）；推荐用预编译二进制，**注意 ABI 尚未稳定，须绑定精确版本 DLL 分发** | **高活跃度**（`v1.10.2611`，随 Windows/Vulkan SDK 分发）；长期演进方向为迁移至 LLVM 上游 Clang HLSL | **成熟稳定**（`glslang 16.7.0`、`shaderc v2026.5`、随 Vulkan SDK 全套打包）；CMake 集成成本最低 |

### 1.2 面向本项目的推荐结论

1. **首选方案：Slang**  
   - 最契合本项目“**Shader 易扩展 + 高性能 + Windows 优先且保留跨平台演进**”的核心诉求。
   - 通过 `ParameterBlock<T>` + 统一反射 API，可将“材质/Pass 参数绑定模型”与具体图形 API（Vulkan / D3D12 / Metal）彻底解耦；通过 `module` / `interface` / 泛型 / 链接期特化，可在不引入宏地狱的前提下扩展多套 Shader 与材质变体。
   - **关键工程约束**：采用预编译包（Vulkan SDK / GitHub Releases / vcpkg）集成而非源码构建；在 C++ 侧封装一层薄反射适配层，并在打包分发时严格随程序绑定所链接版本的 `slang.dll`（及生成 DXIL 时的 `dxcompiler.dll` / `dxil.dll`）。
2. **备选方案：HLSL + DXC（+ SPIRV-Reflect）**  
   - 仅当团队希望强绑定传统 HLSL 生态、且接受双后端维护两套反射代码（DXIL 走 `ID3D12ShaderReflection`，SPIR-V 走 `SPIRV-Reflect`）时考虑。
3. **不推荐作为跨后端主力：GLSL + shaderc/glslang**  
   - 仅适合“确定终身纯 Vulkan 单后端、追求极简工具链”的场景；在 Shader 模块化扩展与跨 D3D12/Metal 演进上存在明显短板。

---

## 2. 分维度深度调研

### 2.1 多图形后端目标输出能力（SPIR-V / DXIL / MSL 等）

#### Slang
- **多目标单一源码**：Slang 定位为面向现代 GPU 的跨平台着色语言与编译器，支持从同一份 `.slang` 源码编译至 **SPIR-V**（Vulkan）、**DXIL**（Direct3D 12）、**MSL**（Metal）、**WGSL**（WebGPU）、**GLSL** 以及 CUDA/CPU 计算目标（见 [Slang Compilation Targets](https://github.com/shader-slang/slang/blob/master/docs/user-guide/09-targets.md)）。
- **直接 SPIR-V 输出**：早期 Slang 通过“先降级到 GLSL 再调用 `glslang`”生成 SPIR-V；现已提供**直接 SPIR-V 后端**（命令行 `-emit-spirv-directly` / API `EmitSpirvDirectly`），不再强制经过 GLSL，可原生利用 Vulkan 指针、内存模型等特性，并配合 `-g2` 生成符合 NonSemantic Shader DebugInfo 规范的调试信息，供 RenderDoc 等工具进行 Slang 源码级调试（见 [SPIR-V Target Specific Features](https://github.com/shader-slang/slang/blob/master/docs/user-guide/a2-01-spirv-target-specific.md)）。
- **DXIL 与 MSL**：生成 DXIL 时，Slang 内部调用 Microsoft 的 `dxcompiler.dll`（DXC）后端完成最终 DXIL 字节码产出；针对 Apple 平台，Slang 可直接输出 MSL 源码供 Metal 工具链编译为 `.metallib`（见 [Metal Target Specific Features](https://github.com/shader-slang/slang/blob/master/docs/user-guide/a2-02-metal-target-specific.md)）。

#### HLSL + DXC
- **双核心目标（DXIL + SPIR-V）**：Microsoft `DirectXShaderCompiler`（DXC）原生支持编译 HLSL 至 **DXIL** 与 **SPIR-V**（通过 `-spirv` 参数启用，映射规则详见 [DXC SPIR-V.rst](https://github.com/microsoft/DirectXShaderCompiler/blob/main/docs/SPIR-V.rst)）。
- **Metal 缺失直出**：DXC 不直接输出 MSL。若未来扩展至 macOS/Metal，必须引入额外转换环节：要么使用 Apple 官方的 [Metal Shader Converter](https://developer.apple.com/metal/shader-converter/)（`metal-shaderconverter` / `libmetalirconverter`）将 DXIL 转为 `.metallib`，要么先编 SPIR-V 再经 `SPIRV-Cross` 转为 MSL。
- **长期演进背景**：DXC 基于老旧的 LLVM/Clang 3.7 分支，Microsoft 正与 LLVM 社区合作将 HLSL 支持迁入上游 Clang/LLVM（见 [Clang HLSL Support](https://clang.llvm.org/docs/HLSLSupport.html)），并规划在未来 DirectX（Shader Model 7）中原生支持 SPIR-V。这意味着 DXC 虽仍在积极维护，但处于“向 Clang HLSL 过渡”的代际周期中。

#### GLSL + shaderc / glslang
- **仅原生面向 SPIR-V**：`KhronosGroup/glslang` 是 Khronos 官方 GLSL/ESSL 参考前端，`google/shaderc` 在其之上封装了更友好的 C/C++ 编译 API 与 `SPIRV-Tools` 优化通道，两者产出均为 **SPIR-V**（见 [KhronosGroup/glslang](https://github.com/KhronosGroup/glslang)、[google/shaderc](https://github.com/google/shaderc)）。
- **跨后端链路冗长**：若要支持 D3D12 或 Metal，必须引入 [KhronosGroup/SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross) 将 SPIR-V 反编译为 HLSL 或 MSL；其中 D3D12 路径还需要把反编译出的 HLSL 再次送入 DXC 编译为 DXIL，工具链复杂且调试源码行号、结构体语义容易在多次转译中劣化。

---

### 2.2 自动反射（Reflection）能力与 C++ API 易用性

对于需要自动构建管线布局（Descriptor Set / Root Signature）、Push Constants、以及顶点输入布局（Vertex Input Layout）的渲染器，三种方案的差异非常显著：

#### Slang：统一的高级语义反射 + `ParameterBlock<T>`
- **统一 API**：通过 `slang::IComponentType::getLayout()` 获取 `slang::ProgramLayout`，遍历 `VariableLayoutReflection` 与 `TypeLayoutReflection`，并使用 `slang::ParameterCategory` 抽象不同后端的绑定空间（见 [Slang Reflection API](https://github.com/shader-slang/slang/blob/master/docs/user-guide/09-reflection.md)）：
  - `DescriptorTableSlot`：Vulkan Descriptor Set / Binding 与 D3D12 Descriptor Table 槽位；
  - `PushConstantBuffer`：对应 Vulkan Push Constants（`[vk::push_constant]`）或 D3D12 Root Constants；
  - `VaryingInput` / `VaryingOutput`：顶点输入属性（location / semantic）与阶段间插值变量；
  - `ConstantBuffer` / `ShaderResource` / `UnorderedAccess` / `SamplerState`：常规资源与常量缓冲偏移。
- **`ParameterBlock<T>` 核心抽象**：允许在 Shader 中将一组 Uniform 标量、纹理、采样器和嵌套结构体打包为一个逻辑参数块（例如 `ParameterBlock<MaterialParams>`、`ParameterBlock<PassParams>`）。Slang 会按目标后端自动映射为 Vulkan Descriptor Set、D3D12 Descriptor Table、Metal Argument Buffer 或 WebGPU Bind Group，并配合反射 API（及 Shader Cursor 模式）自动给出精确字节偏移与槽位索引（见 [Slang Convenience Features](https://github.com/shader-slang/slang/blob/master/docs/user-guide/03-convenience-features.md)）。
- **易用性权衡**：Slang 反射模型比 `SPIRV-Reflect` 更抽象（需要区分 `TypeLayout` 与 `VariableLayout`，并正确累加嵌套结构的各 `ParameterCategory` 偏移），初期编写反射适配层有一定学习成本，但一旦封装完成，即可一次覆盖 Vulkan / D3D12 / Metal，无需为不同后端写多套反射逻辑。

#### HLSL + DXC：双后端反射割裂
- **DXIL 路径**：使用 COM 接口 `IDxcUtils::CreateReflection` 获取 `ID3D12ShaderReflection`，可完整提取 `D3D12_SHADER_INPUT_BIND_DESC`、Constant Buffer 成员偏移、以及 `D3D12_SIGNATURE_PARAMETER_DESC`（顶点输入签名）（见 [microsoft/DirectXShaderCompiler](https://github.com/microsoft/DirectXShaderCompiler)）。
- **SPIR-V 路径**：`ID3D12ShaderReflection` **无法解析 DXC 生成的 SPIR-V**。在 Vulkan 路径下，开发者必须额外引入 `SPIRV-Reflect` 或 `SPIRV-Cross`，并在 DXC 编译参数中开启 `-fspv-reflect`（借助 `SPV_GOOGLE_hlsl_functionality1` 等扩展保留 HLSL semantic 与 counter buffer 信息，见 [DXC SPIR-V.rst](https://github.com/microsoft/DirectXShaderCompiler/blob/main/docs/SPIR-V.rst)）。
- **结论**：若渲染器计划同时面向 Windows D3D12 与跨平台 Vulkan，DXC 方案必然要求在 RHI 上层维护**两套完全不同的反射解析实现**。

#### GLSL + shaderc + SPIRV-Reflect / SPIRV-Cross
- **`shaderc` 本身不负责反射**，仅负责编译产出 SPIR-V 二进制。
- **`SPIRV-Reflect`**（[KhronosGroup/SPIRV-Reflect](https://github.com/KhronosGroup/SPIRV-Reflect)）：
  - 极轻量（核心仅 `spirv_reflect.h` + `spirv_reflect.c`），提供 `spvReflectEnumerateDescriptorBindings`、`spvReflectEnumeratePushConstantBlocks`、`spvReflectEnumerateInputVariables` 等直白接口。
  - `SpvReflectInterfaceVariable::format` 直接与 `VkFormat` 一一对应，非常适合快速自动生成 `VkDescriptorSetLayout`、`VkPushConstantRange` 与 `VkVertexInputAttributeDescription`。
- **`SPIRV-Cross`**（[KhronosGroup/SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross)）：
  - 提供 C++（`spirv_cross::Compiler`）与稳定 C API，通过 `get_shader_resources()` 获取 `uniform_buffers`、`push_constant_buffers`、`stage_inputs` 等，并支持 `get_active_interface_variables()` 过滤死代码剔除后的实际活跃变量。
- **局限**：两者均工作在底层 SPIR-V 字节码层面，缺少 Slang `ParameterBlock<T>` 那样的语言级分组语义；且若 Shader 成员因优化被死代码剔除（DCE），反射结果会随优化变化，需要在引擎侧做好布局合并（Merge across stages）与容错。

---

### 2.3 模块化、泛型/接口与 Shader 变体管理能力

这是本项目“**Shader 易扩展**”诉求下区分度最大的维度：

#### Slang：现代模块化与链接期特化
- **真正的模块系统**：采用 `module` / `import` 替代文本级 `#include`，支持将公共库预编译为目标无关的 `.slang-module` 二进制 IR（`slangc foo.slang -o foo.slang-module`），按需导入链接（见 [Modules and Access Control](https://github.com/shader-slang/slang/blob/master/docs/user-guide/04-modules-and-access-control.md)）。
- **接口与泛型（Interfaces & Generics）**：提供类似 Rust Trait / Swift Protocol 的 `interface` 与带约束的泛型（`where T : IBRDF`）。泛型在**定义期**完成静态类型检查，避免了传统宏展开或 C++ 模板实例化时晦涩的级联报错（见 [Interfaces and Generics](https://github.com/shader-slang/slang/blob/master/docs/user-guide/06-interfaces-generics.md)）。
- **链接期特化（Link-Time Specialization）与动态派发**：
  - 通过 `ISession::createCompositeComponentType()` 将基础着色模块、EntryPoint、链接期常量模块（Link-time Constants）和具体类型实现模块组合后链接，编译器在链接期自动静态特化并裁剪死分支，生成与手写专有 Shader 等价的高性能代码，而无需维护指数级爆炸的 `#ifdef` 宏组合（见 [Link-Time Specialization](https://github.com/shader-slang/slang/blob/master/docs/user-guide/10-link-time-specialization.md)）。
  - 对于需要 Uber-Shader 的场景，也支持通过 `ITypeConformance` 启用接口动态派发（Dynamic Dispatch），在编译开销与运行时分支之间灵活权衡。
- **对本项目的直接价值**：MVP 阶段要验证“至少 2 套可切换/扩展的 Shader”，后续要扩展 PBR / Toon / Debug / Post-Process 等材质与 Pass；使用 Slang 可定义统一的顶点/表面/BRDF 接口，新增着色模型只需新增一个实现模块，样板代码极少。

#### HLSL + DXC
- **HLSL 2021 改进**：自 HLSL 2021（`-HV 2021`，现已为默认版本）起支持模板函数/结构体、运算符重载、位域与严格类型转换（见 [DXC Roadmap](https://github.com/microsoft/DirectXShaderCompiler/wiki/Roadmap)），一定程度上改善了算法复用。
- **结构性短板**：依然基于 C 风格文本 `#include` 预处理器，没有原生模块 IR 与跨模块链接期接口特化机制。大规模 Shader 变体管理仍以 `#define` 宏矩阵为主（DXIL Library 链接仅适用于 DXIL 路径，难以在 SPIR-V 下统一复用）。

#### GLSL + shaderc / glslang
- **语言能力受限**：核心 GLSL 规范无原生模块、无泛型、无接口，甚至不包含标准 `#include`（需依赖扩展 `#extension GL_GOOGLE_include_directive : enable` 并在宿主侧实现 `shaderc::CompileOptions::IncluderInterface`）。
- **变体管理**：完全依赖宏定义（`#define`）或自研源码预处理器拼接。随着 Pass 数量和材质特性增加，Shader 变体爆炸与样板代码维护成本高。

---

### 2.4 运行时/开发期热重载支持与编译性能

#### Slang
- **进程内热重载**：Slang 提供完整的进程内 C++ 编译 API（`slang::createGlobalSession` → `ISession` → `loadModule` → `createCompositeComponentType` → `link` → `getTargetCode`，见 [Compiling Code with Slang](https://github.com/shader-slang/slang/blob/master/docs/user-guide/08-compiling.md)）。开发期监控 `.slang` 文件变动后，可重建 `ISession` 重新加载修改过的模块并触发管线重建，同时保持公共未修改模块从 `.slang-module` 缓存快速载入。
- **编译性能**：由于具备模块级 IR 复用，在多变体/大型 Shader 库场景下可通过避免重复解析公共头文件显著缩短总编译时间；但单文件冷编译开销高于 `glslang`（尤其当目标为 DXIL 时，后端仍需经过 DXC 编译）。生产环境建议离线预编译为 SPIR-V/DXIL 并配合持久化管线/字节码缓存，开发期启用进程内增量热重载。

#### HLSL + DXC
- **进程内热重载**：通过 `IDxcCompiler3::Compile` 配合自定义 `IDxcIncludeHandler` 可在进程内完成热重载编译。
- **编译性能**：DXC 基于 LLVM/Clang 3.7，单次编译相对较重；在 `#include` 嵌套较深且宏变体较多时，开发期全量重编延迟较明显，需要引擎自建头文件依赖图与哈希缓存系统。

#### GLSL + shaderc / glslang
- **进程内热重载**：`shaderc::Compiler::CompileGlslToSpv` 接口简洁直观，开发期文件监听 + 重编译实现成本最低。
- **编译性能**：`glslang` 前端轻量，**单个 GLSL 编译到 SPIR-V 的速度在三者中通常最快**；但如前所述，一旦需要经 SPIRV-Cross 转译 HLSL 再走 DXC 编 DXIL，速度优势即不复存在。

---

### 2.5 Windows + CMake + C++20 项目的集成成本与维护活跃度

#### 生态与维护活跃度（截至 2026-12 实测上游仓数据）
- **Slang**（[shader-slang/slang](https://github.com/shader-slang/slang)）：
  - 最新正式版本：**`v2026.24.2`**（发布于 `2026-12-18`），保持极高频迭代。
  - **治理背书**：2024 年 11 月 21 日，Khronos Group 正式启动 **Slang Initiative**，将 Slang 从 NVIDIA 主导过渡至多厂商开放治理（见 [Khronos Slang 官网](https://shader-slang.org/)）。
  - **SDK 内置**：自 **Vulkan SDK 1.3.296.0** 起，LunarG 正式将 Slang 编译器与运行库纳入 Windows / Linux / macOS Vulkan SDK（见 [LunarG Vulkan SDK](https://www.lunarg.com/vulkan-sdk/)）。
- **DXC**（[microsoft/DirectXShaderCompiler](https://github.com/microsoft/DirectXShaderCompiler)）：
  - 最新正式版本：**`v1.10.2611`**（发布于 `2026-12-02`），持续随 DirectX Shader Model 演进维护，并同时随 Windows SDK 与 Vulkan SDK 分发。
  - 长期路线明确指向向 LLVM 上游 Clang HLSL 过渡（见 [Clang HLSL Support](https://clang.llvm.org/docs/HLSLSupport.html)）。
- **GLSL 工具链**：
  - `KhronosGroup/glslang` 最新版本 **`16.7.0`**（`2026-12-01`）；
  - `google/shaderc` 最新标签 **`v2026.5`**；
  - `KhronosGroup/SPIRV-Reflect` 与 `KhronosGroup/SPIRV-Cross` 均紧跟 **`vulkan-sdk-1.4.370.0`** 同步更新，生态极其稳固。

#### Windows + CMake + C++20 集成成本与实操注意点
- **Slang**：
  - **获取方式**：推荐直接集成预编译二进制（通过 Vulkan SDK、`vcpkg` 的 `shader-slang` 端口或 GitHub Releases 压缩包），**不建议**在业务仓库中用 `FetchContent` 从源码编译整个 Slang（编译依赖多、耗时长）。
  - **C++20 兼容性**：公开头文件 `slang.h` / `slang-com-ptr.h` 为纯 C/COM 风格接口，与 MSVC / Clang-cl C++20 兼容良好。
  - **⚠️ 关键 ABI 坑点**：LunarG 在 Vulkan SDK 1.4.335.0 发布说明中特别警示，**Slang 的二进制 ABI 尚未稳定**（Linux/macOS 以主版本号 `0` 标识如 `libslang-compiler.so.0.2025.xx`，Windows 虽仍名为 `slang.dll` 但规则相同）。因此在 Windows 下构建与分发时，CMake `POST_BUILD` **必须将链接期对应精确版本的 `slang.dll`（以及若启用 DXIL 目标时的 `dxcompiler.dll` / `dxil.dll`）拷贝至可执行文件同目录**，切勿依赖用户机器上的全局环境变量版本。
- **DXC**：
  - Windows 下可通过 Vulkan SDK、NuGet（`Microsoft.Direct3D.DXC`）或 GitHub Releases 获取 `dxcapi.h` + `dxcompiler.lib/.dll` + `dxil.dll`。
  - **注意点**：在 D3D12 非开发者模式下加载 DXIL 需要签名，运行目录必须同时部署 `dxil.dll`；若未来跨平台到 Linux/macOS，需分别拉取对应平台的 `libdxcompiler`。
- **GLSL 工具链**：
  - 集成成本最低：安装 Vulkan SDK 后 CMake 可直接通过 `find_package(Vulkan REQUIRED COMPONENTS shaderc_combined)` 链接 `shaderc`，反射侧直接将 `SPIRV-Reflect` 的两个源文件（`spirv_reflect.h/.c`）纳入静态库目标或通过 `vcpkg` 引入即可。

---

## 3. 对后续架构决策的直接输入

本调研直接支撑规划地图 [#1](https://github.com/ZavierYan/toy-renderer-for-game-engine/issues/1) 中接下来的核心决策：

1. **面向「Shader 扩展机制与材质参数绑定模型」**：
   - 若采纳 **Slang**，材质系统与 Pass 绑定层可直接围绕 **三级参数块（Frame / Pass / Material `ParameterBlock<T>`）+ `PushConstant`（Per-Draw）** 设计，并由 Slang 统一反射层自动驱动 RHI 的 PipelineLayout / DescriptorSetLayout / RootSignature 生成，避免手写重复的绑定描述表。
   - 新增 Shader / 材质变体可通过 Slang `module` + `interface` + 链接期特化实现，直接满足 MVP“至少 2 套可切换/扩展的 Shader”以及远期 PBR/glTF 材质扩展需求。
2. **面向「开发期 vs 发布期工具链边界」**：
   - 建议将 Slang 编译器封装在独立的 `ShaderCompiler` 模块中：
     - **开发期**：进程内持有 `slang::IGlobalSession`，支持 `.slang` 文件监听与热重载，并将编译产物（SPIR-V / DXIL + 序列化反射元数据）写入本地磁盘缓存；
     - **发布期/离线构建**：可通过 `slangc` 或构建工具预编译字节码与反射元数据，运行时仅加载产物而不必强绑定编译器运行库（降低最终发布包体积并规避 ABI 风险）。

---

## 4. 一手参考来源（Primary Sources）

1. **Khronos Slang 官方站点与文档**：<https://shader-slang.org/>
2. **Slang 官方源码与用户指南（`shader-slang/slang`）**：
   - 仓库主页：<https://github.com/shader-slang/slang>
   - 模块与访问控制：<https://github.com/shader-slang/slang/blob/master/docs/user-guide/04-modules-and-access-control.md>
   - 接口与泛型：<https://github.com/shader-slang/slang/blob/master/docs/user-guide/06-interfaces-generics.md>
   - 编译 API：<https://github.com/shader-slang/slang/blob/master/docs/user-guide/08-compiling.md>
   - 反射 API：<https://github.com/shader-slang/slang/blob/master/docs/user-guide/09-reflection.md>
   - 编译目标：<https://github.com/shader-slang/slang/blob/master/docs/user-guide/09-targets.md>
   - 链接期特化：<https://github.com/shader-slang/slang/blob/master/docs/user-guide/10-link-time-specialization.md>
   - SPIR-V 目标特性：<https://github.com/shader-slang/slang/blob/master/docs/user-guide/a2-01-spirv-target-specific.md>
   - Metal 目标特性：<https://github.com/shader-slang/slang/blob/master/docs/user-guide/a2-02-metal-target-specific.md>
3. **Microsoft DirectX Shader Compiler（DXC）**：
   - 仓库主页：<https://github.com/microsoft/DirectXShaderCompiler>
   - SPIR-V 后端规范：<https://github.com/microsoft/DirectXShaderCompiler/blob/main/docs/SPIR-V.rst>
   - 路线图（Roadmap）：<https://github.com/microsoft/DirectXShaderCompiler/wiki/Roadmap>
4. **LLVM / Clang HLSL 支持文档**：<https://clang.llvm.org/docs/HLSLSupport.html>
5. **Apple Metal Shader Converter**：<https://developer.apple.com/metal/shader-converter/>
6. **Khronos & Google GLSL / SPIR-V 工具链**：
   - `KhronosGroup/glslang`：<https://github.com/KhronosGroup/glslang>
   - `google/shaderc`：<https://github.com/google/shaderc>
   - `KhronosGroup/SPIRV-Reflect`：<https://github.com/KhronosGroup/SPIRV-Reflect>
   - `KhronosGroup/SPIRV-Cross`：<https://github.com/KhronosGroup/SPIRV-Cross>
7. **LunarG Vulkan SDK（Slang 集成与 ABI 分发说明）**：<https://www.lunarg.com/vulkan-sdk/>
