#pragma once

// Render2D::UI -- Transform2D: the authored CSS `transform` (+ `transform-origin`)
// property, a STYLE INPUT (like Background / Opacity), not a duplicate of the core
// Transform/WorldTransform (UI_DESIGN.md §1.3 deleted the `UiTransform` bridge).
//
// WHY THIS EXISTS (and is not just core Transform): the core Render2D::Transform is
// TRS -- position / rotation / scale only -- which cannot express a SHEAR. CSS
// `skew()` is a shear, so a transform carrying skew (or any non-TRS affine) has no
// TRS form. UiTransformSystem composes these authored values into a full affine
// Mat3 and post-multiplies it into the core Render2D::WorldTransform.affine (§2.6,
// §10) -- the skew-capable path -- leaving world PLACEMENT to the core pipeline.
//
// transform-origin is carried here as resolved LOCAL-space pixels (the box's own
// frame, origin at its top-left), not as a separate component (§2.6): the default
// CSS `50% 50%` is the box centre, i.e. origin = (width/2, height/2), which the
// caller resolves from the element box. The system applies it as T(O)..T(-O).
//
// A value-initialised ({}) Transform2D has flags == 0 and is therefore INACTIVE:
// the system skips it (identity), so a zero scale never produces a degenerate
// matrix. An active row is expected to set scale_{x,y} = 1 for "no scaling".

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// Transform2D.flags
inline constexpr U32 kTransform2DActive = 1U << 0; // unset => identity (row skipped)

template<class Provider, class Dim>
struct Transform2D {
    float translate_x;     // CSS translate() X, local px
    float translate_y;     // CSS translate() Y, local px
    float scale_x;         // CSS scale() X (1 = identity; set to 1 when active)
    float scale_y;         // CSS scale() Y (1 = identity; set to 1 when active)
    float rotate_radians;  // CSS rotate()
    float skew_x_radians;  // CSS skewX() -- shears X by Y*tan(angle)
    float skew_y_radians;  // CSS skewY() -- shears Y by X*tan(angle)
    float origin_x;        // transform-origin X, local px (box centre for 50%)
    float origin_y;        // transform-origin Y, local px (box centre for 50%)
    U32   flags;           // kTransform2D* (Active)
};

RENDER2D_UI_REGISTER_COMPONENT(Transform2D);

} // namespace Render2D::UI
