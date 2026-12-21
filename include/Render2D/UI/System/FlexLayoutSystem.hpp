#pragma once

// Render2D::UI -- FlexLayoutSystem: multi-line flexbox over a container's
// direct children, writing the children's CORE Transform + LocalBounds.
//
// Contract: lay out the N children of ONE flex container inside a given
// content rect. The caller (the tree layout pass) supplies the container
// config, its resolved content rect and the row-aligned child inputs; this
// fills the child Transform/LocalBounds. Composes with the block
// LayoutSystem -- a container is sized by block flow, then its children are
// placed by flex.
//
// Scope (UI_DESIGN.md decisions #21 + #33): direction row/column; greedy
// wrap line breaking on OUTER (border-box + margin) base sizes; the CSS box
// model per item -- padding/border feed the border box, margins take part in
// the free-space math (margins never collapse in flex), and box-sizing
// chooses the domain of width/height/min/max (content-box: the spec sizes
// the content, border-box: the spec sizes the border box and never goes
// below padding+border); justify {start,center,end,space-between};
// align-items/-self {start,center,end,stretch,baseline}; align-content
// {stretch,start,center,end,space-between} distributing the cross free space
// between wrapped lines (nowrap keeps its single line at container cross);
// flex-grow / flex-shrink with the CSS freeze-and-redistribute loop (items
// clamped by min/max are frozen and the remaining space is re-split among
// the survivors until stable); first-baseline alignment over host-fed
// baselines -- row direction only, an item without a baseline (or column
// direction) falls back to start, and margins are ignored by the baseline
// math (a documented simplification). Auto main sizes still resolve to 0
// (content-based measuring is host-fed later work); reverse and order are
// later work.
//
// The scratch span holds 5n floats: current border-box main size, frozen
// flag, then per-LINE-START slots for line end index, line cross size and
// line ascent. No allocation, no recursion.

#include "Render2D/UI/Component/BoxModel.hpp"
#include "Render2D/UI/Component/Flex.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct FlexLayoutSystem {
    struct ContentRect {
        float world_x, world_y;
        float width, height;
    };

    static SystemResult run(
        FlexContainer<Provider, Dim> container_,
        ContentRect rect_,
        std::span<const BoxSize<Provider, Dim>> box_sizes_,
        std::span<const FlexItem<Provider, Dim>> flex_items_,
        std::span<const Padding<Provider, Dim>> paddings_,
        std::span<const Margin<Provider, Dim>> margins_,
        std::span<const Border<Provider, Dim>> borders_, // empty = no borders
        std::span<const LayoutMode<Provider, Dim>> layout_modes_, // empty = all content-box (only box_sizing is read)
        std::span<const float> baselines_, // empty = baseline alignment off; entry < 0 = item has no baseline
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_,
        std::span<float> scratch_) noexcept // 5 x n floats
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = box_sizes_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (flex_items_.size() != n || paddings_.size() != n || margins_.size() != n
                || out_transforms_.size() != n || out_bounds_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if ((!borders_.empty() && borders_.size() != n)
                || (!layout_modes_.empty() && layout_modes_.size() != n)
                || (!baselines_.empty() && baselines_.size() != n)
                || scratch_.size() < n * 5UZ) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(n);
            if (count == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }

            const bool is_row = container_.direction == kFlexRow;
            const bool wraps = container_.wrap == kFlexWrap;
            const bool baselines_on = !baselines_.empty();
            const float container_main = is_row ? rect_.width : rect_.height;
            const float container_cross = is_row ? rect_.height : rect_.width;
            const float main_origin = is_row ? rect_.world_x : rect_.world_y;
            const float cross_origin = is_row ? rect_.world_y : rect_.world_x;
            const float gap = container_.gap_main;

            const auto* const box = box_sizes_.data();
            const auto* const item = flex_items_.data();
            const auto* const pad = paddings_.data();
            const auto* const mar = margins_.data();
            const auto* const bor = borders_.data();
            const auto* const mode = layout_modes_.data();
            const auto* const baseline = baselines_.data();

            float* const size_bb = scratch_.data();          // [0, n)   current border-box main size
            float* const frozen = size_bb + n;               // [n, 2n)  freeze flag 0/1
            float* const line_end = frozen + n;              // [2n, 3n) at line-start slots
            float* const line_cross = line_end + n;          // [3n, 4n) at line-start slots
            float* const line_ascent = line_cross + n;       // [4n, 5n) at line-start slots

            const auto border_main = [&](U32 i_) noexcept -> float {
                if (borders_.empty() || bor[i_].style == kBorderStyleNone) { return 0.F; }
                return is_row ? bor[i_].width_left + bor[i_].width_right
                              : bor[i_].width_top + bor[i_].width_bottom;
            };
            const auto border_cross = [&](U32 i_) noexcept -> float {
                if (borders_.empty() || bor[i_].style == kBorderStyleNone) { return 0.F; }
                return is_row ? bor[i_].width_top + bor[i_].width_bottom
                              : bor[i_].width_left + bor[i_].width_right;
            };
            const auto extras_main = [&](U32 i_) noexcept -> float {
                return (is_row ? pad[i_].left + pad[i_].right : pad[i_].top + pad[i_].bottom) + border_main(i_);
            };
            const auto extras_cross = [&](U32 i_) noexcept -> float {
                return (is_row ? pad[i_].top + pad[i_].bottom : pad[i_].left + pad[i_].right) + border_cross(i_);
            };
            const auto is_content_box = [&](U32 i_) noexcept -> bool {
                return layout_modes_.empty() || mode[i_].box_sizing == kBoxSizingContentBox;
            };
            // CSS min/max clamping in the box-sizing domain. content-box:
            // clamp the CONTENT extent, then re-add extras. border-box: clamp
            // the border-box extent, never below the extras.
            const auto clamp_main_bb = [&](U32 i_, float bb_) noexcept -> float {
                const float extras = extras_main(i_);
                if (is_content_box(i_)) {
                    return clampBoxExtent(bb_ - extras, is_row ? box[i_].min_w : box[i_].min_h,
                                          is_row ? box[i_].max_w : box[i_].max_h) + extras;
                }
                const float v = clampBoxExtent(bb_, is_row ? box[i_].min_w : box[i_].min_h,
                                               is_row ? box[i_].max_w : box[i_].max_h);
                return v < extras ? extras : v;
            };
            const auto clamp_cross_bb = [&](U32 i_, float bb_) noexcept -> float {
                const float extras = extras_cross(i_);
                if (is_content_box(i_)) {
                    return clampBoxExtent(bb_ - extras, is_row ? box[i_].min_h : box[i_].min_w,
                                          is_row ? box[i_].max_h : box[i_].max_w) + extras;
                }
                const float v = clampBoxExtent(bb_, is_row ? box[i_].min_h : box[i_].min_w,
                                               is_row ? box[i_].max_h : box[i_].max_w);
                return v < extras ? extras : v;
            };
            // Base border-box main size: flex-basis when set, else the main
            // BoxSize spec (px / percent-of-container / auto -> 0).
            const auto base_bb_main = [&](U32 i_) noexcept -> float {
                float spec;
                if (item[i_].basis >= 0.F) {
                    spec = item[i_].basis;
                } else {
                    const U32 m = is_row ? box[i_].width_mode : box[i_].height_mode;
                    const float value = is_row ? box[i_].width : box[i_].height;
                    spec = m == kSizePx ? value
                         : m == kSizePercent ? container_main * value // value holds the 0..1 fraction
                         : 0.F;
                }
                return is_content_box(i_) ? clamp_main_bb(i_, spec + extras_main(i_))
                                          : clamp_main_bb(i_, spec);
            };
            const auto base_bb_cross = [&](U32 i_) noexcept -> float {
                const U32 m = is_row ? box[i_].height_mode : box[i_].width_mode;
                const float value = is_row ? box[i_].height : box[i_].width;
                const float spec = m == kSizePx ? value
                                 : m == kSizePercent ? container_cross * value
                                 : 0.F;
                return is_content_box(i_) ? clamp_cross_bb(i_, spec + extras_cross(i_))
                                          : clamp_cross_bb(i_, spec);
            };
            const auto margin_main_start = [&](U32 i_) noexcept -> float {
                return is_row ? mar[i_].left : mar[i_].top;
            };
            const auto margin_main_end = [&](U32 i_) noexcept -> float {
                return is_row ? mar[i_].right : mar[i_].bottom;
            };
            const auto margin_main = [&](U32 i_) noexcept -> float {
                return margin_main_start(i_) + margin_main_end(i_);
            };
            const auto margin_cross_start = [&](U32 i_) noexcept -> float {
                return is_row ? mar[i_].top : mar[i_].left;
            };
            const auto margin_cross_end = [&](U32 i_) noexcept -> float {
                return is_row ? mar[i_].bottom : mar[i_].right;
            };
            // Effective cross alignment: baseline needs the row direction AND
            // a host-fed baseline; anything else collapses to start.
            const auto eff_align = [&](U32 i_) noexcept -> U32 {
                const U32 a = item[i_].align_self == kAlignAuto ? container_.align_items : item[i_].align_self;
                if (a == kAlignBaseline
                    && (!is_row || !baselines_on || baseline[i_] < 0.F)) {
                    return kAlignStart;
                }
                return a;
            };

            // ---- Pass A: base sizes + greedy line breaking + per-line cross
            // metrics -------------------------------------------------------
            for (U32 i = 0U; i < count; ++i) {
                size_bb[i] = base_bb_main(i);
                frozen[i] = 0.F;
            }

            float total_line_cross = 0.F;
            U32 line_total = 0U;
            U32 line_start = 0U;
            while (line_start < count) {
                U32 le = line_start;
                float acc_outer = 0.F;
                while (le < count) {
                    const float needed = (le == line_start ? 0.F : gap) + size_bb[le] + margin_main(le);
                    if (wraps && le > line_start && acc_outer + needed > container_main) {
                        break;
                    }
                    acc_outer += needed;
                    ++le;
                }

                float max_outer = 0.F;
                float max_asc = 0.F;
                float max_desc = 0.F;
                for (U32 i = line_start; i < le; ++i) {
                    if (eff_align(i) == kAlignBaseline) {
                        const float bl = baseline[i];
                        const float bb_c = base_bb_cross(i);
                        if (bl > max_asc) { max_asc = bl; }
                        const float desc = bb_c - bl;
                        if (desc > max_desc) { max_desc = desc; }
                    } else {
                        const float oc = base_bb_cross(i) + margin_cross_start(i) + margin_cross_end(i);
                        if (oc > max_outer) { max_outer = oc; }
                    }
                }
                const float baseline_cross = max_asc + max_desc;
                // nowrap: the single line spans the container cross (stretch
                // fills it), but baseline alignment still uses the line's
                // max ascent.
                const float lc = !wraps ? container_cross
                    : (max_outer > baseline_cross ? max_outer : baseline_cross);
                const float lascent = max_asc;
                line_end[line_start] = static_cast<float>(le);
                line_cross[line_start] = lc;
                line_ascent[line_start] = lascent;
                total_line_cross += lc;
                ++line_total;
                line_start = le;
            }

            // ---- align-content: distribute the cross free space between
            // lines (wrap only; a nowrap line always spans the container) ---
            float ac_offset = 0.F;   // shifts every line
            float ac_stretch = 0.F;  // added to every line's cross
            float ac_between = 0.F;  // extra spacing between lines
            if (wraps && line_total > 0U) {
                const float free_c = container_cross
                    - (total_line_cross + container_.gap_cross * static_cast<float>(line_total - 1U));
                switch (container_.align_content) {
                case kAlignContentStart:
                    break;
                case kAlignContentCenter:
                    ac_offset = free_c > 0.F ? free_c * 0.5F : 0.F;
                    break;
                case kAlignContentEnd:
                    ac_offset = free_c > 0.F ? free_c : 0.F;
                    break;
                case kAlignContentSpaceBetween:
                    ac_between = free_c > 0.F && line_total > 1U
                        ? free_c / static_cast<float>(line_total - 1U) : 0.F;
                    break;
                case kAlignContentStretch:
                default:
                    ac_stretch = free_c > 0.F ? free_c / static_cast<float>(line_total) : 0.F;
                    break;
                }
            }

            // ---- Pass B: per line, resolve flexible lengths (CSS
            // freeze-and-redistribute), then place --------------------------
            float cross_cursor = cross_origin + ac_offset;
            line_start = 0U;
            while (line_start < count) {
                const U32 le = static_cast<U32>(line_end[line_start]);
                const float lc = line_cross[line_start] + ac_stretch;
                const float lascent = line_ascent[line_start];
                const U32 line_count = le - line_start;
                const float gaps = gap * static_cast<float>(line_count - 1U);

                float sum_grow = 0.F;
                float sum_outer_base = 0.F;
                for (U32 i = line_start; i < le; ++i) {
                    sum_outer_base += size_bb[i] + margin_main(i);
                    if (item[i].grow > 0.F) { sum_grow += item[i].grow; }
                }
                const float free = container_main - sum_outer_base - gaps;

                if (free > 0.F && sum_grow > 0.F) {
                    // Grow: CSS sums the flex factors; when the sum is < 1 only
                    // that fraction of the free space is distributed.
                    U32 guard = 0U;
                    for (;;) {
                        float pool = 0.F;
                        for (U32 i = line_start; i < le; ++i) {
                            if (frozen[i] == 0.F && item[i].grow > 0.F) { pool += item[i].grow; }
                        }
                        if (pool <= 0.F) { break; }
                        float remaining = container_main - gaps;
                        for (U32 i = line_start; i < le; ++i) {
                            remaining -= (frozen[i] != 0.F ? size_bb[i] : base_bb_main(i)) + margin_main(i);
                        }
                        if (remaining <= 0.F) { break; }
                        const float distribute = remaining * (pool < 1.F ? pool : 1.F);
                        bool clamped = false;
                        for (U32 i = line_start; i < le; ++i) {
                            if (frozen[i] != 0.F || item[i].grow <= 0.F) { continue; }
                            const float tentative = base_bb_main(i) + distribute * item[i].grow / pool;
                            const float final = clamp_main_bb(i, tentative);
                            size_bb[i] = final;
                            if (final < tentative - kFreezeEpsilon || final > tentative + kFreezeEpsilon) {
                                frozen[i] = 1.F;
                                clamped = true;
                            }
                        }
                        if (!clamped) { break; }
                        if (++guard > line_count) { break; }
                    }
                } else if (free < 0.F) {
                    // Shrink: CSS scaled shrink factor (shrink x base), with
                    // freeze-and-redistribute when a clamp fires.
                    U32 guard = 0U;
                    for (;;) {
                        float pool = 0.F;
                        for (U32 i = line_start; i < le; ++i) {
                            if (frozen[i] == 0.F && item[i].shrink > 0.F) {
                                pool += item[i].shrink * base_bb_main(i);
                            }
                        }
                        if (pool <= 0.F) { break; }
                        float remaining = container_main - gaps;
                        for (U32 i = line_start; i < le; ++i) {
                            remaining -= (frozen[i] != 0.F ? size_bb[i] : base_bb_main(i)) + margin_main(i);
                        }
                        if (remaining >= 0.F) { break; }
                        bool clamped = false;
                        for (U32 i = line_start; i < le; ++i) {
                            if (frozen[i] != 0.F || item[i].shrink <= 0.F) { continue; }
                            const float base = base_bb_main(i);
                            const float tentative = base + remaining * (item[i].shrink * base) / pool;
                            const float final = clamp_main_bb(i, tentative);
                            size_bb[i] = final;
                            if (final < tentative - kFreezeEpsilon || final > tentative + kFreezeEpsilon) {
                                frozen[i] = 1.F;
                                clamped = true;
                            }
                        }
                        if (!clamped) { break; }
                        if (++guard > line_count) { break; }
                    }
                }

                // justify-content distributes the leftover only when no grow
                // factor claimed the free space.
                float sum_outer_final = 0.F;
                for (U32 i = line_start; i < le; ++i) {
                    sum_outer_final += size_bb[i] + margin_main(i);
                }
                const float free_after = container_main - sum_outer_final - gaps;
                const float leftover = free_after > 0.F && sum_grow <= 0.F ? free_after : 0.F;
                float offset = 0.F;
                float extra_spacing = 0.F;
                switch (container_.justify) {
                case kJustifyCenter: offset = leftover * 0.5F; break;
                case kJustifyEnd: offset = leftover; break;
                case kJustifySpaceBetween:
                    extra_spacing = line_count > 1U ? leftover / static_cast<float>(line_count - 1U) : 0.F;
                    break;
                case kJustifyStart:
                default: break;
                }

                float cursor = main_origin + offset;
                for (U32 i = line_start; i < le; ++i) {
                    const float pos_main = cursor + margin_main_start(i);
                    cursor += margin_main_start(i) + size_bb[i] + margin_main_end(i) + gap + extra_spacing;

                    const U32 align = eff_align(i);
                    const float mcs = margin_cross_start(i);
                    float cross_size;
                    float pos_cross;
                    if (align == kAlignStretch) {
                        cross_size = clamp_cross_bb(i, lc - mcs - margin_cross_end(i));
                        pos_cross = cross_cursor + mcs;
                    } else if (align == kAlignBaseline) {
                        cross_size = base_bb_cross(i);
                        pos_cross = cross_cursor + (lascent - baseline[i]);
                    } else {
                        cross_size = base_bb_cross(i);
                        const float outer = cross_size + mcs + margin_cross_end(i);
                        const float slack = lc - outer;
                        pos_cross = cross_cursor + mcs
                            + (align == kAlignCenter ? slack * 0.5F
                             : align == kAlignEnd ? slack
                             : 0.F); // kAlignStart
                    }

                    const float pos_x = is_row ? pos_main : pos_cross;
                    const float pos_y = is_row ? pos_cross : pos_main;
                    const float width = is_row ? size_bb[i] : cross_size;
                    const float height = is_row ? cross_size : size_bb[i];

                    out_transforms_[i] = {
                        .source_id = i,
                        .position_x = pos_x,
                        .position_y = pos_y,
                        .rotation_radians = 0.F,
                        .scale_x = 1.F,
                        .scale_y = 1.F,
                    };
                    out_bounds_[i] = {.source_id = i, .bounds = makeAabb2(0.F, 0.F, width, height)};
                }

                cross_cursor += lc + (wraps ? container_.gap_cross : 0.F) + ac_between;
                line_start = le;
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    // Tolerance for the freeze test (px). A clamp that moves the size by less
    // than this is treated as "no clamp" to avoid endless float churn.
    static constexpr float kFreezeEpsilon = 1.0e-4F;
};

} // namespace Render2D::UI
