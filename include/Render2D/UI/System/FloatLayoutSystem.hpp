#pragma once

// Render2D::UI -- FloatLayoutSystem: CSS 2.1 §9.5 floats, clearance, and
// Block Formatting Context (BFC) layout over a container's direct children,
// writing core Transform + LocalBounds and placed FloatExclusion rectangles.
//
// Scope (UI_DESIGN.md decision #37):
//   * Left and right floats (CSS 2.1 §9.5.1): placed as high as possible without
//     rising above an earlier float or preceding in-flow block, pushed left or
//     right against the container edge or adjacent floats, dropping past
//     blocking floats when the horizontal band is too narrow.
//   * Clearance (CSS 2.1 §9.5.2): clear: left / right / both advances past the
//     lowest bottom of floats on the cleared side(s) for both in-flow blocks
//     and subsequent floats, and inhibits vertical margin collapsing across the
//     clearance boundary.
//   * BFC avoidance (CSS 2.1 §9.5): an in-flow child that establishes a BFC
//     (kBfcRoot, overflow != visible, or display:inline-block) never overlaps a
//     float's margin box -- auto width shrinks to the available band beside
//     floats, while a definite width that does not fit drops below blocking
//     floats. Non-BFC in-flow blocks span the full container width behind
//     floats; callers query availableBandAt() to shorten line boxes beside
//     floats.
//   * BFC float containment (CSS 2.1 §10.6.7): when container.establishes_bfc
//     is true, out_content_height_ includes all placed float bottoms; when
//     false, auto height tracks normal flow only.
//   * Per-item box model: optional paddings / margins / borders / layout_modes
//     (empty = zero / content-box), matching decisions #30/#33/#34.
//   * Zero allocation: placed exclusions write into caller-provided
//     out_exclusions_ span (InsufficientCapacity if more floats than capacity).

#include "Render2D/UI/Component/BoxModel.hpp"
#include "Render2D/UI/Component/Float.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct FloatLayoutSystem {
    struct ContainerRect {
        float world_x, world_y;
        float width;
        bool  establishes_bfc; // true -> auto height contains floats (CSS 2.1 §10.6.7)
    };

    // Query the available horizontal strip [left_x, right_x) across the
    // vertical band [y_, y_ + height_) given placed float exclusions.
    static FloatBand availableBandAt(
        ContainerRect container_,
        std::span<const FloatExclusion> exclusions_,
        float y_,
        float height_) noexcept
    {
        float left = container_.world_x;
        float right = container_.world_x + container_.width;
        const float y_end = height_ > 0.F ? y_ + height_ : y_;
        for (Usize i = 0U; i < exclusions_.size(); ++i) {
            const FloatExclusion& ex = exclusions_[i];
            const bool overlaps = height_ > 0.F
                ? (ex.y1 > y_ && ex.y0 < y_end)
                : (ex.y1 > y_ && ex.y0 <= y_);
            if (!overlaps) {
                continue;
            }
            if (ex.side == kFloatLeft) {
                if (ex.x1 > left) { left = ex.x1; }
            } else if (ex.side == kFloatRight) {
                if (ex.x0 < right) { right = ex.x0; }
            }
        }
        const float w = right > left ? right - left : 0.F;
        return {.left_x = left, .right_x = right, .width = w};
    }

    static SystemResult run(
        ContainerRect container_,
        std::span<const BoxSize<Provider, Dim>> box_sizes_,
        std::span<const FloatStyle<Provider, Dim>> float_styles_,
        std::span<const Padding<Provider, Dim>> paddings_,        // empty = zero padding
        std::span<const Margin<Provider, Dim>> margins_,          // empty = zero margin
        std::span<const Border<Provider, Dim>> borders_,          // empty = zero border
        std::span<const LayoutMode<Provider, Dim>> layout_modes_, // empty = all block + content-box + visible
        std::span<FloatExclusion> out_exclusions_,                // caller scratch/output for placed floats
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_,
        U32& out_exclusion_count_,
        float& out_content_height_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            out_exclusion_count_ = 0U;
            out_content_height_ = 0.F;

            const Usize n = box_sizes_.size();
            if (!isSystemResultCountRepresentable(n) || container_.width < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (float_styles_.size() != n || out_transforms_.size() != n || out_bounds_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if ((!paddings_.empty() && paddings_.size() != n) ||
                (!margins_.empty() && margins_.size() != n) ||
                (!borders_.empty() && borders_.size() != n) ||
                (!layout_modes_.empty() && layout_modes_.size() != n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(n);
            if (count == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }

            const auto* const box = box_sizes_.data();
            const auto* const flt = float_styles_.data();
            const auto* const pad = paddings_.data();
            const auto* const mar = margins_.data();
            const auto* const bor = borders_.data();
            const auto* const mode = layout_modes_.data();

            const auto extras_axis = [&](bool horizontal_, U32 i_) noexcept -> float {
                float p = 0.F;
                if (!paddings_.empty()) {
                    p = horizontal_ ? pad[i_].left + pad[i_].right : pad[i_].top + pad[i_].bottom;
                }
                float b = 0.F;
                if (!borders_.empty() && bor[i_].style != kBorderStyleNone) {
                    b = horizontal_ ? bor[i_].width_left + bor[i_].width_right
                                    : bor[i_].width_top + bor[i_].width_bottom;
                }
                return p + b;
            };
            const auto is_content_box = [&](U32 i_) noexcept -> bool {
                return layout_modes_.empty() || mode[i_].box_sizing == kBoxSizingContentBox;
            };
            const auto clamp_bb = [&](bool horizontal_, U32 i_, float bb_) noexcept -> float {
                const float extras = extras_axis(horizontal_, i_);
                const float min_v = horizontal_ ? box[i_].min_w : box[i_].min_h;
                const float max_v = horizontal_ ? box[i_].max_w : box[i_].max_h;
                if (is_content_box(i_)) {
                    const float content = bb_ - extras;
                    return clampBoxExtent(content < 0.F ? 0.F : content, min_v, max_v) + extras;
                }
                const float v = clampBoxExtent(bb_, min_v, max_v);
                return v < extras ? extras : v;
            };
            const auto resolve_spec_bb = [&](bool horizontal_, U32 i_, float basis_) noexcept -> float {
                const U32 m = horizontal_ ? box[i_].width_mode : box[i_].height_mode;
                const float val = horizontal_ ? box[i_].width : box[i_].height;
                const float spec = m == kSizePx ? val : (m == kSizePercent ? basis_ * val : 0.F);
                return is_content_box(i_) ? clamp_bb(horizontal_, i_, spec + extras_axis(horizontal_, i_))
                                          : clamp_bb(horizontal_, i_, spec);
            };
            const auto is_item_bfc = [&](U32 i_) noexcept -> bool {
                if ((flt[i_].bfc_flags & kBfcRoot) != 0U) { return true; }
                if (!layout_modes_.empty()) {
                    if (mode[i_].overflow_x != kOverflowVisible || mode[i_].overflow_y != kOverflowVisible ||
                        mode[i_].display == kDisplayInlineBlock) {
                        return true;
                    }
                }
                return false;
            };

            U32 excl_count = 0U;
            float max_left_bottom = container_.world_y;
            float max_right_bottom = container_.world_y;
            float last_float_top = container_.world_y;

            const auto clear_floor = [&](U32 clear_mode_) noexcept -> float {
                float y = container_.world_y;
                if (clear_mode_ == kClearLeft || clear_mode_ == kClearBoth) {
                    if (max_left_bottom > y) { y = max_left_bottom; }
                }
                if (clear_mode_ == kClearRight || clear_mode_ == kClearBoth) {
                    if (max_right_bottom > y) { y = max_right_bottom; }
                }
                return y;
            };

            // Find the smallest float bottom strictly greater than y_ among floats
            // intersecting the band [y_, y_ + h_). Returns -1 if none intersect.
            const auto next_float_drop_y = [&](float y_, float h_) noexcept -> float {
                float best = -1.F;
                const float y_end = h_ > 0.F ? y_ + h_ : y_;
                for (U32 k = 0U; k < excl_count; ++k) {
                    const FloatExclusion& ex = out_exclusions_[k];
                    const bool overlaps = h_ > 0.F
                        ? (ex.y1 > y_ && ex.y0 < y_end)
                        : (ex.y1 > y_ && ex.y0 <= y_);
                    if (overlaps && ex.y1 > y_) {
                        if (best < 0.F || ex.y1 < best) {
                            best = ex.y1;
                        }
                    }
                }
                return best;
            };

            float flow_y = container_.world_y;
            float pending_bottom_margin = 0.F;
            bool has_prev_flow = false;

            for (U32 i = 0U; i < count; ++i) {
                const float mar_l = margins_.empty() ? 0.F : mar[i].left;
                const float mar_r = margins_.empty() ? 0.F : mar[i].right;
                const float mar_t = margins_.empty() ? 0.F : mar[i].top;
                const float mar_b = margins_.empty() ? 0.F : mar[i].bottom;

                const float bb_h = resolve_spec_bb(false, i, 0.F);
                const U32 fmode = flt[i].float_mode;
                const U32 cmode = flt[i].clear_mode;

                if (fmode == kFloatLeft || fmode == kFloatRight) {
                    if (excl_count >= out_exclusions_.size()) {
                        return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = i};
                    }
                    const float bb_w = resolve_spec_bb(true, i, container_.width);
                    const float outer_w = bb_w + mar_l + mar_r;
                    const float outer_h = bb_h + mar_t + mar_b;

                    // CSS 2.1 §9.5.1 rules 4/5/6 + clearance:
                    float cand_y = flow_y;
                    if (has_prev_flow) {
                        cand_y = flow_y + pending_bottom_margin;
                    }
                    if (last_float_top > cand_y) { cand_y = last_float_top; }
                    const float cf = clear_floor(cmode);
                    if (cf > cand_y) { cand_y = cf; }

                    // Drop cand_y until outer_w fits between existing floats or no floats intersect.
                    FloatBand band = availableBandAt(
                        container_, std::span<const FloatExclusion>(out_exclusions_.data(), excl_count),
                        cand_y, outer_h);
                    while (band.width < outer_w) {
                        const float drop = next_float_drop_y(cand_y, outer_h);
                        if (drop < 0.F) {
                            break; // no intersecting floats left; place at container edge
                        }
                        cand_y = drop;
                        band = availableBandAt(
                            container_, std::span<const FloatExclusion>(out_exclusions_.data(), excl_count),
                            cand_y, outer_h);
                    }

                    const float outer_x0 = fmode == kFloatLeft
                        ? band.left_x
                        : (band.right_x - outer_w);
                    const float pos_x = outer_x0 + mar_l;
                    const float pos_y = cand_y + mar_t;

                    out_exclusions_[excl_count] = {
                        .x0 = outer_x0,
                        .y0 = cand_y,
                        .x1 = outer_x0 + outer_w,
                        .y1 = cand_y + outer_h,
                        .side = fmode,
                        .source_row = i,
                    };
                    ++excl_count;

                    if (cand_y > last_float_top) { last_float_top = cand_y; }
                    if (fmode == kFloatLeft && cand_y + outer_h > max_left_bottom) {
                        max_left_bottom = cand_y + outer_h;
                    }
                    if (fmode == kFloatRight && cand_y + outer_h > max_right_bottom) {
                        max_right_bottom = cand_y + outer_h;
                    }

                    out_transforms_[i] = {
                        .source_id = i,
                        .position_x = pos_x,
                        .position_y = pos_y,
                        .rotation_radians = 0.F,
                        .scale_x = 1.F,
                        .scale_y = 1.F,
                    };
                    out_bounds_[i] = {.source_id = i, .bounds = makeAabb2(0.F, 0.F, bb_w, bb_h)};
                } else {
                    // In-flow block (normal or BFC).
                    const float cf = clear_floor(cmode);
                    const float collapsed_gap = has_prev_flow ? collapseMargin(pending_bottom_margin, mar_t) : mar_t;
                    float cand_y = flow_y + collapsed_gap;
                    // Clearance: if cleared floor pushes below the collapsed border-top,
                    // clearance moves the border-box top to cf (CSS 2.1 §9.5.2).
                    if (cmode != kClearNone && cf > cand_y) {
                        cand_y = cf;
                    }

                    const bool bfc = is_item_bfc(i);
                    float pos_x = container_.world_x + mar_l;
                    float bb_w = 0.F;

                    if (!bfc) {
                        if (box[i].width_mode == kSizeAuto) {
                            const float fill = container_.width - (mar_l + mar_r);
                            bb_w = clamp_bb(true, i, fill > 0.F ? fill : 0.F);
                        } else {
                            bb_w = resolve_spec_bb(true, i, container_.width);
                        }
                    } else {
                        // BFC avoids floats (CSS 2.1 §9.5): shrink auto width to the
                        // available band, or drop a definite-width box below blocking floats.
                        const bool auto_w = box[i].width_mode == kSizeAuto;
                        const float fixed_bb_w = auto_w ? 0.F : resolve_spec_bb(true, i, container_.width);
                        const float fixed_outer_w = fixed_bb_w + mar_l + mar_r;

                        FloatBand band = availableBandAt(
                            container_, std::span<const FloatExclusion>(out_exclusions_.data(), excl_count),
                            cand_y, bb_h);
                        for (;;) {
                            if (auto_w) {
                                const float avail_bb = band.width - (mar_l + mar_r);
                                const float min_need = clamp_bb(true, i, 0.F);
                                if (avail_bb >= min_need && band.width > 0.F) {
                                    bb_w = clamp_bb(true, i, avail_bb);
                                    break;
                                }
                            } else {
                                if (band.width >= fixed_outer_w) {
                                    bb_w = fixed_bb_w;
                                    break;
                                }
                            }
                            const float drop = next_float_drop_y(cand_y, bb_h);
                            if (drop < 0.F) {
                                bb_w = auto_w ? clamp_bb(true, i, band.width > mar_l + mar_r ? band.width - (mar_l + mar_r) : 0.F)
                                              : fixed_bb_w;
                                break;
                            }
                            cand_y = drop;
                            band = availableBandAt(
                                container_, std::span<const FloatExclusion>(out_exclusions_.data(), excl_count),
                                cand_y, bb_h);
                        }
                        pos_x = band.left_x + mar_l;
                    }

                    out_transforms_[i] = {
                        .source_id = i,
                        .position_x = pos_x,
                        .position_y = cand_y,
                        .rotation_radians = 0.F,
                        .scale_x = 1.F,
                        .scale_y = 1.F,
                    };
                    out_bounds_[i] = {.source_id = i, .bounds = makeAabb2(0.F, 0.F, bb_w, bb_h)};

                    flow_y = cand_y + bb_h;
                    pending_bottom_margin = mar_b;
                    has_prev_flow = true;
                }
            }

            float end_y = has_prev_flow ? (flow_y + pending_bottom_margin) : container_.world_y;
            if (container_.establishes_bfc) {
                if (max_left_bottom > end_y) { end_y = max_left_bottom; }
                if (max_right_bottom > end_y) { end_y = max_right_bottom; }
            }
            out_exclusion_count_ = excl_count;
            out_content_height_ = end_y > container_.world_y ? end_y - container_.world_y : 0.F;
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    static float collapseMargin(float a_, float b_) noexcept
    {
        if (a_ >= 0.F && b_ >= 0.F) { return a_ > b_ ? a_ : b_; }
        if (a_ <= 0.F && b_ <= 0.F) { return a_ < b_ ? a_ : b_; }
        return a_ + b_;
    }
};

} // namespace Render2D::UI
