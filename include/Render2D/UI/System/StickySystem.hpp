#pragma once

// Render2D::UI -- StickySystem: position:sticky constraint shifts
// (decision UI_DESIGN.md #32).
//
// MODEL (CSS Position 3 section 3.5, first cut): a sticky box participates in
// normal flow (LayoutSystem already places it as static -- it contributes to
// the parent's height and advances the stack) and is then SHIFTED like a
// relative box, by the amount that keeps its border box inside the stick
// threshold of its nearest scrollable ancestor's scrollport:
//   top: t    -> never above    scrollport_top + t    (shifts down only)
//   bottom: b -> never below    scrollport_bottom - b (shifts up only)
//   left/right likewise; top wins over bottom, left over right, when both
//   are set. The shift is CLAMPED so the box never leaves its containing
//   block (the parent's content box): a sticky box whose parent has scrolled
//   past scrolls away with the content instead of escaping.
//
// PIPELINE ORDER: run AFTER ScrollShiftSystem (which clamps the offsets this
// system consumes and shifts the tree) and before ClipRectSystem/paint. All
// constraint math happens in UNSHIFTED (content) coordinates -- the system
// reproduces ScrollShiftSystem's per-row accumulated shift from the CLAMPED
// offsets (fixed rows reset it, each scrollable row subtracts its offset for
// its descendants) and subtracts it back. Because sticky shifts are applied
// after the overflow union is computed, sticking never changes the scrollable
// overflow area -- per CSS, the stuck position does not create overflow.
//
// The scrollport is the scroller's PADDING box; scrollability matches
// ScrollShiftSystem::scrollable (overflow:scroll, or overflow:hidden as a
// programmatic scroll container), per axis. A sticky row that is itself
// scrollable sticks to its nearest scrollable ANCESTOR (never itself). A
// fixed ancestor breaks the chain (its subtree is not scrolled by outer
// containers): unresolved rows fall back to the viewport with zero scroll.
// Only block-level sticky is consumed (display:inline rows are owned by
// InlineLayoutSystem; flex/grid items by their own systems) -- everything
// else keeps its flow position untouched.
//
// The whole SUBTREE of a stuck row translates with it (world-space output,
// same contract as ScrollShiftSystem); nested sticky rows compose because
// evaluation is top-down and shifts land eagerly. Sticky rows do not affect
// their siblings' stacking (the shift is visual, like relative).
//
// Zero allocation: one caller scratch of 3n floats (accumulated shift x/y +
// depth for subtree ranges). transforms_ is mutated in place.

#include "Render2D/UI/Component/BoxModel.hpp"
#include "Render2D/UI/Component/Clip.hpp"
#include "Render2D/UI/System/ScrollShiftSystem.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct StickySystem {
    static constexpr U32 kNoRow = 0xFFFF'FFFFU;

    // The viewport rect in world space, the fallback scrollport for rows with
    // no scrollable ancestor (root scrolling is not modelled: offset 0).
    struct Viewport {
        float world_x, world_y;
        float width, height;
    };

    static SystemResult run(
        std::span<const U32> parent_rows_,
        std::span<const LayoutMode<Provider, Dim>> layout_modes_,
        std::span<const Offset<Provider, Dim>> offsets_,
        std::span<const Padding<Provider, Dim>> paddings_,
        std::span<const Border<Provider, Dim>> borders_, // empty = all-zero borders
        std::span<const ScrollOffset<Provider, Dim>> scroll_offsets_, // clamped
        Viewport viewport_,
        std::span<Render2D::Transform<Provider, Dim>> transforms_, // mutated
        std::span<const Render2D::LocalBounds<Provider, Dim>> bounds_,
        std::span<float> scratch_) noexcept // 3n floats
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = parent_rows_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (layout_modes_.size() != n || offsets_.size() != n || paddings_.size() != n ||
                scroll_offsets_.size() != n || transforms_.size() != n || bounds_.size() != n ||
                scratch_.size() < 3U * n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (!borders_.empty() && borders_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const U32* const parents = parent_rows_.data();
            const auto* const mode = layout_modes_.data();
            const auto* const off = offsets_.data();
            const auto* const pad = paddings_.data();
            const auto* const bor = borders_.empty() ? nullptr : borders_.data();
            const auto* const scroff = scroll_offsets_.data();
            auto* const xf = transforms_.data();
            const auto* const bounds = bounds_.data();

            float* const tshift_x = scratch_.data();
            float* const tshift_y = scratch_.data() + n;
            float* const depth = scratch_.data() + 2U * n;

            const auto bor_l = [&](U32 r_) noexcept {
                return bor != nullptr && bor[r_].style != kBorderStyleNone && bor[r_].width_left > 0.F ? bor[r_].width_left : 0.F;
            };
            const auto bor_r = [&](U32 r_) noexcept {
                return bor != nullptr && bor[r_].style != kBorderStyleNone && bor[r_].width_right > 0.F ? bor[r_].width_right : 0.F;
            };
            const auto bor_t = [&](U32 r_) noexcept {
                return bor != nullptr && bor[r_].style != kBorderStyleNone && bor[r_].width_top > 0.F ? bor[r_].width_top : 0.F;
            };
            const auto bor_b = [&](U32 r_) noexcept {
                return bor != nullptr && bor[r_].style != kBorderStyleNone && bor[r_].width_bottom > 0.F ? bor[r_].width_bottom : 0.F;
            };

            // Depth-sorted-ascending precondition (same contract as LayoutSystem).
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                if (parent != kNoRow && (parent >= count || parent >= row)) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = row, .write_count = 0U};
                }
            }

            // Pass 1 (top-down): reproduce ScrollShiftSystem's accumulated
            // shift (offsets are already clamped) + subtree depth. tshift_*
            // holds the FOR-DESCENDANTS value (own offset subtracted); the
            // shift applied to a row ITSELF is its parent's for-descendants
            // value (roots and fixed rows are not translated at all).
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                float sx = 0.F;
                float sy = 0.F;
                if (parent != kNoRow && mode[row].position != kPositionFixed) {
                    sx = tshift_x[parent];
                    sy = tshift_y[parent];
                }
                if (ScrollShiftSystem<Provider, Dim>::scrollable(mode[row].overflow_x)) {
                    sx -= scroff[row].x > 0.F ? scroff[row].x : 0.F;
                }
                if (ScrollShiftSystem<Provider, Dim>::scrollable(mode[row].overflow_y)) {
                    sy -= scroff[row].y > 0.F ? scroff[row].y : 0.F;
                }
                tshift_x[row] = sx;
                tshift_y[row] = sy;
                depth[row] = parent == kNoRow ? 0.F : depth[parent] + 1.F;
            }
            const auto own_x = [&](U32 r_) noexcept {
                const U32 p = parents[r_];
                return (p == kNoRow || mode[r_].position == kPositionFixed) ? 0.F : tshift_x[p];
            };
            const auto own_y = [&](U32 r_) noexcept {
                const U32 p = parents[r_];
                return (p == kNoRow || mode[r_].position == kPositionFixed) ? 0.F : tshift_y[p];
            };

            // Pass 2 (top-down): evaluate each block-level sticky row in
            // unshifted coordinates; translate its whole subtree eagerly so
            // nested sticky rows see the shifted positions.
            for (U32 row = 0U; row < count; ++row) {
                if (mode[row].position != kPositionSticky || mode[row].display != kDisplayBlock) {
                    continue;
                }
                const U32 parent = parents[row];
                const float box_w = widthOf(bounds[row]);
                const float box_h = heightOf(bounds[row]);
                const float flow_x = xf[row].position_x - own_x(row);
                const float flow_y = xf[row].position_y - own_y(row);

                // Containing block: the parent's content box (viewport for a
                // root row), unshifted.
                float cb_x = viewport_.world_x;
                float cb_y = viewport_.world_y;
                float cb_r = viewport_.world_x + viewport_.width;
                float cb_b = viewport_.world_y + viewport_.height;
                if (parent != kNoRow) {
                    cb_x = xf[parent].position_x - own_x(parent) + bor_l(parent) + pad[parent].left;
                    cb_y = xf[parent].position_y - own_y(parent) + bor_t(parent) + pad[parent].top;
                    cb_r = xf[parent].position_x - own_x(parent) + widthOf(bounds[parent]) -
                           bor_r(parent) - pad[parent].right;
                    cb_b = xf[parent].position_y - own_y(parent) + heightOf(bounds[parent]) -
                           bor_b(parent) - pad[parent].bottom;
                }

                // Nearest scrollable ANCESTOR per axis (a fixed ancestor
                // breaks the chain; the row itself never counts).
                const auto nearest_scroller = [&](bool axis_x_) noexcept {
                    for (U32 p = parents[row]; p != kNoRow; p = parents[p]) {
                        const U32 ov = axis_x_ ? mode[p].overflow_x : mode[p].overflow_y;
                        if (ScrollShiftSystem<Provider, Dim>::scrollable(ov)) { return p; }
                        if (mode[p].position == kPositionFixed) { break; }
                    }
                    return kNoRow;
                };

                float shift_x = 0.F;
                float shift_y = 0.F;
                const U32 sc_y = nearest_scroller(false);
                if ((off[row].edge_flags & (kEdgeTop | kEdgeBottom)) != 0U) {
                    // Scrollport (padding box) + scrolled visible edge, unshifted.
                    float port_t = viewport_.world_y;
                    float port_b = viewport_.world_y + viewport_.height;
                    float scrolled = 0.F;
                    if (sc_y != kNoRow) {
                        port_t = xf[sc_y].position_y - own_y(sc_y) + bor_t(sc_y);
                        port_b = xf[sc_y].position_y - own_y(sc_y) + heightOf(bounds[sc_y]) - bor_b(sc_y);
                        scrolled = scroff[sc_y].y > 0.F ? scroff[sc_y].y : 0.F;
                    }
                    if ((off[row].edge_flags & kEdgeTop) != 0U) {
                        const float target = port_t + scrolled + off[row].top;
                        float hi = cb_b - box_h - flow_y; // stay inside the containing block
                        if (hi < 0.F) { hi = 0.F; }
                        shift_y = target - flow_y;
                        if (shift_y < 0.F) { shift_y = 0.F; }
                        if (shift_y > hi) { shift_y = hi; }
                    } else {
                        const float target = port_b + scrolled - off[row].bottom - box_h;
                        float lo = cb_y - flow_y; // never above the containing block top
                        if (lo > 0.F) { lo = 0.F; }
                        shift_y = target - flow_y;
                        if (shift_y > 0.F) { shift_y = 0.F; }
                        if (shift_y < lo) { shift_y = lo; }
                    }
                }
                const U32 sc_x = nearest_scroller(true);
                if ((off[row].edge_flags & (kEdgeLeft | kEdgeRight)) != 0U) {
                    float port_l = viewport_.world_x;
                    float port_r = viewport_.world_x + viewport_.width;
                    float scrolled = 0.F;
                    if (sc_x != kNoRow) {
                        port_l = xf[sc_x].position_x - own_x(sc_x) + bor_l(sc_x);
                        port_r = xf[sc_x].position_x - own_x(sc_x) + widthOf(bounds[sc_x]) - bor_r(sc_x);
                        scrolled = scroff[sc_x].x > 0.F ? scroff[sc_x].x : 0.F;
                    }
                    if ((off[row].edge_flags & kEdgeLeft) != 0U) {
                        const float target = port_l + scrolled + off[row].left;
                        float hi = cb_r - box_w - flow_x;
                        if (hi < 0.F) { hi = 0.F; }
                        shift_x = target - flow_x;
                        if (shift_x < 0.F) { shift_x = 0.F; }
                        if (shift_x > hi) { shift_x = hi; }
                    } else {
                        const float target = port_r + scrolled - off[row].right - box_w;
                        float lo = cb_x - flow_x;
                        if (lo > 0.F) { lo = 0.F; }
                        shift_x = target - flow_x;
                        if (shift_x > 0.F) { shift_x = 0.F; }
                        if (shift_x < lo) { shift_x = lo; }
                    }
                }

                if (shift_x != 0.F || shift_y != 0.F) {
                    // Translate the contiguous subtree range (depth-sorted).
                    U32 end = row + 1U;
                    while (end < count && depth[end] > depth[row]) { ++end; }
                    for (U32 r = row; r < end; ++r) {
                        xf[r].position_x += shift_x;
                        xf[r].position_y += shift_y;
                    }
                }
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    static float widthOf(const Render2D::LocalBounds<Provider, Dim>& b_) noexcept
    {
        return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x;
    }
    static float heightOf(const Render2D::LocalBounds<Provider, Dim>& b_) noexcept
    {
        return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y;
    }
};

} // namespace Render2D::UI
