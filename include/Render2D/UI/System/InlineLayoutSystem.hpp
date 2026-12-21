#pragma once

// Render2D::UI -- InlineLayoutSystem: one call lays out ONE container's inline
// content as atomic boxes (the Flex/Grid pattern: a system per layout mode,
// pure spans, caller storage). Each atom (measured text run, icon, laid-out
// inline-block subtree) arrives as an InlineBox; the system greedily wraps
// atoms into lines against the container content width and writes core
// Render2D::Transform (world placement) + Render2D::LocalBounds (atom box)
// directly, one output row per atom (§1.3, no bridge).
//
// Line model (CSS 2.1 §10.8 first cut):
//   * line height  = max atom height in the line;
//   * line baseline = max ascent among baseline-aligned atoms (0 when none);
//   * vertical-align: baseline -> y = line_top + baseline - ascent;
//     top -> y = line_top; bottom -> y = line_top + line_height - height;
//     middle -> y = line_top + (line_height - height) / 2 (CSS aligns to
//     baseline + x-height/2; centring is the documented approximation, x-height
//     not being part of InlineBox);
//   * no inter-atom spacing and no inter-line gap -- callers fold margins and
//     leading into the atom extents (the Flex gap philosophy).
//
// Wrapping is greedy with NO fragmentation: an atom wider than the container
// gets a line of its own and overflows (same answer as an unbreakable word in
// TextLayoutSystem). Line boundaries are re-scanned per line (nested loop)
// instead of stored, so the system never allocates -- the same trick as
// FlexLayoutSystem's wrap.
//
// Zero-initialised / empty atom span is legal: content height comes back 0.

#include "Render2D/UI/Component/Inline.hpp"

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct InlineLayoutSystem {
    // Content box the inline atoms flow into, in world coordinates.
    struct ContainerRect {
        float world_x, world_y;
        float width;
    };

    static SystemResult run(
        ContainerRect container_,
        std::span<const InlineBox> boxes_,
        std::span<Render2D::Transform<Provider, Dim>> out_transforms_,
        std::span<Render2D::LocalBounds<Provider, Dim>> out_bounds_,
        float& out_content_height_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = boxes_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_transforms_.size() != n || out_bounds_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (container_.width < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const InlineBox* const atoms = boxes_.data();
            auto* const xf = out_transforms_.data();
            auto* const bounds = out_bounds_.data();

            float line_top = container_.world_y;
            U32 line_begin = 0U;
            float x = 0.F; // cursor within the current line, relative to content x
            for (U32 i = 0U; i < count; ++i) {
                const float w = atoms[i].width;
                if (i > line_begin && x + w > container_.width) {
                    line_top += commitLine(container_, atoms, line_begin, i, line_top, xf, bounds);
                    line_begin = i;
                    x = 0.F;
                }
                x += w;
            }
            if (line_begin < count) {
                line_top += commitLine(container_, atoms, line_begin, count, line_top, xf, bounds);
            }

            out_content_height_ = line_top - container_.world_y;
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    // Places atoms [begin, end) on one line whose top is line_top (world y) and
    // returns the line height.
    static float commitLine(
        ContainerRect container_,
        const InlineBox* atoms_,
        U32 begin_, U32 end_,
        float line_top_,
        Render2D::Transform<Provider, Dim>* xf_,
        Render2D::LocalBounds<Provider, Dim>* bounds_) noexcept
    {
        float line_height = 0.F;
        float baseline = 0.F;
        for (U32 j = begin_; j < end_; ++j) {
            if (atoms_[j].height > line_height) {
                line_height = atoms_[j].height;
            }
            if (atoms_[j].vertical_align == kVerticalAlignBaseline &&
                atoms_[j].ascent > baseline) {
                baseline = atoms_[j].ascent;
            }
        }

        float x = container_.world_x;
        for (U32 j = begin_; j < end_; ++j) {
            const InlineBox& atom = atoms_[j];
            float y;
            if (atom.vertical_align == kVerticalAlignBaseline) {
                y = line_top_ + baseline - atom.ascent;
            } else if (atom.vertical_align == kVerticalAlignTop) {
                y = line_top_;
            } else if (atom.vertical_align == kVerticalAlignMiddle) {
                y = line_top_ + (line_height - atom.height) * 0.5F;
            } else { // kVerticalAlignBottom (and any unknown value)
                y = line_top_ + line_height - atom.height;
            }
            xf_[j] = {
                .source_id = j,
                .position_x = x,
                .position_y = y,
                .rotation_radians = 0.F,
                .scale_x = 1.F,
                .scale_y = 1.F,
            };
            bounds_[j] = {.source_id = j, .bounds = makeAabb2(0.F, 0.F, atom.width, atom.height)};
            x += atom.width;
        }
        return line_height;
    }
};

} // namespace Render2D::UI
