# UI SDF material shaders

`sdf.vert` + `sdf.frag` draw one CSS box (drop shadow, rounded-rect fill or
gradient, border ring) analytically, from the per-element parameters that
`MaterialResolveSystem` flattens into `Render2D::UI::SdfMaterial`. The fragment
shader's `struct SdfParams` mirrors `SdfMaterial` field-for-field (all scalars →
std430 lays it out identically), so the CPU block uploads verbatim into the
storage buffer that `Native::UiSdfRenderRuntime` binds.

There is **no in-build shader compiler** (the Render2D core embeds its SPIR-V the
same way). The compiled SPIR-V lives, hand-regenerated, in
`include/Render2D/UI/Native/UiSdfShaders.hpp`. To regenerate after editing a
shader (needs the Vulkan SDK on `PATH`, or use its `Bin/`):

```sh
glslc -O -mfmt=c -fshader-stage=vert sdf.vert -o sdf.vert.inl
glslc -O -mfmt=c -fshader-stage=frag sdf.frag -o sdf.frag.inl
```

Then re-wrap the two `.inl` initializer lists into `UiSdfShaders.hpp` as
`inline constexpr std::array<Render2D::U32, N> kUiSdfVertSpv = { … };` /
`kUiSdfFragSpv` (update the word counts `N` = `.spv` bytes ÷ 4), and delete the
`.inl`/`.spv` intermediates (they are not committed).

Coordinate convention: the fragment works in element-centered pixels, +x right,
+y down (top edge is y<0). Distances come from the IQ rounded-box SDF.

# Alpha blend shaders

`blend.vert` + `blend.frag` are the premultiplied-alpha proof pipeline for
decision #27: per-vertex straight RGBA in, fragment emits `rgb * a`, and the
(UI-owned) pipeline state is srcColor ONE / dstColor ONE_MINUS_SRC_ALPHA.
Their SPIR-V is embedded in `include/Render2D/UI/Native/UiBlendShaders.hpp`
(same glslc regeneration flow as above).
