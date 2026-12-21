#pragma once

// Render2D::UI -- HitTestSystem: pointer -> topmost interactable node.
//
// Reads the CORE Render2D::WorldBounds directly (produced by the core BoundsSystem
// from the Transform + LocalBounds that LayoutSystem wrote) -- no UI geometry
// type. Picks the front-most node whose world rect contains the pointer and which
// participates in hit testing (pointer_events != None). "Front-most" is the
// highest paint-order key (ties -> later row), so an inner child painted after its
// container wins over the container (UI_DESIGN.md §4.6: stops an outer background
// from swallowing an inner button's click). The resulting row feeds
// EventRouteSystem.
//
// Batch 1 tests the world AABB (kHitShapeRect); rounded/circle/alpha shapes are
// accepted but tested as their bounding rect for now.

#include "Render2D/UI/Component/Interaction.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct HitTestSystem {
    static constexpr U32 kNoRow = 0xFFFF'FFFFU;

    // Find the front-most interactable node containing (x_, y_).
    //   world_bounds_  -> core WorldBounds per row (world-space AABB)
    //   interactables_ -> participation + shape
    //   order_         -> paint order key (higher = in front)
    // Writes the winning row (or kNoRow if none) into out_target_row_.
    static SystemResult hitTest(
        std::span<const Render2D::WorldBounds<Provider, Dim>> world_bounds_,
        std::span<const Interactable<Provider, Dim>> interactables_,
        std::span<const U32> order_,
        float x_,
        float y_,
        U32& out_target_row_) noexcept
    {
        out_target_row_ = kNoRow;
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            if (!isSystemResultCountRepresentable(world_bounds_.size()) ||
                !isSystemResultCountRepresentable(interactables_.size()) ||
                !isSystemResultCountRepresentable(order_.size())) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (world_bounds_.size() != interactables_.size() || world_bounds_.size() != order_.size()) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto* const bounds = world_bounds_.data();
            const auto* const interactables = interactables_.data();
            const auto* const order = order_.data();
            const auto node_count = static_cast<U32>(world_bounds_.size());

            U32 best_row = kNoRow;
            U32 best_order = 0U;
            for (U32 row = 0U; row < node_count; ++row) {
                if (interactables[row].pointer_events == kPointerEventsNone) {
                    continue;
                }
                if (!containsPoint(bounds[row].bounds, x_, y_)) {
                    continue;
                }
                if (best_row == kNoRow || order[row] >= best_order) {
                    best_row = row;
                    best_order = order[row];
                }
            }

            out_target_row_ = best_row;
            return {.code = SystemStatusCode::Ok, .read_count = node_count, .write_count = best_row == kNoRow ? 0U : 1U};
        }
    }

private:
    static bool containsPoint(const Aabb2& bounds_, float x_, float y_) noexcept
    {
        const Vec2 lo = Render2D::aabb2Min(bounds_);
        const Vec2 hi = Render2D::aabb2Max(bounds_);
        return x_ >= lo.x && x_ < hi.x && y_ >= lo.y && y_ < hi.y;
    }
};

} // namespace Render2D::UI
