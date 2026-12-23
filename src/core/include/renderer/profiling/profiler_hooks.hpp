#pragma once

// Lightweight compile-time external profiler hooks (ADR-0007).
// Zero-overhead no-ops by default; hosts may define RENDERER_EXTERNAL_PROFILE_ZONE(name)
// and RENDERER_EXTERNAL_PROFILE_FRAME() before including this header to bridge to
// Tracy, Superluminal, PIX, or custom instrumentation without adding core dependencies.

#if defined(RENDERER_ENABLE_PROFILING) && RENDERER_ENABLE_PROFILING

#if defined(RENDERER_EXTERNAL_PROFILE_ZONE)
#define RENDERER_PROFILE_ZONE(name) RENDERER_EXTERNAL_PROFILE_ZONE(name)
#else
#define RENDERER_PROFILE_ZONE(name) ((void)0)
#endif

#if defined(RENDERER_EXTERNAL_PROFILE_FRAME)
#define RENDERER_PROFILE_FRAME() RENDERER_EXTERNAL_PROFILE_FRAME()
#else
#define RENDERER_PROFILE_FRAME() ((void)0)
#endif

#else

#define RENDERER_PROFILE_ZONE(name) ((void)0)
#define RENDERER_PROFILE_FRAME() ((void)0)

#endif
