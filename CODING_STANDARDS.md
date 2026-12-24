# Coding Standards

Judgement-call invariants enforced during `/code-review`. Mechanical checks (header isolation `#error` guards, banned glossary synonyms, build tiers, and unit tests) are enforced deterministically by `scripts/check.ps1` and `CMakeLists.txt`.

Domain vocabulary lives in [`GLOSSARY.md`](GLOSSARY.md); architectural decisions live in [`docs/adr/`](docs/adr/).

## RenderGraph & Concurrency (ADR-0002, ADR-0008)

- **Physical-handle barrier tracking**: `RenderGraph` barrier deduction must track the last `ResourceState` by allocated physical handle (not only virtual `RGTextureHandle`/`RGBufferHandle`) so pooled transient resources reused within the same frame transition from their true prior state rather than `Undefined`.
- **Parallel pass recording safety**: When `RenderGraph::Execute` dispatches passes across workers, never let two concurrent workers write to the same `RhiCommandList`. Pre-assign deterministic `GpuProfiler` scope/query indices before worker fan-out instead of mutating shared profiler state on worker threads.
- **Render-Owner thread affinity**: Every Render-Owner-only entry point in `renderer_core` (e.g. `RenderGraph`, `RenderScene`, `ShaderHotReloader`) must guard mutations with `ThreadAffinityGuard` so cross-thread misuse fails fast in Debug builds.

## Lifetime & Teardown Safety (ADR-0004)

- **No dangling teardown callbacks**: Any object registering a retirement callback or storing a raw pointer to `DeferredDeletionQueue`, `FrameTimeline`, or `PipelineCache` (e.g. `ShaderHotReloader::RetireContext`) must unregister/null those links in its destructor so non-standard teardown orders cannot dereference freed memory.
- **Timeline consistency**: Upload or synchronization helpers that submit work onto a shared `FrameTimeline` must advance/signal through that `FrameTimeline` (or take an explicit timeline value) rather than maintaining a separate counter that desyncs `FrameTimeline::GetCurrentValue()`.
- **Frame-boundary state transitions**: Shader hot-reload and live material/shader switching happen strictly at frame boundaries, never mid-command-buffer; retired GPU pipelines/programs/descriptors always route through `DeferredDeletionQueue`.

## Vulkan RHI & Shader ABI Invariants (ADR-0001, ADR-0003, ADR-0005)

- **Strict layout validation**: `CreatePipelineLayout` must fail and emit a diagnostic if any `DescriptorSetLayoutHandle` in `setLayouts` is invalid—never silently skip entries and shift descriptor set indices.
- **Immutable sampler arrays**: When `DescriptorBindingDesc::immutableSampler` is valid and `count > 1`, pass an array of `count` `VkSampler` handles to `pImmutableSamplers`.
- **Uniform packing**: `std140` `mat3` uploads must pack 3 columns with 16-byte stride (48 bytes total), matching Slang/Vulkan uniform buffer layout.
- **Cross-platform WSI seams**: Keep platform-specific Vulkan surface creation behind clean `#if defined(_WIN32)` / `#elif defined(__APPLE__)` / `#elif defined(__linux__)` branches so non-Windows builds retain clean compilation seams.
- **Graceful shader fallback**: When a forward material's `ShaderProgram` is missing or fails compilation, bind `ErrorFallback` rather than crashing or silently dropping draws.
