#pragma once

// Render2D::UI -- CSS Grid layout inputs.
//
// Per UI_DESIGN.md §2.4/§8, grid-template-* is variable-length, so the template
// (column/row track lists + gaps) lives in a Native side table
// (Native/GridTemplateStore.hpp, never in this umbrella-visible header) and the
// container component carries only the id+generation handle -- the same
// discipline as TextContent/TextBuffer. GridLayoutSystem reads these inputs and
// writes the children's core Transform + LocalBounds (§1.3, no bridge).
//
// Scope (documented like FlexLayoutSystem's batch notes):
//   * explicit tracks, each Px / Fr / Auto with an optional minmax() clamp
//     (size_min/size_max; applied AFTER Fr distribution, without the spec's
//     redistribute-the-excess pass);
//   * repeat(N, pattern) expanded at intern time by Native/GridTemplateStore
//     (named lines/areas stay upstream -- decision #7);
//   * item placement by 0-based track index + span, or fully automatic
//     (auto-flow row or column; optional dense back-packing via flags);
//   * Auto track = max content of its items: single-span items contribute
//     directly, multi-span items distribute their deficit (content minus the
//     spanned sizes + gaps) equally into the spanned Auto tracks, processed
//     by ascending span (CSS Grid §12.4-12.5 first cut);
//   * implicit tracks for overflowing auto-placed items (sized Auto): rows
//     for row flow, columns for column flow;
//   * per-item box model (padding/border/margin/box-sizing) consumed in the
//     content contribution and in cell alignment (decision #34);
//   * per-axis alignment stretch/start/center/end (container default + per-item
//     override), reusing the kAlign* constants from Flex.hpp.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// GridTrack.mode values (a track is one column or one row).
inline constexpr U32 kGridTrackPx   = 0U; // fixed pixels (GridTrack.size)
inline constexpr U32 kGridTrackFr   = 1U; // fraction of the leftover space (size = weight)
inline constexpr U32 kGridTrackAuto = 2U; // sized to content (size ignored)

// GridItem.*_start sentinel: this axis is auto-placed.
inline constexpr U32 kGridAuto = 0xFFFFFFFFU;

// GridContainer.auto_flow values.
inline constexpr U32 kGridAutoFlowRow    = 0U; // fill each row left-to-right, then wrap
inline constexpr U32 kGridAutoFlowColumn = 1U; // fill each column top-to-bottom, then wrap

// GridContainer.flags bits.
inline constexpr U32 kGridAutoFlowDense = 1U << 0; // back-pack: each auto item rescans from the origin

// One track of a grid template. Pure POD so the component header can share it
// with the Native store AND the layout system without pulling Native into the
// umbrella.
struct GridTrack {
    U32   mode;     // kGridTrack*
    float size;     // px for kGridTrackPx, fr weight for kGridTrackFr, unused for Auto
    float size_min; // minmax() lower bound (px); 0 = unset
    float size_max; // minmax() upper bound (px); 0 = unset
};

// Resolved view of one template, handed to GridLayoutSystem by the caller (who
// resolved the handle through GridTemplateStore). Spans are non-owning.
struct GridTemplateView {
    const GridTrack* columns;    // column_count entries
    U32              column_count;
    const GridTrack* rows;       // row_count entries
    U32              row_count;
    float            gap_column;
    float            gap_row;
};

template<class Provider, class Dim>
struct GridContainer {
    U32 template_id;         // -> GridTemplateStore handle (id+generation)
    U32 template_generation;
    U32 justify_items;       // default item alignment on the x axis: kAlign* (not kAlignAuto)
    U32 align_items;         // default item alignment on the y axis: kAlign* (not kAlignAuto)
    U32 auto_flow;           // kGridAutoFlow*
    U32 flags;
};

template<class Provider, class Dim>
struct GridItem {
    U32 column_start; // 0-based column track index, or kGridAuto
    U32 column_span;  // >= 1 (0 is treated as 1)
    U32 row_start;    // 0-based row track index, or kGridAuto
    U32 row_span;     // >= 1 (0 is treated as 1)
    U32 justify_self; // kAlign* incl. kAlignAuto (defer to container justify_items)
    U32 align_self;   // kAlign* incl. kAlignAuto (defer to container align_items)
};

RENDER2D_UI_REGISTER_COMPONENT(GridContainer);
RENDER2D_UI_REGISTER_COMPONENT(GridItem);

} // namespace Render2D::UI
