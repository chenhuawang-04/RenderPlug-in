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

// TextStyle.overflow (text-overflow)
inline constexpr U32 kTextOverflowClip     = 0U;
inline constexpr U32 kTextOverflowEllipsis = 1U;

// TextLayoutOptions.word_break (CSS Text 3 §5.2)
inline constexpr U32 kWordBreakNormal   = 0U; // UAX #14 default (spaces, hyphens, CJK)
inline constexpr U32 kWordBreakBreakAll = 1U; // break between any non-kinsoku chars
inline constexpr U32 kWordBreakKeepAll  = 2U; // no CJK per-char breaking

// TextLayoutOptions.hyphens (CSS Text 3 §5.4)
inline constexpr U32 kHyphensNone   = 0U; // ignore U+00AD soft hyphens
inline constexpr U32 kHyphensManual = 1U; // allow breaking at U+00AD, adding '-' width

// AdvancedTextLine.flags bits
inline constexpr U32 kTextLineFlagNone       = 0U;
inline constexpr U32 kTextLineFlagHyphenated = 1U << 0; // broke at U+00AD; render trailing '-'
inline constexpr U32 kTextLineFlagEllipsized = 1U << 1; // truncated; render trailing ellipsis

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

// One kerning pair adjustment (left_cp followed by right_cp adds adjust_x px).
// Pure POD, non-component (GridTrack pattern).
struct KerningPair {
    U32   left_cp;
    U32   right_cp;
    float adjust_x;
};

// One shaped glyph from a HarfBuzz-level host shaper (kerning, ligatures,
// multi-font fallback already resolved into cluster-ordered glyph positions).
// Pure POD, non-component.
struct ShapedGlyph {
    U32   glyph_id;
    U32   cluster;   // UTF-8 byte offset of the first codepoint represented by this glyph
    float x_advance; // shaped horizontal advance (px), including kerning & ligature width
    float y_advance;
    float x_offset;
    float y_offset;
    U32   font_id;   // resolved face id (supports per-glyph fallback chains)
    U32   flags;     // caller-defined shaper flags (0 for default)
};

// One font face entry in a caller-owned catalog for CSS Fonts 4 matching and
// codepoint fallback resolution (FontMatchSystem). Pure POD, non-component.
struct FontFaceDescriptor {
    U32 font_id;       // numeric face id returned on match
    U32 family_id;     // numeric family id (resolved upstream, decision #7)
    U32 weight;        // 100..900
    U32 style;         // kFontStyle*
    U32 codepoint_min; // inclusive Unicode range start (0 with max 0 = covers all)
    U32 codepoint_max; // inclusive Unicode range end
};

// Extended text-layout options (decision #36): UAX #14 controls, soft-hyphen
// handling, max-line clamping for ellipsis, and optional kerning table.
struct TextLayoutOptions {
    U32                word_break;     // kWordBreak*
    U32                hyphens;        // kHyphens*
    U32                max_lines;      // 0 = unlimited; >0 clamps lines (triggers ellipsis when set)
    float              ellipsis_width; // px width of ellipsis; <= 0 defaults to 3 x advance('.')
    const KerningPair* kerning_pairs;  // optional kerning table (nullptr when kerning_count == 0)
    U32                kerning_count;
};

// One wrapped line from AdvancedTextLayoutSystem (codepoint or shaped-glyph path).
struct AdvancedTextLine {
    U32   byte_offset;
    U32   byte_count;
    U32   glyph_offset; // shaped path: first glyph index (0 on codepoint path)
    U32   glyph_count;  // shaped path: glyph count on this line (0 on codepoint path)
    float width;        // final line width incl. trailing hyphen / ellipsis if flagged
    float x_offset;     // text-align horizontal offset
    U32   flags;        // kTextLineFlag*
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
