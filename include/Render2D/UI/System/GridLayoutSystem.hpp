#pragma once

// Render2D::UI -- GridLayoutSystem: explicit-track CSS Grid over a container's
// direct children, writing the children's CORE Transform + LocalBounds.
//
// Contract: lay out the N children of ONE grid container inside a given content
// rect. The caller resolves GridContainer's template handle through
// Native/GridTemplateStore and hands the view in here; this fills the child
// Transform/LocalBounds. Composes with the block LayoutSystem exactly like
// FlexLayoutSystem -- a container is sized by block flow, then its children are
// placed by grid.
//
// Scope (Component/Grid.hpp carries the same note):
//   * tracks Px / Fr / Auto; Auto = max content of its single-span items
//     (content = the item's explicit px BoxSize, else 0);
//   * minmax() via GridTrack.size_min/size_max, clamped AFTER Fr distribution
//     (no redistribute-the-excess pass);
//   * repeat(N, pattern) is expanded by Native/GridTemplateStore at intern
//     time -- this system only ever sees plain tracks;
//   * placement by 0-based track index + span, or kGridAuto on BOTH axes =
//     row-major auto-flow (no dense back-packing; partially-explicit items are
//     treated as fully automatic);
//   * auto-flow may overflow the explicit rows: implicit rows are appended and
//     sized Auto (the caller sizes the scratch for the documented upper bound);
//   * Fr splits the leftover after Px+Auto+gaps (no shrink: negative leftover
//     clamps to 0, mirroring FlexLayoutSystem batch 2);
//   * alignment per axis: stretch/start/center/end, per-item override of the
//     container default (kAlign* from Flex.hpp).
//
// NO ALLOCATION: all transient state lives in caller scratch spans. Occupancy
// and row sizes must cover the implicit-row upper bound
// (template rows + item count) -- InsufficientCapacity is returned otherwise.

#include "Render2D/UI/Component/BoxModel.hpp"
#include "Render2D/UI/Component/Flex.hpp" // shared kAlign* axis-alignment constants
#include "Render2D/UI/Component/Grid.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct GridLayoutSystem {
    struct ContentRect {
        float world_x, world_y;
        float width, height;
    };

    // scratch_placement_:   >= item count (packs resolved column<<16 | row)
    // scratch_column_sizes_: >= template column_count
    // scratch_row_sizes_:    >= row capacity (template row_count + item count)
    // scratch_occupancy_:    >= template column_count * row capacity
    static SystemResult run(
        GridContainer<Provider, Dim> container_,
        ContentRect rect_,
        GridTemplateView template_,
        std::span<const BoxSize<Provider, Dim>> box_sizes_,
        std::span<const GridItem<Provider, Dim>> grid_items_,
        std::span<U32> scratch_placement_,
        std::span<float> scratch_column_sizes_,
        std::span<float> scratch_row_sizes_,
        std::span<U32> scratch_occupancy_,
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
            if (grid_items_.size() != n || out_transforms_.size() != n || out_bounds_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(n);
            if (count == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }
            const U32 column_count = template_.column_count;
            if (column_count == 0U || (template_.columns == nullptr && column_count != 0U) ||
                (template_.rows == nullptr && template_.row_count != 0U)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            // Row capacity covers the implicit-row upper bound: every auto item
            // could force one more row.
            const U64 row_capacity64 = static_cast<U64>(template_.row_count) + count;
            if (row_capacity64 > 65535U) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const U32 row_capacity = static_cast<U32>(row_capacity64);
            const U64 cells = static_cast<U64>(column_count) * row_capacity;
            if (scratch_placement_.size() < n || scratch_column_sizes_.size() < column_count ||
                scratch_row_sizes_.size() < row_capacity || scratch_occupancy_.size() < cells) {
                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = 0U};
            }

            U32* const placement = scratch_placement_.data();
            float* const column_sizes = scratch_column_sizes_.data();
            float* const row_sizes = scratch_row_sizes_.data();
            U32* const occupancy = scratch_occupancy_.data();
            for (U32 i = 0U; i < row_capacity; ++i) {
                row_sizes[i] = 0.F;
            }
            for (U64 i = 0U; i < cells; ++i) {
                occupancy[i] = 0U;
            }

            // Pass 1: place fully-explicit items; validate against the template.
            U32 used_rows = template_.row_count;
            for (U32 i = 0U; i < count; ++i) {
                const GridItem<Provider, Dim>& item = grid_items_[i];
                if (item.column_start == kGridAuto || item.row_start == kGridAuto) {
                    placement[i] = kGridAuto; // resolved in pass 2
                    continue;
                }
                const U32 column_span = item.column_span == 0U ? 1U : item.column_span;
                const U32 row_span = item.row_span == 0U ? 1U : item.row_span;
                if (item.column_start + column_span > column_count || item.row_start + row_span > template_.row_count) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                }
                placement[i] = (item.column_start << 16U) | item.row_start;
                occupy(occupancy, column_count, item.column_start, item.row_start, column_span, row_span);
            }

            // Pass 2: row-major auto-flow for the rest, appending implicit rows.
            U32 cursor_row = 0U;
            U32 cursor_column = 0U;
            for (U32 i = 0U; i < count; ++i) {
                if (placement[i] != kGridAuto) {
                    continue;
                }
                const GridItem<Provider, Dim>& item = grid_items_[i];
                const U32 column_span = item.column_span == 0U ? 1U : item.column_span;
                const U32 row_span = item.row_span == 0U ? 1U : item.row_span;
                if (column_span > column_count) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                }
                // Advance the cursor to the first free cell whose span fits.
                for (;;) {
                    if (cursor_column + column_span > column_count) {
                        cursor_column = 0U;
                        ++cursor_row;
                    }
                    if (cursor_row + row_span > row_capacity) {
                        return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = 0U};
                    }
                    if (isFree(occupancy, column_count, cursor_column, cursor_row, column_span, row_span)) {
                        break;
                    }
                    ++cursor_column;
                }
                placement[i] = (cursor_column << 16U) | cursor_row;
                occupy(occupancy, column_count, cursor_column, cursor_row, column_span, row_span);
                if (cursor_row + row_span > used_rows) {
                    used_rows = cursor_row + row_span;
                }
                cursor_column += column_span;
            }

            // Pass 3: track sizing -- Px fixed, Auto = max single-span content.
            for (U32 c = 0U; c < column_count; ++c) {
                column_sizes[c] = template_.columns[c].mode == kGridTrackPx ? template_.columns[c].size : 0.F;
            }
            for (U32 i = 0U; i < count; ++i) {
                const U32 column = placement[i] >> 16U;
                const U32 row = placement[i] & 0xFFFFU;
                const GridItem<Provider, Dim>& item = grid_items_[i];
                if ((item.column_span == 0U ? 1U : item.column_span) == 1U &&
                    template_.columns[column].mode == kGridTrackAuto) {
                    const float content = contentMain(true, box_sizes_[i]);
                    if (content > column_sizes[column]) {
                        column_sizes[column] = content;
                    }
                }
                const bool row_is_auto = row >= template_.row_count /* implicit rows are Auto */ ||
                                         template_.rows[row].mode == kGridTrackAuto;
                if ((item.row_span == 0U ? 1U : item.row_span) == 1U && row_is_auto) {
                    const float content = contentMain(false, box_sizes_[i]);
                    if (content > row_sizes[row]) {
                        row_sizes[row] = content;
                    }
                }
            }
            // Implicit rows are Auto: sized by content (already accumulated above
            // for single-span items; rows beyond the template have no mode).
            for (U32 r = 0U; r < template_.row_count; ++r) {
                if (template_.rows[r].mode == kGridTrackPx) {
                    row_sizes[r] = template_.rows[r].size;
                }
            }

            // Fr tracks split the leftover after fixed + gaps (no shrink).
            distributeFr(template_.columns, column_count, column_sizes, template_.gap_column, rect_.width);
            distributeFrRows(template_, row_sizes, used_rows, rect_.height);

            // minmax(): clamp every resolved explicit track to [size_min,
            // size_max] (0 = unset). Applied AFTER Fr distribution, without the
            // spec's redistribute-the-excess pass (first cut, documented).
            // Implicit rows have no track and are never clamped.
            for (U32 c = 0U; c < column_count; ++c) {
                column_sizes[c] = clampBoxExtent(column_sizes[c], template_.columns[c].size_min, template_.columns[c].size_max);
            }
            for (U32 r = 0U; r < template_.row_count; ++r) {
                row_sizes[r] = clampBoxExtent(row_sizes[r], template_.rows[r].size_min, template_.rows[r].size_max);
            }

            // Pass 4: place each child in its cell, align, write core components.
            for (U32 i = 0U; i < count; ++i) {
                const U32 column = placement[i] >> 16U;
                const U32 row = placement[i] & 0xFFFFU;
                const GridItem<Provider, Dim>& item = grid_items_[i];
                const U32 column_span = item.column_span == 0U ? 1U : item.column_span;
                const U32 row_span = item.row_span == 0U ? 1U : item.row_span;

                const float cell_x = rect_.world_x + trackOffset(column_sizes, column, template_.gap_column);
                const float cell_y = rect_.world_y + trackOffset(row_sizes, row, template_.gap_row);
                const float cell_w = trackSpan(column_sizes, column, column_span, template_.gap_column);
                const float cell_h = trackSpan(row_sizes, row, row_span, template_.gap_row);

                const U32 justify = item.justify_self == kAlignAuto ? container_.justify_items : item.justify_self;
                const U32 align = item.align_self == kAlignAuto ? container_.align_items : item.align_self;

                float width = cell_w;
                float pos_x = cell_x;
                if (justify != kAlignStretch) {
                    width = contentMain(true, box_sizes_[i]);
                    pos_x += justify == kAlignCenter ? (cell_w - width) * 0.5F
                           : justify == kAlignEnd ? (cell_w - width) : 0.F;
                }
                float height = cell_h;
                float pos_y = cell_y;
                if (align != kAlignStretch) {
                    height = contentMain(false, box_sizes_[i]);
                    pos_y += align == kAlignCenter ? (cell_h - height) * 0.5F
                           : align == kAlignEnd ? (cell_h - height) : 0.F;
                }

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

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    static void occupy(U32* occupancy_, U32 column_count_, U32 column_, U32 row_, U32 column_span_, U32 row_span_) noexcept
    {
        for (U32 r = row_; r < row_ + row_span_; ++r) {
            for (U32 c = column_; c < column_ + column_span_; ++c) {
                occupancy_[static_cast<U64>(r) * column_count_ + c] = 1U;
            }
        }
    }

    static bool isFree(const U32* occupancy_, U32 column_count_, U32 column_, U32 row_, U32 column_span_, U32 row_span_) noexcept
    {
        for (U32 r = row_; r < row_ + row_span_; ++r) {
            for (U32 c = column_; c < column_ + column_span_; ++c) {
                if (occupancy_[static_cast<U64>(r) * column_count_ + c] != 0U) {
                    return false;
                }
            }
        }
        return true;
    }

    // Content size along an axis: the item's explicit px BoxSize, else 0.
    static float contentMain(bool horizontal_, const BoxSize<Provider, Dim>& box_) noexcept
    {
        if (horizontal_) {
            return box_.width_mode == kSizePx ? box_.width : 0.F;
        }
        return box_.height_mode == kSizePx ? box_.height : 0.F;
    }

    static void distributeFr(const GridTrack* tracks_, U32 track_count_, float* sizes_, float gap_, float available_) noexcept
    {
        float fixed = 0.F;
        float total_fr = 0.F;
        for (U32 i = 0U; i < track_count_; ++i) {
            if (tracks_[i].mode == kGridTrackFr) {
                total_fr += tracks_[i].size;
            } else {
                fixed += sizes_[i];
            }
        }
        float leftover = available_ - fixed - gap_ * static_cast<float>(track_count_ - 1U);
        if (leftover < 0.F || total_fr <= 0.F) {
            leftover = 0.F;
        }
        for (U32 i = 0U; i < track_count_; ++i) {
            if (tracks_[i].mode == kGridTrackFr) {
                sizes_[i] = total_fr > 0.F ? leftover * (tracks_[i].size / total_fr) : 0.F;
            }
        }
    }

    static void distributeFrRows(GridTemplateView template_, float* row_sizes_, U32 used_rows_, float available_) noexcept
    {
        // Rows beyond the explicit template are implicit Auto (never Fr).
        float fixed = 0.F;
        float total_fr = 0.F;
        for (U32 r = 0U; r < used_rows_; ++r) {
            if (r < template_.row_count && template_.rows[r].mode == kGridTrackFr) {
                total_fr += template_.rows[r].size;
            } else {
                fixed += row_sizes_[r];
            }
        }
        float leftover = available_ - fixed - template_.gap_row * static_cast<float>(used_rows_ - 1U);
        if (leftover < 0.F || total_fr <= 0.F) {
            leftover = 0.F;
        }
        for (U32 r = 0U; r < used_rows_; ++r) {
            if (r < template_.row_count && template_.rows[r].mode == kGridTrackFr) {
                row_sizes_[r] = total_fr > 0.F ? leftover * (template_.rows[r].size / total_fr) : 0.F;
            }
        }
    }

    static float trackOffset(const float* sizes_, U32 track_, float gap_) noexcept
    {
        float offset = 0.F;
        for (U32 i = 0U; i < track_; ++i) {
            offset += sizes_[i];
        }
        return offset + gap_ * static_cast<float>(track_);
    }

    static float trackSpan(const float* sizes_, U32 track_, U32 span_, float gap_) noexcept
    {
        float size = 0.F;
        for (U32 i = track_; i < track_ + span_; ++i) {
            size += sizes_[i];
        }
        return size + gap_ * static_cast<float>(span_ - 1U);
    }
};

} // namespace Render2D::UI
