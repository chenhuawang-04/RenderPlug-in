#pragma once

// Render2D::UI -- Tag components (ID / CLASS / NAME).
//
// Decision (UI_DESIGN.md §2.2): id/class/name are PLAIN NUMBERS at runtime.
// The editor lets authors write strings ("#main", ".card"), but lowering those
// strings to numeric ids is a SEPARATE compiler project's job. By the time this
// library sees anything, they are already U32 ids. So this library does NO
// string handling: selector matching is just U32 equality, and tests use
// numeric ids directly.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// "no id" sentinel for the numeric tag fields.
inline constexpr U32 kNoTagId = 0U;

// ClassList capacity is FIXED at 8 with no overflow path (decision §2.2):
// count > kMaxClassesPerList is treated as invalid input.
inline constexpr U32 kMaxClassesPerList = 8U;

template<class Provider, class Dim>
struct ElementId {  // #id, unique within a document
    U32 id;         // numeric id already lowered by the compiler (kNoTagId = none)
};

template<class Provider, class Dim>
struct ClassList {  // class="..."
    U32 class_id[kMaxClassesPerList]; // up to 8; no overflow path
    U32 count;                        // count > kMaxClassesPerList => invalid
};

template<class Provider, class Dim>
struct Name {       // name=... (form / query semantics)
    U32 name;       // numeric id (kNoTagId = none)
};

RENDER2D_UI_REGISTER_COMPONENT(ElementId);
RENDER2D_UI_REGISTER_COMPONENT(ClassList);
RENDER2D_UI_REGISTER_COMPONENT(Name);

} // namespace Render2D::UI
