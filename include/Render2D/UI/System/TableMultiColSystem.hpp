#pragma once

// Render2D::UI -- TableLayoutSystem, MultiColLayoutSystem, WritingModeSystem
// (decision #38):
//   1. TableLayoutSystem: CSS 2.1 §17.5.2 fixed & automatic column-width
//      algorithms, colspan/rowspan deficit distribution, border-spacing vs
//      border-collapse, writing core Transform + LocalBounds.
//   2. MultiColLayoutSystem: CSS Multi-column Layout Level 1 column count &
//      width resolution, auto balanced distribution vs fixed-height column
//      fragmentation, optional column-span:all flags, writing core Transform +
//      LocalBounds.
//   3. WritingModeSystem: CSS Writing Modes Level 4 logical (inline/block) ->
//      physical (x/y) mapping for horizontal-tb (LTR / RTL), vertical-rl
//      (LTR / RTL), and vertical-lr (LTR / RTL), writing core Transform +
//      LocalBounds.
//
// Zero allocation, pure POD spans, umbrella-visible, lean-clean.

#include "Render2D/UI/Component/BoxModel.hpp"
#include "Render2D/UI/Component/TableMultiCol.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct TableLayoutSystem {
    struct ContainerRect {
        float world_x, world_y;
        float width; // 0 = shrink-to-fit auto table width; >0 = target table width
    };

    // scratch_col_min_: >= column_count
    // scratch_col_max_: >= column_count (holds final resolved column widths on return)
    // scratch_row_h_:   >= row_count    (holds final resolved row heights on return)
    static SystemResult run(
        TableContainer<Provider, Dim> table_,
        ContainerRect rect_,
        std::span<const TableCell<Provider, Dim>> cells_,
        std::span<const BoxSize<Provider, Dim>> box_sizes_, // optional (empty = all auto)
        std::span<float> scratch_col_min_,
        std::span<float> scratch_col_max_,
        std::span<float> scratch_row_h_,
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_,
        TableResolved* out_resolved_ = nullptr) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = cells_.size();
            if (!isSystemResultCountRepresentable(n) || table_.column_count == 0U || table_.row_count == 0U ||
                rect_.width < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_transforms_.size() != n || out_bounds_.size() != n ||
                (!box_sizes_.empty() && box_sizes_.size() != n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (scratch_col_min_.size() < table_.column_count ||
                scratch_col_max_.size() < table_.column_count ||
                scratch_row_h_.size() < table_.row_count) {
                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const U32 cols = table_.column_count;
            const U32 rows = table_.row_count;
            const float gap_h = table_.border_collapse == kBorderCollapse ? 0.F : table_.border_spacing_h;
            const float gap_v = table_.border_collapse == kBorderCollapse ? 0.F : table_.border_spacing_v;

            float* const col_min = scratch_col_min_.data();
            float* const col_max = scratch_col_max_.data();
            float* const row_h = scratch_row_h_.data();
            for (U32 c = 0U; c < cols; ++c) {
                col_min[c] = 0.F;
                col_max[c] = 0.F;
            }
            for (U32 r = 0U; r < rows; ++r) {
                row_h[r] = 0.F;
            }

            // Validate cell coordinates & spans.
            U32 max_col_span = 1U;
            U32 max_row_span = 1U;
            for (U32 i = 0U; i < count; ++i) {
                const TableCell<Provider, Dim>& cell = cells_[i];
                const U32 cs = cell.col_span == 0U ? 1U : cell.col_span;
                const U32 rs = cell.row_span == 0U ? 1U : cell.row_span;
                if (cell.column > cols || cs > cols - cell.column ||
                    cell.row > rows || rs > rows - cell.row) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                }
                if (cs > max_col_span) { max_col_span = cs; }
                if (rs > max_row_span) { max_row_span = rs; }
            }

            // Total horizontal spacing: (cols + 1) * gap_h for separate borders (CSS 2.1 §17.6.1).
            const float total_gap_h = gap_h * static_cast<float>(cols + 1U);
            const float avail_cols_w = rect_.width > total_gap_h ? rect_.width - total_gap_h : 0.F;

            if (table_.layout_mode == kTableLayoutFixed) {
                // CSS 2.1 §17.5.2.1 Fixed table layout: first-row explicit widths,
                // remaining width split equally among auto columns.
                for (U32 i = 0U; i < count; ++i) {
                    const TableCell<Provider, Dim>& cell = cells_[i];
                    if (cell.row != 0U) { continue; }
                    const U32 cs = cell.col_span == 0U ? 1U : cell.col_span;
                    float spec = 0.F;
                    if (!box_sizes_.empty()) {
                        if (box_sizes_[i].width_mode == kSizePx) {
                            spec = box_sizes_[i].width;
                        } else if (box_sizes_[i].width_mode == kSizePercent) {
                            spec = avail_cols_w * box_sizes_[i].width;
                        }
                    }
                    if (spec > 0.F) {
                        const float per = (spec - gap_h * static_cast<float>(cs - 1U)) / static_cast<float>(cs);
                        const float clamped = per > 0.F ? per : 0.F;
                        for (U32 c = cell.column; c < cell.column + cs; ++c) {
                            if (col_min[c] == 0.F) { // mark explicit via col_min = 1
                                col_min[c] = 1.F;
                                col_max[c] = clamped;
                            }
                        }
                    }
                }
                float fixed_sum = 0.F;
                U32 auto_cols = 0U;
                for (U32 c = 0U; c < cols; ++c) {
                    if (col_min[c] > 0.F) {
                        fixed_sum += col_max[c];
                    } else {
                        ++auto_cols;
                    }
                }
                if (auto_cols > 0U) {
                    const float rem = avail_cols_w > fixed_sum ? avail_cols_w - fixed_sum : 0.F;
                    const float share = rem / static_cast<float>(auto_cols);
                    for (U32 c = 0U; c < cols; ++c) {
                        if (col_min[c] == 0.F) {
                            col_max[c] = share;
                        }
                    }
                } else if (avail_cols_w > fixed_sum && fixed_sum > 0.F) {
                    const float extra = (avail_cols_w - fixed_sum) / static_cast<float>(cols);
                    for (U32 c = 0U; c < cols; ++c) {
                        col_max[c] += extra;
                    }
                }
            } else {
                // CSS 2.1 §17.5.2.2 Automatic table layout:
                // 1) single-span cells seed col_min and col_max.
                for (U32 i = 0U; i < count; ++i) {
                    const TableCell<Provider, Dim>& cell = cells_[i];
                    const U32 cs = cell.col_span == 0U ? 1U : cell.col_span;
                    if (cs != 1U) { continue; }
                    float min_w = cell.min_content_w > 0.F ? cell.min_content_w : 0.F;
                    float max_w = cell.max_content_w > min_w ? cell.max_content_w : min_w;
                    if (!box_sizes_.empty() && box_sizes_[i].width_mode == kSizePx) {
                        if (box_sizes_[i].width > min_w) { min_w = box_sizes_[i].width; }
                        if (box_sizes_[i].width > max_w) { max_w = box_sizes_[i].width; }
                    }
                    if (min_w > col_min[cell.column]) { col_min[cell.column] = min_w; }
                    if (max_w > col_max[cell.column]) { col_max[cell.column] = max_w; }
                }
                // 2) multi-span cells distribute min/max deficit equally, ascending span.
                for (U32 span = 2U; span <= max_col_span; ++span) {
                    for (U32 i = 0U; i < count; ++i) {
                        const TableCell<Provider, Dim>& cell = cells_[i];
                        const U32 cs = cell.col_span == 0U ? 1U : cell.col_span;
                        if (cs != span) { continue; }
                        float min_w = cell.min_content_w > 0.F ? cell.min_content_w : 0.F;
                        float max_w = cell.max_content_w > min_w ? cell.max_content_w : min_w;
                        if (!box_sizes_.empty() && box_sizes_[i].width_mode == kSizePx) {
                            if (box_sizes_[i].width > min_w) { min_w = box_sizes_[i].width; }
                            if (box_sizes_[i].width > max_w) { max_w = box_sizes_[i].width; }
                        }
                        const float inner_gaps = gap_h * static_cast<float>(span - 1U);
                        float cur_min = inner_gaps;
                        float cur_max = inner_gaps;
                        for (U32 c = cell.column; c < cell.column + span; ++c) {
                            cur_min += col_min[c];
                            cur_max += col_max[c];
                        }
                        if (min_w > cur_min) {
                            const float share = (min_w - cur_min) / static_cast<float>(span);
                            for (U32 c = cell.column; c < cell.column + span; ++c) {
                                col_min[c] += share;
                                if (col_max[c] < col_min[c]) { col_max[c] = col_min[c]; }
                            }
                        }
                        cur_max = inner_gaps;
                        for (U32 c = cell.column; c < cell.column + span; ++c) {
                            cur_max += col_max[c];
                        }
                        if (max_w > cur_max) {
                            const float share = (max_w - cur_max) / static_cast<float>(span);
                            for (U32 c = cell.column; c < cell.column + span; ++c) {
                                col_max[c] += share;
                            }
                        }
                    }
                }
                // 3) Resolve final column widths into col_max[] against avail_cols_w.
                float sum_min = 0.F;
                float sum_max = 0.F;
                for (U32 c = 0U; c < cols; ++c) {
                    sum_min += col_min[c];
                    sum_max += col_max[c];
                }
                if (rect_.width > 0.F) {
                    if (avail_cols_w <= sum_min) {
                        for (U32 c = 0U; c < cols; ++c) {
                            col_max[c] = col_min[c];
                        }
                    } else if (avail_cols_w < sum_max) {
                        const float flex_total = sum_max - sum_min;
                        const float ratio = (avail_cols_w - sum_min) / flex_total;
                        for (U32 c = 0U; c < cols; ++c) {
                            col_max[c] = col_min[c] + (col_max[c] - col_min[c]) * ratio;
                        }
                    } else if (avail_cols_w > sum_max) {
                        const float extra = avail_cols_w - sum_max;
                        if (sum_max > 0.F) {
                            for (U32 c = 0U; c < cols; ++c) {
                                col_max[c] += extra * (col_max[c] / sum_max);
                            }
                        } else {
                            const float share = extra / static_cast<float>(cols);
                            for (U32 c = 0U; c < cols; ++c) {
                                col_max[c] = share;
                            }
                        }
                    }
                }
            }

            // Row heights: single-span max, then multi-span deficit ascending.
            for (U32 i = 0U; i < count; ++i) {
                const TableCell<Provider, Dim>& cell = cells_[i];
                const U32 rs = cell.row_span == 0U ? 1U : cell.row_span;
                if (rs != 1U) { continue; }
                float h = cell.content_h > 0.F ? cell.content_h : 0.F;
                if (!box_sizes_.empty() && box_sizes_[i].height_mode == kSizePx && box_sizes_[i].height > h) {
                    h = box_sizes_[i].height;
                }
                if (h > row_h[cell.row]) { row_h[cell.row] = h; }
            }
            for (U32 span = 2U; span <= max_row_span; ++span) {
                for (U32 i = 0U; i < count; ++i) {
                    const TableCell<Provider, Dim>& cell = cells_[i];
                    const U32 rs = cell.row_span == 0U ? 1U : cell.row_span;
                    if (rs != span) { continue; }
                    float h = cell.content_h > 0.F ? cell.content_h : 0.F;
                    if (!box_sizes_.empty() && box_sizes_[i].height_mode == kSizePx && box_sizes_[i].height > h) {
                        h = box_sizes_[i].height;
                    }
                    float cur = gap_v * static_cast<float>(span - 1U);
                    for (U32 r = cell.row; r < cell.row + span; ++r) {
                        cur += row_h[r];
                    }
                    if (h > cur) {
                        const float share = (h - cur) / static_cast<float>(span);
                        for (U32 r = cell.row; r < cell.row + span; ++r) {
                            row_h[r] += share;
                        }
                    }
                }
            }

            // Place every cell into core Transform + LocalBounds.
            for (U32 i = 0U; i < count; ++i) {
                const TableCell<Provider, Dim>& cell = cells_[i];
                const U32 cs = cell.col_span == 0U ? 1U : cell.col_span;
                const U32 rs = cell.row_span == 0U ? 1U : cell.row_span;

                float x = rect_.world_x + gap_h;
                for (U32 c = 0U; c < cell.column; ++c) {
                    x += col_max[c] + gap_h;
                }
                float y = rect_.world_y + gap_v;
                for (U32 r = 0U; r < cell.row; ++r) {
                    y += row_h[r] + gap_v;
                }
                float w = gap_h * static_cast<float>(cs - 1U);
                for (U32 c = cell.column; c < cell.column + cs; ++c) {
                    w += col_max[c];
                }
                float h = gap_v * static_cast<float>(rs - 1U);
                for (U32 r = cell.row; r < cell.row + rs; ++r) {
                    h += row_h[r];
                }

                out_transforms_[i] = {
                    .source_id = i,
                    .position_x = x,
                    .position_y = y,
                    .rotation_radians = 0.F,
                    .scale_x = 1.F,
                    .scale_y = 1.F,
                };
                out_bounds_[i] = {.source_id = i, .bounds = makeAabb2(0.F, 0.F, w, h)};
            }

            if (out_resolved_ != nullptr) {
                float tw = total_gap_h;
                for (U32 c = 0U; c < cols; ++c) { tw += col_max[c]; }
                float th = gap_v * static_cast<float>(rows + 1U);
                for (U32 r = 0U; r < rows; ++r) { th += row_h[r]; }
                *out_resolved_ = {.table_width = tw, .table_height = th};
            }
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }
};

template<class Provider, class Dim>
struct MultiColLayoutSystem {
    struct ContainerRect {
        float world_x, world_y;
        float width;
    };

    // column_span_all_: optional span (empty = none; nonzero entry = column-span:all).
    static SystemResult run(
        MultiColContainer<Provider, Dim> container_,
        ContainerRect rect_,
        std::span<const float> item_heights_,
        std::span<const U32> column_span_all_,
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_,
        MultiColResolved& out_resolved_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            out_resolved_ = {.used_column_count = 1U, .used_column_width = rect_.width, .content_height = 0.F};
            const Usize n = item_heights_.size();
            if (!isSystemResultCountRepresentable(n) || rect_.width < 0.F || container_.column_gap < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_transforms_.size() != n || out_bounds_.size() != n ||
                (!column_span_all_.empty() && column_span_all_.size() != n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            // Resolve column count & width (CSS Multi-column Layout 1 §3.4).
            const float gap = container_.column_gap;
            U32 col_count = 1U;
            if (container_.column_width > 0.F) {
                const float denom = container_.column_width + gap;
                const auto fit = denom > 0.F ? static_cast<U32>((rect_.width + gap) / denom) : 1U;
                const U32 max_by_w = fit == 0U ? 1U : fit;
                col_count = container_.column_count > 0U
                    ? (container_.column_count < max_by_w ? container_.column_count : max_by_w)
                    : max_by_w;
            } else if (container_.column_count > 0U) {
                col_count = container_.column_count;
            }
            const float total_gaps = gap * static_cast<float>(col_count - 1U);
            const float col_w = rect_.width > total_gaps
                ? (rect_.width - total_gaps) / static_cast<float>(col_count)
                : 0.F;

            out_resolved_.used_column_count = col_count;
            out_resolved_.used_column_width = col_w;

            const auto count = static_cast<U32>(n);
            if (count == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }

            const auto is_span_all = [&](U32 idx_) noexcept -> bool {
                return !column_span_all_.empty() && column_span_all_[idx_] != 0U;
            };

            float band_y = rect_.world_y;
            U32 i = 0U;
            while (i < count) {
                if (is_span_all(i)) {
                    const float h = item_heights_[i] > 0.F ? item_heights_[i] : 0.F;
                    out_transforms_[i] = {
                        .source_id = i,
                        .position_x = rect_.world_x,
                        .position_y = band_y,
                        .rotation_radians = 0.F,
                        .scale_x = 1.F,
                        .scale_y = 1.F,
                    };
                    out_bounds_[i] = {.source_id = i, .bounds = makeAabb2(0.F, 0.F, rect_.width, h)};
                    band_y += h;
                    ++i;
                    continue;
                }

                // Collect contiguous non-spanning segment [seg_start, seg_end).
                const U32 seg_start = i;
                float total_h = 0.F;
                float max_item_h = 0.F;
                while (i < count && !is_span_all(i)) {
                    const float h = item_heights_[i] > 0.F ? item_heights_[i] : 0.F;
                    total_h += h;
                    if (h > max_item_h) { max_item_h = h; }
                    ++i;
                }
                const U32 seg_end = i;

                // Determine target column height: explicit max_height or balanced target.
                float target_h = container_.max_height;
                if (target_h <= 0.F) {
                    const float avg = total_h / static_cast<float>(col_count);
                    target_h = avg > max_item_h ? avg : max_item_h;
                }

                U32 col = 0U;
                float col_y = 0.F;
                float max_col_h = 0.F;
                for (U32 k = seg_start; k < seg_end; ++k) {
                    const float h = item_heights_[k] > 0.F ? item_heights_[k] : 0.F;
                    const bool can_advance = (container_.max_height > 0.F) || (col + 1U < col_count);
                    if (col_y > 0.F && col_y + h > target_h && can_advance) {
                        if (col_y > max_col_h) { max_col_h = col_y; }
                        ++col;
                        col_y = 0.F;
                    }
                    const float x = rect_.world_x + static_cast<float>(col) * (col_w + gap);
                    out_transforms_[k] = {
                        .source_id = k,
                        .position_x = x,
                        .position_y = band_y + col_y,
                        .rotation_radians = 0.F,
                        .scale_x = 1.F,
                        .scale_y = 1.F,
                    };
                    out_bounds_[k] = {.source_id = k, .bounds = makeAabb2(0.F, 0.F, col_w, h)};
                    col_y += h;
                }
                if (col_y > max_col_h) { max_col_h = col_y; }
                band_y += max_col_h;
            }

            out_resolved_.content_height = band_y - rect_.world_y;
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }
};

template<class Provider, class Dim>
struct WritingModeSystem {
    struct ContainerRect {
        float world_x, world_y;
        float width, height;
    };

    // Map logical (inline/block) rects into physical (x/y) core Transform + LocalBounds
    // according to CSS Writing Modes Level 4:
    //   * horizontal-tb + ltr: inline L->R, block T->B
    //   * horizontal-tb + rtl: inline R->L, block T->B
    //   * vertical-rl   + ltr: inline T->B, block R->L
    //   * vertical-rl   + rtl: inline B->T, block R->L
    //   * vertical-lr   + ltr: inline T->B, block L->R
    //   * vertical-lr   + rtl: inline B->T, block L->R
    static SystemResult mapLogicalToPhysical(
        WritingModeStyle<Provider, Dim> style_,
        ContainerRect container_,
        std::span<const LogicalRect> logical_rects_,
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = logical_rects_.size();
            if (!isSystemResultCountRepresentable(n) || container_.width < 0.F || container_.height < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_transforms_.size() != n || out_bounds_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (style_.writing_mode > kWritingVerticalLr || style_.direction > kDirectionRtl) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const bool rtl = style_.direction == kDirectionRtl;
            for (U32 i = 0U; i < count; ++i) {
                const LogicalRect& lr = logical_rects_[i];
                float x = 0.F;
                float y = 0.F;
                float w = 0.F;
                float h = 0.F;

                if (style_.writing_mode == kWritingHorizontalTb) {
                    w = lr.inline_size;
                    h = lr.block_size;
                    x = rtl ? (container_.world_x + container_.width - lr.inline_start - w)
                            : (container_.world_x + lr.inline_start);
                    y = container_.world_y + lr.block_start;
                } else if (style_.writing_mode == kWritingVerticalRl) {
                    w = lr.block_size;
                    h = lr.inline_size;
                    x = container_.world_x + container_.width - lr.block_start - w;
                    y = rtl ? (container_.world_y + container_.height - lr.inline_start - h)
                            : (container_.world_y + lr.inline_start);
                } else { // kWritingVerticalLr
                    w = lr.block_size;
                    h = lr.inline_size;
                    x = container_.world_x + lr.block_start;
                    y = rtl ? (container_.world_y + container_.height - lr.inline_start - h)
                            : (container_.world_y + lr.inline_start);
                }

                out_transforms_[i] = {
                    .source_id = i,
                    .position_x = x,
                    .position_y = y,
                    .rotation_radians = 0.F,
                    .scale_x = 1.F,
                    .scale_y = 1.F,
                };
                out_bounds_[i] = {.source_id = i, .bounds = makeAabb2(0.F, 0.F, w, h)};
            }
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }
};

} // namespace Render2D::UI
