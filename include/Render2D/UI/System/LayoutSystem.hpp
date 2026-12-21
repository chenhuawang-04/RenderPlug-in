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
//
// Positioning: static is normal flow; relative adds the Offset shift to its
// static position (left/top win over right/bottom); absolute leaves the flow
// (no auto-height contribution, no stack advance) and is placed by Offset
// against the PARENT'S PADDING BOX (first cut: the parent border box, since
// border widths are not layout inputs -- there is no nearest-positioned-
// ancestor walk yet); fixed is the same against the viewport. Out-of-flow
// auto width fills the containing block, or stretches between left+right when
// both are set; an edge left unset falls back to the static position.
// position:sticky stays deferred (needs scroll state).
//
// Inline display: rows whose LayoutMode.display is kDisplayInline or
// kDisplayInlineBlock EXIT the block stack exactly like out-of-flow boxes --
// no auto-height contribution to the parent (pass B) and no stack-cursor
// advance (pass C); they sit at the current flow position. Their real
// placement is written afterwards by InlineLayoutSystem over the atoms of the
// containing block. kDisplayNone and the flex/grid display values stay
// unconsumed here (their own systems / paint stage).
//
// Measured content heights: an optional content_heights_ span (empty =
// disabled, the legacy behaviour; otherwise one entry per row) lets a host
// feed externally measured content heights -- from TextLayoutSystem's
// TextMetrics.content_height or InlineLayoutSystem's out_content_height --
// into auto-height rows (value >= 0 replaces the children-stack sum; a
// negative entry means "no measurement, stack as usual"). The host flow is:
// run layout once to get container widths, measure text/inline content
// against those widths, then re-run with content_heights_ filled.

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
        std::span<const Offset<Provider, Dim>> offsets_,
        std::span<const float> content_heights_,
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
                layout_modes_.size() != n || offsets_.size() != n ||
                out_transforms_.size() != n || out_bounds_.size() != n ||
                scratch_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (content_heights_.size() != 0U && content_heights_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const U32* const parents = parent_rows_.data();
            const auto* const box = box_sizes_.data();
            const auto* const pad = paddings_.data();
            const auto* const mar = margins_.data();
            const auto* const mode = layout_modes_.data();
            const auto* const off = offsets_.data();
            const float* const content_h =
                content_heights_.empty() ? nullptr : content_heights_.data();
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
                const U32 pos = mode[row].position;
                const bool out_of_flow = pos == kPositionAbsolute || pos == kPositionFixed;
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

                // Containing block for out-of-flow boxes: the viewport for
                // fixed (and for a positioned root), else the parent's box.
                float cont_w = parent_content_w;
                float cont_x = parent_content_world_x;
                if (out_of_flow) {
                    if (pos == kPositionFixed || parent == kNoRow) {
                        cont_w = viewport_.width;
                        cont_x = viewport_.world_x;
                    } else {
                        cont_w = boxWidth(bounds[parent]);
                        cont_x = xf[parent].position_x;
                    }
                }

                const bool has_left = (off[row].edge_flags & kEdgeLeft) != 0U;
                const bool has_right = (off[row].edge_flags & kEdgeRight) != 0U;
                float width;
                if (box[row].width_mode == kSizePx) {
                    width = box[row].width;
                } else if (box[row].width_mode == kSizePercent) {
                    width = cont_w * box[row].width; // width holds the 0..1 fraction
                } else if (out_of_flow && has_left && has_right) {
                    width = cont_w - off[row].left - off[row].right; // stretch between the edges
                } else {
                    width = cont_w - mar[row].left - mar[row].right; // fill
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

                float pos_x;
                if (out_of_flow && has_left) {
                    pos_x = cont_x + off[row].left;
                } else if (out_of_flow && has_right) {
                    pos_x = cont_x + cont_w - off[row].right - width;
                } else {
                    pos_x = parent_content_world_x + mar[row].left; // static x
                }
                if (pos == kPositionRelative) {
                    // visual shift from the static position; left wins over right
                    if (has_left)       { pos_x += off[row].left; }
                    else if (has_right) { pos_x -= off[row].right; }
                }

                xf[row] = {
                    .source_id = row,
                    .position_x = pos_x,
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
                    // auto height: an externally measured content height (text /
                    // inline flow, value >= 0) wins over the children-stack sum.
                    const float content =
                        (content_h != nullptr && content_h[row] >= 0.F) ? content_h[row]
                                                                        : scratch[row];
                    height = pad[row].top + pad[row].bottom + content;
                }
                height = clampBoxExtent(height, box[row].min_h, box[row].max_h);
                bounds[row].bounds = makeAabb2(0.F, 0.F, width, height);

                // Out-of-flow and inline-level boxes do not contribute to the
                // parent's auto height (inline atoms are re-placed by
                // InlineLayoutSystem against the containing block).
                const bool out_of_flow = mode[row].position == kPositionAbsolute ||
                                         mode[row].position == kPositionFixed;
                const bool inline_flow = mode[row].display == kDisplayInline ||
                                         mode[row].display == kDisplayInlineBlock;
                if (parent != kNoRow && !out_of_flow && !inline_flow) {
                    scratch[parent] += height + mar[row].top + mar[row].bottom;
                }
            }

            // --- Pass C: world y stacking (top-down) -------------------------
            // scratch[row] reused as each parent's running child cursor (world y),
            // initialized to that node's content-box top.
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                const U32 pos = mode[row].position;
                const float height = boxHeight(bounds[row]);
                float world_y;
                if (pos == kPositionAbsolute || pos == kPositionFixed) {
                    // Containing block: viewport for fixed / positioned root,
                    // else the parent's box (padding-box approximation).
                    float cont_y;
                    float cont_h;
                    if (pos == kPositionFixed || parent == kNoRow) {
                        cont_y = viewport_.world_y;
                        cont_h = viewport_.height;
                    } else {
                        cont_y = xf[parent].position_y;
                        cont_h = boxHeight(bounds[parent]);
                    }
                    const bool has_top = (off[row].edge_flags & kEdgeTop) != 0U;
                    const bool has_bottom = (off[row].edge_flags & kEdgeBottom) != 0U;
                    if (has_top) {
                        world_y = cont_y + off[row].top;
                    } else if (has_bottom) {
                        world_y = cont_y + cont_h - off[row].bottom - height;
                    } else {
                        // static y: where the flow cursor stands, NOT advanced
                        const float cursor = parent == kNoRow ? viewport_.world_y : scratch[parent];
                        world_y = cursor + mar[row].top;
                    }
                    // no flow-cursor advance: out of flow
                } else {
                    const float cursor = parent == kNoRow ? viewport_.world_y : scratch[parent];
                    const float flow_y = cursor + mar[row].top;
                    world_y = flow_y;
                    if (pos == kPositionRelative) {
                        // visual shift only -- siblings stack by the UNSHIFTED y
                        if ((off[row].edge_flags & kEdgeTop) != 0U)         { world_y += off[row].top; }
                        else if ((off[row].edge_flags & kEdgeBottom) != 0U) { world_y -= off[row].bottom; }
                    }
                    // Inline-level rows sit at the flow position but do NOT
                    // advance the stack cursor: InlineLayoutSystem re-places
                    // the inline atoms against the containing block.
                    const bool inline_flow = mode[row].display == kDisplayInline ||
                                             mode[row].display == kDisplayInlineBlock;
                    if (parent != kNoRow && !inline_flow) {
                        scratch[parent] = flow_y + height + mar[row].bottom;
                    }
                }
                xf[row].position_y = world_y;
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
