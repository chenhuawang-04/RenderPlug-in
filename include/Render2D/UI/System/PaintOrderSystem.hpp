#pragma once

// Render2D::UI -- PaintOrderSystem: stacking order + effective opacity, one
// linear pass over the flattened tree (decision UI_DESIGN.md #27).
//
// WHY THIS SYSTEM EXISTS: alpha blending is order-dependent, so "what draws
// on top" must be decided BEFORE anything reaches the GPU. The core's draw
// sort is a STABLE LSD radix over (layer, material, texture) keys -- equal
// keys keep the dense input order -- so the UI's contract with the core is:
// emit sprites in PAINTER'S ORDER and the core preserves it exactly (with
// bindless-equal keys that is also the maximally batchable order). This
// system computes that order.
//
// PAINT ORDER MODEL (CSS 2.1 Appendix E first cut): a pre-order DFS where each
// node's children are visited sorted by (z_index, row) -- negative z first,
// auto/0 in tree order, positive z last -- and each child's whole subtree is
// emitted before the next sibling (that IS the stacking-context grouping:
// a z-indexed child's descendants can never interleave with its siblings).
// Not modeled (documented): the Appendix E block/float/inline layering bands
// WITHIN one stacking context, position:gated z-index (here z sorts siblings
// regardless of position), and opacity/transform as stacking-context triggers
// (multiply-down opacity needs no context grouping -- see below).
//
// OPACITY = MULTIPLY-DOWN (industry-pragmatic, decision #27): effective
// opacity of a row = product of ancestor opacities (Unity CanvasGroup / UMG
// semantics). This is what real-time UI engines ship; it differs from CSS
// group opacity only when SIBLINGS OVERLAP inside an opacity<1 group (their
// overlaps double-blend). True group opacity needs an offscreen compositing
// pass (browsers' saveLayer) and is a documented follow-up, not a per-frame
// cost this engine accepts by default.
//
// ZERO ALLOCATION: the sibling links, the sorted insertion, and the DFS stack
// all live in one caller-provided scratch span (3n words: first_child[n] +
// next_sibling[n] + stack[n]; the stack holds one deferred sibling cursor per
// tree level, so depth <= n always fits). Sibling lists are built by stable
// insertion in row order -- O(n * max_siblings) worst case (near-linear for
// typical UI trees; a pathologically flat tree is the documented trade).

#include "Render2D/UI/Component/BoxModel.hpp"
#include "Render2D/UI/Component/Visual.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct PaintOrderSystem {
    static constexpr U32 kNoRow = 0xFFFF'FFFFU;

    // Compute the paint order and per-row effective opacity.
    //   parent_rows_              -> flattened hierarchy (depth-sorted: parent before child)
    //   z_indices_                -> per-row CSS z-index (signed; 0 = auto)
    //   opacities_                -> per-row authored opacity (0..1)
    //   out_order_                -> size n: row indices in paint order (back to front)
    //   out_effective_opacities_  -> size n: product of ancestor opacities, clamped 0..1
    //   scratch_                  -> size >= 3n U32 words (see header comment)
    static SystemResult run(
        std::span<const U32> parent_rows_,
        std::span<const ZIndex<Provider, Dim>> z_indices_,
        std::span<const Opacity<Provider, Dim>> opacities_,
        std::span<U32> out_order_,
        std::span<float> out_effective_opacities_,
        std::span<U32> scratch_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = parent_rows_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (z_indices_.size() != n || opacities_.size() != n ||
                out_order_.size() != n || out_effective_opacities_.size() != n ||
                scratch_.size() < 3U * n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const U32* const parents = parent_rows_.data();
            const auto* const zin = z_indices_.data();
            const auto* const op = opacities_.data();
            U32* const order = out_order_.data();
            float* const eff = out_effective_opacities_.data();

            U32* const first_child = scratch_.data();
            U32* const next_sibling = scratch_.data() + n;
            U32* const stack = scratch_.data() + 2U * n;

            // Depth-sorted-ascending precondition (same contract as LayoutSystem).
            for (U32 row = 0U; row < count; ++row) {
                const U32 parent = parents[row];
                if (parent != kNoRow && (parent >= count || parent >= row)) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = row, .write_count = 0U};
                }
            }

            for (U32 row = 0U; row < count; ++row) {
                first_child[row] = kNoRow;
                next_sibling[row] = kNoRow;
            }

            // Build per-parent child lists sorted by (z, row): stable insertion in
            // increasing row order, inserting before the first sibling with z > z_row.
            // Roots (parent == kNoRow) go into a virtual root list headed locally.
            U32 root_head = kNoRow;
            for (U32 row = 0U; row < count; ++row) {
                const I32 z = zin[row].value;
                U32* link = parents[row] == kNoRow ? &root_head : &first_child[parents[row]];
                while (*link != kNoRow && zin[*link].value <= z) {
                    link = &next_sibling[*link];
                }
                next_sibling[row] = *link;
                *link = row;
            }

            // Pre-order DFS with an explicit deferred-sibling stack. 'current' is the
            // next node to visit at the current level; the stack holds the deferred
            // next-sibling cursor of each ancestor level (one entry per level).
            U32 out_pos = 0U;
            U32 depth = 0U;
            U32 current = root_head;
            while (current != kNoRow || depth > 0U) {
                if (current == kNoRow) {
                    --depth;
                    current = stack[depth];
                    continue;
                }
                const U32 row = current;
                order[out_pos] = row;
                ++out_pos;

                const float own = op[row].value < 0.F ? 0.F : (op[row].value > 1.F ? 1.F : op[row].value);
                const U32 parent = parents[row];
                eff[row] = (parent == kNoRow ? 1.F : eff[parent]) * own;

                const U32 sibling = next_sibling[row];
                const U32 child = first_child[row];
                if (child != kNoRow) {
                    stack[depth] = sibling; // may be kNoRow: an exhausted level pops through
                    ++depth;
                    current = child;
                } else {
                    current = sibling;
                }
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = out_pos};
        }
    }
};

} // namespace Render2D::UI
