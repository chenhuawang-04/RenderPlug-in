#pragma once

// Render2D::UI -- GridLayoutSystem: CSS Grid layout over a container's direct
// children, writing the children's CORE Transform + LocalBounds.
//
// Contract: lay out the N children of ONE grid container inside a given content
// rect. The caller resolves GridContainer's template handle through
// Native/GridTemplateStore and hands the view in here; this fills the child
// Transform/LocalBounds. Composes with the block LayoutSystem exactly like
// FlexLayoutSystem -- a container is sized by block flow, then its children are
// placed by grid.
//
// Scope (UI_DESIGN.md decisions #19, #24, #34; Component/Grid.hpp carries the
// matching note):
//   * tracks Px / Fr / Auto with optional minmax() clamp (size_min/size_max;
//     applied AFTER Fr distribution, without redistribute-the-excess);
//   * repeat(N, pattern) expanded by Native/GridTemplateStore at intern time --
//     this system only ever sees plain tracks;
//   * placement:
//       - fully explicit (both column_start and row_start != kGridAuto),
//       - partially explicit (one axis definite, the other kGridAuto: scans
//         from 0 along the auto axis for the first free slot),
//       - fully automatic (both kGridAuto): row-major (kGridAutoFlowRow) or
//         column-major (kGridAutoFlowColumn), with optional dense back-packing
//         (kGridAutoFlowDense in container.flags, rescanning from (0,0));
//   * implicit tracks for overflowing auto-placed items (sized Auto): implicit
//     rows for row flow, implicit columns for column flow;
//   * Auto track sizing: single-span items contribute directly, then multi-span
//     items (processed in ascending span order) distribute their deficit
//     (outer content minus current spanned track sizes + gaps) equally into the
//     spanned Auto tracks (CSS Grid §12.4-12.5 first cut);
//   * per-item box model: optional padding / margin / border / box-sizing
//     spans (empty = zero / content-box). Border-style none zeroes used border
//     width. Content contributions use outer (margin-box) size; cell stretch
//     subtracts margins and clamps in the box-sizing domain; non-stretch
//     alignment positions the margin box inside the cell;
//   * Fr splits the leftover after Px+Auto+gaps (no shrink: negative leftover
//     clamps to 0);
//   * alignment per axis: stretch/start/center/end, per-item override of the
//     container default (kAlign* from Flex.hpp);
//   * subgrid seam: scratch_column_sizes_[0..resolved.column_count) and
//     scratch_row_sizes_[0..resolved.row_count) hold the final track sizes on
//     return; sliceSubgridTracks() slices any parent span into fixed GridTrack
//     entries for a nested child GridLayoutSystem::run() call.
//
// NO ALLOCATION: all transient state lives in caller scratch spans.
// Scratch lower bounds:
//   * row flow:    col_cap = template.column_count,
//                  row_cap = template.row_count + item count;
//   * column flow: col_cap = template.column_count + item count,
//                  row_cap = template.row_count;
//   * placement >= item count, column_sizes >= col_cap, row_sizes >= row_cap,
//     occupancy >= col_cap * row_cap. InsufficientCapacity is returned else.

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

    // Final track counts written into scratch_column_sizes_ / scratch_row_sizes_
    // (including any implicit tracks added during auto-placement).
    struct ResolvedTracks {
        U32 column_count;
        U32 row_count;
    };

    // Subgrid seam: materialize a slice [start_, start_ + span_) of a parent
    // grid's resolved track sizes into fixed kGridTrackPx GridTrack entries for
    // a nested subgrid's GridTemplateView. Zero allocation.
    static SystemResult sliceSubgridTracks(
        std::span<const float> parent_track_sizes_,
        U32 start_,
        U32 span_,
        std::span<GridTrack> out_tracks_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            if (span_ == 0U || start_ > parent_track_sizes_.size() ||
                span_ > parent_track_sizes_.size() - start_) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_tracks_.size() < span_) {
                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = 0U};
            }
            for (U32 k = 0U; k < span_; ++k) {
                out_tracks_[k] = {
                    .mode = kGridTrackPx,
                    .size = parent_track_sizes_[start_ + k],
                    .size_min = 0.F,
                    .size_max = 0.F,
                };
            }
            return {.code = SystemStatusCode::Ok, .read_count = span_, .write_count = span_};
        }
    }

    static SystemResult run(
        GridContainer<Provider, Dim> container_,
        ContentRect rect_,
        GridTemplateView template_,
        std::span<const BoxSize<Provider, Dim>> box_sizes_,
        std::span<const GridItem<Provider, Dim>> grid_items_,
        std::span<const Padding<Provider, Dim>> paddings_,          // empty = zero padding
        std::span<const Margin<Provider, Dim>> margins_,            // empty = zero margin
        std::span<const Border<Provider, Dim>> borders_,            // empty = zero border
        std::span<const LayoutMode<Provider, Dim>> layout_modes_,   // empty = all content-box (only box_sizing read)
        std::span<U32> scratch_placement_,
        std::span<float> scratch_column_sizes_,
        std::span<float> scratch_row_sizes_,
        std::span<U32> scratch_occupancy_,
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_,
        ResolvedTracks* out_resolved_ = nullptr) noexcept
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
            if ((!paddings_.empty() && paddings_.size() != n) ||
                (!margins_.empty() && margins_.size() != n) ||
                (!borders_.empty() && borders_.size() != n) ||
                (!layout_modes_.empty() && layout_modes_.size() != n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(n);
            if (count == 0U) {
                if (out_resolved_ != nullptr) {
                    *out_resolved_ = {.column_count = template_.column_count, .row_count = template_.row_count};
                }
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }
            if ((template_.columns == nullptr && template_.column_count != 0U) ||
                (template_.rows == nullptr && template_.row_count != 0U)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const bool is_column_flow = container_.auto_flow == kGridAutoFlowColumn;
            const bool is_dense = (container_.flags & kGridAutoFlowDense) != 0U;
            // The fixed (non-growing) axis must declare at least one explicit track.
            if (!is_column_flow && template_.column_count == 0U) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (is_column_flow && template_.row_count == 0U) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            // Capacity covers the implicit-track upper bound along the growth axis.
            const U64 col_capacity64 = is_column_flow
                ? static_cast<U64>(template_.column_count) + count
                : static_cast<U64>(template_.column_count);
            const U64 row_capacity64 = is_column_flow
                ? static_cast<U64>(template_.row_count)
                : static_cast<U64>(template_.row_count) + count;
            if (col_capacity64 > 65535U || row_capacity64 > 65535U) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const U32 col_capacity = static_cast<U32>(col_capacity64);
            const U32 row_capacity = static_cast<U32>(row_capacity64);
            const U64 cells = static_cast<U64>(col_capacity) * row_capacity;
            if (scratch_placement_.size() < n || scratch_column_sizes_.size() < col_capacity ||
                scratch_row_sizes_.size() < row_capacity || scratch_occupancy_.size() < cells) {
                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = 0U};
            }

            U32* const placement = scratch_placement_.data();
            float* const column_sizes = scratch_column_sizes_.data();
            float* const row_sizes = scratch_row_sizes_.data();
            U32* const occupancy = scratch_occupancy_.data();
            for (U32 c = 0U; c < col_capacity; ++c) {
                column_sizes[c] = 0.F;
            }
            for (U32 r = 0U; r < row_capacity; ++r) {
                row_sizes[r] = 0.F;
            }
            for (U64 i = 0U; i < cells; ++i) {
                occupancy[i] = 0U;
            }

            U32 used_columns = template_.column_count;
            U32 used_rows = template_.row_count;

            // Pass 1a: place fully-explicit items; validate against the explicit template.
            for (U32 i = 0U; i < count; ++i) {
                const GridItem<Provider, Dim>& item = grid_items_[i];
                if (item.column_start == kGridAuto || item.row_start == kGridAuto) {
                    placement[i] = kGridAuto;
                    continue;
                }
                const U32 column_span = item.column_span == 0U ? 1U : item.column_span;
                const U32 row_span = item.row_span == 0U ? 1U : item.row_span;
                if (item.column_start > template_.column_count ||
                    column_span > template_.column_count - item.column_start ||
                    item.row_start > template_.row_count ||
                    row_span > template_.row_count - item.row_start) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                }
                placement[i] = (item.column_start << 16U) | item.row_start;
                occupy(occupancy, col_capacity, item.column_start, item.row_start, column_span, row_span);
            }

            // Pass 1b: place partially-explicit items (one axis definite, the other kGridAuto).
            for (U32 i = 0U; i < count; ++i) {
                if (placement[i] != kGridAuto) {
                    continue;
                }
                const GridItem<Provider, Dim>& item = grid_items_[i];
                if (item.column_start == kGridAuto && item.row_start == kGridAuto) {
                    continue; // handled in pass 2
                }
                const U32 column_span = item.column_span == 0U ? 1U : item.column_span;
                const U32 row_span = item.row_span == 0U ? 1U : item.row_span;
                if (item.column_start != kGridAuto) {
                    if (item.column_start > col_capacity || column_span > col_capacity - item.column_start) {
                        return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                    }
                    if (row_span > row_capacity) {
                        return {.code = is_column_flow ? SystemStatusCode::InvalidInput
                                                       : SystemStatusCode::InsufficientCapacity,
                                .read_count = 0U, .write_count = 0U};
                    }
                    U32 row = 0U;
                    while (row <= row_capacity - row_span &&
                           !isFree(occupancy, col_capacity, item.column_start, row, column_span, row_span)) {
                        ++row;
                    }
                    if (row > row_capacity - row_span) {
                        return {.code = is_column_flow ? SystemStatusCode::InvalidInput
                                                       : SystemStatusCode::InsufficientCapacity,
                                .read_count = 0U, .write_count = 0U};
                    }
                    placement[i] = (item.column_start << 16U) | row;
                    occupy(occupancy, col_capacity, item.column_start, row, column_span, row_span);
                    if (item.column_start + column_span > used_columns) {
                        used_columns = item.column_start + column_span;
                    }
                    if (row + row_span > used_rows) {
                        used_rows = row + row_span;
                    }
                } else {
                    if (item.row_start > row_capacity || row_span > row_capacity - item.row_start) {
                        return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                    }
                    if (column_span > col_capacity) {
                        return {.code = is_column_flow ? SystemStatusCode::InsufficientCapacity
                                                       : SystemStatusCode::InvalidInput,
                                .read_count = 0U, .write_count = 0U};
                    }
                    U32 col = 0U;
                    while (col <= col_capacity - column_span &&
                           !isFree(occupancy, col_capacity, col, item.row_start, column_span, row_span)) {
                        ++col;
                    }
                    if (col > col_capacity - column_span) {
                        return {.code = is_column_flow ? SystemStatusCode::InsufficientCapacity
                                                       : SystemStatusCode::InvalidInput,
                                .read_count = 0U, .write_count = 0U};
                    }
                    placement[i] = (col << 16U) | item.row_start;
                    occupy(occupancy, col_capacity, col, item.row_start, column_span, row_span);
                    if (col + column_span > used_columns) {
                        used_columns = col + column_span;
                    }
                    if (item.row_start + row_span > used_rows) {
                        used_rows = item.row_start + row_span;
                    }
                }
            }

            // Pass 2: auto-flow (row or column; sparse or dense) for remaining items.
            U32 cursor_row = 0U;
            U32 cursor_column = 0U;
            for (U32 i = 0U; i < count; ++i) {
                if (placement[i] != kGridAuto) {
                    continue;
                }
                const GridItem<Provider, Dim>& item = grid_items_[i];
                const U32 column_span = item.column_span == 0U ? 1U : item.column_span;
                const U32 row_span = item.row_span == 0U ? 1U : item.row_span;
                if (is_dense) {
                    cursor_column = 0U;
                    cursor_row = 0U;
                }
                if (!is_column_flow) {
                    if (column_span > col_capacity) {
                        return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                    }
                    for (;;) {
                        if (cursor_column + column_span > col_capacity) {
                            cursor_column = 0U;
                            ++cursor_row;
                        }
                        if (cursor_row + row_span > row_capacity) {
                            return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = 0U};
                        }
                        if (isFree(occupancy, col_capacity, cursor_column, cursor_row, column_span, row_span)) {
                            break;
                        }
                        ++cursor_column;
                    }
                    placement[i] = (cursor_column << 16U) | cursor_row;
                    occupy(occupancy, col_capacity, cursor_column, cursor_row, column_span, row_span);
                    if (cursor_row + row_span > used_rows) {
                        used_rows = cursor_row + row_span;
                    }
                    cursor_column += column_span;
                } else {
                    if (row_span > row_capacity) {
                        return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                    }
                    for (;;) {
                        if (cursor_row + row_span > row_capacity) {
                            cursor_row = 0U;
                            ++cursor_column;
                        }
                        if (cursor_column + column_span > col_capacity) {
                            return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = 0U};
                        }
                        if (isFree(occupancy, col_capacity, cursor_column, cursor_row, column_span, row_span)) {
                            break;
                        }
                        ++cursor_row;
                    }
                    placement[i] = (cursor_column << 16U) | cursor_row;
                    occupy(occupancy, col_capacity, cursor_column, cursor_row, column_span, row_span);
                    if (cursor_column + column_span > used_columns) {
                        used_columns = cursor_column + column_span;
                    }
                    cursor_row += row_span;
                }
            }

            // Box-model helpers (mirroring FlexLayoutSystem decision #33).
            const auto* const box = box_sizes_.data();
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
            const auto margin_start = [&](bool horizontal_, U32 i_) noexcept -> float {
                if (margins_.empty()) { return 0.F; }
                return horizontal_ ? mar[i_].left : mar[i_].top;
            };
            const auto margin_end = [&](bool horizontal_, U32 i_) noexcept -> float {
                if (margins_.empty()) { return 0.F; }
                return horizontal_ ? mar[i_].right : mar[i_].bottom;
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
            const auto item_bb = [&](bool horizontal_, U32 i_) noexcept -> float {
                const U32 m = horizontal_ ? box[i_].width_mode : box[i_].height_mode;
                const float spec = m == kSizePx ? (horizontal_ ? box[i_].width : box[i_].height) : 0.F;
                return is_content_box(i_) ? clamp_bb(horizontal_, i_, spec + extras_axis(horizontal_, i_))
                                          : clamp_bb(horizontal_, i_, spec);
            };
            const auto item_outer = [&](bool horizontal_, U32 i_) noexcept -> float {
                const float outer = item_bb(horizontal_, i_) + margin_start(horizontal_, i_) + margin_end(horizontal_, i_);
                return outer > 0.F ? outer : 0.F;
            };

            // Pass 3a: initialize explicit Px tracks; Auto / Fr / implicit start at 0.
            for (U32 c = 0U; c < template_.column_count; ++c) {
                if (template_.columns[c].mode == kGridTrackPx) {
                    column_sizes[c] = template_.columns[c].size;
                }
            }
            for (U32 r = 0U; r < template_.row_count; ++r) {
                if (template_.rows[r].mode == kGridTrackPx) {
                    row_sizes[r] = template_.rows[r].size;
                }
            }

            // Pass 3b: single-span items contribute directly to Auto/implicit tracks.
            U32 max_col_span = 1U;
            U32 max_row_span = 1U;
            for (U32 i = 0U; i < count; ++i) {
                const U32 column = placement[i] >> 16U;
                const U32 row = placement[i] & 0xFFFFU;
                const GridItem<Provider, Dim>& item = grid_items_[i];
                const U32 col_span = item.column_span == 0U ? 1U : item.column_span;
                const U32 row_span = item.row_span == 0U ? 1U : item.row_span;
                if (col_span > max_col_span) { max_col_span = col_span; }
                if (row_span > max_row_span) { max_row_span = row_span; }

                const bool col_is_auto = column >= template_.column_count ||
                                         template_.columns[column].mode == kGridTrackAuto;
                if (col_span == 1U && col_is_auto) {
                    const float content = item_outer(true, i);
                    if (content > column_sizes[column]) {
                        column_sizes[column] = content;
                    }
                }
                const bool row_is_auto = row >= template_.row_count ||
                                         template_.rows[row].mode == kGridTrackAuto;
                if (row_span == 1U && row_is_auto) {
                    const float content = item_outer(false, i);
                    if (content > row_sizes[row]) {
                        row_sizes[row] = content;
                    }
                }
            }

            // Pass 3c: multi-span Auto contribution, ascending span (CSS Grid §12.4-12.5 first cut).
            // Each multi-span item's deficit (outer size minus current spanned tracks + gaps)
            // is split equally across the Auto/implicit tracks it spans.
            for (U32 span = 2U; span <= max_col_span; ++span) {
                for (U32 i = 0U; i < count; ++i) {
                    const GridItem<Provider, Dim>& item = grid_items_[i];
                    const U32 col_span = item.column_span == 0U ? 1U : item.column_span;
                    if (col_span != span) { continue; }
                    const U32 start = placement[i] >> 16U;
                    U32 auto_count = 0U;
                    for (U32 c = start; c < start + span; ++c) {
                        if (c >= template_.column_count || template_.columns[c].mode == kGridTrackAuto) {
                            ++auto_count;
                        }
                    }
                    if (auto_count == 0U) { continue; }
                    const float spanned = trackSpan(column_sizes, start, span, template_.gap_column);
                    const float needed = item_outer(true, i);
                    if (needed > spanned) {
                        const float share = (needed - spanned) / static_cast<float>(auto_count);
                        for (U32 c = start; c < start + span; ++c) {
                            if (c >= template_.column_count || template_.columns[c].mode == kGridTrackAuto) {
                                column_sizes[c] += share;
                            }
                        }
                    }
                }
            }
            for (U32 span = 2U; span <= max_row_span; ++span) {
                for (U32 i = 0U; i < count; ++i) {
                    const GridItem<Provider, Dim>& item = grid_items_[i];
                    const U32 row_span = item.row_span == 0U ? 1U : item.row_span;
                    if (row_span != span) { continue; }
                    const U32 start = placement[i] & 0xFFFFU;
                    U32 auto_count = 0U;
                    for (U32 r = start; r < start + span; ++r) {
                        if (r >= template_.row_count || template_.rows[r].mode == kGridTrackAuto) {
                            ++auto_count;
                        }
                    }
                    if (auto_count == 0U) { continue; }
                    const float spanned = trackSpan(row_sizes, start, span, template_.gap_row);
                    const float needed = item_outer(false, i);
                    if (needed > spanned) {
                        const float share = (needed - spanned) / static_cast<float>(auto_count);
                        for (U32 r = start; r < start + span; ++r) {
                            if (r >= template_.row_count || template_.rows[r].mode == kGridTrackAuto) {
                                row_sizes[r] += share;
                            }
                        }
                    }
                }
            }

            // Pass 3d: Fr tracks split the leftover after Px + Auto + gaps (no shrink).
            distributeFrTracks(template_.columns, template_.column_count, column_sizes, used_columns,
                               template_.gap_column, rect_.width);
            distributeFrTracks(template_.rows, template_.row_count, row_sizes, used_rows,
                               template_.gap_row, rect_.height);

            // Pass 3e: minmax() clamp on explicit tracks (after Fr; implicit tracks are never clamped).
            for (U32 c = 0U; c < template_.column_count; ++c) {
                column_sizes[c] = clampBoxExtent(column_sizes[c], template_.columns[c].size_min, template_.columns[c].size_max);
            }
            for (U32 r = 0U; r < template_.row_count; ++r) {
                row_sizes[r] = clampBoxExtent(row_sizes[r], template_.rows[r].size_min, template_.rows[r].size_max);
            }

            // Pass 4: place each child in its cell, align with box model + margins, write core components.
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

                const float mar_l = margin_start(true, i);
                const float mar_r = margin_end(true, i);
                float width;
                float pos_x;
                if (justify == kAlignStretch) {
                    const float avail_w = cell_w - (mar_l + mar_r);
                    width = clamp_bb(true, i, avail_w > 0.F ? avail_w : 0.F);
                    pos_x = cell_x + mar_l;
                } else {
                    width = item_bb(true, i);
                    const float outer_w = width + mar_l + mar_r;
                    pos_x = cell_x + mar_l +
                            (justify == kAlignCenter ? (cell_w - outer_w) * 0.5F
                             : justify == kAlignEnd  ? (cell_w - outer_w) : 0.F);
                }

                const float mar_t = margin_start(false, i);
                const float mar_b = margin_end(false, i);
                float height;
                float pos_y;
                if (align == kAlignStretch) {
                    const float avail_h = cell_h - (mar_t + mar_b);
                    height = clamp_bb(false, i, avail_h > 0.F ? avail_h : 0.F);
                    pos_y = cell_y + mar_t;
                } else {
                    height = item_bb(false, i);
                    const float outer_h = height + mar_t + mar_b;
                    pos_y = cell_y + mar_t +
                            (align == kAlignCenter ? (cell_h - outer_h) * 0.5F
                             : align == kAlignEnd  ? (cell_h - outer_h) : 0.F);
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

            if (out_resolved_ != nullptr) {
                *out_resolved_ = {.column_count = used_columns, .row_count = used_rows};
            }
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    static void occupy(U32* occupancy_, U32 col_stride_, U32 column_, U32 row_, U32 column_span_, U32 row_span_) noexcept
    {
        for (U32 r = row_; r < row_ + row_span_; ++r) {
            for (U32 c = column_; c < column_ + column_span_; ++c) {
                occupancy_[static_cast<U64>(r) * col_stride_ + c] = 1U;
            }
        }
    }

    static bool isFree(const U32* occupancy_, U32 col_stride_, U32 column_, U32 row_, U32 column_span_, U32 row_span_) noexcept
    {
        for (U32 r = row_; r < row_ + row_span_; ++r) {
            for (U32 c = column_; c < column_ + column_span_; ++c) {
                if (occupancy_[static_cast<U64>(r) * col_stride_ + c] != 0U) {
                    return false;
                }
            }
        }
        return true;
    }

    static void distributeFrTracks(const GridTrack* explicit_tracks_, U32 explicit_count_,
                                   float* sizes_, U32 used_count_, float gap_, float available_) noexcept
    {
        if (used_count_ == 0U) {
            return;
        }
        float fixed = 0.F;
        float total_fr = 0.F;
        for (U32 t = 0U; t < used_count_; ++t) {
            if (t < explicit_count_ && explicit_tracks_[t].mode == kGridTrackFr) {
                total_fr += explicit_tracks_[t].size;
            } else {
                fixed += sizes_[t];
            }
        }
        float leftover = available_ - fixed - gap_ * static_cast<float>(used_count_ - 1U);
        if (leftover < 0.F || total_fr <= 0.F) {
            leftover = 0.F;
        }
        for (U32 t = 0U; t < explicit_count_ && t < used_count_; ++t) {
            if (explicit_tracks_[t].mode == kGridTrackFr) {
                sizes_[t] = total_fr > 0.F ? leftover * (explicit_tracks_[t].size / total_fr) : 0.F;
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
