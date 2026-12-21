#pragma once

// Render2D::UI -- event value & routing-record types.
//
// These are NOT entity components: UiEvent is a transient input parameter and
// DispatchedEvent is a system OUTPUT record. They never get lowered into core
// components, so (unlike the stored components) they carry no Provider/Dim tag
// -- there is nothing for those tags to flow into. They are plain Strict PODs.

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// Event types as single-bit values so an EventMask can OR several together.
enum class UiEventType : U32 {
    None         = 0U,
    PointerDown  = 1U << 0,
    PointerUp    = 1U << 1,
    PointerMove  = 1U << 2,
    Click        = 1U << 3,
    PointerEnter = 1U << 4,
    PointerLeave = 1U << 5,
    Wheel        = 1U << 6,
    KeyDown      = 1U << 7,
    KeyUp        = 1U << 8,
};

[[nodiscard]] constexpr U32 eventTypeBit(UiEventType type_) noexcept
{
    return static_cast<U32>(type_);
}

// DOM-style propagation phases.
enum class EventPhase : U32 {
    Capture  = 0U, // root -> target's parent
    AtTarget = 1U, // the hit target itself
    Bubble   = 2U, // target's parent -> root  (this is "inner triggers outer")
};

// One event in flight. Carries the hit point and the (single) event type bit.
struct UiEvent {
    U32   type;       // a single UiEventType bit
    float pointer_x;
    float pointer_y;
    U32   key_code;
    U32   modifiers;
    U32   flags;
};

// One ordered routing record produced by EventRouteSystem: "node `listener_row`
// should receive the event in `phase`." A thin host-side driver walks the output
// in order, invokes `handler_set`, and stops early if a handler requests it
// (stopPropagation lives in the driver, not in the stateless system).
struct DispatchedEvent {
    U32 listener_row; // which node receives it (row index into the input spans)
    U32 target_row;   // the original hit target row
    U32 phase;        // EventPhase
    U32 handler_set;  // listener's callback-table handle
    U32 event_type;   // UiEventType bit being delivered
};

} // namespace Render2D::UI
