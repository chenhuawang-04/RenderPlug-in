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

// TextStyle.white_space
inline constexpr U32 kWhiteSpaceNormal = 0U; // collapse spaces, wrap at width
inline constexpr U32 kWhiteSpaceNoWrap = 1U; // collapse spaces, wrap only at '\n'
inline constexpr U32 kWhiteSpacePre    = 2U; // preserve spaces, wrap only at '\n'

// Caller-resolved font metrics for ONE font at ONE pixel size -- the data seam
// between TextLayoutSystem (pure) and the host's font runtime (Native). The
// host fills it from its shaper/face; a monotone test font is a flat array.
// Shared POD in this umbrella header so both sides see it (GridTrack pattern).
struct FontMetricsView {
    const float* advances;      // per-codepoint advance in px (indexed by codepoint)
    U32          advance_count; // codepoints >= this use fallback_advance
    float        fallback_advance;
    float        ascent;        // px, top -> baseline (0 -> 0.8 x pixel_size)
    float        line_gap;      // px, default line height (0 -> 1.2 x pixel_size)
};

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
