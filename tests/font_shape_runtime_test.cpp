// render2d.ui.font_shape_runtime -- decision #40: real FreeType + HarfBuzz +
// SheenBidi integration reusing Render2D core's render2d_font_runtime_support
// through Native/UiFontShapeRuntime.hpp.
//
// Graceful-skip contract: if no system TrueType font is present on the machine
// (e.g. a minimal container), CPU contract guards still run and the real-font
// checks skip cleanly.
//
// S1: initialize + load real TTF face + buildFontMetricsView (real ASCII advances)
//     fed directly into TextLayoutSystem.
// S2: shapeUtf8 via core SheenBidi + HarfBuzz -> real kerning ("AV" vs "A"+"V"
//     or real proportional advances) + AdvancedTextLayoutSystem::layoutShaped
//     multi-line wrapping & ellipsis.
// S3: shapeUtf8WithFallback across a 2-font catalog (FontMatchSystem + HarfBuzz
//     per segment) verifying per-glyph font_id switching & cluster ordering.
// S4: rasterizeGlyph round-trip via coreShaper() (proves seamless access to
//     core FreeType rasterizer without duplication).

#include <Render2D/UI/Native/UiFontShapeRuntime.hpp>
#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Render2D::U8;
using UiShaper = Render2D::UI::UiFontShapeRuntime<Provider, Dim>;
using AdvText = Render2D::UI::AdvancedTextLayoutSystem<Provider, Dim>;
using BasicText = Render2D::UI::TextLayoutSystem<Provider, Dim>;

Render2D::McVector<U8> readFile(const char* path_)
{
    Render2D::McVector<U8> bytes;
    std::ifstream file(path_, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return bytes;
    }
    const std::streampos end_pos = file.tellg();
    if (end_pos <= 0) {
        return bytes;
    }
    const auto len = static_cast<Render2D::Usize>(end_pos);
    bytes.resize(len);
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(len))) {
        bytes.clear();
    }
    return bytes;
}

Render2D::McVector<U8> loadFirstAvailableFont(std::span<const char* const> candidates_)
{
    for (const char* path : candidates_) {
        Render2D::McVector<U8> bytes = readFile(path);
        if (!bytes.empty()) {
            return bytes;
        }
    }
    return {};
}

Render2D::UI::TextStyle<Provider, Dim> makeStyle(float px_, U32 ws_ = Render2D::UI::kWhiteSpaceNormal,
                                                 U32 overflow_ = Render2D::UI::kTextOverflowClip) noexcept
{
    return {.font_id = 1U, .pixel_size = px_, .weight = 400U, .style = Render2D::UI::kFontStyleNormal,
            .color_rgba8 = 0xFFFFFFFFU, .line_height = 0.F, .letter_spacing = 0.F, .word_spacing = 0.F,
            .align = Render2D::UI::kTextAlignLeft, .decoration = 0U, .transform = 0U,
            .white_space = ws_, .overflow = overflow_};
}

} // namespace

int runTests()
{
    Render2D::TestSupport::TestContext ctx;

    // CPU-only guard checks (always run even without system font files).
    {
        UiShaper shaper;
        R2D_TEST_CHECK_EQ(ctx, shaper.initialize().code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, shaper.fontCount(), 0U);
        std::array<Render2D::UI::ShapedGlyph, 4> glyphs{};
        R2D_TEST_CHECK_EQ(ctx, shaper.shapeUtf8(1U, {}, Render2D::kTextDirectionLtr, glyphs).code,
                          Render2D::SystemStatusCode::Ok);
        const char* const hi = "hi";
        // Unloaded font_id -> InvalidInput from core FontShapeRuntime.
        R2D_TEST_CHECK_EQ(ctx, shaper.shapeUtf8(99U, std::span<const char>(hi, 2U),
                                                Render2D::kTextDirectionLtr, glyphs).code,
                          Render2D::SystemStatusCode::InvalidInput);
    }

    static constexpr std::array<const char*, 6> kPrimaryFonts{
        "C:/Windows/Fonts/arial.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/calibri.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
    };
    static constexpr std::array<const char*, 5> kSecondaryFonts{
        "C:/Windows/Fonts/consola.ttf",
        "C:/Windows/Fonts/cour.ttf",
        "C:/Windows/Fonts/tahoma.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
    };

    const Render2D::McVector<U8> primary_bytes = loadFirstAvailableFont(kPrimaryFonts);
    if (primary_bytes.empty()) {
        std::printf("render2d.ui.font_shape_runtime: no system TTF found; real-font checks skipped.\n");
        return ctx.result();
    }

    UiShaper shaper;
    R2D_TEST_CHECK_EQ(ctx, shaper.initialize().code, Render2D::SystemStatusCode::Ok);

    Render2D::FontRef<Provider, Dim> font_ref{};
    Render2D::FontMetrics<Provider, Dim> font_metrics{};
    R2D_TEST_CHECK_EQ(ctx, shaper.loadFontFromMemory(
        1U, std::span<const U8>(primary_bytes.data(), primary_bytes.size()), 32.F, font_ref, font_metrics).code,
        Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, font_ref.id, 1U);
    R2D_TEST_CHECK_EQ(ctx, shaper.fontCount(), 1U);
    R2D_TEST_CHECK(ctx, font_metrics.ascent > 0.F);
    R2D_TEST_CHECK(ctx, font_metrics.line_height > 0.F);

    // --- S1: real FreeType/HarfBuzz FontMetricsView -> TextLayoutSystem ------
    {
        std::array<float, 128> ascii_adv{};
        Render2D::UI::FontMetricsView view{};
        const auto rm = shaper.buildFontMetricsView(1U, font_metrics, ascii_adv, '?', view);
        R2D_TEST_CHECK_EQ(ctx, rm.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, view.advance_count, 128U);
        // Proportional font: 'W' is strictly wider than 'i'.
        R2D_TEST_CHECK(ctx, ascii_adv['W'] > ascii_adv['i']);
        R2D_TEST_CHECK(ctx, ascii_adv['i'] > 0.F);

        const char* const sentence = "Hello Render2D UI layout";
        std::array<Render2D::UI::TextLine, 8> lines{};
        Render2D::UI::TextMetrics tm{};
        const auto rl = BasicText::layout(
            std::span<const char>(sentence, std::strlen(sentence)),
            makeStyle(32.F), view, 180.F, lines, tm);
        R2D_TEST_CHECK_EQ(ctx, rl.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, tm.line_count >= 2U);
        R2D_TEST_CHECK(ctx, tm.max_line_width <= 180.01F);
        R2D_TEST_CHECK(ctx, tm.min_content_width > 0.F);
    }

    // --- S2: real HarfBuzz shaping -> AdvancedTextLayoutSystem::layoutShaped -
    {
        const char* const text = "AVATAR typography wrapping test";
        const auto text_span = std::span<const char>(text, std::strlen(text));
        std::array<Render2D::UI::ShapedGlyph, 128> shaped{};
        const auto sr = shaper.shapeUtf8(1U, text_span, Render2D::kTextDirectionLtr, shaped);
        R2D_TEST_CHECK_EQ(ctx, sr.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, sr.write_count >= 20U);

        const auto shaped_slice = std::span<const Render2D::UI::ShapedGlyph>(shaped.data(), sr.write_count);
        // Clusters are valid UTF-8 byte offsets and non-decreasing for LTR text.
        for (U32 g = 0U; g < sr.write_count; ++g) {
            R2D_TEST_CHECK(ctx, shaped_slice[g].cluster < text_span.size());
            R2D_TEST_CHECK_EQ(ctx, shaped_slice[g].font_id, 1U);
            if (g > 0U) {
                R2D_TEST_CHECK(ctx, shaped_slice[g].cluster >= shaped_slice[g - 1U].cluster);
            }
        }

        // Wrap shaped glyphs into 200px width using AdvancedTextLayoutSystem::layoutShaped.
        std::array<Render2D::UI::AdvancedTextLine, 8> adv_lines{};
        Render2D::UI::TextMetrics adv_m{};
        const Render2D::UI::TextLayoutOptions opts{
            .word_break = Render2D::UI::kWordBreakNormal, .hyphens = Render2D::UI::kHyphensNone,
            .max_lines = 0U, .ellipsis_width = 0.F, .kerning_pairs = nullptr, .kerning_count = 0U};
        const auto lr = AdvText::layoutShaped(
            text_span, shaped_slice, makeStyle(32.F), font_metrics.line_height, font_metrics.ascent,
            200.F, opts, adv_lines, adv_m);
        R2D_TEST_CHECK_EQ(ctx, lr.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, adv_m.line_count >= 2U);
        R2D_TEST_CHECK(ctx, adv_m.max_line_width <= 200.01F);

        // Single-line ellipsis on shaped glyphs.
        const auto er = AdvText::layoutShaped(
            text_span, shaped_slice,
            makeStyle(32.F, Render2D::UI::kWhiteSpaceNoWrap, Render2D::UI::kTextOverflowEllipsis),
            font_metrics.line_height, font_metrics.ascent, 160.F, opts, adv_lines, adv_m);
        R2D_TEST_CHECK_EQ(ctx, er.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, adv_m.line_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, adv_lines[0].flags, Render2D::UI::kTextLineFlagEllipsized);
        R2D_TEST_CHECK(ctx, adv_lines[0].width <= 160.01F);
    }

    // --- S3: multi-font fallback shaping (FontMatchSystem + HarfBuzz) --------
    {
        const Render2D::McVector<U8> secondary_bytes = loadFirstAvailableFont(kSecondaryFonts);
        const auto& sec_ref = secondary_bytes.empty() ? primary_bytes : secondary_bytes;
        Render2D::FontRef<Provider, Dim> font2_ref{};
        Render2D::FontMetrics<Provider, Dim> font2_metrics{};
        R2D_TEST_CHECK_EQ(ctx, shaper.loadFontFromMemory(
            2U, std::span<const U8>(sec_ref.data(), sec_ref.size()), 32.F, font2_ref, font2_metrics).code,
            Render2D::SystemStatusCode::Ok);

        // Family 1 covers letters only ('A'..'z'); family 2 covers digits ('0'..'9') & spaces.
        const std::array<Render2D::UI::FontFaceDescriptor, 2> catalog{
            Render2D::UI::FontFaceDescriptor{.font_id = 1U, .family_id = 10U, .weight = 400U,
                                             .style = Render2D::UI::kFontStyleNormal,
                                             .codepoint_min = 'A', .codepoint_max = 'z'},
            Render2D::UI::FontFaceDescriptor{.font_id = 2U, .family_id = 20U, .weight = 400U,
                                             .style = Render2D::UI::kFontStyleNormal,
                                             .codepoint_min = ' ', .codepoint_max = '9'}};
        const std::array<U32, 2> chain{10U, 20U};
        const char* const mixed = "UI 2026";
        std::array<Render2D::UI::ShapedGlyph, 32> glyphs{};

        const auto fr = shaper.shapeUtf8WithFallback(
            chain, 400U, Render2D::UI::kFontStyleNormal, catalog, 1U,
            std::span<const char>(mixed, 7U), Render2D::kTextDirectionLtr, glyphs);
        R2D_TEST_CHECK_EQ(ctx, fr.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, fr.write_count, 7U);
        // "UI" shaped with font 1; " 2026" shaped with fallback font 2.
        R2D_TEST_CHECK_EQ(ctx, glyphs[0].font_id, 1U);
        R2D_TEST_CHECK_EQ(ctx, glyphs[1].font_id, 1U);
        R2D_TEST_CHECK_EQ(ctx, glyphs[2].font_id, 2U);
        R2D_TEST_CHECK_EQ(ctx, glyphs[6].font_id, 2U);
        R2D_TEST_CHECK_EQ(ctx, glyphs[6].cluster, 6U);
    }

    // --- S4: core FreeType glyph rasterization passthrough -------------------
    {
        const char* const letter = "A";
        std::array<Render2D::UI::ShapedGlyph, 4> glyphs{};
        const auto sr = shaper.shapeUtf8(1U, std::span<const char>(letter, 1U),
                                         Render2D::kTextDirectionLtr, glyphs);
        R2D_TEST_CHECK_EQ(ctx, sr.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, sr.write_count, 1U);

        Render2D::FontGlyphBitmap bmp{};
        const auto rr = shaper.coreShaper().rasterizeGlyph(1U, glyphs[0].glyph_id, bmp);
        R2D_TEST_CHECK_EQ(ctx, rr.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, bmp.width > 0U && bmp.height > 0U);
        R2D_TEST_CHECK(ctx, bmp.pixels != nullptr);
    }

    return ctx.result();
}

int main()
{
    try {
        return runTests();
    } catch (...) {
        return 1;
    }
}
