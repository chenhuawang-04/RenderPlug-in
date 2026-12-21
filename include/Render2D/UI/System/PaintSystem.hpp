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
    // Compose sprites in PAINTER'S ORDER (decision #27): out_sprites_[i] is the
    // i-th quad to draw, built from row paint_order_[i]. Pair with
    // PaintOrderSystem: it supplies the order and the EFFECTIVE opacities
    // (ancestor product), this overload folds them into alpha. With all UI
    // sprites sharing one (layer, material, texture) key, the core's stable
    // sort preserves this emission order exactly -- and bindless-equal keys
    // make it one maximal batch.
    //   premultiply_ = true scales the packed RGB by the final alpha, the
    //   representation the UI premultiplied-alpha blend pipeline consumes
    //   (alpha 0 then zeroes RGB, which premultiplied blending requires).
    static SystemResult runOrdered(
        std::span<const Background<Provider, Dim>> backgrounds_,
        std::span<const Opacity<Provider, Dim>> opacities_,
        std::span<const Visibility<Provider, Dim>> visibilities_,
        std::span<const U32> paint_order_,
        bool premultiply_,
        std::span<Render2D::Sprite<Provider, Dim>> out_sprites_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = backgrounds_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (opacities_.size() != n || visibilities_.size() != n ||
                paint_order_.size() != n || out_sprites_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const auto* const bg = backgrounds_.data();
            const auto* const op = opacities_.data();
            const auto* const vis = visibilities_.data();
            const U32* const order = paint_order_.data();
            auto* const out = out_sprites_.data();

            for (U32 i = 0U; i < count; ++i) {
                const U32 row = order[i];
                if (row >= count) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = i, .write_count = i};
                }
                const bool visible = vis[row].visible != 0U;
                U32 color = visible
                    ? applyOpacity(bg[row].color_rgba8, op[row].value)
                    : (bg[row].color_rgba8 & 0xFFFF'FF00U); // alpha -> 0
                if (premultiply_) {
                    color = premultiply(color);
                }

                out[i] = {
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

    // Scale the packed RGB bytes by the alpha byte (premultiplied-alpha form,
    // 0xRRGGBBAA in, same layout out). Round-to-nearest per channel.
    static U32 premultiply(U32 color_rgba8_) noexcept
    {
        const U32 alpha = color_rgba8_ & 0xFFU;
        const auto scale = [alpha](U32 shift_, U32 color_) noexcept {
            const U32 channel = (color_ >> shift_) & 0xFFU;
            return ((channel * alpha + 127U) / 255U) << shift_;
        };
        return scale(24U, color_rgba8_) | scale(16U, color_rgba8_) | scale(8U, color_rgba8_) | alpha;
    }
};

} // namespace Render2D::UI
