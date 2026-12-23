# Renderer

An embeddable, game-engine-oriented rendering subsystem that decouples high-level frame orchestration and shader/material authoring from concrete graphics APIs.

## Language

### RHI & Hardware Abstraction

**RHI**:
The thin, explicit hardware abstraction boundary that exposes GPU primitives to upper layers without leaking native graphics API types or headers.
_Avoid_: Graphics driver, HAL, renderer backend

**Backend**:
A concrete graphics API implementation (such as Vulkan 1.3 or a test-only Null implementation) that fulfills the **RHI** interface.
_Avoid_: Driver, API layer, RHI

**Resource Handle**:
A strongly typed, generational value identifier representing a GPU resource owned inside a **Backend** pool.
_Avoid_: Resource pointer, GPU object, smart pointer

**NativeWindowHandle**:
A platform-agnostic descriptor carrying a host-owned native window handle used by the **RHI** to create a **Swapchain** without depending on any windowing library.
_Avoid_: Window, GLFW window, surface handle

**Swapchain**:
The presentation surface and ring of presentable images bridging a **Backend** with a host-provided **NativeWindowHandle**.
_Avoid_: Backbuffer, framebuffer, window surface

**QueueType**:
A logical GPU execution queue category (`Graphics`, `Compute`, or `Transfer`) exposed by the **RHI**, mapped by a **Backend** onto physical hardware queue families.
_Avoid_: Hardware queue, queue family

**CommandPool**:
A per-thread, per-frame allocator owned by a **Backend** from which **CommandList** instances are allocated and reset.
_Avoid_: Command allocator, command manager

**CommandList**:
A recordable sequence of explicit GPU commands (rendering scopes, draws, dispatches, copies, and barriers) allocated from a **CommandPool** and submitted to a **QueueType**.
_Avoid_: Command buffer, draw list, render context

### Frame Orchestration & Render Graph

**RenderGraph**:
A per-frame, dynamically rebuilt declarative frame schedule that compiles **GraphPass** dependencies into execution order, dead-pass culling, automatic synchronization barriers, and **TransientResource** allocation.
_Avoid_: FrameGraph, RenderPipeline, PassManager

**GraphPass**:
A single logical execution unit within a **RenderGraph** that declares its target **QueueType**, resource read/write intents, and command recording callback.
_Avoid_: Subpass, RenderStage, VkRenderPass

**TransientResource**:
A virtual GPU resource declared within a **RenderGraph** whose lifetime is owned by the graph for a single frame and mapped to a pooled **Resource Handle** during compilation.
_Avoid_: TempTarget, ScratchTexture, VirtualTarget

**ImportedResource**:
An externally owned GPU resource (such as a **Swapchain** image or cross-frame history texture) imported into a **RenderGraph** with explicit initial and final state contracts for automatic synchronization.
_Avoid_: ExternalTarget, PersistentTexture

**PassBuilder**:
The setup-phase declaration interface handed to each **GraphPass** to create **TransientResource** entries and declare resource read/write usages.
_Avoid_: GraphContext, SetupContext

**RenderPath**:
A replaceable high-level rendering strategy (such as Forward or Deferred) that registers and sequences **GraphPass**es into a **RenderGraph** to render a **RenderView**.
_Avoid_: RenderPipeline, RenderLoop, RendererCore

**FrameBlackboard**:
A per-frame typed registry used by a **RenderPath** to share named **TransientResource** and **ImportedResource** handles across **GraphPass**es without coupling pass implementations directly.
_Avoid_: RenderContext, GlobalState, ResourceMap

**TaskScheduler**:
The host-injectable parallel execution interface used by the renderer to dispatch synchronous fork-join workloads (such as parallel **GraphPass** recording) without owning a private thread pool, defaulting to inline single-threaded execution.
_Avoid_: ThreadPool, JobManager, WorkerPool

### Shader & Material System

**ShaderProgram**:
A compiled and linked set of GPU shader stages paired with its **ShaderReflection**, independent of fixed-function pipeline state or render target attachment formats.
_Avoid_: Shader, Effect, ShaderAsset

**ShaderReflection**:
The graphics-API-agnostic metadata extracted from a **ShaderProgram** describing its binding sets, push constant ranges, vertex input slots, and material parameter layout.
_Avoid_: ReflectionData, ShaderLayout, UniformMap

**Material**:
A surface shading template that pairs a **ShaderProgram** with logical render state intent (such as blend, cull, and depth modes) to define how a class of surfaces is rendered.
_Avoid_: ShaderMaterial, PipelineTemplate, MaterialArchetype

**MaterialInstance**:
A concrete parameterization of a **Material** that holds overridden scalar, vector, and texture **Resource Handle** values and owns its per-material GPU binding state.
_Avoid_: MaterialVariant, MaterialOverride, MaterialObject

**PipelineCache**:
The renderer component that lazily creates and reuses concrete **RHI** pipeline **Resource Handle**s keyed by a **Material**'s **ShaderProgram**, render state intent, and the target **GraphPass** attachment formats.
_Avoid_: PSOCache, PipelineManager, PipelineLibrary

### Frame Lifecycle & Resource Management

**FrameContext**:
The per-in-flight-frame execution slot that owns frame-scoped transient allocators and synchronization state while a frame is being recorded or executed on the GPU.
_Avoid_: FrameData, FrameSlot, PerFrameResources

**ThreadFrameContext**:
A per-worker-slot slice within a **FrameContext** holding thread-exclusive recording allocators (such as a **CommandPool**, transient descriptor pool, and upload slice) so workers can record **CommandList**s concurrently without lock contention.
_Avoid_: WorkerState, ThreadData, RecordingContext

**FrameTimeline**:
A monotonically increasing GPU progress counter used to coordinate multi-frame concurrency, deferred resource reclamation, and staging buffer reuse across submissions.
_Avoid_: FrameFence, SyncCounter, FrameNumber

**DeferredDeletionQueue**:
The renderer-layer reclamation queue above the **RHI** that holds retired **Resource Handle**s tagged with their retirement **FrameTimeline** value until the GPU completes all prior work.
_Avoid_: GarbageCollector, ReleaseQueue, DeletionList

**LinearUploadBuffer**:
A per-**FrameContext** host-visible linear allocator reset at frame start for short-lived dynamic GPU data such as frame, pass, and material uniforms.
_Avoid_: DynamicBuffer, RingBuffer, ScratchBuffer

**UploadManager**:
The unified asset transfer coordinator that batches CPU-to-GPU copies for static resources through reusable staging memory reclaimed along the **FrameTimeline**.
_Avoid_: TransferManager, StagingPool, AssetUploader

**MemoryUsage**:
The semantic memory residency intent (`GpuOnly`, `CpuToGpu`, or `GpuToCpu`) passed to the **RHI** when allocating GPU buffers or textures, decoupling callers from graphics-API memory flags.
_Avoid_: MemoryFlags, HeapType, AllocationUsage

### Scene & Submission

**Mesh**:
A pure geometric GPU asset holding vertex and index **Resource Handle**s, local bounding volume, and one or more **Submesh** slices, without permanently owning materials.
_Avoid_: Model, GeometryAsset, RenderMesh

**Submesh**:
A single drawable primitive slice within a **Mesh** (index range, topology, and material slot index), aligned one-to-one with a glTF primitive.
_Avoid_: Primitive, MeshPart, Section

**RenderObject**:
A flat renderable entry registered in a **RenderScene** that binds a **Mesh**, a world-space transform, and per-slot **MaterialInstance** assignments.
_Avoid_: Entity, SceneNode, Actor

**RenderScene**:
A lightweight, flat, retained container owned by the renderer that tracks **RenderObject** entries without maintaining scene-graph hierarchy or ECS state.
_Avoid_: World, SceneGraph, Level

**RenderView**:
A pure-data snapshot of viewing and output parameters (camera transforms, world position, viewport, clip planes, and target configuration) supplied per frame to render a **RenderScene**.
_Avoid_: Camera, Viewport, ViewContext

**DrawItem**:
An immutable, per-frame, per-**RenderView** flattened draw record extracted from a **RenderScene** pairing a **Submesh**, a **MaterialInstance**, an object transform reference, and a sort key for **GraphPass** consumption.
_Avoid_: RenderCommand, DrawCall, BatchEntry

### Observability & Diagnostics

**QueryPool**:
An **RHI**-managed pool of GPU hardware queries (such as timestamps) allocated and reset per **FrameContext** to collect non-blocking GPU execution measurements.
_Avoid_: TimestampBuffer, ProfilerPool, MetricPool

**GpuProfiler**:
The renderer-layer timing coordinator above the **RHI** that automatically brackets **GraphPass** execution (and optional nested scopes) with **QueryPool** timestamps and reads back completed **FrameContext** results without stalling the GPU.
_Avoid_: GpuTimer, PerfTracker, FrameTimer

**FrameProfileSnapshot**:
A pure-data, per-frame observability report exposed to the host application containing CPU phase timings, delayed per-**GraphPass** GPU timings, and aggregated **FrameStats**.
_Avoid_: PerfReport, TimingDump, TelemetryBlob

**FrameStats**:
The per-frame collection of structural and workload counters—such as draw/dispatch counts, submitted geometry counts, pipeline switches, **RenderGraph** pass culling counts, and **TransientResource** reuse rates—merged from per-**CommandList** local tallies and graph compilation metrics.
_Avoid_: RenderMetrics, PerfCounters, DrawStats

**DiagnosticCallback**:
A host-injected logging and diagnostic sink through which the renderer emits categorized, severity-tagged messages from the **RHI**, graphics validation layers, **RenderGraph**, and shader compilation without coupling to a concrete logging library.
_Avoid_: Logger, LogHandler, DebugCallback
