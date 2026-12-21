#pragma once

// Render2D::UI -- LayoutSystem: vertical block flow that writes the CORE render
// components directly. No UI-invented geometry type, no bridge: the system reads
// the CSS box inputs (UI-only) plus the flattened hierarchy and WRITES core
// Render2D::Transform (world placement) + Render2D::LocalBounds (the element
// BORDER box) in place. The unchanged core pipeline (TransformSystem ->
// BoundsSystem -> ...) then consumes them with zero glue.
//
// WHY WORLD-SPACE POSITIONS: core TransformSystem turns each Transform into an
// affine INDEPENDENTLY (translation = position, no parent composition) -- scene-
// graph/hierarchy is out of the core's scope. Resolving the hierarchy into world
// coordinates is precisely this layer's job, and we have the Hierarchy data to do
// it, so LayoutSystem emits world-space Transform.position.
//
// Flattening (UI_DESIGN.md §4.4): the tree lives only in parent_rows[]; rows MUST
// be depth-sorted ascending (parent before child). Block flow is then four
// linear passes, no recursion:
//   0 (bottom-up) : intrinsic min/max-content CONTENT widths -- host-measured
//                   (content_widths_) or derived from the in-flow children.
//   A (top-down)  : width + world x from the parent's content box.
//   B (bottom-up) : auto height = padding + border + collapsed children stack,
//                   plus per-row effective (collapsed) margins.
//   C (top-down)  : world y by stacking each parent's children with collapsed
//                   margin gaps.
// All per-row accumulators live in a caller-provided 6n-float scratch span, so
// the system never allocates (matching the core's no-hot-path-allocation rule).
// Pass 0 reuses the pass-B effective-margin slots (eff_top/eff_bot) for its
// intrinsic widths -- pass A reads them before pass B overwrites them.
//
// INTRINSIC SIZING (decision #31): width:min-content / max-content resolve to
// the measured-or-derived intrinsic CONTENT width; an out-of-flow box with
// auto width and at most one edge set, and an inline-block with auto width,
// shrink-to-fit: min(max(min-content, available), max-content), the CSS 2.1
// section 10.3.7/10.3.9 formula with the available width in the content
// domain (containing block minus margins, set offsets, padding and border).
// Per CSS Basic Box Model 3 section 11 the intrinsic keywords are NOT
// influenced by box-sizing -- they always size the content box, so the border
// box grows by padding + border; min/max still clamp in the property's
// domain. Percent-width rows are unresolvable bottom-up and derive from their
// children (treated as auto for intrinsic sizing); inline-level rows are
// skipped as contributors (their container's host measurement carries them).
// aspect-ratio (optional aspect_ratios_ span; entry <= 0 = unset) transfers a
// definite width into a PREFERRED auto height -- content still wins when
// taller (max of the two); under box-sizing:border-box the ratio applies to
// the border box (CSS Box Sizing 4 section 5.3).
//
// BOX MODEL (decision #30): LocalBounds IS the BORDER box. Border widths are
// real layout inputs (optional borders_ span; empty = all-zero borders).
// box_sizing is honored: content-box (CSS default) makes px/percent width and
// height set the CONTENT extent (the border box grows by padding + border);
// border-box makes them set the border box directly. Fill (auto width) always
// resolves the border box to the containing block minus horizontal margins.
// min/max clamp in the property's domain (content for content-box, border box
// for border-box, CSS 2.2 section 10.4/10.7). A percent HEIGHT resolves only
// against a definite parent content height (px, or a percent chain that bottoms
// out in px/viewport); against an auto parent it falls back to auto.
//
// MARGIN COLLAPSING (CSS 2.1 section 8.3.1, first cut): adjoining VERTICAL
// margins collapse -- same sign keeps the larger magnitude, mixed signs add.
//   * adjacent in-flow block siblings collapse, folding through zero-height
//     "collapse-through" boxes (zero border box, no padding/border, no in-flow
//     non-collapsing content), whose own top+bottom margins join the chain;
//   * a parent's top margin collapses with its first in-flow child's top
//     margin unless separated by top border/padding or a BFC (overflow !=
//     visible); the bottom margin likewise with the last child, additionally
//     requiring an auto height;
//   * horizontal margins never collapse; roots never collapse with the
//     viewport; out-of-flow boxes do not participate; inline-level rows break
//     the chain (their own margins are line-level, InlineLayoutSystem folds
//     them into atoms). Flex/grid item margins are out of scope here (their
//     systems own their boxes).
//
// Positioning: static is normal flow; relative adds the Offset shift to its
// static position (left/top win over right/bottom); absolute leaves the flow
// (no auto-height contribution, no stack advance) and is placed by Offset
// against the PARENT'S PADDING BOX (border widths now real; still no nearest-
// positioned-ancestor walk); fixed is the same against the viewport. Out-of-
// flow auto width shrinks to fit (decision #31), or stretches between
// left+right when both are set; an edge left unset falls back to the static
// position. position:sticky flows exactly like static here (in-flow, stacks,
// contributes height); StickySystem (decision #32) applies the scroll-
// dependent constraint shift after ScrollShiftSystem.
//
// Inline display: rows whose LayoutMode.display is kDisplayInline or
// kDisplayInlineBlock EXIT the block stack exactly like out-of-flow boxes --
// no auto-height contribution beyond breaking the margin chain (pass B) and no
// stack-cursor advance (pass C); they sit at the current flow position. Their
// real placement is written afterwards by InlineLayoutSystem over the atoms of
// the containing block. kDisplayNone and the flex/grid display values stay
// unconsumed here (their own systems / paint stage).
//
// Measured content heights: an optional content_heights_ span (empty =
// disabled, the legacy behaviour; otherwise one entry per row) lets a host
// feed externally measured CONTENT heights -- from TextLayoutSystem's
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
        std::span<const Border<Provider, Dim>> borders_, // empty = all-zero borders
        std::span<const LayoutMode<Provider, Dim>> layout_modes_,
        std::span<const Offset<Provider, Dim>> offsets_,
        std::span<const float> content_heights_,
        std::span<const IntrinsicSize> content_widths_, // empty = disabled; min_w < 0 = derive
        std::span<const float> aspect_ratios_,          // empty = disabled; <= 0 = unset
        Viewport viewport_,
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_,
        std::span<float> scratch_) noexcept // 6n floats (see below)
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
                scratch_.size() < 6U * n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if ((!borders_.empty() && borders_.size() != n) ||
                (content_heights_.size() != 0U && content_heights_.size() != n) ||
                (content_widths_.size() != 0U && content_widths_.size() != n) ||
                (aspect_ratios_.size() != 0U && aspect_ratios_.size() != n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const U32* const parents = parent_rows_.data();
            const auto* const box = box_sizes_.data();
            const auto* const pad = paddings_.data();
            const auto* const mar = margins_.data();
            const auto* const bor = borders_.empty() ? nullptr : borders_.data();
            const auto* const mode = layout_modes_.data();
            const auto* const off = offsets_.data();
            const float* const content_h =
                content_heights_.empty() ? nullptr : content_heights_.data();
            const IntrinsicSize* const content_w =
                content_widths_.empty() ? nullptr : content_widths_.data();
            const float* const aspect =
                aspect_ratios_.empty() ? nullptr : aspect_ratios_.data();
            auto* const xf = out_transforms_.data();
            auto* const bounds = out_bounds_.data();

            // 6n scratch layout: child-content accumulator / pending margin
            // chain / effective top / effective bottom / bottom-edge chain /
            // flags (bit0 collapse-through, bit1 pass-B seen, bit2 pass-C seen).
            float* const accum = scratch_.data();
            float* const open_m = scratch_.data() + n;
            float* const eff_top = scratch_.data() + 2U * n;
            float* const eff_bot = scratch_.data() + 3U * n;
            float* const bot_chain = scratch_.data() + 4U * n;
            float* const flags = scratch_.data() + 5U * n;
            constexpr U32 kFlagCt = 1U;
            constexpr U32 kFlagSeenB = 2U;
            constexpr U32 kFlagSeenC = 4U;

            // CSS: border-style:none computes the used widths to zero.
            const auto bor_t = [&](U32 r_) noexcept {
                return bor != nullptr && bor[r_].style != kBorderStyleNone && bor[r_].width_top > 0.F ? bor[r_].width_top : 0.F;
            };
            const auto bor_r = [&](U32 r_) noexcept {
                return bor != nullptr && bor[r_].style != kBorderStyleNone && bor[r_].width_right > 0.F ? bor[r_].width_right : 0.F;
            };
            const auto bor_b = [&](U32 r_) noexcept {
                return bor != nullptr && bor[r_].style != kBorderStyleNone && bor[r_].width_bottom > 0.F ? bor[r_].width_bottom : 0.F;
            };
            const auto bor_l = [&](U32 r_) noexcept {
                return bor != nullptr && bor[r_].style != kBorderStyleNone && bor[r_].width_left > 0.F ? bor[r_].width_left : 0.F;
            };
            const auto is_bfc = [&](U32 r_) noexcept {
                return mode[r_].overflow_x != kOverflowVisible || mode[r_].overflow_y != kOverflowVisible;
            };

            // Depth-sorted-ascending precondition: a parent must sit at a strictly
            // lower row index than its child.
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                if (parent != kNoRow && (parent >= count || parent >= row)) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = row, .write_count = 0U};
                }
            }

            // --- Pass 0: intrinsic content widths (bottom-up) ----------------
            // eff_top/eff_bot double as each row's min/max-content CONTENT
            // width (pass A consumes them; pass B overwrites them with the
            // effective margins). accum/open_m double as each parent's running
            // max over already-processed children -- reverse row order means a
            // parent's maxima are complete exactly when the parent is visited.
            for (U32 row = 0U; row < count; ++row) {
                accum[row] = 0.F;
                open_m[row] = 0.F;
            }
            for (U32 i = count; i-- > 0U;) {
                const U32 row = i;
                float mn;
                float mx;
                if (content_w != nullptr && content_w[row].min_w >= 0.F) {
                    // Host-measured content wins (it covers text/inline content
                    // the tree cannot see).
                    mn = content_w[row].min_w;
                    mx = content_w[row].max_w > mn ? content_w[row].max_w : mn;
                } else if (box[row].width_mode == kSizePx) {
                    // A definite width IS the intrinsic size (CSS Sizing 3
                    // section 5.2): resolve in the box-sizing domain, back to
                    // content.
                    if (mode[row].box_sizing == kBoxSizingBorderBox) {
                        mn = clampBoxExtent(box[row].width, box[row].min_w, box[row].max_w) -
                             pad[row].left - pad[row].right - bor_l(row) - bor_r(row);
                        if (mn < 0.F) { mn = 0.F; }
                    } else {
                        mn = clampBoxExtent(box[row].width, box[row].min_w, box[row].max_w);
                    }
                    mx = mn;
                } else {
                    // auto / percent / min|max-content: derive from the in-flow
                    // children (a percent is unresolvable bottom-up -> auto).
                    mn = accum[row];
                    mx = open_m[row];
                }
                eff_top[row] = mn;
                eff_bot[row] = mx;
                const U32 parent = parents[row];
                if (parent != kNoRow) {
                    const bool contributes = mode[row].position != kPositionAbsolute &&
                                             mode[row].position != kPositionFixed &&
                                             mode[row].display != kDisplayInline &&
                                             mode[row].display != kDisplayInlineBlock;
                    if (contributes) {
                        // Margin-box contribution to the parent's content maxima.
                        const float outer = mn + pad[row].left + pad[row].right +
                                            bor_l(row) + bor_r(row) +
                                            mar[row].left + mar[row].right;
                        if (outer > accum[parent]) { accum[parent] = outer; }
                        const float outer_max = outer - mn + mx;
                        if (outer_max > open_m[parent]) { open_m[parent] = outer_max; }
                    }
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
                    parent_content_w = boxWidth(bounds[parent]) - bor_l(parent) - bor_r(parent) -
                                       pad[parent].left - pad[parent].right;
                    if (parent_content_w < 0.F) { parent_content_w = 0.F; }
                    parent_content_world_x = xf[parent].position_x + bor_l(parent) + pad[parent].left;
                    parent_content_h_def = boxHeight(bounds[parent]); // pass-A stash
                }

                // Containing block for out-of-flow boxes: the viewport for
                // fixed (and for a positioned root), else the parent's PADDING
                // box (its border box minus its border widths).
                float cont_w = parent_content_w;
                float cont_x = parent_content_world_x;
                if (out_of_flow) {
                    if (pos == kPositionFixed || parent == kNoRow) {
                        cont_w = viewport_.width;
                        cont_x = viewport_.world_x;
                    } else {
                        cont_w = boxWidth(bounds[parent]) - bor_l(parent) - bor_r(parent);
                        if (cont_w < 0.F) { cont_w = 0.F; }
                        cont_x = xf[parent].position_x + bor_l(parent);
                    }
                }

                const float pad_lr = pad[row].left + pad[row].right;
                const float bor_lr = bor_l(row) + bor_r(row);
                const float pad_tb = pad[row].top + pad[row].bottom;
                const float bor_tb = bor_t(row) + bor_b(row);
                const bool bb_sizing = mode[row].box_sizing == kBoxSizingBorderBox;
                const bool has_left = (off[row].edge_flags & kEdgeLeft) != 0U;
                const bool has_right = (off[row].edge_flags & kEdgeRight) != 0U;

                // Border-box width. px/percent set the CONTENT (content-box) or
                // the border box (border-box) directly; the intrinsic keywords
                // and shrink-to-fit ALWAYS size the content box (box-sizing
                // does not apply to keyword sizes, CSS Box 3 section 11), so
                // the border box grows by padding + border; fill/stretch
                // resolve the border box from the containing block. min/max
                // clamp in the property's domain throughout.
                const bool stretch = box[row].width_mode == kSizeAuto && out_of_flow &&
                                     has_left && has_right;
                const bool shrink_fit = box[row].width_mode == kSizeAuto && !stretch &&
                                        (out_of_flow ||
                                         mode[row].display == kDisplayInlineBlock);
                float bb_w;
                if (box[row].width_mode == kSizePx || box[row].width_mode == kSizePercent) {
                    const float spec = box[row].width_mode == kSizePx ? box[row].width
                                                                      : cont_w * box[row].width;
                    const float clamped = clampBoxExtent(spec, box[row].min_w, box[row].max_w);
                    bb_w = bb_sizing ? clamped : clamped + pad_lr + bor_lr;
                } else if (box[row].width_mode == kSizeMinContent ||
                           box[row].width_mode == kSizeMaxContent || shrink_fit) {
                    float spec; // content domain
                    if (box[row].width_mode == kSizeMinContent) {
                        spec = eff_top[row];
                    } else if (box[row].width_mode == kSizeMaxContent) {
                        spec = eff_bot[row];
                    } else {
                        // Shrink-to-fit: min(max(min-content, available),
                        // max-content), CSS 2.1 section 10.3.7/10.3.9.
                        float avail = cont_w - mar[row].left - mar[row].right - pad_lr - bor_lr;
                        if (out_of_flow) {
                            if (has_left)  { avail -= off[row].left; }
                            if (has_right) { avail -= off[row].right; }
                        }
                        if (avail < 0.F) { avail = 0.F; }
                        spec = eff_top[row] > avail ? eff_top[row] : avail;
                        if (spec > eff_bot[row]) { spec = eff_bot[row]; }
                    }
                    if (bb_sizing) {
                        bb_w = clampBoxExtent(spec + pad_lr + bor_lr, box[row].min_w, box[row].max_w);
                    } else {
                        bb_w = clampBoxExtent(spec, box[row].min_w, box[row].max_w) + pad_lr + bor_lr;
                    }
                } else {
                    if (out_of_flow && has_left && has_right) {
                        bb_w = cont_w - off[row].left - off[row].right; // stretch (margin-box approx)
                    } else {
                        bb_w = cont_w - mar[row].left - mar[row].right; // fill
                    }
                    if (bb_sizing) {
                        bb_w = clampBoxExtent(bb_w, box[row].min_w, box[row].max_w);
                    } else {
                        float c = clampBoxExtent(bb_w - pad_lr - bor_lr, box[row].min_w, box[row].max_w);
                        if (c < 0.F) { c = 0.F; }
                        bb_w = c + pad_lr + bor_lr;
                    }
                }
                if (bb_w < 0.F) { bb_w = 0.F; }

                // Definite CONTENT height for percent-height children (-1 =
                // indefinite), stashed in the bounds height slot for pass B.
                float content_h_def = -1.F;
                float spec_h = -1.F;
                if (box[row].height_mode == kSizePx) {
                    spec_h = box[row].height;
                } else if (box[row].height_mode == kSizePercent && parent_content_h_def >= 0.F) {
                    spec_h = parent_content_h_def * box[row].height;
                }
                if (spec_h >= 0.F) {
                    if (bb_sizing) {
                        const float bb = clampBoxExtent(spec_h, box[row].min_h, box[row].max_h);
                        content_h_def = bb - pad_tb - bor_tb;
                        if (content_h_def < 0.F) { content_h_def = 0.F; }
                    } else {
                        content_h_def = clampBoxExtent(spec_h, box[row].min_h, box[row].max_h);
                    }
                }

                float pos_x;
                if (out_of_flow && has_left) {
                    pos_x = cont_x + off[row].left;
                } else if (out_of_flow && has_right) {
                    pos_x = cont_x + cont_w - off[row].right - bb_w;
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
                bounds[row] = {.source_id = row, .bounds = makeAabb2(0.F, 0.F, bb_w, content_h_def)}; // real height in pass B
            }

            // --- Pass B: height + margin collapsing (bottom-up) --------------
            for (U32 row = 0U; row < count; ++row) {
                accum[row] = 0.F;
                open_m[row] = 0.F;
                bot_chain[row] = 0.F;
                flags[row] = 0.F;
            }
            for (U32 i = count; i-- > 0U;) {
                const U32 row = i;
                const U32 parent = parents[row];
                const float bb_w = boxWidth(bounds[row]);
                const float pad_tb = pad[row].top + pad[row].bottom;
                const float bor_tb = bor_t(row) + bor_b(row);
                const float extras = pad_tb + bor_tb;
                const bool bb_sizing = mode[row].box_sizing == kBoxSizingBorderBox;
                const bool bfc = is_bfc(row);
                const bool seen = (static_cast<U32>(flags[row]) & kFlagSeenB) != 0U;

                // Resolve the CONTENT height: definite (px / percent against a
                // definite parent) or auto (collapsed children stack, or an
                // externally measured content height).
                float content;
                bool definite = false;
                if (box[row].height_mode == kSizePx) {
                    content = box[row].height;
                    definite = true;
                } else if (box[row].height_mode == kSizePercent) {
                    const float parent_content_h_def =
                        parent == kNoRow ? (viewport_.height > 0.F ? viewport_.height : -1.F)
                                         : boxHeight(bounds[parent]); // pass-A stash still intact
                    if (parent_content_h_def >= 0.F) {
                        content = parent_content_h_def * box[row].height;
                        definite = true;
                    } else {
                        content = -1.F; // indefinite: auto fallback
                    }
                } else {
                    content = -1.F;
                }

                if (definite) {
                    if (bb_sizing) {
                        const float bb = clampBoxExtent(content, box[row].min_h, box[row].max_h);
                        content = bb - extras;
                        if (content < 0.F) { content = 0.F; }
                    } else {
                        content = clampBoxExtent(content, box[row].min_h, box[row].max_h);
                    }
                } else {
                    if (content_h != nullptr && content_h[row] >= 0.F) {
                        content = content_h[row]; // externally measured content
                    } else {
                        const bool sep_t = pad[row].top > 0.F || bor_t(row) > 0.F || bfc;
                        const bool sep_b = pad[row].bottom > 0.F || bor_b(row) > 0.F || bfc;
                        float c = accum[row];
                        if (seen) {
                            if (sep_t) { c += open_m[row]; }     // first child's top chain trapped inside
                            if (sep_b) { c += bot_chain[row]; }  // last child's bottom chain trapped inside
                        } else if (sep_t && sep_b) {
                            c += open_m[row]; // bordered/padded empty box: the folded chain stays inside
                        }
                        content = c;
                    }
                    // aspect-ratio: transfer the definite width into a
                    // PREFERRED auto height -- taller content still wins (CSS
                    // Box Sizing 4 section 5.3). box-sizing:border-box applies
                    // the ratio to the border box.
                    if (aspect != nullptr && aspect[row] > 0.F) {
                        float preferred;
                        if (bb_sizing) {
                            preferred = bb_w / aspect[row] - extras;
                            if (preferred < 0.F) { preferred = 0.F; }
                        } else {
                            float cw = bb_w - pad[row].left - pad[row].right -
                                       bor_l(row) - bor_r(row);
                            if (cw < 0.F) { cw = 0.F; }
                            preferred = cw / aspect[row];
                        }
                        if (preferred > content) { content = preferred; }
                    }
                    if (bb_sizing) {
                        const float bb = clampBoxExtent(content + extras, box[row].min_h, box[row].max_h);
                        content = bb - extras;
                        if (content < 0.F) { content = 0.F; }
                    } else {
                        content = clampBoxExtent(content, box[row].min_h, box[row].max_h);
                    }
                }
                const float bb_h = content + extras;
                bounds[row].bounds = makeAabb2(0.F, 0.F, bb_w, bb_h);

                // Collapse-through: zero border box, no padding/border, and no
                // in-flow non-collapsing content -- its top and bottom margins
                // collapse with each other and with the adjoining chains.
                const bool ct = bb_h == 0.F && pad_tb == 0.F && bor_tb == 0.F && !seen;
                if (ct) { flags[row] = static_cast<float>(static_cast<U32>(flags[row]) | kFlagCt); }

                // Effective margins this row presents to ITS parent (parent-
                // child collapsing folds the inner chains outward).
                if (!seen) {
                    if (ct) {
                        const float self = collapseMargin(mar[row].top, mar[row].bottom);
                        eff_top[row] = collapseMargin(self, open_m[row]);
                        eff_bot[row] = eff_top[row];
                    } else {
                        eff_top[row] = mar[row].top;
                        eff_bot[row] = mar[row].bottom;
                    }
                } else {
                    // Roots DO collapse with their first/last in-flow child --
                    // the folded chain positions the root itself (pass C uses
                    // eff_top); there is just no viewport margin to fold with.
                    const bool sep_t_full = pad[row].top > 0.F || bor_t(row) > 0.F || bfc;
                    const bool sep_b_full =
                        pad[row].bottom > 0.F || bor_b(row) > 0.F || bfc || definite;
                    eff_top[row] = sep_t_full ? mar[row].top : collapseMargin(mar[row].top, open_m[row]);
                    eff_bot[row] = sep_b_full ? mar[row].bottom : collapseMargin(mar[row].bottom, bot_chain[row]);
                }

                // Contribute to the parent's content stack (reverse order keeps
                // one pending-chain accumulator per parent).
                if (parent != kNoRow) {
                    const bool out_of_flow = mode[row].position == kPositionAbsolute ||
                                             mode[row].position == kPositionFixed;
                    const bool inline_flow = mode[row].display == kDisplayInline ||
                                             mode[row].display == kDisplayInlineBlock;
                    const U32 pf = static_cast<U32>(flags[parent]);
                    if (out_of_flow) {
                        // no contribution
                    } else if (inline_flow) {
                        // Line-level content breaks the margin chain; the
                        // pending chain above it still counts as space.
                        const float pending = open_m[parent];
                        accum[parent] += pending;
                        if ((pf & kFlagSeenB) == 0U) {
                            bot_chain[parent] = pending;
                            flags[parent] = static_cast<float>(pf | kFlagSeenB);
                        }
                        open_m[parent] = 0.F;
                    } else if (ct) {
                        open_m[parent] = collapseMargin(open_m[parent], eff_top[row]);
                    } else {
                        const float gap = collapseMargin(eff_bot[row], open_m[parent]);
                        if ((pf & kFlagSeenB) == 0U) {
                            bot_chain[parent] = gap; // bottom-edge chain of the parent
                            flags[parent] = static_cast<float>(pf | kFlagSeenB);
                            accum[parent] += bb_h;   // bottom margin charged via bot_chain
                        } else {
                            accum[parent] += bb_h + gap;
                        }
                        open_m[parent] = eff_top[row];
                    }
                }
            }

            // --- Pass C: world y stacking (top-down) -------------------------
            // accum[row] is reused as each parent's content-top cursor,
            // open_m[row] as its pending margin chain; kFlagSeenC marks "an
            // in-flow child already placed".
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                const U32 pos = mode[row].position;
                const float bb_h = boxHeight(bounds[row]);
                float world_y;
                if (pos == kPositionAbsolute || pos == kPositionFixed) {
                    // Containing block: viewport for fixed / positioned root,
                    // else the parent's PADDING box.
                    float cont_y;
                    float cont_h;
                    if (pos == kPositionFixed || parent == kNoRow) {
                        cont_y = viewport_.world_y;
                        cont_h = viewport_.height;
                    } else {
                        cont_y = xf[parent].position_y + bor_t(parent);
                        cont_h = boxHeight(bounds[parent]) - bor_t(parent) - bor_b(parent);
                        if (cont_h < 0.F) { cont_h = 0.F; }
                    }
                    const bool has_top = (off[row].edge_flags & kEdgeTop) != 0U;
                    const bool has_bottom = (off[row].edge_flags & kEdgeBottom) != 0U;
                    if (has_top) {
                        world_y = cont_y + off[row].top;
                    } else if (has_bottom) {
                        world_y = cont_y + cont_h - off[row].bottom - bb_h;
                    } else {
                        // static y: where the flow cursor stands, NOT advanced
                        const float cursor = parent == kNoRow ? viewport_.world_y : accum[parent];
                        world_y = cursor + mar[row].top;
                    }
                    // no flow-cursor advance: out of flow
                } else {
                    const bool ct = (static_cast<U32>(flags[row]) & kFlagCt) != 0U;
                    const bool inline_flow = mode[row].display == kDisplayInline ||
                                             mode[row].display == kDisplayInlineBlock;
                    if (parent == kNoRow) {
                        // eff_top already folds the first-child chain (pass B).
                        world_y = viewport_.world_y + eff_top[row];
                    } else {
                        const bool p_sep_t = pad[parent].top > 0.F || bor_t(parent) > 0.F || is_bfc(parent);
                        const U32 pf = static_cast<U32>(flags[parent]);
                        const bool p_seen = (pf & kFlagSeenC) != 0U;
                        if (ct) {
                            // Zero-height collapse-through box: joins the pending
                            // chain without advancing the cursor. Same first-
                            // child rule as real boxes: with no separation its
                            // chain escaped through the parent's top (folded
                            // into the parent's eff_top in pass B), so nothing
                            // is charged inside.
                            const float folded = (p_seen || p_sep_t) ? collapseMargin(open_m[parent], eff_top[row]) : 0.F;
                            world_y = accum[parent] + folded;
                            open_m[parent] = folded;
                        } else if (inline_flow) {
                            const float gap = (p_seen || p_sep_t) ? collapseMargin(open_m[parent], mar[row].top) : 0.F;
                            world_y = accum[parent] + gap;
                            // Line content breaks the chain but does not advance
                            // the block cursor: InlineLayoutSystem re-places the
                            // atoms against the containing block.
                            open_m[parent] = 0.F;
                            flags[parent] = static_cast<float>(pf | kFlagSeenC);
                        } else {
                            const float gap = (p_seen || p_sep_t) ? collapseMargin(open_m[parent], eff_top[row]) : 0.F;
                            world_y = accum[parent] + gap;
                            accum[parent] = world_y + bb_h;
                            open_m[parent] = eff_bot[row];
                            flags[parent] = static_cast<float>(pf | kFlagSeenC);
                        }
                    }
                    if (pos == kPositionRelative) {
                        // visual shift only -- siblings stack by the UNSHIFTED y
                        if ((off[row].edge_flags & kEdgeTop) != 0U)         { world_y += off[row].top; }
                        else if ((off[row].edge_flags & kEdgeBottom) != 0U) { world_y -= off[row].bottom; }
                    }
                }
                xf[row].position_y = world_y;
                // Content-box top cursor for this node's own children.
                accum[row] = world_y + bor_t(row) + pad[row].top;
                open_m[row] = 0.F;
                flags[row] = static_cast<float>(static_cast<U32>(flags[row]) & ~kFlagSeenC);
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
    // Collapse two adjoining vertical margins (CSS 2.1 section 8.3.1): same
    // sign keeps the larger magnitude, mixed signs add. Associative and
    // commutative, so chains fold pairwise in any order.
    static float collapseMargin(float a_, float b_) noexcept
    {
        const float pa = a_ > 0.F ? a_ : 0.F;
        const float pb = b_ > 0.F ? b_ : 0.F;
        const float na = a_ < 0.F ? a_ : 0.F;
        const float nb = b_ < 0.F ? b_ : 0.F;
        return (pa > pb ? pa : pb) + (na < nb ? na : nb);
    }
};

} // namespace Render2D::UI
