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

} // namespace Render2D::UI
