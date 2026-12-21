#pragma once

// Render2D::UI -- box-model & block-layout input components.
//
// These are the inputs LayoutSystem turns into a ComputedLayout. The block
// system implements vertical flow with fill/fixed/percent width, auto/fixed/
// percent height, and CSS min/max clamping; flex and grid have their own
// systems built on the same box inputs.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// BoxSize.*_mode values.
inline constexpr U32 kSizeAuto       = 0U; // width: fill parent content; height: fit children
inline constexpr U32 kSizePx         = 1U; // use the explicit pixel value
inline constexpr U32 kSizePercent    = 2U; // width/height hold a 0..1 fraction of the parent's content box
inline constexpr U32 kSizeMinContent = 3U; // width: largest unbreakable piece (decision #31)
inline constexpr U32 kSizeMaxContent = 4U; // width: the content's preferred (no-wrap) size

// Intrinsic (content-box) widths a host measured for one row -- e.g. from
// TextLayoutSystem's TextMetrics (min_content_width, and max_line_width of a
// no-wrap measuring pass) or InlineLayoutSystem. Shared POD, NOT a component
// (the GridTrack pattern): handed to LayoutSystem as a span parallel to the
// rows. A negative min_w means "no host measurement for this row -- derive it
// from the in-flow children".
struct IntrinsicSize {
    float min_w;
    float max_w;
};

// Applies CSS min/max clamping to a resolved extent. A min/max of 0 (or
// negative) means "unset". When both are set and min > max, max wins
// (CSS 2.2 section 10.4/10.7).
inline constexpr float clampBoxExtent(float value_, float min_, float max_) noexcept
{
    float v = value_;
    if (min_ > 0.F && v < min_) { v = min_; }
    if (max_ > 0.F && v > max_) { v = max_; }
    return v;
}

// LayoutMode.display values.
inline constexpr U32 kDisplayBlock       = 0U;
inline constexpr U32 kDisplayInline      = 1U;
inline constexpr U32 kDisplayInlineBlock = 2U;
inline constexpr U32 kDisplayFlex        = 3U; // deferred
inline constexpr U32 kDisplayGrid        = 4U; // deferred
inline constexpr U32 kDisplayNone        = 5U; // not laid out, not painted

// LayoutMode.position values.
inline constexpr U32 kPositionStatic   = 0U;
inline constexpr U32 kPositionRelative = 1U;
inline constexpr U32 kPositionAbsolute = 2U; // out of flow; containing block = parent's padding box
inline constexpr U32 kPositionFixed    = 3U; // out of flow; containing block = the viewport
inline constexpr U32 kPositionSticky   = 4U; // deferred (needs scroll state)

// LayoutMode.box_sizing values.
inline constexpr U32 kBoxSizingContentBox = 0U;
inline constexpr U32 kBoxSizingBorderBox  = 1U;

// LayoutMode.overflow_* values.
inline constexpr U32 kOverflowVisible = 0U;
inline constexpr U32 kOverflowHidden  = 1U;
inline constexpr U32 kOverflowScroll  = 2U; // deferred
inline constexpr U32 kOverflowClip    = 3U;

template<class Provider, class Dim>
struct BoxSize {
    float width;  float height;
    float min_w;  float min_h;
    float max_w;  float max_h;
    U32   width_mode;   // kSize*
    U32   height_mode;  // kSize*
};

template<class Provider, class Dim>
struct Padding { float top, right, bottom, left; };

template<class Provider, class Dim>
struct Margin { float top, right, bottom, left; }; // may be negative

template<class Provider, class Dim>
struct Border {
    float width_top, width_right, width_bottom, width_left;
    U32   color_rgba8;
    U32   style; // kBorderStyle*
    // Dash on-length (dashed) / dot centre spacing (dotted), px.
    // 0 = style default (3x width dashes / 2x width spacing). Solid ignores it.
    float dash_len;
};

inline constexpr U32 kBorderStyleNone   = 0U;
inline constexpr U32 kBorderStyleSolid  = 1U;
inline constexpr U32 kBorderStyleDashed = 2U;
inline constexpr U32 kBorderStyleDotted = 3U;

template<class Provider, class Dim>
struct LayoutMode {
    U32 display;     // kDisplay*
    U32 position;    // kPosition*
    U32 box_sizing;  // kBoxSizing*
    U32 overflow_x;  // kOverflow*
    U32 overflow_y;  // kOverflow*
};

template<class Provider, class Dim>
struct ZIndex { I32 value; }; // lowered to core RenderLayer / sort_key

// Offset.edge_flags values: which edges are set. An edge not flagged is
// "auto" (ignored) -- the box keeps its static position on that axis side.
inline constexpr U32 kEdgeTop    = 1U << 0;
inline constexpr U32 kEdgeRight  = 1U << 1;
inline constexpr U32 kEdgeBottom = 1U << 2;
inline constexpr U32 kEdgeLeft   = 1U << 3;

// CSS top/right/bottom/left. Consumed by position:relative (visual shift from
// the static position), :absolute (against the parent's padding box) and
// :fixed (against the viewport); ignored for static. When BOTH left and right
// are set on an out-of-flow box with auto width, the width stretches to fill
// between them (same for top/bottom + auto height is future work).
template<class Provider, class Dim>
struct Offset {
    float top, right, bottom, left;
    U32   edge_flags; // kEdge* bitmask
};

RENDER2D_UI_REGISTER_COMPONENT(BoxSize);
RENDER2D_UI_REGISTER_COMPONENT(Padding);
RENDER2D_UI_REGISTER_COMPONENT(Margin);
RENDER2D_UI_REGISTER_COMPONENT(Border);
RENDER2D_UI_REGISTER_COMPONENT(LayoutMode);
RENDER2D_UI_REGISTER_COMPONENT(ZIndex);
RENDER2D_UI_REGISTER_COMPONENT(Offset);

} // namespace Render2D::UI
