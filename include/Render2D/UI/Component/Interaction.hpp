#pragma once

// Render2D::UI -- interaction & event-listener components.
//
// These let the event systems decide WHO participates in hit testing and WHO
// listens for which event in which phase. The listener masks are what make the
// flattened bubble walk (EventRouteSystem) fire the right ancestors.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// Interactable.pointer_events values.
inline constexpr U32 kPointerEventsNone = 0U; // skipped by hit testing
inline constexpr U32 kPointerEventsAuto = 1U; // participates in hit testing

// Interactable.hit_shape values.
inline constexpr U32 kHitShapeRect        = 0U;
inline constexpr U32 kHitShapeRoundedRect = 1U;
inline constexpr U32 kHitShapeCircle      = 2U;
inline constexpr U32 kHitShapeAlphaMask   = 3U;

// InputState.state_flags bits (pseudo-class state; consumed by StyleResolve in a
// later batch -- the component ships now so the data shape is stable).
inline constexpr U32 kInputStateHovered  = 1U << 0;
inline constexpr U32 kInputStatePressed  = 1U << 1;
inline constexpr U32 kInputStateFocused  = 1U << 2;
inline constexpr U32 kInputStateDisabled = 1U << 3;
inline constexpr U32 kInputStateChecked  = 1U << 4;

// Whether a node takes part in hit testing, and how its area is tested.
template<class Provider, class Dim>
struct Interactable {
    U32 pointer_events; // kPointerEvents*
    U32 hit_shape;      // kHitShape*
    U32 flags;
};

// Which events a node listens for, per propagation phase. The bubble_mask is the
// "inner triggers outer" knob: an ancestor with the event bit set in bubble_mask
// receives the event during the bubble walk.
template<class Provider, class Dim>
struct EventMask {
    U32 bubble_mask;  // UiEventType bits this node listens for while bubbling
    U32 capture_mask; // UiEventType bits this node listens for while capturing
    U32 handler_set;  // handle into the host's callback table (kNoEntity = none)
    U32 flags;
};

// Written by the event system, read by the style system (pseudo-classes).
template<class Provider, class Dim>
struct InputState {
    U32 state_flags;      // kInputState* for this node directly
    U32 hover_path_flags; // set when a descendant is hovered (ancestor :hover)
};

RENDER2D_UI_REGISTER_COMPONENT(Interactable);
RENDER2D_UI_REGISTER_COMPONENT(EventMask);
RENDER2D_UI_REGISTER_COMPONENT(InputState);

} // namespace Render2D::UI
