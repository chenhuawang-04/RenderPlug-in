#pragma once

// Render2D::UI -- overflow clipping inputs/outputs (decision UI_DESIGN.md #28).
//
// ScrollOffset is the per-frame mutable scroll state of an overflow:scroll (or
// programmatically scrolled overflow:hidden) element: how far its CONTENT is
// shifted, in px, positive = content moved up/left (the CSS scrollTop/scrollLeft
// direction). ScrollShiftSystem clamps it against the scrollable overflow area
// and applies it to the descendants' world transforms.
//
// ClipRect is a SHARED POD OUTPUT (GridTrack pattern, not a component): the
// world-space scissor rectangle ClipRectSystem resolves for every row from the
// ancestors' overflow modes. Paint consumption: rectangular clips map 1:1 to
// VkRect2D scissors (the blend runtime consumes them per draw); hit-testing
// against clips is a documented follow-up.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

template<class Provider, class Dim>
struct ScrollOffset { float x, y; }; // px the content is scrolled (>= 0 after clamping)

RENDER2D_UI_REGISTER_COMPONENT(ScrollOffset);

// World-space clip rectangle (half-open: [x0, x1) x [y0, y1)).
struct ClipRect {
    float x0, y0, x1, y1;
};

// --- Scrollbar, scroll-snap, smooth scrolling & virtualization (decision #39)

// ScrollbarConfig.axis values.
inline constexpr U32 kScrollAxisVertical   = 0U;
inline constexpr U32 kScrollAxisHorizontal = 1U;

// ScrollSnapConfig.strictness values.
inline constexpr U32 kScrollSnapNone      = 0U;
inline constexpr U32 kScrollSnapMandatory = 1U;
inline constexpr U32 kScrollSnapProximity = 2U;

// ScrollSnapAlign values (per child or default).
inline constexpr U32 kScrollSnapAlignNone   = 0U;
inline constexpr U32 kScrollSnapAlignStart  = 1U;
inline constexpr U32 kScrollSnapAlignCenter = 2U;
inline constexpr U32 kScrollSnapAlignEnd    = 3U;

// Scrollbar widget geometry inputs & resolved track/thumb rects.
struct ScrollbarMetrics {
    float track_x, track_y, track_w, track_h;
    float thumb_x, thumb_y, thumb_w, thumb_h;
    U32   visible; // 1 if content overflows viewport, 0 otherwise
};

template<class Provider, class Dim>
struct ScrollbarStyle {
    float thickness;        // track width (vertical) or height (horizontal), px
    float min_thumb_length; // minimum thumb size along scroll axis, px
    U32   axis;             // kScrollAxis*
    U32   auto_hide;        // 1 = hide when content fits viewport
};

template<class Provider, class Dim>
struct SmoothScrollState {
    float target_x;
    float target_y;
    float velocity_x;
    float velocity_y;
    float stiffness; // spring stiffness (e.g. 120.0); <=0 falls back to exponential smoothing
    float damping;   // damping factor; <=0 uses critical damping 2*sqrt(stiffness)
    U32   active;    // 1 while animating toward target, 0 when settled
};

template<class Provider, class Dim>
struct ScrollSnapConfig {
    U32   strictness;          // kScrollSnap*
    float proximity_threshold; // max distance (px) for kScrollSnapProximity
    float padding_start;       // scroll-padding-start (px)
    float padding_end;         // scroll-padding-end (px)
};

// One child snap target in content coordinates (pure POD, non-component).
struct ScrollSnapItem {
    float start; // child edge along scroll axis (px)
    float size;  // child extent along scroll axis (px)
    U32   align; // kScrollSnapAlign*
};

// Virtualized scroll list window result (pure POD, non-component).
struct VirtualWindow {
    U32   first_index;   // inclusive first visible item index (with overscan)
    U32   visible_count; // number of items to materialize [first_index, first_index + visible_count)
    float content_extent; // total scrollable extent (px)
    float first_offset;   // content-space start offset of first_index (px)
};

// --- Incremental layout / dirty invalidation (decision #39) -----------------

// LayoutDirty.flags bits.
inline constexpr U32 kDirtyNone        = 0U;
inline constexpr U32 kDirtySelf        = 1U << 0; // this row's own style/size changed
inline constexpr U32 kDirtySubtree     = 1U << 1; // at least one descendant is dirty
inline constexpr U32 kDirtyRelayout    = 1U << 2; // resolved: row must be re-laid out this frame

template<class Provider, class Dim>
struct LayoutDirty {
    U32 flags;      // kDirty* bitmask
    U32 generation; // incremented when the row is re-laid out
};

// Cached per-row layout inputs for change detection (pure POD, non-component).
struct LayoutCacheEntry {
    float width_avail;
    float height_avail;
    U32   input_hash; // caller-computed hash of row's layout inputs
    U32   valid;      // 1 if cached transform/bounds are valid
};

RENDER2D_UI_REGISTER_COMPONENT(ScrollbarStyle);
RENDER2D_UI_REGISTER_COMPONENT(SmoothScrollState);
RENDER2D_UI_REGISTER_COMPONENT(ScrollSnapConfig);
RENDER2D_UI_REGISTER_COMPONENT(LayoutDirty);

} // namespace Render2D::UI
