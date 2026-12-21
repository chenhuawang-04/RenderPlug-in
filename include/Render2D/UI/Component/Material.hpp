#pragma once

// Render2D::UI -- SDF material components: the CSS paint properties that need a
// fragment shader (border-radius / box-shadow / gradient), plus the flattened,
// GPU-ready parameter block they resolve into.
//
// THE MODEL (UI_DESIGN.md §2.5, §10, decision 方案 A)
// One CSS box often paints background + border + shadow, but an entity carries one
// quad. Rather than child entities or a bridge, a single quad is drawn by an SDF
// fragment shader fed per-element parameters (the modern UI-renderer approach).
//
// IMPORTANT (corrected premise): the core Render2D::SpriteMaterialBinding is a
// *binding* (material_id / pipeline_id), NOT a parameter carrier, and the core
// has no SDF shader -- and Render2D is read-only. So the UI library owns BOTH the
// resolved parameter block (SdfMaterial, below) AND the gated GPU pipeline that
// consumes it (Native/UiSdfRenderRuntime, behind render2d_ui_vulkan_support).
//
// MaterialResolveSystem turns the authored inputs here (+ the resolved box from
// the core LocalBounds, + Background for the fill color, + the existing Border)
// into one SdfMaterial per row. SdfMaterial's layout is deliberately a sequence
// of 16-byte rows of 4-byte scalars so it maps 1:1 onto the shader's std430
// storage-buffer struct (no vecN members -> no std430 alignment surprises).

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// BorderRadius.flags
inline constexpr U32 kBorderRadiusPercent = 1U << 0; // tl..bl are % (of min(w,h)), not px

// BoxShadow.flags
inline constexpr U32 kBoxShadowInset = 1U << 0; // inner shadow (vs outer/drop)

// Gradient.type
inline constexpr U32 kGradientNone   = 0U;
inline constexpr U32 kGradientLinear = 1U;
inline constexpr U32 kGradientRadial = 2U;
inline constexpr U32 kGradientConic  = 3U; // resolved like radial for now (shader stub)

// SdfMaterial.flags -- which features the resolved block carries.
inline constexpr U32 kSdfMatActive      = 1U << 0; // any feature present (else row skipped)
inline constexpr U32 kSdfMatHasBorder   = 1U << 1;
inline constexpr U32 kSdfMatHasRadius   = 1U << 2;
inline constexpr U32 kSdfMatHasShadow   = 1U << 3;
inline constexpr U32 kSdfMatHasGradient = 1U << 4;
inline constexpr U32 kSdfMatShadowInset = 1U << 5;

// ---- authored CSS inputs (per UI_DESIGN.md §2.5) ---------------------------

template<class Provider, class Dim>
struct BorderRadius {
    float tl, tr, br, bl; // per-corner radius (px, or % of min(w,h) if flags set)
    U32   flags;          // kBorderRadius*
};

template<class Provider, class Dim>
struct BoxShadow {
    float offset_x, offset_y, blur, spread;
    U32   color_rgba8;
    U32   flags; // kBoxShadow* (inset)
};

template<class Provider, class Dim>
struct Gradient {            // fixed 4 stops; more would go via a Native side table
    U32   type;              // kGradient*
    float angle;             // radians, for linear/conic
    U32   stop_color[4];     // packed 0xRRGGBBAA
    float stop_pos[4];       // 0..1 along the ramp
    U32   stop_count;        // 0..4 (0 or 1 => no gradient)
};

// ---- resolved, GPU-ready parameter block (the shader's std430 struct) ------
// 8 rows x 16 bytes = 128 bytes. All scalars are 4 bytes; the layout mirrors the
// GLSL `struct SdfParams` field-for-field so the CPU block can be uploaded
// verbatim into the storage buffer (UiSdfRenderRuntime, Phase 3).
template<class Provider, class Dim>
struct SdfMaterial {
    // row 0: box half-extents (centered SDF space) + border dash params
    float half_w, half_h;
    U32   border_style; // kBorderStyle* (kBorderStyleNone when no border)
    float dash_len;     // dash on-length / dot spacing (px); 0 = style default
    // row 1: clamped per-corner radii (px)
    float radius_tl, radius_tr, radius_br, radius_bl;
    // row 2: border widths (px)
    float border_top, border_right, border_bottom, border_left;
    // row 3: packed colors + feature flags
    U32 fill_color_rgba8;
    U32 border_color_rgba8;
    U32 shadow_color_rgba8;
    U32 flags; // kSdfMat*
    // row 4: shadow geometry
    float shadow_offset_x, shadow_offset_y, shadow_blur, shadow_spread;
    // row 5: gradient header
    U32   gradient_type;
    float gradient_angle;
    U32   gradient_stop_count;
    U32   reserved_2;
    // row 6: gradient stop colors
    U32 grad_color_0, grad_color_1, grad_color_2, grad_color_3;
    // row 7: gradient stop positions (0..1)
    float grad_pos_0, grad_pos_1, grad_pos_2, grad_pos_3;
};

RENDER2D_UI_REGISTER_COMPONENT(BorderRadius);
RENDER2D_UI_REGISTER_COMPONENT(BoxShadow);
RENDER2D_UI_REGISTER_COMPONENT(Gradient);
RENDER2D_UI_REGISTER_COMPONENT(SdfMaterial);

} // namespace Render2D::UI
