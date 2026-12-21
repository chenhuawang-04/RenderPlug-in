#pragma once

// Render2D::UI -- identity & hierarchy components: the flattening backbone.
//
// The HTML tree is NOT stored as nested objects or heap pointers. It is stored
// as DATA on flat entities: every node carries a `parent` link (plus an
// intrusive sibling/child linked list and a precomputed `depth`). This is what
// lets a stateless system reconstruct any ancestor chain in O(depth) -- see
// EventRouteSystem for how inner->outer event bubbling falls out of the parent
// link alone (UI_DESIGN.md §4).
//
// This library owns NO ECS and NO lifecycle (UI_DESIGN.md §1.2): these links are
// just entity-id references. Keeping them consistent across create/destroy is
// the host ECS's job; the UI library only CONSUMES an already-built hierarchy.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// Sentinel "no entity" / "no link". Mirrors the core's id+generation style.
inline constexpr U32 kNoEntity = 0xFFFF'FFFFU;

// Node.flags bits.
inline constexpr U32 kNodeFlagEnabled     = 1U << 0; // participates at all
inline constexpr U32 kNodeFlagVisibleSelf = 1U << 1; // this node draws (display != none)
inline constexpr U32 kNodeFlagDirtyStyle  = 1U << 2; // needs style re-resolve
inline constexpr U32 kNodeFlagDirtyLayout = 1U << 3; // needs relayout

// Every UI entity carries a Node: its stable identity within the UI world.
template<class Provider, class Dim>
struct Node {
    U32 entity_id;   // stable id within the UI world
    U32 generation;  // slot-reuse detection (core id+generation convention)
    U32 flags;       // kNodeFlag* bits
};

// The flattened tree. Only `parent` is required for bubbling; the sibling/child
// links express children without putting a variable-length set inside the POD,
// and `depth` lets layout run as a single depth-sorted linear pass.
template<class Provider, class Dim>
struct Hierarchy {
    U32 parent;        // parent entity id; kNoEntity for a root
    U32 first_child;   // head child; kNoEntity if none
    U32 last_child;    // tail child (cheap append)
    U32 next_sibling;  // next sibling; kNoEntity if last
    U32 prev_sibling;  // previous sibling; kNoEntity if first
    U32 child_count;   // cached direct-child count
    U32 depth;         // root = 0; precomputed; bounds the bubble path length
    U32 flags;
};

RENDER2D_UI_REGISTER_COMPONENT(Node);
RENDER2D_UI_REGISTER_COMPONENT(Hierarchy);

} // namespace Render2D::UI
