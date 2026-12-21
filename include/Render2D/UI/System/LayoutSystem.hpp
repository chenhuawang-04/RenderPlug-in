#pragma once

// Render2D::UI -- LayoutSystem: vertical block flow that writes the CORE render
// components directly. No UI-invented geometry type, no bridge: the system reads
// the CSS box inputs (UI-only) plus the flattened hierarchy and WRITES core
// Render2D::Transform (world placement) + Render2D::LocalBounds (the element box)
// in place. The unchanged core pipeline (TransformSystem -> BoundsSystem -> ...)
// then consumes them with zero glue.
//
// WHY WORLD-SPACE POSITIONS: core TransformSystem turns each Transform into an
// affine INDEPENDENTLY (translation = position, no parent composition) -- scene-
// graph/hierarchy is out of the core's scope. Resolving the hierarchy into world
// coordinates is precisely this layer's job, and we have the Hierarchy data to do
// it, so LayoutSystem emits world-space Transform.position.
//
// Flattening (UI_DESIGN.md §4.4): the tree lives only in parent_rows[]; rows MUST
// be depth-sorted ascending (parent before child). Block flow is then three
// linear passes, no recursion:
//   A (top-down)  : width + world x from the parent's content box.
//   B (bottom-up) : auto height = padding + sum of children outer heights.
//   C (top-down)  : world y by stacking each parent's children.
// Pass B accumulates child heights into a caller-provided scratch span, so the
// system never allocates (matching the core's no-hot-path-allocation rule).
//
// Sizing scope: display:block; width fill/fixed/percent-of-parent-content;
// height auto/fixed/percent; CSS min/max clamping on both axes; padding +
// margin, content-box; no rotation/scale (Transform written with identity TRS).
// A percent HEIGHT resolves only against a definite parent content height
// (parent sized in px, or a percent chain that bottoms out in px/viewport);
// against an auto parent it falls back to auto, matching CSS.

#include "Render2D/UI/Component/BoxModel.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct LayoutSystem {
    static constexpr U32 kNoRow = 0xFFFF'FFFFU;

    // Available content rect for root nodes (parent_rows[row] == kNoRow), e.g. the
    // viewport; world_x/world_y is its top-left in world space.
    struct Viewport {
        float world_x, world_y;
        float width, height;
    };

    static SystemResult run(
        std::span<const U32> parent_rows_,
        std::span<const BoxSize<Provider, Dim>> box_sizes_,
        std::span<const Padding<Provider, Dim>> paddings_,
        std::span<const Margin<Provider, Dim>> margins_,
        std::span<const LayoutMode<Provider, Dim>> layout_modes_,
        Viewport viewport_,
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_,
        std::span<float> scratch_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = parent_rows_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (box_sizes_.size() != n || paddings_.size() != n || margins_.size() != n ||
                layout_modes_.size() != n || out_transforms_.size() != n || out_bounds_.size() != n ||
                scratch_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const U32* const parents = parent_rows_.data();
            const auto* const box = box_sizes_.data();
            const auto* const pad = paddings_.data();
            const auto* const mar = margins_.data();
            auto* const xf = out_transforms_.data();
            auto* const bounds = out_bounds_.data();
            float* const scratch = scratch_.data();

            // Depth-sorted-ascending precondition: a parent must sit at a strictly
            // lower row index than its child.
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                if (parent != kNoRow && (parent >= count || parent >= row)) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = row, .write_count = 0U};
                }
            }

            // --- Pass A: width + world x (top-down) --------------------------
            // Also resolves each node's DEFINITE content height (px, or a
            // percent chain that bottoms out in px/viewport) and stashes it in
            // bounds[row]'s height slot for pass B. Bottom-up pass B reads the
            // parent's stash before the parent's own real height is written.
            // -1 marks "indefinite" (auto somewhere up the chain).
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                float parent_content_w;
                float parent_content_world_x;
                float parent_content_h_def;
                if (parent == kNoRow) {
                    parent_content_w = viewport_.width;
                    parent_content_world_x = viewport_.world_x;
                    parent_content_h_def = viewport_.height > 0.F ? viewport_.height : -1.F;
                } else {
                    parent_content_w = boxWidth(bounds[parent]) - pad[parent].left - pad[parent].right;
                    parent_content_world_x = xf[parent].position_x + pad[parent].left;
                    parent_content_h_def = boxHeight(bounds[parent]); // pass-A stash
                }

                float width;
                if (box[row].width_mode == kSizePx) {
                    width = box[row].width;
                } else if (box[row].width_mode == kSizePercent) {
                    width = parent_content_w * box[row].width; // width holds the 0..1 fraction
                } else {
                    width = parent_content_w - mar[row].left - mar[row].right; // fill
                }
                width = clampBoxExtent(width, box[row].min_w, box[row].max_w);

                // Definite border-box height, then content height for percent children.
                float height_def = -1.F;
                if (box[row].height_mode == kSizePx) {
                    height_def = clampBoxExtent(box[row].height, box[row].min_h, box[row].max_h);
                } else if (box[row].height_mode == kSizePercent && parent_content_h_def >= 0.F) {
                    height_def = clampBoxExtent(parent_content_h_def * box[row].height, box[row].min_h, box[row].max_h);
                }
                float content_h_def = -1.F;
                if (height_def >= 0.F) {
                    content_h_def = height_def - pad[row].top - pad[row].bottom;
                    if (content_h_def < 0.F) {
                        content_h_def = 0.F;
                    }
                }

                xf[row] = {
                    .source_id = row,
                    .position_x = parent_content_world_x + mar[row].left,
                    .position_y = 0.F, // set in pass C
                    .rotation_radians = 0.F,
                    .scale_x = 1.F,
                    .scale_y = 1.F,
                };
                bounds[row] = {.source_id = row, .bounds = makeAabb2(0.F, 0.F, width, content_h_def)}; // real height in pass B
            }

            // --- Pass B: height (bottom-up) ----------------------------------
            for (U32 row = 0U; row < count; ++row) {
                scratch[row] = 0.F; // accumulates children outer heights
            }
            for (U32 i = count; i-- > 0U;) {
                const U32 row = i;
                const U32 parent = parents[row];
                const float width = boxWidth(bounds[row]);

                float height;
                if (box[row].height_mode == kSizePx) {
                    height = box[row].height;
                } else if (box[row].height_mode == kSizePercent) {
                    // Parent's pass-A stash is still intact: bottom-up visits
                    // children before their parent is rewritten.
                    const float parent_content_h_def =
                        parent == kNoRow ? (viewport_.height > 0.F ? viewport_.height : -1.F)
                                         : boxHeight(bounds[parent]);
                    height = parent_content_h_def >= 0.F
                        ? parent_content_h_def * box[row].height
                        : pad[row].top + pad[row].bottom + scratch[row]; // indefinite: auto fallback
                } else {
                    height = pad[row].top + pad[row].bottom + scratch[row];
                }
                height = clampBoxExtent(height, box[row].min_h, box[row].max_h);
                bounds[row].bounds = makeAabb2(0.F, 0.F, width, height);

                if (parent != kNoRow) {
                    scratch[parent] += height + mar[row].top + mar[row].bottom;
                }
            }

            // --- Pass C: world y stacking (top-down) -------------------------
            // scratch[row] reused as each parent's running child cursor (world y),
            // initialized to that node's content-box top.
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                const float cursor = parent == kNoRow ? viewport_.world_y : scratch[parent];
                const float world_y = cursor + mar[row].top;
                xf[row].position_y = world_y;

                const float height = boxHeight(bounds[row]);
                if (parent != kNoRow) {
                    scratch[parent] = world_y + height + mar[row].bottom;
                }
                scratch[row] = world_y + pad[row].top; // content-box top for this node's children
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    static float boxWidth(const Render2D::LocalBounds<Provider, Dim>& b_) noexcept
    {
        return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x;
    }
    static float boxHeight(const Render2D::LocalBounds<Provider, Dim>& b_) noexcept
    {
        return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y;
    }
};

} // namespace Render2D::UI
