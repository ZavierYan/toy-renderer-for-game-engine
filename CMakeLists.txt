cmake_minimum_required(VERSION 3.24)

project(renderer_for_game_engine LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# -----------------------------------------------------------------------------
# Build Tier (ADR-0007): Debug / Development / Release
# -----------------------------------------------------------------------------
set(RENDERER_BUILD_TIER "" CACHE STRING "Build tier: Debug, Development, or Release")
set_property(CACHE RENDERER_BUILD_TIER PROPERTY STRINGS Debug Development Release)

if(NOT RENDERER_BUILD_TIER)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(RENDERER_BUILD_TIER "Debug")
    elseif(CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
        set(RENDERER_BUILD_TIER "Development")
    else()
        set(RENDERER_BUILD_TIER "Release")
    endif()
endif()

if(RENDERER_BUILD_TIER STREQUAL "Debug")
    set(RENDERER_TIER_DEFS
        RENDERER_BUILD_DEBUG=1
        RENDERER_BUILD_DEVELOPMENT=0
        RENDERER_BUILD_RELEASE=0
        RENDERER_ENABLE_VALIDATION=1
        RENDERER_ENABLE_DEBUG_UTILS=1
        RENDERER_ENABLE_PROFILING=1
        RENDERER_ENABLE_THREAD_ASSERTIONS=1
    )
elseif(RENDERER_BUILD_TIER STREQUAL "Development")
    set(RENDERER_TIER_DEFS
        RENDERER_BUILD_DEBUG=0
        RENDERER_BUILD_DEVELOPMENT=1
        RENDERER_BUILD_RELEASE=0
        RENDERER_ENABLE_VALIDATION=0
        RENDERER_ENABLE_DEBUG_UTILS=1
        RENDERER_ENABLE_PROFILING=1
        RENDERER_ENABLE_THREAD_ASSERTIONS=0
    )
elseif(RENDERER_BUILD_TIER STREQUAL "Release")
    set(RENDERER_TIER_DEFS
        RENDERER_BUILD_DEBUG=0
        RENDERER_BUILD_DEVELOPMENT=0
        RENDERER_BUILD_RELEASE=1
        RENDERER_ENABLE_VALIDATION=0
        RENDERER_ENABLE_DEBUG_UTILS=0
        RENDERER_ENABLE_PROFILING=0
        RENDERER_ENABLE_THREAD_ASSERTIONS=0
    )
else()
    message(FATAL_ERROR "Invalid RENDERER_BUILD_TIER='${RENDERER_BUILD_TIER}'. Expected Debug, Development, or Release.")
endif()

message(STATUS "Renderer build tier: ${RENDERER_BUILD_TIER} (CMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE})")

# -----------------------------------------------------------------------------
# System Dependency: VULKAN_SDK (Vulkan Headers + bundled Slang)
# -----------------------------------------------------------------------------
find_package(Vulkan REQUIRED)

set(RENDERER_VULKAN_SDK "$ENV{VULKAN_SDK}")
if(NOT RENDERER_VULKAN_SDK)
    get_filename_component(RENDERER_VULKAN_SDK "${Vulkan_INCLUDE_DIR}" DIRECTORY)
endif()

if(NOT EXISTS "${RENDERER_VULKAN_SDK}")
    message(FATAL_ERROR "VULKAN_SDK environment variable is not set or points to a non-existent path.")
endif()

if(EXISTS "${RENDERER_VULKAN_SDK}/Include/slang/slang.h")
    set(RENDERER_SLANG_INCLUDE_DIR "${RENDERER_VULKAN_SDK}/Include/slang")
elseif(EXISTS "${RENDERER_VULKAN_SDK}/include/slang/slang.h")
    set(RENDERER_SLANG_INCLUDE_DIR "${RENDERER_VULKAN_SDK}/include/slang")
else()
    message(FATAL_ERROR "Could not find bundled Slang header under ${RENDERER_VULKAN_SDK}/Include/slang or include/slang")
endif()

add_library(VulkanSDK::Slang UNKNOWN IMPORTED)
set_target_properties(VulkanSDK::Slang PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${RENDERER_SLANG_INCLUDE_DIR}"
)

set(RENDERER_SLANG_RUNTIME_DLLS "")

if(WIN32)
    find_library(RENDERER_SLANG_LIB_RELEASE NAMES slang PATHS "${RENDERER_VULKAN_SDK}/Lib" NO_DEFAULT_PATH REQUIRED)
    find_library(RENDERER_SLANG_LIB_DEBUG NAMES slangd slang PATHS "${RENDERER_VULKAN_SDK}/Lib" NO_DEFAULT_PATH REQUIRED)

    if(RENDERER_BUILD_TIER STREQUAL "Debug" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(_selected_slang_lib "${RENDERER_SLANG_LIB_DEBUG}")
    else()
        set(_selected_slang_lib "${RENDERER_SLANG_LIB_RELEASE}")
    endif()

    set_target_properties(VulkanSDK::Slang PROPERTIES
        IMPORTED_LOCATION "${_selected_slang_lib}"
    )

    get_filename_component(_selected_slang_name "${_selected_slang_lib}" NAME_WE)
    if(_selected_slang_name STREQUAL "slangd")
        set(_slang_dll_candidates
            "${RENDERER_VULKAN_SDK}/Bin/slangd.dll"
            "${RENDERER_VULKAN_SDK}/Bin/slang-compiler.dll"
            "${RENDERER_VULKAN_SDK}/Bin/slang-rtd.dll"
            "${RENDERER_VULKAN_SDK}/Bin/slang-glsl-moduled.dll"
            "${RENDERER_VULKAN_SDK}/Bin/slang-glslangd.dll"
        )
    else()
        set(_slang_dll_candidates
            "${RENDERER_VULKAN_SDK}/Bin/slang.dll"
            "${RENDERER_VULKAN_SDK}/Bin/slang-compiler.dll"
            "${RENDERER_VULKAN_SDK}/Bin/slang-rt.dll"
            "${RENDERER_VULKAN_SDK}/Bin/slang-glsl-module.dll"
            "${RENDERER_VULKAN_SDK}/Bin/slang-glslang.dll"
        )
    endif()

    foreach(_dll IN LISTS _slang_dll_candidates)
        if(EXISTS "${_dll}")
            list(APPEND RENDERER_SLANG_RUNTIME_DLLS "${_dll}")
        endif()
    endforeach()

    if(NOT RENDERER_SLANG_RUNTIME_DLLS)
        message(FATAL_ERROR "No Slang runtime DLLs found under ${RENDERER_VULKAN_SDK}/Bin")
    endif()
else()
    find_library(RENDERER_SLANG_LIB NAMES slang PATHS "${RENDERER_VULKAN_SDK}/lib" REQUIRED)
    set_target_properties(VulkanSDK::Slang PROPERTIES
        IMPORTED_LOCATION "${RENDERER_SLANG_LIB}"
    )
endif()

function(renderer_copy_slang_dlls target_name)
    if(WIN32 AND RENDERER_SLANG_RUNTIME_DLLS)
        foreach(_dll IN LISTS RENDERER_SLANG_RUNTIME_DLLS)
            add_custom_command(TARGET ${target_name} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_dll}"
                    "$<TARGET_FILE_DIR:${target_name}>"
                COMMENT "Copying Slang runtime DLL ${_dll} for ${target_name}"
            )
        endforeach()
    endif()
endfunction()

# -----------------------------------------------------------------------------
# Third-Party Dependencies (FetchContent, pinned tags/commits)
# -----------------------------------------------------------------------------
include(FetchContent)

# volk (Vulkan dynamic loader - PRIVATE to renderer_rhi)
set(VOLK_STATIC_DEFINES "" CACHE STRING "" FORCE)
if(WIN32)
    set(VOLK_STATIC_DEFINES VK_USE_PLATFORM_WIN32_KHR CACHE STRING "" FORCE)
endif()
set(VOLK_PULL_IN_VULKAN ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    volk
    GIT_REPOSITORY https://github.com/zeux/volk.git
    GIT_TAG        1.4.304
    GIT_SHALLOW    TRUE
)

# VulkanMemoryAllocator (PRIVATE to renderer_rhi)
set(VMA_BUILD_DOCUMENTATION OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    VulkanMemoryAllocator
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG        v3.2.1
    GIT_SHALLOW    TRUE
)

# glm (PUBLIC to renderer_core)
set(GLM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.1
    GIT_SHALLOW    TRUE
)

# GLFW (PRIVATE to mvp_host)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4
    GIT_SHALLOW    TRUE
)

# fastgltf (PRIVATE to mvp_host)
set(FASTGLTF_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(FASTGLTF_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(FASTGLTF_BUILD_DOCS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    fastgltf
    GIT_REPOSITORY https://github.com/spnda/fastgltf.git
    GIT_TAG        v0.8.0
    GIT_SHALLOW    TRUE
)

# stb (header-only stb_image - PRIVATE to mvp_host)
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        f58f558c120e9b32c217290b80bad1a0729fbb2c
)

# doctest (PRIVATE to renderer_tests)
set(DOCTEST_WITH_TESTS OFF CACHE BOOL "" FORCE)
set(DOCTEST_WITH_MAIN_IN_STATIC_LIB OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG        v2.4.11
    GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(
    volk
    VulkanMemoryAllocator
    glm
    glfw
    fastgltf
    stb
    doctest
)

add_library(stb_image INTERFACE)
target_include_directories(stb_image INTERFACE "${stb_SOURCE_DIR}")

# -----------------------------------------------------------------------------
# Compiler Warning Helper
# -----------------------------------------------------------------------------
function(renderer_apply_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

# -----------------------------------------------------------------------------
# Target 1: renderer_rhi (STATIC)
# - PUBLIC: zero native graphics API headers, zero windowing, zero Slang
# - PRIVATE: volk + VulkanMemoryAllocator + Vulkan::Headers
# -----------------------------------------------------------------------------
add_library(renderer_rhi STATIC
    src/rhi/diagnostics.cpp
    src/rhi/null/null_backend.cpp
    src/rhi/vulkan/vk_vma_impl.cpp
    src/rhi/vulkan/vk_command.cpp
    src/rhi/vulkan/vk_swapchain.cpp
    src/rhi/vulkan/vk_device.cpp
)

target_include_directories(renderer_rhi
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/include"
)

target_compile_definitions(renderer_rhi
    PUBLIC
        ${RENDERER_TIER_DEFS}
)

target_link_libraries(renderer_rhi
    PRIVATE
        volk
        GPUOpen::VulkanMemoryAllocator
        Vulkan::Headers
)

renderer_apply_warnings(renderer_rhi)

# -----------------------------------------------------------------------------
# Target 2: renderer_core (STATIC)
# - PUBLIC: renderer_rhi, glm::glm
# - PRIVATE: VulkanSDK::Slang (never leaked to RHI or mvp_host)
# -----------------------------------------------------------------------------
add_library(renderer_core STATIC
    src/core/renderer.cpp
    src/core/frame/thread_affinity.cpp
    src/core/frame/frame_timeline.cpp
    src/core/frame/deferred_deletion_queue.cpp
    src/core/frame/frame_context.cpp
    src/core/frame/linear_upload_buffer.cpp
    src/core/frame/upload_manager.cpp
    src/core/graph/frame_arena.cpp
    src/core/graph/pass_builder.cpp
    src/core/graph/render_graph.cpp
    src/core/profiling/gpu_profiler.cpp
    src/core/profiling/frame_stats.cpp
    src/core/shader/shader_reflection.cpp
    src/core/shader/shader_compiler.cpp
    src/core/shader/shader_program.cpp
    src/core/shader/shader_hot_reload.cpp
    src/core/shader/material.cpp
    src/core/shader/material_instance.cpp
    src/core/shader/pipeline_cache.cpp
    src/core/scene/mesh.cpp
    src/core/scene/render_view.cpp
    src/core/scene/render_scene.cpp
    src/core/path/forward_render_path.cpp
)

target_include_directories(renderer_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/core/include"
)

target_link_libraries(renderer_core
    PUBLIC
        renderer_rhi
        glm::glm
    PRIVATE
        VulkanSDK::Slang
)

renderer_apply_warnings(renderer_core)

# -----------------------------------------------------------------------------
# Target 3a: mvp_host_assets (STATIC)
# - Externalized asset loaders & procedural geometry (fastgltf/stb_image strictly PRIVATE)
# -----------------------------------------------------------------------------
add_library(mvp_host_assets STATIC
    src/host/asset/gltf_loader.cpp
    src/host/asset/procedural_sphere.cpp
)

target_include_directories(mvp_host_assets
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/host"
)

target_link_libraries(mvp_host_assets
    PUBLIC
        renderer_core
    PRIVATE
        fastgltf::fastgltf
        stb_image
)

renderer_apply_warnings(mvp_host_assets)

# -----------------------------------------------------------------------------
# Target 3: mvp_host (EXE)
# - PRIVATE: renderer_core, mvp_host_assets, glfw, fastgltf, stb_image
# -----------------------------------------------------------------------------
add_executable(mvp_host
    src/host/main.cpp
    src/host/orbit_camera.cpp
)

target_compile_definitions(mvp_host
    PRIVATE
        RENDERER_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
)

add_custom_command(TARGET mvp_host POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        "$<TARGET_FILE_DIR:mvp_host>/shaders"
    COMMENT "Copying Slang shaders for mvp_host"
)

target_link_libraries(mvp_host
    PRIVATE
        renderer_core
        mvp_host_assets
        glfw
        fastgltf::fastgltf
        stb_image
)

renderer_apply_warnings(mvp_host)
renderer_copy_slang_dlls(mvp_host)

# -----------------------------------------------------------------------------
# Target 4: renderer_tests (EXE)
# - PRIVATE: renderer_core, doctest::doctest
# -----------------------------------------------------------------------------
enable_testing()

add_executable(renderer_tests
    tests/test_main.cpp
    tests/test_handle_pool.cpp
    tests/test_diagnostics.cpp
    tests/test_null_backend.cpp
    tests/test_isolation.cpp
    tests/test_frame_lifecycle.cpp
    tests/test_upload_manager.cpp
    tests/test_render_graph.cpp
    tests/test_shader_material.cpp
    tests/test_hot_reload.cpp
    tests/test_scene_and_render_path.cpp
    tests/test_profiling.cpp
)

target_compile_definitions(renderer_tests
    PRIVATE
        RENDERER_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
)

target_link_libraries(renderer_tests
    PRIVATE
        renderer_core
        doctest::doctest
)

renderer_apply_warnings(renderer_tests)
renderer_copy_slang_dlls(renderer_tests)

add_test(NAME renderer_tests COMMAND renderer_tests)

# -----------------------------------------------------------------------------
# Target 5: asset_loader_tests (EXE)
# - Tests externalized host asset loader & procedural geometry without leaking
#   fastgltf/stb_image into renderer_core or renderer_tests
# -----------------------------------------------------------------------------
add_executable(asset_loader_tests
    tests/test_main.cpp
    tests/test_asset_loader.cpp
)

target_link_libraries(asset_loader_tests
    PRIVATE
        mvp_host_assets
        doctest::doctest
)

renderer_apply_warnings(asset_loader_tests)
renderer_copy_slang_dlls(asset_loader_tests)

add_test(NAME asset_loader_tests COMMAND asset_loader_tests)
