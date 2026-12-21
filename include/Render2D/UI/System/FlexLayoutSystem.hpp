#pragma once

// Render2D::UI -- FlexLayoutSystem: single-line flexbox over a container's
// direct children, writing the children's CORE Transform + LocalBounds.
//
// Contract: lay out the N children of ONE flex container inside a given content
// rect. The caller (the tree layout pass) supplies the container config + its
// resolved content rect and the row-aligned child inputs; this fills the child
// Transform/LocalBounds. This composes with the block LayoutSystem -- a container
// is sized by block flow, then its children are placed by flex.
//
// Scope (decisions UI_DESIGN.md §10, #21): direction row/column; justify
// {start,center,end,space-between}; align-items/-self {start,center,end,stretch};
// flex-grow free-space distribution; flex-shrink overflow reduction with the
// CSS scaled shrink factor (shrink x base, no freeze-and-redistribute);
// percent base sizes against the container main/cross extent; CSS min/max
// clamping on base and flexed sizes. wrap performs greedy line breaking on
// base sizes; each wrapped line is then laid out independently (justify/grow/
// shrink per line) and its cross size is the largest item cross in the line
// (content-based cross sizing and align-content are later work). No reverse
// or order yet. The line walk is an allocation-free nested loop: line extents
// are re-derived per line instead of stored.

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
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = box_sizes_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (flex_items_.size() != n || out_transforms_.size() != n || out_bounds_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(n);
            if (count == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }

            const bool is_row = container_.direction == kFlexRow;
            const bool wraps = container_.wrap == kFlexWrap;
            const float container_main = is_row ? rect_.width : rect_.height;
            const float container_cross = is_row ? rect_.height : rect_.width;
            const float main_origin = is_row ? rect_.world_x : rect_.world_y;
            const float cross_origin = is_row ? rect_.world_y : rect_.world_x;
            const float gap = container_.gap_main;

            const auto* const box = box_sizes_.data();
            const auto* const item = flex_items_.data();

            // Line-at-a-time layout. nowrap is exactly one line spanning all
            // items, so the single-line behavior is the wrap loop's degenerate
            // case. Line extents are re-derived per line (no scratch storage).
            float cross_cursor = cross_origin;
            U32 line_start = 0U;
            while (line_start < count) {
                // Greedy line break on base main sizes.
                U32 line_end = line_start;
                float line_main = 0.F;
                while (line_end < count) {
                    const float needed = (line_end == line_start ? 0.F : gap)
                                       + baseMain(is_row, box[line_end], item[line_end], container_main);
                    if (wraps && line_end > line_start && line_main + needed > container_main) {
                        break;
                    }
                    line_main += needed;
                    ++line_end;
                }
                const U32 line_count = line_end - line_start;

                // Per-line sums + the line's cross size.
                float sum_base = 0.F;
                float sum_grow = 0.F;
                float sum_scaled_shrink = 0.F;
                float line_cross = 0.F;
                for (U32 i = line_start; i < line_end; ++i) {
                    const float base = baseMain(is_row, box[i], item[i], container_main);
                    sum_base += base;
                    sum_grow += item[i].grow > 0.F ? item[i].grow : 0.F;
                    if (item[i].shrink > 0.F) {
                        sum_scaled_shrink += item[i].shrink * base;
                    }
                    const float cross = baseCross(is_row, box[i], container_cross);
                    if (cross > line_cross) {
                        line_cross = cross;
                    }
                }
                if (!wraps) {
                    line_cross = container_cross; // single line: stretch fills the container
                }

                const float gaps = gap * static_cast<float>(line_count - 1U);
                const float free = container_main - sum_base - gaps;

                // justify: only meaningful on positive leftover no grow consumed.
                const float leftover = free > 0.F && sum_grow <= 0.F ? free : 0.F;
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

                // Place the line along main, align on cross, write core.
                float cursor = main_origin + offset;
                for (U32 i = line_start; i < line_end; ++i) {
                    float main_size = baseMain(is_row, box[i], item[i], container_main);
                    if (free > 0.F && sum_grow > 0.F && item[i].grow > 0.F) {
                        main_size += (item[i].grow / sum_grow) * free;
                    } else if (free < 0.F && item[i].shrink > 0.F && sum_scaled_shrink > 0.F) {
                        // CSS scaled shrink factor: shrink x base, so larger
                        // and heavier items give up more. No redistribution.
                        main_size += free * (item[i].shrink * main_size) / sum_scaled_shrink;
                        if (main_size < 0.F) {
                            main_size = 0.F;
                        }
                    }
                    main_size = clampMain(is_row, box[i], main_size);

                    const U32 align = item[i].align_self == kAlignAuto ? container_.align_items : item[i].align_self;
                    float cross_size;
                    float cross_pos;
                    if (align == kAlignStretch) {
                        cross_size = clampCross(is_row, box[i], line_cross);
                        cross_pos = 0.F;
                    } else {
                        cross_size = baseCross(is_row, box[i], container_cross);
                        cross_pos = align == kAlignCenter ? (line_cross - cross_size) * 0.5F
                                  : align == kAlignEnd ? (line_cross - cross_size)
                                  : 0.F; // kAlignStart
                    }

                    const float main_world = cursor;
                    const float cross_world = cross_cursor + cross_pos;

                    const float pos_x = is_row ? main_world : cross_world;
                    const float pos_y = is_row ? cross_world : main_world;
                    const float width = is_row ? main_size : cross_size;
                    const float height = is_row ? cross_size : main_size;

                    out_transforms_[i] = {
                        .source_id = i,
                        .position_x = pos_x,
                        .position_y = pos_y,
                        .rotation_radians = 0.F,
                        .scale_x = 1.F,
                        .scale_y = 1.F,
                    };
                    out_bounds_[i] = {.source_id = i, .bounds = makeAabb2(0.F, 0.F, width, height)};

                    cursor += main_size + gap + extra_spacing;
                }

                cross_cursor += line_cross + (wraps ? container_.gap_cross : 0.F);
                line_start = line_end;
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    static float clampMain(bool is_row_, const BoxSize<Provider, Dim>& box_, float v_) noexcept
    {
        return clampBoxExtent(v_, is_row_ ? box_.min_w : box_.min_h, is_row_ ? box_.max_w : box_.max_h);
    }
    static float clampCross(bool is_row_, const BoxSize<Provider, Dim>& box_, float v_) noexcept
    {
        return clampBoxExtent(v_, is_row_ ? box_.min_h : box_.min_w, is_row_ ? box_.max_h : box_.max_w);
    }
    static float baseMain(bool is_row_, const BoxSize<Provider, Dim>& box_, const FlexItem<Provider, Dim>& item_,
                          float container_main_) noexcept
    {
        float base;
        if (item_.basis >= 0.F) {
            base = item_.basis;
        } else {
            const U32 mode = is_row_ ? box_.width_mode : box_.height_mode;
            const float value = is_row_ ? box_.width : box_.height;
            base = mode == kSizePx ? value
                 : mode == kSizePercent ? container_main_ * value // value holds the 0..1 fraction
                 : 0.F;
        }
        return clampMain(is_row_, box_, base);
    }
    static float baseCross(bool is_row_, const BoxSize<Provider, Dim>& box_, float container_cross_) noexcept
    {
        const U32 mode = is_row_ ? box_.height_mode : box_.width_mode;
        const float value = is_row_ ? box_.height : box_.width;
        const float base = mode == kSizePx ? value
                         : mode == kSizePercent ? container_cross_ * value
                         : 0.F;
        return clampCross(is_row_, box_, base);
    }
};

} // namespace Render2D::UI
