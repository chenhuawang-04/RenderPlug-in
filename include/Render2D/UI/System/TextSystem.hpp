#pragma once

// Render2D::UI -- TextSystem: compose CSS text inputs into the CORE Text.
//
// Like PaintSystem, a UI system whose OUTPUT is a core component. It reads the
// UI-only TextStyle (font/size/color) + TextContent (the UTF-8 buffer handle) and
// writes Render2D::Text in place -- the same handle-based component the core glyph
// pipeline (TextDirty -> GlyphRunBuild -> ... -> GlyphBatch) consumes. The actual
// UTF-8 bytes live in a host/Native buffer; this only forwards the handle.

#include "Render2D/UI/Component/Media.hpp"
#include "Render2D/UI/Component/Typography.hpp"

#include <Render2D/Component/Text.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct TextSystem {
    // Compose one core Text per row from the CSS text inputs.
    //   styles_   -> resolved TextStyle (font, size, color)
    //   contents_ -> TextContent (UTF-8 buffer handle + span)
    //   layers_   -> per-row paint layer (z), e.g. from RenderLayer/ZIndex
    //   out_texts_ -> core Render2D::Text written in place
    static SystemResult run(
        std::span<const TextStyle<Provider, Dim>> styles_,
        std::span<const TextContent<Provider, Dim>> contents_,
        std::span<const U32> layers_,
        std::span<Render2D::Text<Provider, Dim>> out_texts_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = styles_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (contents_.size() != n || layers_.size() != n || out_texts_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const auto* const styles = styles_.data();
            const auto* const contents = contents_.data();
            const U32* const layers = layers_.data();
            auto* const out = out_texts_.data();

            for (U32 row = 0U; row < count; ++row) {
                out[row] = {
                    .source_id = row,
                    .font_id = styles[row].font_id,
                    .utf8_buffer_id = contents[row].utf8_buffer_id,
                    .utf8_offset = contents[row].utf8_offset,
                    .utf8_size = contents[row].utf8_size,
                    .color_rgba8 = styles[row].color_rgba8,
                    .pixel_size = styles[row].pixel_size,
                    .layer = layers[row],
                    .flags = 0U,
                };
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }
};

} // namespace Render2D::UI
