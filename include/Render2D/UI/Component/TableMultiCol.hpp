#pragma once

// Render2D::UI -- CSS Table, Multi-Column, and Writing-Mode inputs (decision #38).
//
// Strict-POD registered components: TableContainer, TableCell, MultiColContainer,
// WritingModeStyle. Pure POD non-component helpers: TableResolved, MultiColResolved,
// LogicalRect / PhysicalRect.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// TableContainer.layout_mode values (CSS 2.1 §17.5.2).
inline constexpr U32 kTableLayoutAuto  = 0U; // column widths derived from min/max intrinsic widths
inline constexpr U32 kTableLayoutFixed = 1U; // column widths from explicit specs / equal split

// TableContainer.border_collapse values.
inline constexpr U32 kBorderSeparate = 0U;
inline constexpr U32 kBorderCollapse = 1U;

// TableCell.vertical_align values (reusing semantic names; 0=top, 1=middle, 2=bottom).
inline constexpr U32 kTableAlignTop    = 0U;
inline constexpr U32 kTableAlignMiddle = 1U;
inline constexpr U32 kTableAlignBottom = 2U;

template<class Provider, class Dim>
struct TableContainer {
    U32   column_count;    // > 0
    U32   row_count;       // > 0
    U32   layout_mode;     // kTableLayout*
    U32   border_collapse; // kBorderSeparate / kBorderCollapse
    float border_spacing_h; // horizontal spacing (ignored when kBorderCollapse)
    float border_spacing_v; // vertical spacing (ignored when kBorderCollapse)
};

template<class Provider, class Dim>
struct TableCell {
    U32   row;            // 0-based row index
    U32   column;         // 0-based column index
    U32   row_span;       // >= 1 (0 treated as 1)
    U32   col_span;       // >= 1 (0 treated as 1)
    float min_content_w;  // measured min-content width (px)
    float max_content_w;  // measured max-content width (px)
    float content_h;      // measured content height (px)
    U32   vertical_align; // kTableAlign*
};

// Resolved table dimensions returned alongside core Transform/LocalBounds.
struct TableResolved {
    float table_width;
    float table_height;
};

// --- Multi-Column Layout (CSS Multi-column Layout Level 1) ------------------
// MultiColContainer: if column_count > 0 and column_width > 0, count = min(column_count, floor((W+gap)/(col_w+gap))).
// If only column_count > 0 -> fixed column_count. If only column_width > 0 -> floor((W+gap)/(col_w+gap)) >= 1.
template<class Provider, class Dim>
struct MultiColContainer {
    U32   column_count; // 0 = auto
    float column_width; // 0 = auto
    float column_gap;   // gap between columns (px)
    float max_height;   // 0 = auto (balance items across columns); >0 = fill column height before breaking
    U32   flags;        // reserved (0)
};

struct MultiColResolved {
    U32   used_column_count;
    float used_column_width;
    float content_height;
};

// --- Writing-Mode & Direction (CSS Writing Modes Level 4) -------------------
// WritingModeStyle.writing_mode values.
inline constexpr U32 kWritingHorizontalTb = 0U; // inline L->R (or R->L), block T->B
inline constexpr U32 kWritingVerticalRl   = 1U; // inline T->B (or B->T), block R->L
inline constexpr U32 kWritingVerticalLr   = 2U; // inline T->B (or B->T), block L->R

// WritingModeStyle.direction values.
inline constexpr U32 kDirectionLtr = 0U;
inline constexpr U32 kDirectionRtl = 1U;

template<class Provider, class Dim>
struct WritingModeStyle {
    U32 writing_mode; // kWriting*
    U32 direction;    // kDirection*
};

// Logical coordinates (inline/block) before mapping into physical (x/y) space.
struct LogicalRect {
    float inline_start;
    float block_start;
    float inline_size;
    float block_size;
};

RENDER2D_UI_REGISTER_COMPONENT(TableContainer);
RENDER2D_UI_REGISTER_COMPONENT(TableCell);
RENDER2D_UI_REGISTER_COMPONENT(MultiColContainer);
RENDER2D_UI_REGISTER_COMPONENT(WritingModeStyle);

} // namespace Render2D::UI
