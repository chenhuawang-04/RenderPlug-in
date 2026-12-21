#pragma once

// Render2D::UI -- ImageBindSystem: stamp a decoded image's texture onto the Sprite.
//
// The downstream half of the image pipeline (UI_DESIGN.md §9.1). Once a row's
// ImagePng has been decoded AND its pixels uploaded to a GPU texture
// (load_state == kImageReady, texture_id/generation valid), this system writes
// that texture_id/texture_generation onto the row's core Sprite IN PLACE -- so the
// element samples the uploaded image over whatever CSS background PaintSystem
// wrote. It runs AFTER PaintSystem. Rows whose ImagePng is not ready are left
// untouched: a non-image row simply carries a kImageUnloaded ImagePng and no-ops,
// exactly the dense parallel-column model the rest of the library uses.
//
// Pure span-in/span-out POD: no Vulkan, no allocation. The GPU upload that FILLS
// ImagePng (decoded RGBA8 -> sampled VkImage) lives behind the Vulkan-only
// UiImageUploadRuntime; THIS seam stays in the lean build so the id+generation
// invalidation is exercisable without a device. The gate is load_state, never a
// texture_id sentinel -- image slot 0 is a valid handle.

#include "Render2D/UI/Component/Media.hpp"

#include <Render2D/Component/Sprite.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct ImageBindSystem {
    // For each kImageReady ImagePng, stamp its texture_id/texture_generation onto
    // the matching core Sprite row. read_count = images seen; write_count = sprites
    // actually stamped (the ready ones only).
    static SystemResult run(
        std::span<const ImagePng<Provider, Dim>> images_,
        std::span<Render2D::Sprite<Provider, Dim>> out_sprites_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = images_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_sprites_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const auto* const img = images_.data();
            auto* const out = out_sprites_.data();

            U32 stamped = 0U;
            for (U32 row = 0U; row < count; ++row) {
                if (img[row].load_state != kImageReady) {
                    continue;
                }
                out[row].texture_id = img[row].texture_id;
                out[row].texture_generation = img[row].texture_generation;
                ++stamped;
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = stamped};
        }
    }
};

} // namespace Render2D::UI
