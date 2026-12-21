#pragma once

// Render2D::UI -- VideoBindSystem: stamp a video's current frame texture onto the Sprite.
//
// The downstream half of the video pipeline (UI_DESIGN.md §10, batch 3, stage 3) and the
// direct analog of ImageBindSystem: once a VideoMp4 row is kVideoReady and its current
// frame has been decoded, color-converted and uploaded (texture_id/texture_generation
// valid, bumped per presented frame by UiImageUploadRuntime::fillReadyVideo), this system
// writes that texture_id/texture_generation onto the row's core Sprite IN PLACE -- so the
// element samples the current video frame. Because the upload bumps texture_generation
// every frame, the core's existing id+generation invalidation re-samples each tick, with
// no per-frame work in this stage beyond the copy. Rows not yet ready are left untouched.
//
// Pure span-in/span-out POD: no Vulkan, no allocation -- the GPU upload that FILLS the
// texture handle lives behind the gated UiImageUploadRuntime, so this seam (like
// ImageBindSystem) stays in the lean build and is exercisable without a device. It is a
// separate type from ImageBindSystem only because the source component differs (VideoMp4
// vs ImagePng); the logic is identical.

#include "Render2D/UI/Component/Media.hpp"

#include <Render2D/Component/Sprite.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct VideoBindSystem {
    // For each kVideoReady VideoMp4, stamp its texture_id/texture_generation onto the
    // matching core Sprite row. read_count = videos seen; write_count = sprites actually
    // stamped (the ready ones only).
    static SystemResult run(
        std::span<const VideoMp4<Provider, Dim>> videos_,
        std::span<Render2D::Sprite<Provider, Dim>> out_sprites_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = videos_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_sprites_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const auto* const vid = videos_.data();
            auto* const out = out_sprites_.data();

            U32 stamped = 0U;
            for (U32 row = 0U; row < count; ++row) {
                if (vid[row].load_state != kVideoReady) {
                    continue;
                }
                out[row].texture_id = vid[row].texture_id;
                out[row].texture_generation = vid[row].texture_generation;
                ++stamped;
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = stamped};
        }
    }
};

} // namespace Render2D::UI
