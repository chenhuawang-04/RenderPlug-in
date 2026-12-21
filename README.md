# Render2D::UI

Render2D::UI is a C++23, **header-only `INTERFACE` library** (`Render2D::UI`) of generic,
Strict-POD UI components and span-only systems built on top of
[Render2D](https://github.com/chenhuawang-04/Render2D). HTML elements degrade to bare
entities; CSS properties degrade to components; layout, style, paint, text, animation,
event routing, and media (image/audio/video) are pure systems over caller-owned spans.
The design baseline is [`docs/UI_DESIGN.md`](docs/UI_DESIGN.md).

> **Scope:** like the core, this library owns **no ECS and no lifecycle**. Entity
> storage, the app/window loop, and the production asset pipeline are the host's
> responsibility. The core never knows the UI exists (one-way dependency).

## Dependencies

| Dependency | How resolved | Override |
| --- | --- | --- |
| Render2D core headers | sibling checkout `../Render2D/include` (default) | `RENDER2D_UI_CORE_INCLUDE_DIR` |
| Render2D core tests (support harness) | sibling checkout `../Render2D/tests` (default) | `RENDER2D_UI_CORE_TEST_DIR` |
| fast_math (`MMath`) headers | `E:/Project/MelosyneTest/Math/fast_math/include` (default) | `RENDER2D_UI_FAST_MATH_INCLUDE_DIR` |
| zlib + libpng | pinned git submodules under `third_party/` (`git submodule update --init --recursive`) | tier-1 target reuse (`zlibstatic` / `png_static`) |

The optional Vulkan runtime (`RENDER2D_UI_BUILD_VULKAN_RUNTIME=ON`, default) additionally
`add_subdirectory`s the sibling core checkout, whose own three-tier resolver provides
MemoryCenter / fast_math / McVector / ThreadCenter and requires the Vulkan SDK
(`find_package(Vulkan)`; set the standard `VULKAN_SDK` env var). Set the option `OFF`
for a Vulkan-free configure — the lean target and the pure-POD tests never see Vulkan.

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

`.github/workflows/ci.yml`, two tiers mirroring the core:

- **portable-checks** (hosted, every push/PR): constraint scan, conflict-marker scan,
  `CMakePresets.json` validity — no dependencies, no build.
- **full-build** (hosted, pushes to master + manual): checks out the pinned core
  (`v0.1.0`) and fast_math as siblings, then configure → build → `ctest` for **both**
  presets, plus clang-tidy and the constraint scan. No GPU on hosted runners, so
  device-gated tests skip (green ≠ GPU paths exercised).

## Conventions

Same discipline as the core: Strict-POD components, span-only stateless systems,
`id + generation` resource handles, `McVector` for owned dynamic arrays, clang-tidy
naming enforced as errors (`.clang-tidy`), CTest cases named `render2d.ui.<feature>`,
and an ADR for any contract change (see `docs/UI_DESIGN.md` status header).
