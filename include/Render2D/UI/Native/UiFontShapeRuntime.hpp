#pragma once

// Render2D::UI -- UiFontShapeRuntime: gated FreeType + HarfBuzz + SheenBidi
// bridge reusing the Render2D core's `FontShapeRuntime` and
// `BidiItemizeRuntime` directly (UI_DESIGN.md decision #40).
//
// Isolation discipline (same as UiImageUploadRuntime / UiSdfRenderRuntime):
//   * NEVER included from the public umbrella `Render2D/UI/UI.hpp`.
//   * Exposed only behind the internal `render2d_ui_font_support` target
//     (gated on RENDER2D_UI_BUILD_FONT_RUNTIME, linking the core's
//     `render2d_font_runtime_support`).
//   * The lean `render2d_ui` target stays header-only and dependency-free.
//
// What it connects:
//   * Loads TTF/OTF faces via core `Render2D::FontShapeRuntime` (FreeType +
//     HarfBuzz) and populates UI `FontMetricsView` (per-codepoint advance table,
//     ascent, line_gap) for `TextLayoutSystem` / `IfcLayoutSystem`.
//   * Shapes UTF-8 text through core `Utf8DecodeSystem` -> `BidiItemizeRuntime`
//     (SheenBidi) -> `FontShapeRuntime` (HarfBuzz), converting core
//     `Render2D::ShapedGlyph` (codepoint-index clusters) into UI
//     `Render2D::UI::ShapedGlyph` (UTF-8 byte-offset clusters + font_id) ready
//     for `AdvancedTextLayoutSystem::layoutShaped`.
//   * Supports multi-font fallback chains: partitions a UTF-8 string across
//     caller-provided `FontFaceDescriptor` / `FontMatchSystem` before invoking
//     the core shaper per uniform-font segment, preserving byte clusters and
//     resolved `font_id` per glyph.

#include "Render2D/UI/Component/Typography.hpp"
#include "Render2D/UI/System/TextShapingLayoutSystem.hpp"

#include <Render2D/Component/Text.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Font/BidiItemizeRuntime.hpp>
#include <Render2D/Font/FontShapeRuntime.hpp>
#include <Render2D/Memory/RenderVector.hpp>
#include <Render2D/Meta/Domain.hpp>
#include <Render2D/System/TextShapingSystem.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
class UiFontShapeRuntime {
public:
    UiFontShapeRuntime() = default;
    ~UiFontShapeRuntime() = default;

    UiFontShapeRuntime(const UiFontShapeRuntime&) = delete;
    UiFontShapeRuntime& operator=(const UiFontShapeRuntime&) = delete;
    UiFontShapeRuntime(UiFontShapeRuntime&&) = delete;
    UiFontShapeRuntime& operator=(UiFontShapeRuntime&&) = delete;

    SystemResult initialize()
    {
        return core_shaper.initialize();
    }

    void shutdown()
    {
        core_shaper.shutdown();
    }

    // Load a TTF/OTF face from caller-owned memory (bytes must outlive the font)
    // directly into the core Render2D::FontShapeRuntime.
    SystemResult loadFontFromMemory(
        U32 font_id_,
        std::span<const U8> font_bytes_,
        float pixel_size_,
        Render2D::FontRef<Provider, Dim>& out_ref_,
        Render2D::FontMetrics<Provider, Dim>& out_metrics_)
    {
        return core_shaper.loadFontFromMemory(font_id_, font_bytes_, pixel_size_, out_ref_, out_metrics_);
    }

    [[nodiscard]] U32 fontCount() const noexcept
    {
        return core_shaper.fontCount();
    }

    // Direct access to the underlying core FreeType+HarfBuzz runtime (e.g. for
    // rasterizeGlyph / GlyphAtlasRuntime integration).
    [[nodiscard]] Render2D::FontShapeRuntime<Provider, Dim>& coreShaper() noexcept
    {
        return core_shaper;
    }

    // Populate a caller-owned ASCII/BMP advance table and build a UI
    // FontMetricsView backed by real FreeType/HarfBuzz glyph advances.
    SystemResult buildFontMetricsView(
        U32 font_id_,
        const Render2D::FontMetrics<Provider, Dim>& core_metrics_,
        std::span<float> out_advances_,
        U32 fallback_codepoint_,
        FontMetricsView& out_view_)
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            if (!isSystemResultCountRepresentable(out_advances_.size())) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(out_advances_.size());
            for (U32 cp = 0U; cp < count; ++cp) {
                float adv = 0.F;
                const auto r = measureSingleCodepointAdvance(font_id_, cp, adv);
                if (r.code != SystemStatusCode::Ok) {
                    return r;
                }
                out_advances_[cp] = adv;
            }
            float fallback_adv = 0.F;
            const auto rf = measureSingleCodepointAdvance(font_id_, fallback_codepoint_, fallback_adv);
            if (rf.code != SystemStatusCode::Ok) {
                return rf;
            }
            out_view_ = {
                .advances = count > 0U ? out_advances_.data() : nullptr,
                .advance_count = count,
                .fallback_advance = fallback_adv,
                .ascent = core_metrics_.ascent,
                .line_gap = core_metrics_.line_height,
            };
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

    // Shape a single-font UTF-8 string through core Utf8DecodeSystem ->
    // BidiItemizeRuntime (SheenBidi) -> FontShapeRuntime (HarfBuzz) and emit UI
    // ShapedGlyph entries with UTF-8 byte-offset clusters ready for
    // AdvancedTextLayoutSystem::layoutShaped.
    SystemResult shapeUtf8(
        U32 font_id_,
        std::span<const char> utf8_,
        U32 base_direction_, // Render2D::kTextDirectionLtr or kTextDirectionRtl
        std::span<Render2D::UI::ShapedGlyph> out_glyphs_)
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            if (!isSystemResultCountRepresentable(utf8_.size()) ||
                !isSystemResultCountRepresentable(out_glyphs_.size())) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (utf8_.empty()) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }
            if (utf8_.data() == nullptr) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            U32 written = 0U;
            const SystemResult r = shapeSegment(font_id_, utf8_, 0U, base_direction_, out_glyphs_, written);
            if (r.code != SystemStatusCode::Ok) {
                return r;
            }
            return {.code = SystemStatusCode::Ok,
                    .read_count = static_cast<U32>(utf8_.size()),
                    .write_count = written};
        }
    }

    // Shape a UTF-8 string across a CSS font-family fallback chain using
    // FontMatchSystem to pick the face per codepoint, partitioning into maximal
    // uniform-font segments and invoking the core HarfBuzz shaper on each.
    SystemResult shapeUtf8WithFallback(
        std::span<const U32> family_chain_,
        U32 desired_weight_,
        U32 desired_style_,
        std::span<const FontFaceDescriptor> catalog_,
        U32 fallback_font_id_,
        std::span<const char> utf8_,
        U32 base_direction_,
        std::span<Render2D::UI::ShapedGlyph> out_glyphs_)
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            if (!isSystemResultCountRepresentable(utf8_.size()) ||
                !isSystemResultCountRepresentable(out_glyphs_.size())) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (utf8_.empty()) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }
            if (utf8_.data() == nullptr) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto byte_count = static_cast<U32>(utf8_.size());
            const char* const text = utf8_.data();
            U32 written = 0U;
            U32 pos = 0U;
            while (pos < byte_count) {
                U32 scan = pos;
                const U32 first_cp = decodeUtf8(text, byte_count, scan);
                const U32 seg_font = resolveFontId(
                    family_chain_, desired_weight_, desired_style_, first_cp, catalog_, fallback_font_id_);
                U32 seg_end = scan;
                while (seg_end < byte_count) {
                    U32 next_scan = seg_end;
                    const U32 cp = decodeUtf8(text, byte_count, next_scan);
                    const U32 f = resolveFontId(
                        family_chain_, desired_weight_, desired_style_, cp, catalog_, fallback_font_id_);
                    if (f != seg_font) {
                        break;
                    }
                    seg_end = next_scan;
                }
                const auto seg_span = std::span<const char>(text + pos, seg_end - pos);
                const SystemResult r = shapeSegment(seg_font, seg_span, pos, base_direction_, out_glyphs_, written);
                if (r.code != SystemStatusCode::Ok) {
                    return r;
                }
                pos = seg_end;
            }
            return {.code = SystemStatusCode::Ok, .read_count = byte_count, .write_count = written};
        }
    }

private:
    Render2D::FontShapeRuntime<Provider, Dim> core_shaper{};
    Render2D::BidiItemizeRuntime<Provider, Dim> core_bidi{};
    Render2D::McVector<Render2D::Codepoint<Provider, Dim>> cp_scratch{};
    Render2D::McVector<Render2D::ShapingRun<Provider, Dim>> run_scratch{};
    Render2D::McVector<Render2D::ShapedGlyph<Provider, Dim>> core_glyph_scratch{};

    static U32 resolveFontId(
        std::span<const U32> family_chain_,
        U32 desired_weight_,
        U32 desired_style_,
        U32 cp_,
        std::span<const FontFaceDescriptor> catalog_,
        U32 fallback_font_id_) noexcept
    {
        U32 matched = 0U;
        const auto r = FontMatchSystem<Provider, Dim>::matchFallbackChain(
            family_chain_, desired_weight_, desired_style_, cp_, catalog_, matched);
        if (r.code == SystemStatusCode::Ok && r.write_count == 1U) {
            return matched;
        }
        return fallback_font_id_;
    }

    SystemResult measureSingleCodepointAdvance(U32 font_id_, U32 codepoint_, float& out_advance_)
    {
        out_advance_ = 0.F;
        const Render2D::Codepoint<Provider, Dim> cp{
            .text_index = 0U, .codepoint = codepoint_, .byte_offset = 0U, .flags = 0U};
        const Render2D::ShapingRun<Provider, Dim> run{
            .text_index = 0U,
            .codepoint_first = 0U,
            .codepoint_count = 1U,
            .font_id = font_id_,
            .script = 0U,
            .direction = Render2D::kTextDirectionLtr,
            .bidi_level = 0U,
            .flags = 0U,
        };
        Render2D::ShapedGlyph<Provider, Dim> glyph{};
        const SystemResult r = core_shaper.shape(
            std::span<const Render2D::ShapingRun<Provider, Dim>>(&run, 1U),
            std::span<const Render2D::Codepoint<Provider, Dim>>(&cp, 1U),
            std::span<Render2D::ShapedGlyph<Provider, Dim>>(&glyph, 1U));
        if (r.code != SystemStatusCode::Ok) {
            return r;
        }
        out_advance_ = r.write_count > 0U ? glyph.x_advance : 0.F;
        return {.code = SystemStatusCode::Ok, .read_count = 1U, .write_count = 1U};
    }

    SystemResult shapeSegment(
        U32 font_id_,
        std::span<const char> segment_,
        U32 byte_base_,
        U32 base_direction_,
        std::span<Render2D::UI::ShapedGlyph> out_glyphs_,
        U32& io_written_)
    {
        const auto seg_bytes = static_cast<U32>(segment_.size());
        if (seg_bytes == 0U) {
            return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
        }

        const Render2D::Text<Provider, Dim> core_text{
            .source_id = 0U,
            .font_id = font_id_,
            .utf8_buffer_id = 1U,
            .utf8_offset = 0U,
            .utf8_size = seg_bytes,
            .color_rgba8 = 0xFFFFFFFFU,
            .pixel_size = 16.F,
            .layer = 0U,
            .flags = base_direction_,
        };
        const Render2D::Utf8BufferView buf_view{
            .buffer_id = 1U,
            .bytes = reinterpret_cast<const U8*>(segment_.data()),
            .byte_count = seg_bytes,
        };

        cp_scratch.resize(seg_bytes);
        const SystemResult dr = Render2D::Utf8DecodeSystem<Provider, Dim>::run(
            std::span<const Render2D::Text<Provider, Dim>>(&core_text, 1U),
            std::span<const Render2D::Utf8BufferView>(&buf_view, 1U),
            std::span<Render2D::Codepoint<Provider, Dim>>(cp_scratch.data(), cp_scratch.size()));
        if (dr.code != SystemStatusCode::Ok) {
            return dr;
        }
        const U32 cp_count = dr.write_count;
        if (cp_count == 0U) {
            return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
        }

        // Bidi + script itemization via core SheenBidi runtime.
        run_scratch.resize(cp_count);
        const SystemResult br = core_bidi.itemize(
            std::span<const Render2D::Codepoint<Provider, Dim>>(cp_scratch.data(), cp_count),
            std::span<const Render2D::Text<Provider, Dim>>(&core_text, 1U),
            std::span<Render2D::ShapingRun<Provider, Dim>>(run_scratch.data(), run_scratch.size()));
        if (br.code != SystemStatusCode::Ok) {
            return br;
        }
        const U32 run_count = br.write_count;
        if (run_count == 0U) {
            return {.code = SystemStatusCode::Ok, .read_count = cp_count, .write_count = 0U};
        }

        // Shape via core HarfBuzz runtime (allocate generous scratch for expansions like decomposed glyphs).
        const Usize glyph_cap = static_cast<Usize>(cp_count) * 4UZ + 16UZ;
        core_glyph_scratch.resize(glyph_cap);
        const SystemResult sr = core_shaper.shape(
            std::span<const Render2D::ShapingRun<Provider, Dim>>(run_scratch.data(), run_count),
            std::span<const Render2D::Codepoint<Provider, Dim>>(cp_scratch.data(), cp_count),
            std::span<Render2D::ShapedGlyph<Provider, Dim>>(core_glyph_scratch.data(), core_glyph_scratch.size()));
        if (sr.code != SystemStatusCode::Ok) {
            return sr;
        }

        const U32 glyph_count = sr.write_count;
        if (static_cast<Usize>(io_written_) + glyph_count > out_glyphs_.size()) {
            return {.code = SystemStatusCode::InsufficientCapacity, .read_count = seg_bytes, .write_count = io_written_};
        }

        // Convert core ShapedGlyph (run-relative codepoint cluster) -> UI ShapedGlyph
        // (UTF-8 byte-offset cluster + resolved font_id).
        for (U32 g = 0U; g < glyph_count; ++g) {
            const Render2D::ShapedGlyph<Provider, Dim>& cg = core_glyph_scratch[g];
            const Render2D::ShapingRun<Provider, Dim>& run = run_scratch[cg.run_index];
            const U32 cp_idx = run.codepoint_first + cg.cluster;
            const U32 byte_off = cp_idx < cp_count ? (byte_base_ + cp_scratch[cp_idx].byte_offset) : byte_base_;
            out_glyphs_[io_written_] = {
                .glyph_id = cg.glyph_id,
                .cluster = byte_off,
                .x_advance = cg.x_advance,
                .y_advance = cg.y_advance,
                .x_offset = cg.x_offset,
                .y_offset = cg.y_offset,
                .font_id = font_id_,
                .flags = cg.flags,
            };
            ++io_written_;
        }
        return {.code = SystemStatusCode::Ok, .read_count = seg_bytes, .write_count = glyph_count};
    }

    static U32 decodeUtf8(const char* data_, U32 size_, U32& io_index_) noexcept
    {
        const auto b0 = static_cast<U8>(data_[io_index_]);
        if (b0 < 0x80U) {
            ++io_index_;
            return b0;
        }
        if ((b0 & 0xE0U) == 0xC0U && io_index_ + 1U < size_) {
            const auto b1 = static_cast<U8>(data_[io_index_ + 1U]);
            if ((b1 & 0xC0U) == 0x80U) {
                io_index_ += 2U;
                return (static_cast<U32>(b0 & 0x1FU) << 6U) | static_cast<U32>(b1 & 0x3FU);
            }
        } else if ((b0 & 0xF0U) == 0xE0U && io_index_ + 2U < size_) {
            const auto b1 = static_cast<U8>(data_[io_index_ + 1U]);
            const auto b2 = static_cast<U8>(data_[io_index_ + 2U]);
            if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U) {
                io_index_ += 3U;
                return (static_cast<U32>(b0 & 0x0FU) << 12U) |
                       (static_cast<U32>(b1 & 0x3FU) << 6U) |
                       static_cast<U32>(b2 & 0x3FU);
            }
        } else if ((b0 & 0xF8U) == 0xF0U && io_index_ + 3U < size_) {
            const auto b1 = static_cast<U8>(data_[io_index_ + 1U]);
            const auto b2 = static_cast<U8>(data_[io_index_ + 2U]);
            const auto b3 = static_cast<U8>(data_[io_index_ + 3U]);
            if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U) {
                io_index_ += 4U;
                return (static_cast<U32>(b0 & 0x07U) << 18U) |
                       (static_cast<U32>(b1 & 0x3FU) << 12U) |
                       (static_cast<U32>(b2 & 0x3FU) << 6U) |
                       static_cast<U32>(b3 & 0x3FU);
            }
        }
        ++io_index_;
        return 0xFFFDU;
    }
};

} // namespace Render2D::UI
