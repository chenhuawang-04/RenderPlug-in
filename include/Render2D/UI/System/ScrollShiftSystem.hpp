#pragma once

// Render2D::UI -- ScrollShiftSystem: clamp scroll offsets against the
// scrollable overflow area, then shift scrolled descendants in world space
// (decision UI_DESIGN.md #28).
//
// MODEL (CSS overflow, first cut): an element with overflow:scroll (or
// overflow:hidden, which CSS treats as programmatically scrollable) is a
// scroll container. Its ScrollOffset (px, CSS scrollLeft/scrollTop direction)
// moves its DESCENDANTS by -offset; the container itself never moves. Nested
// scroll containers compose: a row's total shift = minus the sum of the
// clamped offsets of its scroll-container ancestors.
//
// CLAMPING: the scrollable overflow area per axis is the union of the
// subtree's boxes (computed on the layout's unshifted coordinates) minus the
// container's own box extent; the offset clamps into [0, that excess]. The
// comparison is shift-invariant (ancestor scrolling moves the container and
// its subtree together), so unshifted unions stay valid under nesting.
// Content shorter than the container clamps to 0. Non-scrollable axes force
// the offset to 0. Padding is not subtracted from the container extent
// (border-box approximation, same as LayoutSystem/ClipRectSystem).
//
// position:fixed rows are viewport-anchored (containing block, decision
// #23): ancestor scroll offsets do NOT move them, and their subtrees do NOT
// contribute to the scrollable overflow union of ancestors outside the fixed
// subtree (they are not laid out in the ancestor's coordinate space).
//
// The system MUTATES both spans in place: scroll_offsets_ come back clamped,
// transforms_ come back shifted. Run it after layout, before ClipRectSystem
// (clips are read from the shifted boxes) and before paint. Wheel/keyboard
// input that WRITES the offsets is host interaction work (EventRouteSystem
// delivers the events); this system is the pure layout consequence.
//
// Zero allocation: one caller scratch of 6n floats (subtree union 4n +
// accumulated shift 2n).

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
struct ScrollShiftSystem {
    static constexpr U32 kNoRow = 0xFFFF'FFFFU;

    static bool scrollable(U32 overflow_) noexcept
    {
        return overflow_ == kOverflowScroll || overflow_ == kOverflowHidden;
    }

    static SystemResult run(
        std::span<const U32> parent_rows_,
        std::span<const LayoutMode<Provider, Dim>> layout_modes_,
        std::span<ScrollOffset<Provider, Dim>> scroll_offsets_,
        std::span<Render2D::Transform<Provider, Dim>> transforms_,
        std::span<const Render2D::LocalBounds<Provider, Dim>> bounds_,
        std::span<float> scratch_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = parent_rows_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (layout_modes_.size() != n || scroll_offsets_.size() != n ||
                transforms_.size() != n || bounds_.size() != n ||
                scratch_.size() < 6U * n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const U32* const parents = parent_rows_.data();
            const auto* const mode = layout_modes_.data();
            auto* const off = scroll_offsets_.data();
            auto* const xf = transforms_.data();
            const auto* const bounds = bounds_.data();

            float* const ux0 = scratch_.data();
            float* const uy0 = scratch_.data() + n;
            float* const ux1 = scratch_.data() + 2U * n;
            float* const uy1 = scratch_.data() + 3U * n;
            float* const shift_x = scratch_.data() + 4U * n;
            float* const shift_y = scratch_.data() + 5U * n;

            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                if (parent != kNoRow && (parent >= count || parent >= row)) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = row, .write_count = 0U};
                }
            }

            // Fixed-subtree flags, temporarily stored in shift_x (Pass 1
            // consumes them, Pass 2 overwrites the array with real shifts).
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                const bool fixed_here = mode[row].position == kPositionFixed;
                const bool fixed_above = parent != kNoRow && shift_x[parent] != 0.F;
                shift_x[row] = (fixed_here || fixed_above) ? 1.F : 0.F;
            }

            // Pass 1 (bottom-up): subtree union of the unshifted world boxes.
            // A fixed subtree's boxes propagate within it but not out of it:
            // viewport-anchored content is not part of an ancestor's
            // scrollable overflow.
            for (U32 row = 0U; row < count; ++row) {
                ux0[row] = xf[row].position_x;
                uy0[row] = xf[row].position_y;
                ux1[row] = xf[row].position_x + widthOf(bounds[row]);
                uy1[row] = xf[row].position_y + heightOf(bounds[row]);
            }
            for (U32 i = count; i-- > 0U;) {
                const U32 parent = parents[i];
                if (parent != kNoRow && (shift_x[i] == 0.F || shift_x[parent] != 0.F)) {
                    if (ux0[i] < ux0[parent]) { ux0[parent] = ux0[i]; }
                    if (uy0[i] < uy0[parent]) { uy0[parent] = uy0[i]; }
                    if (ux1[i] > ux1[parent]) { ux1[parent] = ux1[i]; }
                    if (uy1[i] > uy1[parent]) { uy1[parent] = uy1[i]; }
                }
            }

            // Pass 2 (top-down): clamp each scroll container, accumulate shifts,
            // apply. shift[row] is the TOTAL shift applied to row (ancestors only),
            // so the unshifted box = shifted position - shift[row].
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                float sx = 0.F;
                float sy = 0.F;
                if (parent != kNoRow) {
                    sx = shift_x[parent];
                    sy = shift_y[parent];
                }
                if (mode[row].position == kPositionFixed) {
                    // Viewport-anchored: ancestor scroll offsets do not move
                    // this row. Its own scroll offset (below) still applies
                    // to its descendants via shift_x/shift_y.
                    sx = 0.F;
                    sy = 0.F;
                }
                shift_x[row] = sx;
                shift_y[row] = sy;
                xf[row].position_x += sx;
                xf[row].position_y += sy;

                const bool can_x = scrollable(mode[row].overflow_x);
                const bool can_y = scrollable(mode[row].overflow_y);
                if (!can_x) { off[row].x = 0.F; }
                if (!can_y) { off[row].y = 0.F; }
                if (can_x || can_y) {
                    // Unshifted container extent (positions were just shifted).
                    const float cx1 = xf[row].position_x - sx + widthOf(bounds[row]);
                    const float cy1 = xf[row].position_y - sy + heightOf(bounds[row]);
                    const float max_x = ux1[row] > cx1 ? ux1[row] - cx1 : 0.F;
                    const float max_y = uy1[row] > cy1 ? uy1[row] - cy1 : 0.F;
                    if (can_x) {
                        off[row].x = off[row].x < 0.F ? 0.F : (off[row].x > max_x ? max_x : off[row].x);
                    }
                    if (can_y) {
                        off[row].y = off[row].y < 0.F ? 0.F : (off[row].y > max_y ? max_y : off[row].y);
                    }
                    // Children of this container shift by the clamped offset.
                    shift_x[row] = sx - off[row].x;
                    shift_y[row] = sy - off[row].y;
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
