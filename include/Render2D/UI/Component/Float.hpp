#pragma once

// Render2D::UI -- CSS float, clear, and BFC (Block Formatting Context) inputs.
//
// FloatStyle is a registered Strict-POD component (<Provider, Dim>);
// FloatExclusion and FloatBand are shared non-component PODs (GridTrack pattern)
// connecting FloatLayoutSystem with inline/line-box consumers so line boxes can
// query the shortened horizontal band beside placed floats.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// FloatStyle.float_mode values (CSS 2.1 §9.5.1).
inline constexpr U32 kFloatNone  = 0U;
inline constexpr U32 kFloatLeft  = 1U;
inline constexpr U32 kFloatRight = 2U;

// FloatStyle.clear_mode values (CSS 2.1 §9.5.2).
inline constexpr U32 kClearNone  = 0U;
inline constexpr U32 kClearLeft  = 1U;
inline constexpr U32 kClearRight = 2U;
inline constexpr U32 kClearBoth  = 3U;

// FloatStyle.bfc_flags bits.
inline constexpr U32 kBfcNone = 0U;
inline constexpr U32 kBfcRoot = 1U << 0; // establishes a new BFC (e.g. display:flow-root)

template<class Provider, class Dim>
struct FloatStyle {
    U32 float_mode; // kFloat*
    U32 clear_mode; // kClear*
    U32 bfc_flags;  // kBfc*
};

// One placed float's outer (margin-box) exclusion rectangle in world coords.
// Pure POD, non-component.
struct FloatExclusion {
    float x0, y0, x1, y1; // margin box [x0, x1) x [y0, y1)
    U32   side;           // kFloatLeft or kFloatRight
    U32   source_row;     // child index in the container
};

// Available horizontal strip at a given vertical band [y, y + h) after
// subtracting intersecting left and right floats. Pure POD, non-component.
struct FloatBand {
    float left_x;  // available left edge (world x)
    float right_x; // available right edge (world x)
    float width;   // max(0, right_x - left_x)
};

RENDER2D_UI_REGISTER_COMPONENT(FloatStyle);

} // namespace Render2D::UI
