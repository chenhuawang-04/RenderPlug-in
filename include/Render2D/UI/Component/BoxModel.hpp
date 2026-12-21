#pragma once

// Render2D::UI -- box-model & block-layout input components.
//
// These are the inputs LayoutSystem turns into a ComputedLayout. Batch 1
// implements vertical block flow with fixed-or-fill width and fixed-or-auto
// height; percent sizing, min/max clamping, flex and grid are later batches.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// BoxSize.*_mode values.
inline constexpr U32 kSizeAuto    = 0U; // width: fill parent content; height: fit children
inline constexpr U32 kSizePx      = 1U; // use the explicit pixel value
inline constexpr U32 kSizePercent = 2U; // percent of parent (deferred; treated as Auto in batch 1)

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
inline constexpr U32 kPositionAbsolute = 2U; // deferred
inline constexpr U32 kPositionFixed    = 3U; // deferred
inline constexpr U32 kPositionSticky   = 4U; // deferred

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

RENDER2D_UI_REGISTER_COMPONENT(BoxSize);
RENDER2D_UI_REGISTER_COMPONENT(Padding);
RENDER2D_UI_REGISTER_COMPONENT(Margin);
RENDER2D_UI_REGISTER_COMPONENT(Border);
RENDER2D_UI_REGISTER_COMPONENT(LayoutMode);
RENDER2D_UI_REGISTER_COMPONENT(ZIndex);

} // namespace Render2D::UI
