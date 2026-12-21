#pragma once

// Render2D::UI -- transition/animation inputs (CSS transition / @keyframes-lite).
//
// Batch-2 scope: a scalar Transition that interpolates one numeric property from
// `from` to `to` over `duration`, with easing. AnimationSystem advances `elapsed`
// by dt and emits the current value; a trivial per-target apply step then writes
// it into the core component (e.g. Sprite alpha, Transform.position). Keeping the
// produced value generic keeps the system pure and unaware of the target type.
//
// Full @keyframes (variable-length, multi-property, multi-stop) needs a Native
// KeyframeStore (handle) and is later work.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// Transition.easing
inline constexpr U32 kEaseLinear    = 0U;
inline constexpr U32 kEaseIn        = 1U; // quadratic ease-in
inline constexpr U32 kEaseOut       = 2U; // quadratic ease-out
inline constexpr U32 kEaseInOut     = 3U; // quadratic ease-in-out

// Transition.flags
inline constexpr U32 kTransitionActive = 1U << 0; // cleared by the system on completion

// What property the produced value should be applied to (the apply step reads
// this; the system itself is target-agnostic). A small batch-2 set.
inline constexpr U32 kAnimTargetOpacity    = 0U;
inline constexpr U32 kAnimTargetTranslateX = 1U;
inline constexpr U32 kAnimTargetTranslateY = 2U;
inline constexpr U32 kAnimTargetScaleX     = 3U;
inline constexpr U32 kAnimTargetScaleY     = 4U;

template<class Provider, class Dim>
struct Transition {
    U32   target;    // kAnimTarget* (consumed by the apply step, not the system)
    float from;
    float to;
    float duration;  // seconds (> 0)
    float elapsed;    // seconds elapsed so far (advanced by AnimationSystem)
    U32   easing;    // kEase*
    U32   flags;     // kTransition* (Active)
};

RENDER2D_UI_REGISTER_COMPONENT(Transition);

} // namespace Render2D::UI
