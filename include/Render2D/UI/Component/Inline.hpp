#pragma once

// Render2D::UI -- inline flow inputs (shared POD, no components).
//
// Inline formatting (CSS "display: inline / inline-block") is deliberately NOT
// a new component family: the atoms of an inline line (text runs, icon quads,
// inline-block subtrees) are described to InlineLayoutSystem as plain InlineBox
// spans -- the same shared-POD discipline as GridTrack (Component/Grid.hpp),
// so the system header can share the type with host-side builders without any
// handle table.
//
// Who produces InlineBox: text runs come from TextLayoutSystem's TextLine
// (width/ascent per line) or from a host font runtime measuring a run; icon
// images from their authored px BoxSize; inline-block subtrees from a host
// two-pass layout (lay the subtree out first, then feed its border box as one
// atomic InlineBox). All of that is host work; this header only defines the
// seam.
//
// First-cut scope (documented like the Flex/Grid batch notes):
//   * atomic boxes only -- a text run does NOT fragment across line breaks
//     (a full inline formatting context with text fragmentation is later
//     work; hosts fragment by calling TextLayoutSystem per line first);
//   * vertical-align: baseline / top / middle / bottom (no px offsets, no
//     sub/super, no text-top/text-bottom);
//   * no inter-atom spacing, no line-gap between stacked lines -- the caller
//     folds margins/leading into the box extents (same philosophy as
//     FlexLayoutSystem's gap being explicit input).

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// InlineBox.vertical_align values.
inline constexpr U32 kVerticalAlignBaseline = 0U; // box ascent sits on the line baseline
inline constexpr U32 kVerticalAlignTop      = 1U; // box top on the line top
inline constexpr U32 kVerticalAlignMiddle   = 2U; // box centred in the line height
inline constexpr U32 kVerticalAlignBottom   = 3U; // box bottom on the line bottom

// One atomic inline-level box (a measured text run, an icon, an inline-block
// subtree's border box). Pure POD, shared between host builders and
// InlineLayoutSystem.
struct InlineBox {
    float width;          // border-box width (px)
    float height;         // border-box height (px)
    float ascent;         // baseline distance below the box top (px); only
                          // meaningful for kVerticalAlignBaseline
    U32   vertical_align; // kVerticalAlign*
};

} // namespace Render2D::UI
