# Render2D::UI -- a generic, header-only UI component library built on Render2D.
#
# Two consumption shapes (docs/UI_DESIGN.md §9):
#   * LEAN (the default render2d_ui INTERFACE target): the Strict-POD components
#     and pure systems need only the core's header-only types + fast_math, so
#     this target consumes the Render2D headers + fast_math include directly,
#     WITHOUT the core's Vulkan/MemoryCenter/ThreadCenter dependency graph.
#   * VULKAN (RENDER2D_UI_BUILD_VULKAN_RUNTIME=ON): the GPU runtimes (image
#     upload, SDF render, video decode/ycbcr, texture ring) pull the core's full
#     graph by add_subdirectory'ing the sibling Render2D checkout and linking
#     Render2D::Render2D, isolated behind render2d_ui_vulkan_support.
#
# This library owns NO ECS and NO lifecycle: tests drive the span-only systems
# with flat row arrays, exactly the shape a host ECS (production) or the core's
# tests/support MiniEcs produces (see tests/ecs_integration_test.cpp).

# 3.28 matches the Render2D core: when RENDER2D_UI_BUILD_VULKAN_RUNTIME is ON this
# add_subdirectory's the core, whose own cmake_minimum_required is 3.28.
cmake_minimum_required(VERSION 3.28)
project(Render2D_UI CXX)

# clang-tidy consumption (-p build), same as the core.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# --- where to find the dependencies we consume as headers -------------------
get_filename_component(_r2d_ui_default_core "${CMAKE_CURRENT_SOURCE_DIR}/../Render2D" ABSOLUTE)

set(RENDER2D_UI_CORE_INCLUDE_DIR "${_r2d_ui_default_core}/include"
    CACHE PATH "Path to the Render2D core include/ directory")
set(RENDER2D_UI_CORE_TEST_DIR "${_r2d_ui_default_core}/tests"
    CACHE PATH "Path to the Render2D tests/ directory (for support/TestHarness.hpp)")
set(RENDER2D_UI_FAST_MATH_INCLUDE_DIR "E:/Project/MelosyneTest/Math/fast_math/include"
    CACHE PATH "Path to the fast_math include/ directory")

# --- the library ------------------------------------------------------------
add_library(render2d_ui INTERFACE)
add_library(Render2D::UI ALIAS render2d_ui)
target_compile_features(render2d_ui INTERFACE cxx_std_23)
target_include_directories(render2d_ui INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${RENDER2D_UI_CORE_INCLUDE_DIR}"
    "${RENDER2D_UI_FAST_MATH_INCLUDE_DIR}")

# --- PNG decode runtime (libpng + zlib) -------------------------------------
# The ONLY part of the UI lib that leaves the lean header-only world. libpng+zlib
# are pinned git submodules under third_party/ (UI_DESIGN.md §9.1), built static
# behind the internal render2d_ui_png_runtime_support target. libpng is included
# by exactly ONE TU (src/Native/PngDecodeRuntime.cpp) and never from the umbrella
# UI.hpp -- the same isolation the core gives FreeType/SDL.
#
# Dependency resolution mirrors the core's three tiers: (1) reuse a host-provided
# zlib/png target if the enclosing project already defines one; else (2)
# add_subdirectory the pinned submodule. (Tier 3 FetchContent is unnecessary -- the
# submodule IS the pin.)
option(RENDER2D_UI_BUILD_PNG_RUNTIME "Build the libpng+zlib PNG decode runtime (ImagePng)" ON)
if(RENDER2D_UI_BUILD_PNG_RUNTIME)
    set(_r2d_ui_zlib_src "${CMAKE_CURRENT_SOURCE_DIR}/third_party/zlib")
    set(_r2d_ui_libpng_src "${CMAKE_CURRENT_SOURCE_DIR}/third_party/libpng")

    # zlib: tier 1 reuse, else tier 2 add_subdirectory -> zlibstatic.
    if(NOT TARGET zlibstatic AND NOT TARGET ZLIB::ZLIB)
        set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
        add_subdirectory("${_r2d_ui_zlib_src}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/zlib" EXCLUDE_FROM_ALL)
    endif()

    # libpng does an unconditional find_package(ZLIB REQUIRED) and links ZLIB::ZLIB.
    # Provide that target from our static zlib, and pre-seed the FindZLIB cache vars
    # so the REQUIRED probe is satisfied by the submodule (never a system zlib).
    if(NOT TARGET ZLIB::ZLIB)
        add_library(ZLIB::ZLIB ALIAS zlibstatic)
    endif()
    set(ZLIB_INCLUDE_DIR "${_r2d_ui_zlib_src}" CACHE PATH "" FORCE)
    set(ZLIB_LIBRARY zlibstatic CACHE STRING "" FORCE)

    # libpng: static only, no shared/framework/tools/tests/install. Force the
    # shipped prebuilt pnglibconf.h (PNG_LIBCONF_HEADER) instead of the AWK-driven
    # generation path: the latter compiles a probe that #includes <zlib.h> at
    # configure time, but zlib's CMake moves the generated zconf.h into its BINARY
    # dir (off that probe's include path), so generation fails. The prebuilt config
    # is the officially-supported no-AWK route and is functionally identical here.
    if(NOT TARGET png_static)
        set(PNG_SHARED OFF CACHE BOOL "" FORCE)
        set(PNG_STATIC ON CACHE BOOL "" FORCE)
        set(PNG_FRAMEWORK OFF CACHE BOOL "" FORCE)
        set(PNG_TESTS OFF CACHE BOOL "" FORCE)
        set(PNG_TOOLS OFF CACHE BOOL "" FORCE)
        set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
        set(PNG_LIBCONF_HEADER "${_r2d_ui_libpng_src}/scripts/pnglibconf.h.prebuilt"
            CACHE FILEPATH "" FORCE)
        add_subdirectory("${_r2d_ui_libpng_src}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/libpng" EXCLUDE_FROM_ALL)
    endif()

    # The single libpng TU, behind an internal target. libpng/zlib headers reach it
    # transitively from png_static; they are NOT propagated to consumers (PRIVATE),
    # so the umbrella stays backend-free. Compiled with -Wall -Wextra (not the
    # project -Werror/-Wpedantic) since it consumes third-party C headers.
    add_library(render2d_ui_png_runtime_support STATIC src/Native/PngDecodeRuntime.cpp)
    target_compile_features(render2d_ui_png_runtime_support PUBLIC cxx_std_23)
    target_include_directories(render2d_ui_png_runtime_support PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${RENDER2D_UI_CORE_INCLUDE_DIR}"
        "${RENDER2D_UI_FAST_MATH_INCLUDE_DIR}")
    target_link_libraries(render2d_ui_png_runtime_support PRIVATE png_static)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(render2d_ui_png_runtime_support PRIVATE -Wall -Wextra)
    elseif(MSVC)
        target_compile_options(render2d_ui_png_runtime_support PRIVATE /W4)
    endif()
endif()

# --- Vulkan image-upload runtime (UI gains the core GPU stack) --------------
# The GPU half of the image pipeline (UI_DESIGN.md §9.1): decoded RGBA8 -> a
# shader-sampled VkImage. This is the deliberate, one-way escalation off the lean
# header-only world -- it pulls the core's full dependency graph (MemoryCenter +
# Vulkan) by add_subdirectory'ing the Render2D submodule and linking
# Render2D::Render2D, exactly the "switch to add_subdirectory(Render2D)" this
# file's top comment anticipated.
#
# It is gated AND isolated: the lean render2d_ui INTERFACE target above is
# untouched, so the pure-POD tests keep building with only fast_math + core
# headers (no Vulkan SDK required). Only render2d_ui_vulkan_support -- and the one
# test that links it -- ever sees Vulkan, the same isolation the single libpng TU
# gets. Set OFF for a Vulkan-free configure.
option(RENDER2D_UI_BUILD_VULKAN_RUNTIME "Build the Vulkan image-upload runtime (UiImageUploadRuntime); pulls the core Vulkan + MemoryCenter graph" ON)
option(RENDER2D_UI_BUILD_FONT_RUNTIME "Build the FreeType + HarfBuzz + SheenBidi font runtime bridge (UiFontShapeRuntime) reusing Render2D core's render2d_font_runtime_support" ON)
if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
    if(NOT TARGET Render2D::Render2D)
        # Consume the core by source. Reuse the core's font runtime (FreeType +
        # HarfBuzz + SheenBidi) when RENDER2D_UI_BUILD_FONT_RUNTIME is ON and the
        # core's submodules are checked out; keep tests/benchmarks/present OFF.
        set(_r2d_ui_have_core_font_submodules OFF)
        if(EXISTS "${_r2d_ui_default_core}/third_party/freetype/CMakeLists.txt"
           AND EXISTS "${_r2d_ui_default_core}/third_party/harfbuzz/CMakeLists.txt"
           AND EXISTS "${_r2d_ui_default_core}/third_party/sheenbidi/CMakeLists.txt")
            set(_r2d_ui_have_core_font_submodules ON)
        endif()

        set(RENDER2D_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(RENDER2D_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
        if(RENDER2D_UI_BUILD_FONT_RUNTIME AND _r2d_ui_have_core_font_submodules)
            set(RENDER2D_BUILD_FONT_RUNTIME ON CACHE BOOL "" FORCE)
        else()
            set(RENDER2D_BUILD_FONT_RUNTIME OFF CACHE BOOL "" FORCE)
        endif()
        set(RENDER2D_BUILD_PRESENT_HOST OFF CACHE BOOL "" FORCE)
        set(RENDER2D_INSTALL OFF CACHE BOOL "" FORCE)
        set(RENDER2D_REQUIRE_VULKAN ON CACHE BOOL "" FORCE)
        add_subdirectory("${_r2d_ui_default_core}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/render2d")
    endif()

    # The UI's Vulkan-only face. The upload runtime is a header-only template, so
    # this is INTERFACE; it links the full core graph and adds the UI include dir.
    # NEVER linked by render2d_ui or pulled by the umbrella UI.hpp -- only by code
    # that explicitly opts into the GPU path (Native/UiImageUploadRuntime.hpp).
    add_library(render2d_ui_vulkan_support INTERFACE)
    add_library(Render2D::UI::VulkanSupport ALIAS render2d_ui_vulkan_support)
    target_compile_features(render2d_ui_vulkan_support INTERFACE cxx_std_23)
    target_include_directories(render2d_ui_vulkan_support INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(render2d_ui_vulkan_support INTERFACE Render2D::Render2D)

    # The UI's FreeType + HarfBuzz + SheenBidi face (decision #40). Reuses the
    # core's render2d_font_runtime_support directly without duplicating any
    # font submodule in ui/. Isolated from the lean render2d_ui and UI.hpp.
    if(RENDER2D_UI_BUILD_FONT_RUNTIME AND TARGET render2d_font_runtime_support)
        add_library(render2d_ui_font_support INTERFACE)
        add_library(Render2D::UI::FontSupport ALIAS render2d_ui_font_support)
        target_compile_features(render2d_ui_font_support INTERFACE cxx_std_23)
        target_include_directories(render2d_ui_font_support INTERFACE
            "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_link_libraries(render2d_ui_font_support INTERFACE render2d_font_runtime_support)
    endif()
endif()

# Shared project warning level for all UI-owned C++ targets (tests + examples).
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    set(_r2d_ui_warn -Wall -Wextra -Wpedantic -Werror)
elseif(MSVC)
    set(_r2d_ui_warn /W4 /WX)
endif()

# --- tests ------------------------------------------------------------------
option(RENDER2D_UI_BUILD_TESTS "Build Render2D::UI tests" ON)
if(RENDER2D_UI_BUILD_TESTS)
    enable_testing()

    # CTest names follow the core convention: render2d.ui.<feature>
    add_executable(render2d_ui_compile_smoke tests/compile_smoke.cpp)
    target_link_libraries(render2d_ui_compile_smoke PRIVATE render2d_ui)
    target_compile_options(render2d_ui_compile_smoke PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.compile_smoke COMMAND render2d_ui_compile_smoke)

    add_executable(render2d_ui_event_bubbling tests/event_bubbling_test.cpp)
    target_link_libraries(render2d_ui_event_bubbling PRIVATE render2d_ui)
    target_include_directories(render2d_ui_event_bubbling PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_event_bubbling PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.event_bubbling COMMAND render2d_ui_event_bubbling)

    add_executable(render2d_ui_layout_block tests/layout_system_test.cpp)
    target_link_libraries(render2d_ui_layout_block PRIVATE render2d_ui)
    target_include_directories(render2d_ui_layout_block PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_layout_block PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.layout_block COMMAND render2d_ui_layout_block)

    add_executable(render2d_ui_layout_sizing tests/layout_sizing_test.cpp)
    target_link_libraries(render2d_ui_layout_sizing PRIVATE render2d_ui)
    target_include_directories(render2d_ui_layout_sizing PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_layout_sizing PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.layout_sizing COMMAND render2d_ui_layout_sizing)

    add_executable(render2d_ui_position tests/position_test.cpp)
    target_link_libraries(render2d_ui_position PRIVATE render2d_ui)
    target_include_directories(render2d_ui_position PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_position PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.position COMMAND render2d_ui_position)

    add_executable(render2d_ui_style_resolve tests/style_resolve_test.cpp)
    target_link_libraries(render2d_ui_style_resolve PRIVATE render2d_ui)
    target_include_directories(render2d_ui_style_resolve PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_style_resolve PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.style_resolve COMMAND render2d_ui_style_resolve)

    add_executable(render2d_ui_paint_sprite tests/paint_system_test.cpp)
    target_link_libraries(render2d_ui_paint_sprite PRIVATE render2d_ui)
    target_include_directories(render2d_ui_paint_sprite PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_paint_sprite PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.paint_sprite COMMAND render2d_ui_paint_sprite)

    # --- batch 2 ---
    add_executable(render2d_ui_flex_layout tests/flex_layout_test.cpp)
    target_link_libraries(render2d_ui_flex_layout PRIVATE render2d_ui)
    target_include_directories(render2d_ui_flex_layout PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_flex_layout PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.flex_layout COMMAND render2d_ui_flex_layout)

    add_executable(render2d_ui_flex_sizing tests/flex_sizing_test.cpp)
    target_link_libraries(render2d_ui_flex_sizing PRIVATE render2d_ui)
    target_include_directories(render2d_ui_flex_sizing PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_flex_sizing PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.flex_sizing COMMAND render2d_ui_flex_sizing)

    add_executable(render2d_ui_flex_wrap tests/flex_wrap_test.cpp)
    target_link_libraries(render2d_ui_flex_wrap PRIVATE render2d_ui)
    target_include_directories(render2d_ui_flex_wrap PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_flex_wrap PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.flex_wrap COMMAND render2d_ui_flex_wrap)

    add_executable(render2d_ui_text_system tests/text_system_test.cpp)
    target_link_libraries(render2d_ui_text_system PRIVATE render2d_ui)
    target_include_directories(render2d_ui_text_system PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_text_system PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.text_system COMMAND render2d_ui_text_system)

    add_executable(render2d_ui_text_layout tests/text_layout_test.cpp)
    target_link_libraries(render2d_ui_text_layout PRIVATE render2d_ui)
    target_include_directories(render2d_ui_text_layout PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_text_layout PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.text_layout COMMAND render2d_ui_text_layout)

    add_executable(render2d_ui_transition tests/transition_test.cpp)
    target_link_libraries(render2d_ui_transition PRIVATE render2d_ui)
    target_include_directories(render2d_ui_transition PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_transition PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.transition COMMAND render2d_ui_transition)

    add_executable(render2d_ui_pseudo_class tests/pseudo_class_test.cpp)
    target_link_libraries(render2d_ui_pseudo_class PRIVATE render2d_ui)
    target_include_directories(render2d_ui_pseudo_class PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_pseudo_class PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.pseudo_class COMMAND render2d_ui_pseudo_class)

    add_executable(render2d_ui_combinator_selector tests/combinator_selector_test.cpp)
    target_link_libraries(render2d_ui_combinator_selector PRIVATE render2d_ui)
    target_include_directories(render2d_ui_combinator_selector PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_combinator_selector PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.combinator_selector COMMAND render2d_ui_combinator_selector)

    add_executable(render2d_ui_ui_transform tests/ui_transform_test.cpp)
    target_link_libraries(render2d_ui_ui_transform PRIVATE render2d_ui)
    target_include_directories(render2d_ui_ui_transform PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_ui_transform PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.ui_transform COMMAND render2d_ui_ui_transform)

    add_executable(render2d_ui_sdf_material tests/sdf_material_test.cpp)
    target_link_libraries(render2d_ui_sdf_material PRIVATE render2d_ui)
    target_include_directories(render2d_ui_sdf_material PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_sdf_material PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.sdf_material COMMAND render2d_ui_sdf_material)

    # Native side tables behind the Media handles (lean, CPU-only, caller storage --
    # no Vulkan, no MemoryCenter): TextBuffer is the UTF-8 store behind TextContent;
    # AudioRuntime is the PCM store + clip-state advance + software mixer for AudioClip.
    add_executable(render2d_ui_text_buffer tests/text_buffer_test.cpp)
    target_link_libraries(render2d_ui_text_buffer PRIVATE render2d_ui)
    target_include_directories(render2d_ui_text_buffer PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_text_buffer PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.text_buffer COMMAND render2d_ui_text_buffer)

    add_executable(render2d_ui_audio_runtime tests/audio_runtime_test.cpp)
    target_link_libraries(render2d_ui_audio_runtime PRIVATE render2d_ui)
    target_include_directories(render2d_ui_audio_runtime PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_audio_runtime PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.audio_runtime COMMAND render2d_ui_audio_runtime)

    # Batch 3, stage 1: the device-free A/V scheduler. VideoClockSystem is a pure-POD
    # system (no codec, no Vulkan) -- it picks current_frame from the playhead and locks
    # it to a master clock, the hard codec-independent half of video playback.
    add_executable(render2d_ui_video_clock tests/video_clock_test.cpp)
    target_link_libraries(render2d_ui_video_clock PRIVATE render2d_ui)
    target_include_directories(render2d_ui_video_clock PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_video_clock PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.video_clock COMMAND render2d_ui_video_clock)

    # Batch 3, stage 2: the codec-independent container parser. Mp4Demux is a hand-rolled
    # ISO-BMFF reader (zero third-party deps, CPU-only, caller-provided output array) that
    # flattens the sample table; VideoDemuxSystem (pure POD) stamps its facts onto VideoMp4
    # rows. Header-only -- the test just links the lean render2d_ui (no Vulkan, no codec).
    add_executable(render2d_ui_mp4_demux tests/mp4_demux_test.cpp)
    target_link_libraries(render2d_ui_mp4_demux PRIVATE render2d_ui)
    target_include_directories(render2d_ui_mp4_demux PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_mp4_demux PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.mp4_demux COMMAND render2d_ui_mp4_demux)

    # Batch 3, stages 2-3 (device-free half): the decoded-frame ring + the pure-POD
    # decode/convert/bind systems. Mp4DecodeRuntime (header-only, CPU, caller storage --
    # synthetic YUV420 stands in for the gated real codec) and VideoDecodeSystem /
    # VideoColorConvertSystem / VideoBindSystem all run without a device, so this links
    # the lean render2d_ui. The gated GPU upload round-trip is render2d.ui.video_upload.
    add_executable(render2d_ui_video_decode tests/video_decode_test.cpp)
    target_link_libraries(render2d_ui_video_decode PRIVATE render2d_ui)
    target_include_directories(render2d_ui_video_decode PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_video_decode PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.video_decode COMMAND render2d_ui_video_decode)

    # Batch 3, stage 2 (real codec, part 1): the H.264 parameter-set / slice-header
    # parser. Native/H264Bitstream.hpp emits NEUTRAL POD structs (no Vulkan), so this
    # parses on the lean render2d_ui with no device. The test round-trips a bit WRITER
    # (tests/H264TestStream.hpp) through the parser; that same scaffolding builds the
    # encoder-free I_PCM keyframe the gated Vulkan Video decode test verifies.
    add_executable(render2d_ui_h264_bitstream tests/h264_bitstream_test.cpp)
    target_link_libraries(render2d_ui_h264_bitstream PRIVATE render2d_ui)
    target_include_directories(render2d_ui_h264_bitstream PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_h264_bitstream PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.h264_bitstream COMMAND render2d_ui_h264_bitstream)

    # Grid: the Native template side table + the explicit-track layout system.
    # Both are lean (pure POD spans, caller storage -- no Vulkan, no MemoryCenter).
    add_executable(render2d_ui_grid_template_store tests/grid_template_store_test.cpp)
    target_link_libraries(render2d_ui_grid_template_store PRIVATE render2d_ui)
    target_include_directories(render2d_ui_grid_template_store PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_grid_template_store PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.grid_template_store COMMAND render2d_ui_grid_template_store)

    add_executable(render2d_ui_grid_layout tests/grid_layout_test.cpp)
    target_link_libraries(render2d_ui_grid_layout PRIVATE render2d_ui)
    target_include_directories(render2d_ui_grid_layout PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_grid_layout PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.grid_layout COMMAND render2d_ui_grid_layout)

    # Inline flow: the atomic-box line breaker + LayoutSystem display:inline /
    # measured-content-height consumption. Lean (pure POD spans).
    add_executable(render2d_ui_inline_layout tests/inline_layout_test.cpp)
    target_link_libraries(render2d_ui_inline_layout PRIVATE render2d_ui)
    target_include_directories(render2d_ui_inline_layout PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_inline_layout PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.inline_layout COMMAND render2d_ui_inline_layout)

    # Paint order: stacking-aware painter's order + multiply-down opacity +
    # ordered sprite emission. Lean (pure POD spans).
    add_executable(render2d_ui_paint_order tests/paint_order_test.cpp)
    target_link_libraries(render2d_ui_paint_order PRIVATE render2d_ui)
    target_include_directories(render2d_ui_paint_order PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_paint_order PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.paint_order COMMAND render2d_ui_paint_order)

    # Overflow clipping + scroll containers (decision #28): clip resolution and
    # scroll clamp/shift. Lean (pure POD spans).
    add_executable(render2d_ui_clip_rect tests/clip_rect_test.cpp)
    target_link_libraries(render2d_ui_clip_rect PRIVATE render2d_ui)
    target_include_directories(render2d_ui_clip_rect PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_clip_rect PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.clip_rect COMMAND render2d_ui_clip_rect)

    # Block-flow correctness (decision #30): border widths as layout inputs,
    # box_sizing domains, vertical margin collapsing. Lean (pure POD spans).
    add_executable(render2d_ui_block_flow tests/block_flow_test.cpp)
    target_link_libraries(render2d_ui_block_flow PRIVATE render2d_ui)
    target_include_directories(render2d_ui_block_flow PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_block_flow PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.block_flow COMMAND render2d_ui_block_flow)

    # Intrinsic sizing (decision #31): min/max-content keywords, shrink-to-fit,
    # aspect-ratio, TextMetrics.min_content_width. Lean (pure POD spans).
    add_executable(render2d_ui_intrinsic_sizing tests/intrinsic_sizing_test.cpp)
    target_link_libraries(render2d_ui_intrinsic_sizing PRIVATE render2d_ui)
    target_include_directories(render2d_ui_intrinsic_sizing PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_intrinsic_sizing PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.intrinsic_sizing COMMAND render2d_ui_intrinsic_sizing)

    # flex spec details (decision #33): box model, freeze-redistribute,
    # align-content, first-baseline alignment.
    add_executable(render2d_ui_flex_spec tests/flex_spec_test.cpp)
    target_link_libraries(render2d_ui_flex_spec PRIVATE render2d_ui)
    target_include_directories(render2d_ui_flex_spec PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_flex_spec PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.flex_spec COMMAND render2d_ui_flex_spec)

    # grid spec completion (decision #34): column flow, dense back-packing,
    # partial explicit placement, multi-span Auto deficit, box model, subgrid seam.
    add_executable(render2d_ui_grid_spec tests/grid_spec_test.cpp)
    target_link_libraries(render2d_ui_grid_spec PRIVATE render2d_ui)
    target_include_directories(render2d_ui_grid_spec PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_grid_spec PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.grid_spec COMMAND render2d_ui_grid_spec)

    # full inline formatting context (decision #35): text fragmentation around
    # atomic boxes, sliced inline boxes (padding/border/margin), strut model.
    add_executable(render2d_ui_ifc_layout tests/ifc_layout_test.cpp)
    target_link_libraries(render2d_ui_ifc_layout PRIVATE render2d_ui)
    target_include_directories(render2d_ui_ifc_layout PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_ifc_layout PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.ifc_layout COMMAND render2d_ui_ifc_layout)

    # advanced text breaking & shaping seam (decision #36): UAX #14 kinsoku/glue,
    # word-break, manual soft hyphens, ellipsis, kerning, shaped glyph wrapping,
    # CSS Fonts 4 font matching & fallback chain.
    add_executable(render2d_ui_text_shaping_layout tests/text_shaping_layout_test.cpp)
    target_link_libraries(render2d_ui_text_shaping_layout PRIVATE render2d_ui)
    target_include_directories(render2d_ui_text_shaping_layout PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_text_shaping_layout PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.text_shaping_layout COMMAND render2d_ui_text_shaping_layout)

    # float + clear + BFC (decision #37): left/right float placement & drop,
    # clearance, BFC avoidance & containment, availableBandAt line-box seam.
    add_executable(render2d_ui_float_bfc tests/float_bfc_test.cpp)
    target_link_libraries(render2d_ui_float_bfc PRIVATE render2d_ui)
    target_include_directories(render2d_ui_float_bfc PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_float_bfc PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.float_bfc COMMAND render2d_ui_float_bfc)

    # table, multi-column, writing-mode (decision #38): CSS table auto/fixed
    # column sizing, multi-col balancing & column-span:all, vertical/RTL mapping.
    add_executable(render2d_ui_table_multicol_writing tests/table_multicol_writing_test.cpp)
    target_link_libraries(render2d_ui_table_multicol_writing PRIVATE render2d_ui)
    target_include_directories(render2d_ui_table_multicol_writing PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_table_multicol_writing PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.table_multicol_writing COMMAND render2d_ui_table_multicol_writing)

    # scroll engineering & incremental layout (decision #39): scrollbar widget
    # geometry, scroll-snap, smooth scroll, virtualized scroll, dirty relayout.
    add_executable(render2d_ui_scroll_engineering tests/scroll_engineering_test.cpp)
    target_link_libraries(render2d_ui_scroll_engineering PRIVATE render2d_ui)
    target_include_directories(render2d_ui_scroll_engineering PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_scroll_engineering PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.scroll_engineering COMMAND render2d_ui_scroll_engineering)

    # position:sticky (decision #32): constraint shifts after ScrollShiftSystem.
    # Lean (pure POD spans).
    add_executable(render2d_ui_sticky tests/sticky_test.cpp)
    target_link_libraries(render2d_ui_sticky PRIVATE render2d_ui)
    target_include_directories(render2d_ui_sticky PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_sticky PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.sticky COMMAND render2d_ui_sticky)

    # --- end-to-end: the whole pipeline on one real tree ---
    add_executable(render2d_ui_integration tests/integration_test.cpp)
    target_link_libraries(render2d_ui_integration PRIVATE render2d_ui)
    target_include_directories(render2d_ui_integration PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
    target_compile_options(render2d_ui_integration PRIVATE ${_r2d_ui_warn})
    add_test(NAME render2d.ui.integration COMMAND render2d_ui_integration)

    # --- PNG decode (libpng): real dependency, lean non-Vulkan path ---
    if(RENDER2D_UI_BUILD_PNG_RUNTIME)
        add_executable(render2d_ui_png_decode tests/png_decode_test.cpp)
        target_link_libraries(render2d_ui_png_decode PRIVATE render2d_ui render2d_ui_png_runtime_support)
        target_include_directories(render2d_ui_png_decode PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_png_decode PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.png_decode COMMAND render2d_ui_png_decode)
    endif()

    # --- image upload (Vulkan): decoded RGBA8 -> sampled VkImage ---
    # CPU-always part validates the lean ImageBindSystem seam; the GPU part runs
    # only when a device is present (createVulkanSmokeContext), else skips -- the
    # same pass-without-a-GPU contract as the core's vulkan_* tests.
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        add_executable(render2d_ui_image_upload tests/image_upload_test.cpp)
        target_link_libraries(render2d_ui_image_upload PRIVATE
            render2d_ui_vulkan_support render2d_ui_png_runtime_support)
        target_include_directories(render2d_ui_image_upload PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_image_upload PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.image_upload COMMAND render2d_ui_image_upload)
    endif()

    # --- video upload (Vulkan): a decoded+converted frame -> sampled VkImage ---
    # The video pipeline's GPU half REUSES UiImageUploadRuntime verbatim (RGBA8 -> VkImage),
    # so this needs no new Vulkan target -- it links the same vulkan-support face. CPU
    # decode+convert always runs; the GPU upload/readback runs only with a device, else
    # skips -- the same pass-without-a-GPU contract as image_upload.
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        add_executable(render2d_ui_video_upload tests/video_upload_test.cpp)
        target_link_libraries(render2d_ui_video_upload PRIVATE render2d_ui_vulkan_support)
        target_include_directories(render2d_ui_video_upload PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_video_upload PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.video_upload COMMAND render2d_ui_video_upload)
    endif()

    # --- video decode (Vulkan Video): REAL H.264 hardware decode ---
    # The drop-in behind the synthetic codec seam. VulkanVideoDecodeRuntime owns its own
    # video-decode device (the core smoke context has no video queue), so this links the
    # vulkan-support face. It decodes an encoder-free I_PCM keyframe and asserts the NV12
    # readback matches byte-for-byte; skips cleanly when no video-decode device exists --
    # the same pass-without-a-GPU contract as image_upload.
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        add_executable(render2d_ui_video_decode_hw tests/video_decode_hw_test.cpp)
        target_link_libraries(render2d_ui_video_decode_hw PRIVATE render2d_ui_vulkan_support)
        target_include_directories(render2d_ui_video_decode_hw PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_video_decode_hw PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.video_decode_hw COMMAND render2d_ui_video_decode_hw)
    endif()

    # --- video texture ring (Vulkan): reusable per-frame textures, no alloc churn ---
    # Replaces the first-cut "new VkImage per presented frame" with a small ring of
    # textures cycled round-robin (UI_DESIGN.md §10 deferred item). CPU input guards
    # always run; the real ring cycle (upload N frames, readback, prove reuse) runs only
    # with a device, else skips -- the same pass-without-a-GPU contract as video_upload.
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        add_executable(render2d_ui_video_texture_ring tests/video_texture_ring_test.cpp)
        target_link_libraries(render2d_ui_video_texture_ring PRIVATE render2d_ui_vulkan_support)
        target_include_directories(render2d_ui_video_texture_ring PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_video_texture_ring PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.video_texture_ring COMMAND render2d_ui_video_texture_ring)
    endif()

    # --- video YCbCr sampler (Vulkan): hardware YUV->RGB ---
    # The GPU color path (UI_DESIGN.md §10 deferred item): sample NV12 through a
    # VkSamplerYcbcrConversion, convert in fixed-function hardware. UiVideoYcbcrSampler owns
    # its own ycbcr-enabled device (the core smoke context doesn't enable the feature and
    # can't make multi-planar images), so this links the vulkan-support face. CPU guards
    # always run; the GPU conversion (cross-checked vs the CPU reference) runs only with an
    # ycbcr-capable device, else skips -- the same pass-without-a-GPU contract.
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        add_executable(render2d_ui_video_ycbcr tests/video_ycbcr_test.cpp)
        target_link_libraries(render2d_ui_video_ycbcr PRIVATE render2d_ui_vulkan_support)
        target_include_directories(render2d_ui_video_ycbcr PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_video_ycbcr PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.video_ycbcr COMMAND render2d_ui_video_ycbcr)
    endif()

    # --- SDF material render (Vulkan): SdfMaterial -> rounded-rect/gradient pixels ---
    # The GPU half of the SDF material path. UiSdfRenderRuntime owns its own pipeline
    # (the core has no SDF shader), so this links only the vulkan-support face. CPU
    # resolve always runs; the GPU render runs when a device + dynamic rendering are
    # present, else skips -- the same pass-without-a-GPU contract as image_upload.
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        add_executable(render2d_ui_sdf_render tests/sdf_render_test.cpp)
        target_link_libraries(render2d_ui_sdf_render PRIVATE render2d_ui_vulkan_support)
        target_include_directories(render2d_ui_sdf_render PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_sdf_render PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.sdf_render COMMAND render2d_ui_sdf_render)
    endif()

    # --- alpha blend render (Vulkan): painter's-order quads through the UI-owned
    # premultiplied-alpha pipeline (decision #27). The core pipeline runtime
    # hardcodes blendEnable=VK_FALSE and is read-only, so UiBlendRenderRuntime
    # creates its own VkGraphicsPipeline with raw Vulkan calls. CPU guards
    # always run; the GPU render runs with a device + dynamic rendering, else
    # skips -- the same pass-without-a-GPU contract.
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        add_executable(render2d_ui_alpha_blend tests/alpha_blend_test.cpp)
        target_link_libraries(render2d_ui_alpha_blend PRIVATE render2d_ui_vulkan_support)
        target_include_directories(render2d_ui_alpha_blend PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_alpha_blend PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.alpha_blend COMMAND render2d_ui_alpha_blend)
    endif()

    # --- overflow clip render (Vulkan): per-quad scissor through the blend
    # pipeline (decision #28). Same pass-without-a-GPU contract.
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        add_executable(render2d_ui_clip_render tests/clip_render_test.cpp)
        target_link_libraries(render2d_ui_clip_render PRIVATE render2d_ui_vulkan_support)
        target_include_directories(render2d_ui_clip_render PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_clip_render PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.clip_render COMMAND render2d_ui_clip_render)
    endif()

    # --- ECS host-level integration: the pipeline through the core's MiniEcs ---
    # Reuses the core's tests/support/MiniEcs (McVector-backed -> needs MemoryCenter),
    # which only the Vulkan-escalated build pulls in -- hence the same gate. It is a
    # CPU-only test (no device), but it links the full core graph through the
    # vulkan-support face to get MemoryCenter + the core Transform/Bounds systems.
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        add_executable(render2d_ui_ecs_integration tests/ecs_integration_test.cpp)
        target_link_libraries(render2d_ui_ecs_integration PRIVATE render2d_ui_vulkan_support)
        target_include_directories(render2d_ui_ecs_integration PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_ecs_integration PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.ecs_integration COMMAND render2d_ui_ecs_integration)

        add_executable(render2d_ui_unified_core_render tests/ui_unified_core_render_test.cpp)
        target_link_libraries(render2d_ui_unified_core_render PRIVATE render2d_ui_vulkan_support)
        target_include_directories(render2d_ui_unified_core_render PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_unified_core_render PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.unified_core_render COMMAND render2d_ui_unified_core_render)
    endif()

    # --- FreeType + HarfBuzz + SheenBidi font shaping runtime (decision #40) --
    # Reuses Render2D core's render2d_font_runtime_support behind the isolated
    # render2d_ui_font_support target. Graceful-skips if no system TTF is found.
    if(TARGET render2d_ui_font_support)
        add_executable(render2d_ui_font_shape_runtime tests/font_shape_runtime_test.cpp)
        target_link_libraries(render2d_ui_font_shape_runtime PRIVATE render2d_ui_font_support)
        target_include_directories(render2d_ui_font_shape_runtime PRIVATE "${RENDER2D_UI_CORE_TEST_DIR}")
        target_compile_options(render2d_ui_font_shape_runtime PRIVATE ${_r2d_ui_warn})
        add_test(NAME render2d.ui.font_shape_runtime COMMAND render2d_ui_font_shape_runtime)
    endif()
endif()

# --- examples ---------------------------------------------------------------
# The grid showcase paints its computed layout to a PNG via libpng's simplified
# write API, so it needs the PNG runtime's vendored libpng. It is an EXAMPLE --
# it demonstrates the layout systems' output, not the GPU render path (that is
# what the render2d.ui.*_render / *_upload tests prove). Registered as a CTest
# case so bit-rot in the example fails the suite.
option(RENDER2D_UI_BUILD_EXAMPLES "Build Render2D::UI examples" ON)
if(RENDER2D_UI_BUILD_EXAMPLES AND RENDER2D_UI_BUILD_PNG_RUNTIME)
    add_executable(render2d_ui_grid_showcase examples/grid_showcase.cpp)
    target_link_libraries(render2d_ui_grid_showcase PRIVATE render2d_ui png_static)
    target_compile_options(render2d_ui_grid_showcase PRIVATE ${_r2d_ui_warn})
    if(RENDER2D_UI_BUILD_TESTS)
        add_test(NAME render2d.ui.example_grid_showcase
                 COMMAND render2d_ui_grid_showcase "${CMAKE_CURRENT_BINARY_DIR}/grid_showcase.png")
    endif()

    # Alpha-blend showcase (decision #27): paint order + multiply-down opacity
    # + premultiplied sprites, composited CPU-side with the GPU's blend math.
    add_executable(render2d_ui_alpha_blend_showcase examples/alpha_blend_showcase.cpp)
    target_link_libraries(render2d_ui_alpha_blend_showcase PRIVATE render2d_ui png_static)
    target_compile_options(render2d_ui_alpha_blend_showcase PRIVATE ${_r2d_ui_warn})
    if(RENDER2D_UI_BUILD_TESTS)
        add_test(NAME render2d.ui.example_alpha_blend_showcase
                 COMMAND render2d_ui_alpha_blend_showcase "${CMAKE_CURRENT_BINARY_DIR}/alpha_blend_showcase.png")
    endif()
endif()
