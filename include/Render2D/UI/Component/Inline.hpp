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

// --- Full Inline Formatting Context (IFC, decision #35) ---------------------
// Shared POD seam between host inline-tree flatteners and IfcLayoutSystem:
// mixes fragmentable UTF-8 text runs, atomic inline boxes (icons / inline-block
// subtrees), and non-replaced inline boxes (<span> with padding/border/margin)
// in one line-breaking pass with the CSS 2.1 §10.8.1 strut line-height model.

// IfcItem.kind values.
inline constexpr U32 kIfcItemText        = 0U; // UTF-8 byte slice, fragments across lines
inline constexpr U32 kIfcItemAtomic      = 1U; // unbreakable inline-level box (icon / inline-block)
inline constexpr U32 kIfcItemInlineStart = 2U; // opens a non-replaced inline box (e.g. <span>)
inline constexpr U32 kIfcItemInlineEnd   = 3U; // closes the innermost open inline box

// IfcFragment.kind values.
inline constexpr U32 kIfcFragText      = 0U; // one line-slice of a text item
inline constexpr U32 kIfcFragAtomic    = 1U; // placed border box of an atomic item
inline constexpr U32 kIfcFragInlineBox = 2U; // one line-fragment of an inline box's border box

// Maximum nested kIfcItemInlineStart depth (fixed stack, zero allocation).
inline constexpr U32 kIfcMaxInlineDepth = 16U;

struct IfcItem {
    U32   kind;           // kIfcItem*
    U32   source_id;      // caller entity/row id forwarded to emitted fragments
    U32   byte_offset;    // kIfcItemText: start byte offset in utf8 buffer
    U32   byte_count;     // kIfcItemText: byte length in utf8 buffer
    U32   style_index;    // kIfcItemText / kIfcItemInlineStart: index into styles_
    U32   font_index;     // kIfcItemText / kIfcItemInlineStart: index into fonts_
    float width;          // kIfcItemAtomic: border-box width (px)
    float height;         // kIfcItemAtomic: border-box height (px)
    float ascent;         // kIfcItemAtomic: baseline below border-box top (px)
    U32   vertical_align; // kVerticalAlign*
    float margin_left;    // kIfcItemAtomic / kIfcItemInlineStart
    float margin_right;   // kIfcItemAtomic / kIfcItemInlineStart (applied on InlineEnd)
    float margin_top;     // kIfcItemAtomic
    float margin_bottom;  // kIfcItemAtomic
    float padding_left;   // kIfcItemInlineStart
    float padding_right;  // kIfcItemInlineStart (applied on InlineEnd)
    float padding_top;    // kIfcItemInlineStart (visual box extent; does not grow line height)
    float padding_bottom; // kIfcItemInlineStart (visual box extent; does not grow line height)
    float border_left;    // kIfcItemInlineStart
    float border_right;   // kIfcItemInlineStart (applied on InlineEnd)
    float border_top;     // kIfcItemInlineStart (visual box extent; does not grow line height)
    float border_bottom;  // kIfcItemInlineStart (visual box extent; does not grow line height)
};

struct IfcContainer {
    float world_x, world_y;
    float width;
    float strut_line_height; // CSS 2.1 §10.8.1 strut height (0 = no strut)
    float strut_ascent;      // strut baseline below strut top (<= 0 -> 0.8 * strut_line_height)
    U32   text_align;        // kTextAlign* (from Typography.hpp)
};

struct IfcFragment {
    U32   kind;        // kIfcFrag*
    U32   item_index;  // index into input items_
    U32   source_id;   // copied from items_[item_index].source_id
    U32   line_index;  // 0-based index in out_lines_
    U32   byte_offset; // kIfcFragText: byte offset in utf8 buffer
    U32   byte_count;  // kIfcFragText: byte length in utf8 buffer
    float x;           // world x of fragment border box
    float y;           // world y of fragment border box
    float width;       // fragment border-box width (px)
    float height;      // fragment border-box height (px)
    float ascent;      // baseline distance below fragment top (px)
};

struct IfcLineBox {
    U32   first_fragment; // start index in out_fragments_
    U32   fragment_count; // fragments belonging to this line
    float x;              // line content start (world x, after text-align)
    float y;              // line box top (world y)
    float width;          // trimmed content width of the line
    float height;         // resolved line height (incl. strut + vertical-align)
    float baseline;       // baseline offset below line box top (px)
};

struct IfcMetrics {
    U32   line_count;
    U32   fragment_count;
    float max_line_width;
    float content_height;
    float first_baseline; // distance from container top to first line's baseline
};

} // namespace Render2D::UI
