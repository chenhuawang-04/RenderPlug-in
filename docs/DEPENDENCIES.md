# Dependency ownership

RenderPlug-in is the independent UI extension repository. Its third_party/Render
submodule pins a compatible commit of the Render repository. Render recursively
owns its math, memory, thread, vector, font, windowing and test-image dependencies.
UI owns only its additional zlib and libpng dependencies.

Run git submodule update --init --recursive before configuring. CMake never
clones repositories or downloads archives. An uninitialized required submodule
is a hard configuration error, not a silently substituted system dependency.

The Render2D::UI target links Render2D::Headers. Disabling
RENDER2D_UI_BUILD_VULKAN_RUNTIME gives a math-only Render dependency. PNG can be
disabled independently with RENDER2D_UI_BUILD_PNG_RUNTIME=OFF.
Render2D::UI::VulkanSupport links the complete renderer. FontSupport additionally
links Render2D::FontSupport. PngSupport isolates libpng/zlib in its compiled TU.

A host may add Render first and then UI; the existing namespaced targets are
reused. RENDER2D_UI_CORE_SOURCE_DIR is an explicit source override for joint
development, not a dependency on a particular sibling directory. UI tests use
the matching pinned Render test fixtures via RENDER2D_UI_CORE_TEST_DIR; these
fixtures are never a dependency of the public UI target.

Update Render deliberately: commit and publish Render first, check out that
commit in third_party/Render, run UI tests, then commit the new gitlink in UI.
Do not use git submodule update --remote for reproducible builds.
