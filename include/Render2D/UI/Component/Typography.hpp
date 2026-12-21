#pragma once

// Render2D::UI -- typography input (CSS text properties).
//
// UI-only authoring input. TextSystem composes TextStyle + TextContent (Media.hpp)
// into the CORE Render2D::Text component (UI_DESIGN.md §1.3). The font itself is
// referenced by a numeric font_id resolved upstream, exactly like id/class.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// TextStyle.style (font slant)
inline constexpr U32 kFontStyleNormal  = 0U;
inline constexpr U32 kFontStyleItalic  = 1U;
inline constexpr U32 kFontStyleOblique = 2U;

// TextStyle.align
inline constexpr U32 kTextAlignLeft    = 0U;
inline constexpr U32 kTextAlignCenter  = 1U;
inline constexpr U32 kTextAlignRight   = 2U;
inline constexpr U32 kTextAlignJustify = 3U;

// TextStyle.decoration (bit flags)
inline constexpr U32 kTextDecorationNone        = 0U;
inline constexpr U32 kTextDecorationUnderline   = 1U << 0;
inline constexpr U32 kTextDecorationLineThrough = 1U << 1;
inline constexpr U32 kTextDecorationOverline    = 1U << 2;

template<class Provider, class Dim>
struct TextStyle {
    U32   font_id;          // numeric font id (resolved upstream)
    float pixel_size;
    U32   weight;           // 100..900
    U32   style;            // kFontStyle*
    U32   color_rgba8;
    float line_height;
    float letter_spacing;
    float word_spacing;
    U32   align;            // kTextAlign*
    U32   decoration;       // kTextDecoration* (OR-able)
    U32   transform;        // text-transform (None/Upper/Lower/Capitalize)
    U32   white_space;      // Normal/NoWrap/Pre/...
    U32   overflow;         // Clip/Ellipsis
};

RENDER2D_UI_REGISTER_COMPONENT(TextStyle);

} // namespace Render2D::UI
