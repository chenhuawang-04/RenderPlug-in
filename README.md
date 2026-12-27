# Render2D::UI

Render2D::UI is a C++23, **header-only `INTERFACE` library** (`Render2D::UI`) of generic,
Strict-POD UI components and span-only systems built on top of
[Render2D](https://github.com/chenhuawang-04/Render). HTML elements degrade to bare
entities; CSS properties degrade to components; layout, style, paint, text, animation,
event routing, and media (image/audio/video) are pure systems over caller-owned spans.
The design baseline is [`docs/UI_DESIGN.md`](docs/UI_DESIGN.md).

> **Scope:** like the core, this library owns **no ECS and no lifecycle**. Entity
> storage, the app/window loop, and the production asset pipeline are the host's
> responsibility. The core never knows the UI exists (one-way dependency).

## Dependencies

This library is published at https://github.com/chenhuawang-04/RenderPlug-in.
All source dependencies are pinned submodules:

| Submodule | Responsibility |
| --- | --- |
| third_party/Render | compatible Render implementation and its recursive dependencies |
| third_party/zlib | PNG compression |
| third_party/libpng | PNG decode runtime |

```sh
git clone --recurse-submodules https://github.com/chenhuawang-04/RenderPlug-in.git
cd RenderPlug-in
git submodule update --init --recursive
```

`Render2D::UI` links the lightweight `Render2D::Headers` target. There are no
injected sibling include directories or machine-specific math paths.
`RENDER2D_UI_BUILD_VULKAN_RUNTIME=OFF` avoids the full core dependency graph.
Optional `Render2D::UI::VulkanSupport`, `FontSupport` and `PngSupport` targets
opt into their backends separately. CMake never downloads dependencies.

A host that adds Render first has its targets reused. Joint source development
can override `RENDER2D_UI_CORE_SOURCE_DIR`; its default is the Render submodule,
not a sibling checkout. Tests alone use matching core fixtures through
`RENDER2D_UI_CORE_TEST_DIR`. Parent-provided PNG/ZLIB targets may also be reused.
See `docs/DEPENDENCIES.md` for ownership and version-update rules.

## Build & test

CMake presets (Ninja + Clang):

| Preset | Vulkan runtime | Build dir |
| --- | --- | --- |
| `clang-ninja-debug` | ON (full GPU runtimes; GPU tests skip without a device) | `build/` |
| `clang-ninja-lean` | OFF (header-only + PNG decode) | `build_lean/` |

```bash
git submodule update --init --recursive
cmake --preset clang-ninja-debug
cmake --build --preset clang-ninja-debug
ctest --preset clang-ninja-debug          # render2d.ui.<feature> cases
```

GPU-backed tests (`image_upload`, `video_upload`, `sdf_render`, `video_decode_hw`,
`video_ycbcr`, `video_texture_ring`) follow the core's pass-without-a-GPU contract:
they run their real path when a suitable device exists and graceful-skip otherwise.

### Known issue

`render2d.ui.video_decode_hw` currently **fails** (not skips) on this machine's
driver: `configureH264` returns a hard error instead of `Unsupported`, so the test's
graceful-skip path is not taken. Tracked as a follow-up — the skip contract should
cover hard configure failures too (or the configure failure itself fixed).

## Constraint scan

`scripts/scan_constraints.sh` enforces the inherited core invariants — no `std::vector`
(use `Render2D::McVector<T>`), no direct Vulkan memory API (route through the core
`VulkanMemoryCenterAllocator`; the two documented, self-device video leaves
`UiVideoYcbcrSampler.hpp` / `VulkanVideoDecodeRuntime.hpp` carry an explicit,
anti-rot-checked exemption), and no UI-local math structs (use the `MMath` aliases):

```bash
bash scripts/scan_constraints.sh
```

## Continuous integration

`.github/workflows/ci.yml` runs portable constraint and preset checks.
The build matrix checks out all submodules recursively and builds both lean
and full presets using the pinned Render dependency. GPU tests follow their
device availability rules on hosted runners.

## Conventions

Same discipline as the core: Strict-POD components, span-only stateless systems,
`id + generation` resource handles, `McVector` for owned dynamic arrays, clang-tidy
naming enforced as errors (`.clang-tidy`), CTest cases named `render2d.ui.<feature>`,
and an ADR for any contract change (see `docs/UI_DESIGN.md` status header).
