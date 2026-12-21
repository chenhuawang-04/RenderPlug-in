#pragma once

// Render2D::UI -- Flexbox layout inputs (CSS flexbox).
//
// UI-only inputs the core has no concept of. FlexLayoutSystem reads them and
// writes the children's core Transform + LocalBounds (UI_DESIGN.md §1.3).
//
// Scope: multi-line (wrap) main-axis flow for direction row/column,
// justify-content {start,center,end,space-between}, align-items/-self
// {start,center,end,stretch,baseline}, align-content
// {stretch,start,center,end,space-between}, flex-grow free-space
// distribution, and flex-shrink overflow reduction with the CSS
// freeze-and-redistribute loop. Line breaking is greedy on outer
// (border-box + margin) base sizes. Reverse directions and order are later
// work.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// FlexContainer.direction
inline constexpr U32 kFlexRow    = 0U; // main axis = x
inline constexpr U32 kFlexColumn = 1U; // main axis = y

// FlexContainer.wrap
inline constexpr U32 kFlexNoWrap = 0U; // single line (overflow allowed)
inline constexpr U32 kFlexWrap   = 1U; // greedy line breaking on base main sizes

// FlexContainer.justify (main-axis distribution)
inline constexpr U32 kJustifyStart        = 0U;
inline constexpr U32 kJustifyCenter       = 1U;
inline constexpr U32 kJustifyEnd          = 2U;
inline constexpr U32 kJustifySpaceBetween = 3U;

// align-items / align-self (cross-axis)
inline constexpr U32 kAlignStretch  = 0U;
inline constexpr U32 kAlignStart    = 1U;
inline constexpr U32 kAlignCenter   = 2U;
inline constexpr U32 kAlignEnd      = 3U;
inline constexpr U32 kAlignAuto     = 4U; // align-self only: defer to container's align_items
inline constexpr U32 kAlignBaseline = 5U; // first-baseline (row direction; host-fed baselines)

// FlexContainer.align_content (multi-line cross distribution, wrap only;
// CSS initial = stretch)
inline constexpr U32 kAlignContentStretch      = 0U; // lines share the free cross equally
inline constexpr U32 kAlignContentStart        = 1U;
inline constexpr U32 kAlignContentCenter       = 2U;
inline constexpr U32 kAlignContentEnd          = 3U;
inline constexpr U32 kAlignContentSpaceBetween = 4U;

template<class Provider, class Dim>
struct FlexContainer {
    U32   direction;    // kFlexRow / kFlexColumn
    U32   justify;      // kJustify*
    U32   align_items;  // kAlign* (not kAlignAuto)
    U32   wrap;         // kFlexNoWrap / kFlexWrap
    float gap_main;     // between items on the main axis
    float gap_cross;    // between lines when wrapping
    U32   align_content; // kAlignContent* (decision #33; appended -- old inits default to stretch)
};

template<class Provider, class Dim>
struct FlexItem {
    float grow;       // share of free main-axis space
    float shrink;     // overflow reduction weight (CSS scaled shrink factor: shrink x base)
    float basis;      // main-axis base size; < 0 means "use BoxSize main size"
    U32   align_self; // kAlign* incl. kAlignAuto
    U32   order;      // reserved (visual reordering is later work)
};

RENDER2D_UI_REGISTER_COMPONENT(FlexContainer);
RENDER2D_UI_REGISTER_COMPONENT(FlexItem);

} // namespace Render2D::UI
