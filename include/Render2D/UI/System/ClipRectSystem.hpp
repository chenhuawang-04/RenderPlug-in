#pragma once

// Render2D::UI -- ClipRectSystem: resolve every row's world-space clip
// rectangle from the ancestors' overflow modes (decision UI_DESIGN.md #28).
//
// CSS model (overflow section, first cut): an element with
// overflow-x/y: hidden | scroll | clip clips its DESCENDANTS (never itself)
// to its padding box -- here the element box, since border widths are not
// layout inputs (the LayoutSystem documents the same approximation). Clips
// compose by INTERSECTION down the tree: a row's clip = its parent's clip,
// intersected with the parent's box on each axis where the parent clips.
// overflow:visible adds nothing. Roots start from the viewport rect.
//
// Per-axis independence is honored: overflow-x:hidden alone clips only the x
// range; the y range passes through untouched. position:fixed rows escape
// ancestor clipping entirely (containing block = the viewport).
//
// Boxes are read from the core Transform position + LocalBounds extent, i.e.
// axis-aligned; rotation/scale and UiTransformSystem's CSS affine are not
// part of clipping (documented first-cut simplification).
//
// The output is meant for SCISSOR consumption: ClipRect is 1:1 with VkRect2D
// (UiBlendRenderRuntime applies one per quad), so rectangular clipping costs
// zero extra geometry and no stencil. Runs AFTER layout (and after
// ScrollShiftSystem when scrolling) since it reads world-space boxes.

#include "Render2D/UI/Component/BoxModel.hpp"
#include "Render2D/UI/Component/Clip.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct ClipRectSystem {
    static constexpr U32 kNoRow = 0xFFFF'FFFFU;

    static bool clips(U32 overflow_) noexcept
    {
        return overflow_ == kOverflowHidden || overflow_ == kOverflowScroll ||
               overflow_ == kOverflowClip;
    }

    static SystemResult run(
        std::span<const U32> parent_rows_,
        std::span<const LayoutMode<Provider, Dim>> layout_modes_,
        std::span<const Render2D::Transform<Provider, Dim>> transforms_,
        std::span<const Render2D::LocalBounds<Provider, Dim>> bounds_,
        ClipRect viewport_,
        std::span<ClipRect> out_clip_rects_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = parent_rows_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (layout_modes_.size() != n || transforms_.size() != n ||
                bounds_.size() != n || out_clip_rects_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const U32* const parents = parent_rows_.data();
            const auto* const mode = layout_modes_.data();
            const auto* const xf = transforms_.data();
            const auto* const bounds = bounds_.data();
            ClipRect* const clip = out_clip_rects_.data();

            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                if (parent != kNoRow && (parent >= count || parent >= row)) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = row, .write_count = 0U};
                }
                // position:fixed escapes ancestor clipping: its containing
                // block is the viewport (decision #23), not the ancestor's
                // box, so neither the inherited clip nor the parent's box
                // applies to it.
                const bool fixed = mode[row].position == kPositionFixed;
                ClipRect rect = (parent == kNoRow || fixed) ? viewport_ : clip[parent];
                if (parent != kNoRow && !fixed) {
                    // The parent's box in world space (its clip already applied
                    // to IT, but descendants clip to the full padding box).
                    const float px0 = xf[parent].position_x;
                    const float py0 = xf[parent].position_y;
                    const float px1 = px0 + (Render2D::aabb2Max(bounds[parent].bounds).x -
                                             Render2D::aabb2Min(bounds[parent].bounds).x);
                    const float py1 = py0 + (Render2D::aabb2Max(bounds[parent].bounds).y -
                                             Render2D::aabb2Min(bounds[parent].bounds).y);
                    if (clips(mode[parent].overflow_x)) {
                        rect.x0 = rect.x0 > px0 ? rect.x0 : px0;
                        rect.x1 = rect.x1 < px1 ? rect.x1 : px1;
                        if (rect.x1 < rect.x0) { rect.x1 = rect.x0; }
                    }
                    if (clips(mode[parent].overflow_y)) {
                        rect.y0 = rect.y0 > py0 ? rect.y0 : py0;
                        rect.y1 = rect.y1 < py1 ? rect.y1 : py1;
                        if (rect.y1 < rect.y0) { rect.y1 = rect.y0; }
                    }
                }
                clip[row] = rect;
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }
};

} // namespace Render2D::UI
