function(render2d_ui_resolve_core)
    set(_render2d_ui_required_target Render2D::Headers)
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
        set(_render2d_ui_required_target Render2D::Render2D)
    endif()
    if(NOT TARGET ${_render2d_ui_required_target})
        if(TARGET Render2D::Headers)
            message(FATAL_ERROR
                "UI needs the full Render runtime, but the host provided only Headers. "
                "Build Render with RENDER2D_HEADERS_ONLY=OFF or disable RENDER2D_UI_BUILD_VULKAN_RUNTIME.")
        endif()
        if(NOT EXISTS "${RENDER2D_UI_CORE_SOURCE_DIR}/CMakeLists.txt")
            message(FATAL_ERROR
                "Render submodule is missing at '${RENDER2D_UI_CORE_SOURCE_DIR}'. "
                "Run git submodule update --init --recursive in RenderPlug-in, "
                "or set RENDER2D_UI_CORE_SOURCE_DIR to a compatible Render checkout.")
        endif()
        set(RENDER2D_HEADERS_ONLY ON)
        if(RENDER2D_UI_BUILD_VULKAN_RUNTIME)
            set(RENDER2D_HEADERS_ONLY OFF)
        endif()
        set(RENDER2D_BUILD_TESTS OFF)
        set(RENDER2D_BUILD_BENCHMARKS OFF)
        set(RENDER2D_BUILD_PRESENT_HOST OFF)
        set(RENDER2D_BUILD_FONT_RUNTIME ${RENDER2D_UI_BUILD_FONT_RUNTIME})
        set(RENDER2D_INSTALL OFF)
        add_subdirectory("${RENDER2D_UI_CORE_SOURCE_DIR}"
            "${CMAKE_CURRENT_BINARY_DIR}/_deps/render" EXCLUDE_FROM_ALL)
    endif()
    if(NOT TARGET Render2D::Headers)
        message(FATAL_ERROR "This Render version does not provide Render2D::Headers. Update the pinned Render submodule.")
    endif()
    if(RENDER2D_UI_BUILD_VULKAN_RUNTIME AND RENDER2D_UI_BUILD_FONT_RUNTIME
       AND NOT TARGET Render2D::FontSupport)
        message(FATAL_ERROR
            "UI font support requires Render2D::FontSupport. Enable RENDER2D_BUILD_FONT_RUNTIME "
            "in the host Render build, or disable RENDER2D_UI_BUILD_FONT_RUNTIME.")
    endif()
endfunction()
