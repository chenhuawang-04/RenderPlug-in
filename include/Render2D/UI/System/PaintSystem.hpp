#pragma once

// Render2D::UI -- PaintSystem: compose CSS paint inputs into the CORE Sprite.
//
// This is the clearest face of the no-bridge design: a UI system whose OUTPUT IS
// a core component. It reads the UI-only CSS inputs that the core has no concept
// of (Background = the CSS background shorthand, Opacity, Visibility) and writes
// Render2D::Sprite in place -- folding opacity into the packed alpha and zeroing
// alpha when hidden. The element's fill quad IS its core Sprite; there is no
// UI-side "Background sprite" type to translate.
//
// Batch-1 scope: solid color + optional background texture. border / radius /
// shadow / gradient become SpriteMaterialBinding params in a later batch (1:1
// quad, decision: 1:N via material params, not child entities or a bridge).
//
// color_rgba8 byte order here is 0xRRGGBBAA (alpha = lowest byte), matching how
// the lowered sprite alpha is interpreted downstream.

#include "Render2D/UI/Component/Visual.hpp"

#include <Render2D/Component/Sprite.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct PaintSystem {
    // Compose one Sprite per row from the CSS inputs.
    //   backgrounds_  -> resolved CSS background (color + optional texture)
    //   opacities_    -> resolved opacity (0..1), folded into alpha
    //   visibilities_ -> 0 hides the fill (alpha forced to 0)
    //   out_sprites_  -> core Sprite written in place
    static SystemResult run(
        std::span<const Background<Provider, Dim>> backgrounds_,
        std::span<const Opacity<Provider, Dim>> opacities_,
        std::span<const Visibility<Provider, Dim>> visibilities_,
        std::span<Render2D::Sprite<Provider, Dim>> out_sprites_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = backgrounds_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (opacities_.size() != n || visibilities_.size() != n || out_sprites_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const auto* const bg = backgrounds_.data();
            const auto* const op = opacities_.data();
            const auto* const vis = visibilities_.data();
            auto* const out = out_sprites_.data();

            for (U32 row = 0U; row < count; ++row) {
                const bool visible = vis[row].visible != 0U;
                const U32 color = visible
                    ? applyOpacity(bg[row].color_rgba8, op[row].value)
                    : (bg[row].color_rgba8 & 0xFFFF'FF00U); // alpha -> 0

                out[row] = {
                    .source_id = row,
                    .texture_id = bg[row].texture_id,
                    .texture_generation = bg[row].texture_generation,
                    .texture_region_id = 0U,
                    .texture_region_generation = 0U,
                    .material_id = 0U,
                    .material_generation = 0U,
                    .color_rgba8 = color,
                    .layer = 0U,
                    .flags = 0U,
                };
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    // Multiply the packed alpha (lowest byte) by a clamped 0..1 opacity.
    static U32 applyOpacity(U32 color_rgba8_, float opacity_) noexcept
    {
        const float clamped = opacity_ < 0.F ? 0.F : (opacity_ > 1.F ? 1.F : opacity_);
        const U32 alpha = color_rgba8_ & 0xFFU;
        const auto scaled = static_cast<U32>(static_cast<float>(alpha) * clamped + 0.5F);
        return (color_rgba8_ & 0xFFFF'FF00U) | (scaled & 0xFFU);
    }
};

} // namespace Render2D::UI
