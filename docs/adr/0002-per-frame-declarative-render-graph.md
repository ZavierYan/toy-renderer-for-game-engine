# Per-Frame Declarative Render Graph Above the RHI

To achieve both flexible multi-pass orchestration and high runtime performance without leaking synchronization boilerplate into rendering features, we chose a **per-frame dynamically rebuilt declarative `RenderGraph`** (Setup / Compile / Execute) sitting strictly above the **RHI**. Each `GraphPass` is registered via a typed `PassData` + Lambda API (`AddPass<PassData>`), uses a `PassBuilder` to declare resource usages (with implicit in-order version tracking), and delegates barrier deduction (`Synchronization2`), dead-pass culling, and `BeginRendering`/`EndRendering` scoping to the graph compiler and executor.

## Considered Options

- **Static Render Graph with explicit invalidation/recompilation**: Avoids per-frame graph construction, but conditional passes, debug toggles, and dynamic resolution changes require brittle cache invalidation logic while per-frame rebuilding with a linear arena costs only tens of microseconds.
- **Linear Pass List**: Minimal initial implementation, but lacks automatic dead-pass culling, dependency-driven reordering, and a clean foundation for future multi-queue scheduling.
- **Virtual base class (`IGraphPass`) instead of typed `PassData` + Lambda**: Familiar OOP style, but introduces per-pass boilerplate and makes data-flow ownership between Setup and Execute less explicit.
- **Immediate VMA physical memory aliasing in MVP**: Maximizes VRAM reuse from day one, but adds significant alignment, aliasing-barrier, and debugging complexity before multi-pass G-Buffer workloads exist.
- **Immediate multi-queue (Async Compute / Transfer) execution in MVP**: Exercises all `QueueType` lanes early, but introduces cross-queue `Timeline Semaphore` and queue-family ownership complexity before the core rendering loop is proven.
- **Manual `BeginRendering`/`EndRendering` inside every pass callback**: Slightly thinner executor, but duplicates attachment boilerplate across every raster pass and risks mismatches between declared attachments and actual rendering targets.

## Consequences

- **Setup / Compile / Execute + Frame Arena**: Graph nodes, `PassData`, and dependency edges are allocated from a per-frame linear arena and discarded at frame end, keeping dynamic pass toggling zero-boilerplate and heap-allocation-free.
- **Automatic sync and culling**: The compiler derives `Synchronization2` barriers and image layout transitions from declared usages, culls passes unreachable from exported outputs (or `SideEffect`-marked passes), and automatically wraps attachment-declaring graphics passes in `BeginRendering`/`EndRendering` (leaving `Compute`, `Transfer`, and explicit Raw graphics passes unwrapped).
- **Two-phase transient allocation**: The API separates `TransientResource` from `ImportedResource` (with explicit initial/final state contracts and `Extract` for cross-frame persistence) from day one; MVP backs transient resources with a lifetime-based descriptor pool and reserves VMA physical memory aliasing behind the same graph interface.
- **Forward-compatible multi-queue & subresource API**: `GraphPass` declarations carry `QueueType` (MVP executes sequentially on `Graphics`) and resource usage declarations carry an optional `SubresourceRange` (MVP tracks whole resources by default), allowing Async Compute and per-mip/per-layer tracking to be enabled in the compiler later without changing existing pass code.
