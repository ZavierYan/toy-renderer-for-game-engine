# Vulkan 1.3+ Backend Behind a Custom Thin Handle-Based RHI

We target Windows first with a path to Linux and macOS, while aiming for a high-performance, embeddable game-engine rendering subsystem. We chose **Vulkan 1.3+** as the sole initial graphics backend behind a **custom thin RHI** that exposes strongly typed generational handles for GPU resources, thin virtual interfaces for coarse control objects (`RhiDevice`, `RhiCommandList`, `RhiSwapchain`), and zero dependency on windowing libraries (`NativeWindowHandle` injection).

## Considered Options

- **DirectX 12 as initial backend**: Excellent Windows tooling (PIX), but moving to Linux or macOS later requires implementing a second backend from scratch.
- **WebGPU (Dawn / wgpu-native)**: Easiest cross-platform setup, but too high-level for explicit synchronization, bindless resource models, and fine-grained memory control.
- **Direct Vulkan without an RHI**: Fastest initial code, but leaks `Vk*` types into the Render Graph and resource layers, making future backend isolation or unit testing without a GPU prohibitively expensive.
- **Third-party RHI (e.g. NVRHI / Diligent)**: Reduces initial wrapper code, but couples our architecture, build system, and evolution pace to an external abstraction model.
- **Static dispatch / PIMPL for coarse RHI objects**: Eliminates all virtual dispatch, but prevents injecting a Null/Mock backend for headless unit testing or hosting multiple backends in the same build.

## Consequences

- Upper layers (Render Graph, Shader/Material system, resource lifetime management) must never `#include` native graphics API headers.
- The RHI stays intentionally thin and explicit: it exposes barriers (`Synchronization2`), dynamic rendering (`BeginRendering`/`EndRendering`), explicit sync primitives (Fence / Timeline Semaphore), logical queues (`Graphics` / `Compute` / `Transfer`), and `CommandPool`-allocated `CommandList`s. Automatic barrier deduction, deferred destruction, and pass orchestration belong strictly above the RHI.
- The Vulkan backend requires the modern desktop Vulkan 1.3 core baseline (`dynamicRendering`, `synchronization2`, `timelineSemaphore`, `descriptorIndexing` / `updateAfterBind`, `bufferDeviceAddress`), drops legacy `VkRenderPass` / `VkFramebuffer` paths, and encapsulates VMA (memory suballocation) and volk (dynamic function loading) internally.
- Host applications own window creation and pass a `NativeWindowHandle` into the renderer to construct the `Swapchain`.
