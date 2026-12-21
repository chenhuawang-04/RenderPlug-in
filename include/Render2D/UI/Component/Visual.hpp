#pragma once

// Render2D::UI -- visual / paint components.
//
// Batch 1 ships the values that lower cleanly to a core Sprite: a packed
// background color (+ optional texture), opacity, and a visibility flag.
// border-radius / box-shadow / gradient (which need shader support) are batch 2.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// Background.repeat values.
inline constexpr U32 kBgRepeatNone = 0U;
inline constexpr U32 kBgRepeatX    = 1U;
inline constexpr U32 kBgRepeatY    = 2U;
inline constexpr U32 kBgRepeat     = 3U;

// Background.size_mode values.
inline constexpr U32 kBgSizeAuto    = 0U;
inline constexpr U32 kBgSizeCover   = 1U;
inline constexpr U32 kBgSizeContain = 2U;
inline constexpr U32 kBgSizeStretch = 3U;

template<class Provider, class Dim>
struct Background {
    U32   color_rgba8;
    U32   texture_id;          // 0 = no image
    U32   texture_generation;
    U32   repeat;              // kBgRepeat*
    U32   size_mode;           // kBgSize*
    float pos_x, pos_y;
};

template<class Provider, class Dim>
struct Opacity { float value; }; // 0..1; folded into the lowered sprite's alpha

template<class Provider, class Dim>
struct Visibility { U32 visible; }; // 1 = visible, 0 = hidden (occupies layout, not painted)

RENDER2D_UI_REGISTER_COMPONENT(Background);
RENDER2D_UI_REGISTER_COMPONENT(Opacity);
RENDER2D_UI_REGISTER_COMPONENT(Visibility);

} // namespace Render2D::UI
