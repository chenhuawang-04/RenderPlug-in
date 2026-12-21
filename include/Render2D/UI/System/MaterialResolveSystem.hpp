#pragma once

// Render2D::UI -- MaterialResolveSystem: CSS border-radius / box-shadow / gradient
// (+ the existing Border, + Background for the fill, + the resolved box) -> one
// flattened SdfMaterial parameter block per row.
//
// THE MODEL (UI_DESIGN.md §2.5, 方案 A): the authored CSS material properties need
// a fragment shader. This pure pass does the geometry-DEPENDENT CPU work the
// shader should not redo per pixel -- it resolves % radii against the box, applies
// the CSS corner-overlap clamp (so adjacent corner radii can never exceed an
// edge), folds border / shadow / gradient into the std430 SdfMaterial block, and
// sets the feature flags. A row with no border/radius/shadow/gradient is inactive
// (matched = 0): it needs no SDF draw and falls back to the plain Sprite quad.
//
// The block is consumed by the gated Native/UiSdfRenderRuntime (Phase 3); on the
// lean (fast_math-only) build this system still resolves it -- it is pure POD.

#include "Render2D/UI/Component/BoxModel.hpp"
#include "Render2D/UI/Component/Material.hpp"
#include "Render2D/UI/Component/Visual.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct MaterialResolveSystem {
    // Resolve one SdfMaterial per row. All spans are row-aligned (same length).
    //   backgrounds_ -> fill color (CSS background-color; opacity folding deferred)
    //   borders_     -> border widths/color/style (reused from BoxModel)
    //   radii_       -> CSS border-radius (px or %)
    //   shadows_     -> CSS box-shadow
    //   gradients_   -> CSS gradient (fixed 4 stops)
    //   bounds_      -> core LocalBounds (the resolved box, (0,0)-(w,h))
    //   out_         -> SdfMaterial written per row
    //   out_matched_ -> 1 if the row carries an SDF material, else 0
    static SystemResult resolve(
        std::span<const Background<Provider, Dim>> backgrounds_,
        std::span<const Border<Provider, Dim>> borders_,
        std::span<const BorderRadius<Provider, Dim>> radii_,
        std::span<const BoxShadow<Provider, Dim>> shadows_,
        std::span<const Gradient<Provider, Dim>> gradients_,
        std::span<const Render2D::LocalBounds<Provider, Dim>> bounds_,
        std::span<SdfMaterial<Provider, Dim>> out_,
        std::span<U32> out_matched_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = backgrounds_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (borders_.size() != n || radii_.size() != n || shadows_.size() != n ||
                gradients_.size() != n || bounds_.size() != n || out_.size() != n ||
                out_matched_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            U32 write_count = 0U;
            for (U32 row = 0U; row < count; ++row) {
                const U32 matched = resolveRow(backgrounds_[row], borders_[row], radii_[row],
                                               shadows_[row], gradients_[row], bounds_[row], out_[row]);
                out_matched_[row] = matched;
                write_count += matched;
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = write_count};
        }
    }

private:
    static float minf(float a_, float b_) noexcept { return a_ < b_ ? a_ : b_; }
    static float maxf(float a_, float b_) noexcept { return a_ > b_ ? a_ : b_; }
    static U32   alpha8(U32 rgba8_) noexcept { return rgba8_ & 0xFFU; }

    // Scale `sum` against `limit`: returns the factor (<=1) that keeps sum<=limit.
    static float edgeFactor(float sum_, float limit_) noexcept
    {
        return (sum_ > limit_ && sum_ > 0.F) ? (limit_ / sum_) : 1.F;
    }

    // Returns 1 if the row carries an SDF material (and fills out_), else 0.
    static U32 resolveRow(
        const Background<Provider, Dim>& bg_,
        const Border<Provider, Dim>& border_,
        const BorderRadius<Provider, Dim>& radius_,
        const BoxShadow<Provider, Dim>& shadow_,
        const Gradient<Provider, Dim>& gradient_,
        const Render2D::LocalBounds<Provider, Dim>& bounds_,
        SdfMaterial<Provider, Dim>& out_) noexcept
    {
        const Render2D::Vec2 lo = Render2D::aabb2Min(bounds_.bounds);
        const Render2D::Vec2 hi = Render2D::aabb2Max(bounds_.bounds);
        const float w = maxf(hi.x - lo.x, 0.F);
        const float h = maxf(hi.y - lo.y, 0.F);

        // border-radius: resolve % (of min(w,h)) then clamp negatives.
        const bool pct = (radius_.flags & kBorderRadiusPercent) != 0U;
        const float unit = pct ? (minf(w, h) / 100.F) : 1.F;
        float r_tl = maxf(radius_.tl * unit, 0.F);
        float r_tr = maxf(radius_.tr * unit, 0.F);
        float r_br = maxf(radius_.br * unit, 0.F);
        float r_bl = maxf(radius_.bl * unit, 0.F);

        // CSS corner-overlap clamp: no edge's two radii may exceed its length.
        float f = 1.F;
        f = minf(f, edgeFactor(r_tl + r_tr, w)); // top
        f = minf(f, edgeFactor(r_bl + r_br, w)); // bottom
        f = minf(f, edgeFactor(r_tl + r_bl, h)); // left
        f = minf(f, edgeFactor(r_tr + r_br, h)); // right
        if (f < 1.F) {
            r_tl *= f; r_tr *= f; r_br *= f; r_bl *= f;
        }

        // border widths.
        const float bt = maxf(border_.width_top, 0.F);
        const float brr = maxf(border_.width_right, 0.F);
        const float bb = maxf(border_.width_bottom, 0.F);
        const float bl = maxf(border_.width_left, 0.F);

        // feature detection.
        const bool has_radius = (r_tl + r_tr + r_br + r_bl) > 0.F;
        const bool has_border = border_.style != kBorderStyleNone &&
                                maxf(maxf(bt, brr), maxf(bb, bl)) > 0.F && alpha8(border_.color_rgba8) != 0U;
        const bool has_shadow = alpha8(shadow_.color_rgba8) != 0U;
        const bool has_gradient = gradient_.type != kGradientNone && gradient_.stop_count >= 2U;
        const bool active = has_radius || has_border || has_shadow || has_gradient;

        U32 flags = 0U;
        if (active)      { flags |= kSdfMatActive; }
        if (has_border)  { flags |= kSdfMatHasBorder; }
        if (has_radius)  { flags |= kSdfMatHasRadius; }
        if (has_shadow)  { flags |= kSdfMatHasShadow; }
        if (has_gradient){ flags |= kSdfMatHasGradient; }
        if ((shadow_.flags & kBoxShadowInset) != 0U) { flags |= kSdfMatShadowInset; }

        out_ = {
            .half_w = w * 0.5F, .half_h = h * 0.5F,
            .border_style = has_border ? border_.style : kBorderStyleNone,
            .dash_len = maxf(border_.dash_len, 0.F),
            .radius_tl = r_tl, .radius_tr = r_tr, .radius_br = r_br, .radius_bl = r_bl,
            .border_top = bt, .border_right = brr, .border_bottom = bb, .border_left = bl,
            .fill_color_rgba8 = bg_.color_rgba8,
            .border_color_rgba8 = border_.color_rgba8,
            .shadow_color_rgba8 = shadow_.color_rgba8,
            .flags = flags,
            .shadow_offset_x = shadow_.offset_x, .shadow_offset_y = shadow_.offset_y,
            .shadow_blur = maxf(shadow_.blur, 0.F), .shadow_spread = shadow_.spread,
            .gradient_type = has_gradient ? gradient_.type : kGradientNone,
            .gradient_angle = gradient_.angle,
            .gradient_stop_count = has_gradient ? gradient_.stop_count : 0U,
            .reserved_2 = 0U,
            .grad_color_0 = gradient_.stop_color[0], .grad_color_1 = gradient_.stop_color[1],
            .grad_color_2 = gradient_.stop_color[2], .grad_color_3 = gradient_.stop_color[3],
            .grad_pos_0 = gradient_.stop_pos[0], .grad_pos_1 = gradient_.stop_pos[1],
            .grad_pos_2 = gradient_.stop_pos[2], .grad_pos_3 = gradient_.stop_pos[3],
        };
        return active ? 1U : 0U;
    }
};

} // namespace Render2D::UI
