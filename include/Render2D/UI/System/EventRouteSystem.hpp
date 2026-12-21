#pragma once

// Render2D::UI -- EventRouteSystem: flattened DOM-style event propagation.
//
// THE CORE IDEA (UI_DESIGN.md §4)
// A tree engine bubbles events implicitly via the call stack: finishing a
// child's handler returns up to the parent. ECS is flat -- there is no such
// stack. So we make the relationship DATA: each node stores its parent (as a row
// index here, already flattened from Hierarchy by the host/adapter). Bubbling is
// then just walking the parent chain upward -- O(depth), no recursion, no heap
// pointer chasing. Capture is the same chain reversed.
//
// PURITY
// This system is stateless and span-only (like every core system). It does NOT
// execute user handlers and therefore does NOT itself honor stopPropagation:
// instead it PRODUCES the full ordered route (capture entries root->target, the
// at-target entry, then bubble entries target->root), filtered to nodes that
// actually listen for the event in that phase. A thin host-side driver walks the
// produced DispatchedEvent stream in order, invokes each handler_set, and stops
// early if a handler requests it. Keeping the stop decision in the driver is
// what keeps this system side-effect free.

#include "Render2D/UI/Component/Interaction.hpp"
#include "Render2D/UI/Event/Event.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct EventRouteSystem {
    // "no parent" row sentinel (a root's parent_rows_ entry).
    static constexpr U32 kNoRow = 0xFFFF'FFFFU;

    // Max ancestor-chain length. The bubble path lives in a fixed stack buffer of
    // this size, so routing never heap-allocates; a deeper chain is rejected as
    // InvalidInput (mirrors the core's "U32-bounded, reject oversized" style).
    static constexpr U32 kMaxDepth = 64U;

    // Route one event whose hit target is row `target_row_`.
    //
    //   parent_rows_[row]  -> parent row index, or kNoRow for a root.
    //   event_masks_[row]  -> that row's listener masks (bubble/capture).
    // Both spans are row-aligned (column[row] names the same node) -- exactly the
    // shape a host/adapter produces when flattening the Hierarchy.
    //
    // Writes the ordered route into out_dispatched_ and returns Ok with
    // write_count = number of records emitted, read_count = nodes walked (depth).
    static SystemResult route(
        std::span<const U32> parent_rows_,
        std::span<const EventMask<Provider, Dim>> event_masks_,
        U32 target_row_,
        UiEvent event_,
        std::span<DispatchedEvent> out_dispatched_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            if (!isSystemResultCountRepresentable(parent_rows_.size()) ||
                !isSystemResultCountRepresentable(event_masks_.size()) ||
                !isSystemResultCountRepresentable(out_dispatched_.size())) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (parent_rows_.size() != event_masks_.size()) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto node_count = static_cast<U32>(parent_rows_.size());
            if (target_row_ >= node_count) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const U32* const parents = parent_rows_.data();
            const EventMask<Provider, Dim>* const masks = event_masks_.data();
            const U32 type_bit = event_.type;

            // 1) Build the ancestor path: path[0] = target, ... , path[depth-1] = root.
            U32 path[kMaxDepth];
            U32 depth = 0U;
            U32 cursor = target_row_;
            while (cursor != kNoRow) {
                if (depth >= kMaxDepth) {
                    // Chain deeper than the fixed buffer -> reject (no allocation).
                    return {.code = SystemStatusCode::InvalidInput, .read_count = depth, .write_count = 0U};
                }
                path[depth] = cursor;
                ++depth;
                const U32 parent = parents[cursor];
                if (parent != kNoRow && parent >= node_count) {
                    // Out-of-range parent link -> malformed input.
                    return {.code = SystemStatusCode::InvalidInput, .read_count = depth, .write_count = 0U};
                }
                cursor = parent;
            }

            // 2) Emit the ordered route. We bounds-check every write against the
            //    output capacity and bail out with InsufficientCapacity if short.
            U32 write_index = 0U;

            // 2a) Capture phase: root -> target's parent  (path[depth-1] .. path[1]).
            for (U32 i = depth; i-- > 1U;) {
                const U32 row = path[i];
                if ((masks[row].capture_mask & type_bit) != 0U) {
                    if (write_index >= out_dispatched_.size()) {
                        return {
                            .code = SystemStatusCode::InsufficientCapacity,
                            .read_count = depth,
                            .write_count = write_index,
                        };
                    }
                    out_dispatched_[write_index] = makeRecord(row, target_row_, EventPhase::Capture, masks[row], type_bit);
                    ++write_index;
                }
            }

            // 2b) At-target: the hit node fires if it listens in EITHER phase.
            {
                const U32 row = path[0];
                const U32 combined = masks[row].capture_mask | masks[row].bubble_mask;
                if ((combined & type_bit) != 0U) {
                    if (write_index >= out_dispatched_.size()) {
                        return {
                            .code = SystemStatusCode::InsufficientCapacity,
                            .read_count = depth,
                            .write_count = write_index,
                        };
                    }
                    out_dispatched_[write_index] = makeRecord(row, target_row_, EventPhase::AtTarget, masks[row], type_bit);
                    ++write_index;
                }
            }

            // 2c) Bubble phase: target's parent -> root  (path[1] .. path[depth-1]).
            //     This loop is exactly "inner triggers outer".
            for (U32 i = 1U; i < depth; ++i) {
                const U32 row = path[i];
                if ((masks[row].bubble_mask & type_bit) != 0U) {
                    if (write_index >= out_dispatched_.size()) {
                        return {
                            .code = SystemStatusCode::InsufficientCapacity,
                            .read_count = depth,
                            .write_count = write_index,
                        };
                    }
                    out_dispatched_[write_index] = makeRecord(row, target_row_, EventPhase::Bubble, masks[row], type_bit);
                    ++write_index;
                }
            }

            return {.code = SystemStatusCode::Ok, .read_count = depth, .write_count = write_index};
        }
    }

private:
    static DispatchedEvent makeRecord(
        U32 listener_row_,
        U32 target_row_,
        EventPhase phase_,
        const EventMask<Provider, Dim>& mask_,
        U32 type_bit_) noexcept
    {
        return {
            .listener_row = listener_row_,
            .target_row = target_row_,
            .phase = static_cast<U32>(phase_),
            .handler_set = mask_.handler_set,
            .event_type = type_bit_,
        };
    }
};

} // namespace Render2D::UI
