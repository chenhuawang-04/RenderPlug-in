// render2d.ui.text_shaping_layout -- decision #36: UAX #14 line-breaking rules,
// word-break, manual soft hyphens, text-overflow: ellipsis, kerning pairs,
// HarfBuzz-compatible shaped-glyph wrapping (ligatures/kerning/multi-font),
// and CSS Fonts 4 font-weight/style + fallback-chain matching.
//
// S1: UAX #14 core rules (LB13 line-start prohibition, LB14 line-end
//     prohibition, LB12/12a NBSP glue, LB21 hyphen break-after).
// S2: word-break: Normal vs KeepAll vs BreakAll.
// S3: hyphens: Manual vs None with U+00AD soft hyphen.
// S4: text-overflow: ellipsis (NoWrap single-line + multi-line max_lines).
// S5: KerningPair adjustments on the codepoint path.
// S6: layoutShaped over pre-shaped HarfBuzz-level ShapedGlyph runs (ligatures,
//     cluster preservation, ellipsis).
// S7: FontMatchSystem CSS Fonts 4 weight/style preference & fallback chain.
// S8: error and capacity guards.

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <cstring>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using AdvText = Render2D::UI::AdvancedTextLayoutSystem<Provider, Dim>;
using FontMatch = Render2D::UI::FontMatchSystem<Provider, Dim>;
using Render2D::UI::AdvancedTextLine;
using Render2D::UI::FontFaceDescriptor;
using Render2D::UI::FontMetricsView;
using Render2D::UI::KerningPair;
using Render2D::UI::ShapedGlyph;
using Render2D::UI::TextLayoutOptions;
using Render2D::UI::TextMetrics;
using Render2D::UI::TextStyle;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }

TextStyle<Provider, Dim> makeStyle(U32 ws_ = Render2D::UI::kWhiteSpaceNormal,
                                   U32 overflow_ = Render2D::UI::kTextOverflowClip) noexcept
{
    return {.font_id = 1U, .pixel_size = 16.F, .weight = 400U, .style = Render2D::UI::kFontStyleNormal,
            .color_rgba8 = 0xFFFFFFFFU, .line_height = 20.F, .letter_spacing = 0.F, .word_spacing = 0.F,
            .align = Render2D::UI::kTextAlignLeft, .decoration = 0U, .transform = 0U,
            .white_space = ws_, .overflow = overflow_};
}

FontMetricsView mono10() noexcept
{
    return {.advances = nullptr, .advance_count = 0U, .fallback_advance = 10.F,
            .ascent = 12.F, .line_gap = 20.F};
}

TextLayoutOptions defaultOpts() noexcept
{
    return {.word_break = Render2D::UI::kWordBreakNormal, .hyphens = Render2D::UI::kHyphensNone,
            .max_lines = 0U, .ellipsis_width = 0.F, .kerning_pairs = nullptr, .kerning_count = 0U};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;
    std::array<AdvancedTextLine, 8> lines{};
    TextMetrics metrics{};

    // --- S1: UAX #14 core rules ----------------------------------------------
    {
        // LB13: line-start prohibition -- "中文。下" (10px each) in width 25px.
        // '。' (U+3002) cannot start a line, so break moves before '文':
        // line 0 = "中" (3 bytes), line 1 = "文。" (6 bytes), line 2 = "下" (3 bytes).
        const char* const s_cl = "\xE4\xB8\xAD\xE6\x96\x87\xE3\x80\x82\xE4\xB8\x8B";
        const auto r1 = AdvText::layoutAdvanced(std::span<const char>(s_cl, 12U),
                                                makeStyle(), mono10(), 25.F, defaultOpts(), lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r1.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 3U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_offset, 0U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 3U); // "中"
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 3U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 6U); // "文。"
        R2D_TEST_CHECK_EQ(ctx, lines[2].byte_offset, 9U);
        R2D_TEST_CHECK_EQ(ctx, lines[2].byte_count, 3U); // "下"

        // LB14: line-end prohibition -- "看见（这）" (5 chars = 15 bytes, 10px each) in width 35px.
        // '（' (U+FF08) cannot be stranded at line end, so break moves before '（':
        // line 0 = "看见" (6 bytes), line 1 = "（这）" (9 bytes).
        const char* const s_op = "\xE7\x9C\x8B\xE8\xA7\x81\xEF\xBC\x88\xE8\xBF\x99\xEF\xBC\x89";
        const auto r2 = AdvText::layoutAdvanced(std::span<const char>(s_op, 15U),
                                                makeStyle(), mono10(), 35.F, defaultOpts(), lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r2.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 6U); // "看见"
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 6U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 9U); // "（这）"

        // LB12/12a: NBSP (U+00A0) glues "a\u00A0b" together; "hi a\u00A0b" in width 45px
        // breaks at the normal space -> line 0 = "hi", line 1 = "a\u00A0b" (4 bytes, 30px).
        const char* const s_nbsp = "hi a\xC2\xA0" "b";
        const auto r3 = AdvText::layoutAdvanced(std::span<const char>(s_nbsp, std::strlen(s_nbsp)),
                                                makeStyle(), mono10(), 45.F, defaultOpts(), lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r3.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 2U); // "hi"
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 3U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 4U); // "a\u00A0b"
        R2D_TEST_CHECK(ctx, approx(lines[1].width, 30.F));

        // LB21: hyphen break-after: "well-known" in width 60px -> "well-" (50) + "known" (50);
        // negative number "-5" does NOT allow break after '-'.
        const char* const s_hy = "well-known";
        const auto r4 = AdvText::layoutAdvanced(std::span<const char>(s_hy, 10U),
                                                makeStyle(), mono10(), 60.F, defaultOpts(), lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r4.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 5U); // "well-"
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 5U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 5U); // "known"
        R2D_TEST_CHECK(ctx, !AdvText::canBreakBetween('-', '5', Render2D::UI::kWordBreakNormal));
        R2D_TEST_CHECK(ctx, AdvText::canBreakBetween('-', 'k', Render2D::UI::kWordBreakNormal));
    }

    // --- S2: word-break: Normal vs KeepAll vs BreakAll -----------------------
    {
        // "ab 中文测试" in width 50px (10px/char):
        // Normal: "ab 中文" (50) + "测试" (20).
        // KeepAll: CJK does not break -> "ab" (20) + "中文测试" (40).
        const char* const s_cjk = "ab \xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95";
        const auto rn = AdvText::layoutAdvanced(std::span<const char>(s_cjk, 15U),
                                                makeStyle(), mono10(), 50.F, defaultOpts(), lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, rn.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 9U); // "ab 中文"

        TextLayoutOptions keep_opts = defaultOpts();
        keep_opts.word_break = Render2D::UI::kWordBreakKeepAll;
        const auto rk = AdvText::layoutAdvanced(std::span<const char>(s_cjk, 15U),
                                                makeStyle(), mono10(), 50.F, keep_opts, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, rk.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 2U);  // "ab"
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 12U); // "中文测试" kept intact

        // BreakAll: "hi abcdef" in width 55px -> "hi ab" (50) + "cdef" (40)
        // (breaks inside "abcdef" instead of wrapping the whole word to line 1).
        const char* const s_lat = "hi abcdef";
        TextLayoutOptions break_opts = defaultOpts();
        break_opts.word_break = Render2D::UI::kWordBreakBreakAll;
        const auto rb = AdvText::layoutAdvanced(std::span<const char>(s_lat, 9U),
                                                makeStyle(), mono10(), 55.F, break_opts, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, rb.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 5U); // "hi ab"
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 5U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 4U); // "cdef"
    }

    // --- S3: hyphens: Manual vs None (U+00AD soft hyphen) --------------------
    {
        // "co\u00ADop" (6 bytes: 'c','o', 0xC2, 0xAD, 'o', 'p').
        const char* const s_shy = "co\xC2\xAD" "op";
        TextLayoutOptions hy_opts = defaultOpts();
        hy_opts.hyphens = Render2D::UI::kHyphensManual;

        // Wide enough (50px): fits on 1 line, soft hyphen has 0 width -> width 40, no flag.
        const auto r_fit = AdvText::layoutAdvanced(std::span<const char>(s_shy, 6U),
                                                   makeStyle(), mono10(), 50.F, hy_opts, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r_fit.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 1U);
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 40.F));
        R2D_TEST_CHECK_EQ(ctx, lines[0].flags, Render2D::UI::kTextLineFlagNone);

        // Narrow (35px): breaks at soft hyphen -> line 0 "co" + '-' (30px, Hyphenated), line 1 "op" (20px).
        const auto r_brk = AdvText::layoutAdvanced(std::span<const char>(s_shy, 6U),
                                                   makeStyle(), mono10(), 35.F, hy_opts, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r_brk.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 2U);
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 30.F));
        R2D_TEST_CHECK_EQ(ctx, lines[0].flags, Render2D::UI::kTextLineFlagHyphenated);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 4U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].flags, Render2D::UI::kTextLineFlagNone);

        // With hyphens:None, soft hyphen is NOT a break opportunity -> hard breaks at 35px after "coo" (3 chars).
        const auto r_none = AdvText::layoutAdvanced(std::span<const char>(s_shy, 6U),
                                                    makeStyle(), mono10(), 35.F, defaultOpts(), lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r_none.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].flags, Render2D::UI::kTextLineFlagNone);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 5U); // "co\u00ADo"
    }

    // --- S4: text-overflow: ellipsis (NoWrap + multi-line max_lines) ---------
    {
        // Single-line NoWrap: "abcdefghij" (100px) in 65px with ellipsis_width=24px.
        // Budget = 41px -> 4 chars "abcd" (40px) + 24px = 64px, Ellipsized.
        const char* const s_long = "abcdefghij";
        TextLayoutOptions e_opts = defaultOpts();
        e_opts.ellipsis_width = 24.F;
        const auto r_nw = AdvText::layoutAdvanced(
            std::span<const char>(s_long, 10U),
            makeStyle(Render2D::UI::kWhiteSpaceNoWrap, Render2D::UI::kTextOverflowEllipsis),
            mono10(), 65.F, e_opts, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r_nw.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 4U);
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 64.F));
        R2D_TEST_CHECK_EQ(ctx, lines[0].flags, Render2D::UI::kTextLineFlagEllipsized);

        // Multi-line max_lines=2 on "aaa bbb ccc ddd eee" in width 75px, ellipsis=20px.
        // Line 0: "aaa bbb" (70px). Line 1 overflows ("ccc ddd eee" -> budget 55 -> "ccc d" 50 + 20 = 70, Ellipsized).
        const char* const s_multi = "aaa bbb ccc ddd eee";
        e_opts.max_lines = 2U;
        e_opts.ellipsis_width = 20.F;
        const auto r_ml = AdvText::layoutAdvanced(
            std::span<const char>(s_multi, 19U),
            makeStyle(Render2D::UI::kWhiteSpaceNormal, Render2D::UI::kTextOverflowEllipsis),
            mono10(), 75.F, e_opts, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r_ml.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].flags, Render2D::UI::kTextLineFlagNone);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 7U); // "aaa bbb"
        R2D_TEST_CHECK_EQ(ctx, lines[1].flags, Render2D::UI::kTextLineFlagEllipsized);
        R2D_TEST_CHECK(ctx, approx(lines[1].width, 70.F));
    }

    // --- S5: KerningPair on codepoint path -----------------------------------
    {
        const std::array<KerningPair, 2> kerns{
            KerningPair{.left_cp = 'A', .right_cp = 'V', .adjust_x = -2.F},
            KerningPair{.left_cp = 'V', .right_cp = 'A', .adjust_x = -2.F}};
        TextLayoutOptions k_opts = defaultOpts();
        k_opts.kerning_pairs = kerns.data();
        k_opts.kerning_count = 2U;

        // "AVA" without kerning = 30px; with -2 each pair = 26px -> fits in 27px!
        const char* const s_kern = "AVA";
        const auto rk = AdvText::layoutAdvanced(std::span<const char>(s_kern, 3U),
                                                makeStyle(), mono10(), 27.F, k_opts, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, rk.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 1U);
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 26.F));
    }

    // --- S6: layoutShaped over HarfBuzz-level ShapedGlyph runs ---------------
    {
        // "fi world":
        //   glyph 0: ligature "fi" (cluster=0, bytes 0..2, x_advance=12, font_id=1)
        //   glyph 1: ' ' (cluster=2, x_advance=6, font_id=1)
        //   glyphs 2..6: 'w','o','r','l','d' (clusters 3..7, x_advance=10 each, font_id=2)
        const char* const s_shaped = "fi world";
        const std::array<ShapedGlyph, 7> glyphs{
            ShapedGlyph{.glyph_id = 100U, .cluster = 0U, .x_advance = 12.F, .y_advance = 0.F, .x_offset = 0.F, .y_offset = 0.F, .font_id = 1U, .flags = 0U},
            ShapedGlyph{.glyph_id = 32U,  .cluster = 2U, .x_advance = 6.F,  .y_advance = 0.F, .x_offset = 0.F, .y_offset = 0.F, .font_id = 1U, .flags = 0U},
            ShapedGlyph{.glyph_id = 87U,  .cluster = 3U, .x_advance = 10.F, .y_advance = 0.F, .x_offset = 0.F, .y_offset = 0.F, .font_id = 2U, .flags = 0U},
            ShapedGlyph{.glyph_id = 79U,  .cluster = 4U, .x_advance = 10.F, .y_advance = 0.F, .x_offset = 0.F, .y_offset = 0.F, .font_id = 2U, .flags = 0U},
            ShapedGlyph{.glyph_id = 82U,  .cluster = 5U, .x_advance = 10.F, .y_advance = 0.F, .x_offset = 0.F, .y_offset = 0.F, .font_id = 2U, .flags = 0U},
            ShapedGlyph{.glyph_id = 76U,  .cluster = 6U, .x_advance = 10.F, .y_advance = 0.F, .x_offset = 0.F, .y_offset = 0.F, .font_id = 2U, .flags = 0U},
            ShapedGlyph{.glyph_id = 68U,  .cluster = 7U, .x_advance = 10.F, .y_advance = 0.F, .x_offset = 0.F, .y_offset = 0.F, .font_id = 2U, .flags = 0U}};

        const auto rs = AdvText::layoutShaped(std::span<const char>(s_shaped, 8U), glyphs,
                                              makeStyle(), 20.F, 14.F, 55.F, defaultOpts(), lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, rs.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        // Line 0: "fi" ligature intact (1 glyph, 2 bytes, width 12)
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_offset, 0U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].glyph_offset, 0U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].glyph_count, 1U);
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 12.F));
        // Line 1: "world" (5 glyphs, 5 bytes, width 50)
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 3U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 5U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].glyph_offset, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].glyph_count, 5U);
        R2D_TEST_CHECK(ctx, approx(lines[1].width, 50.F));

        // Shaped ellipsis with NoWrap: width 40, ellipsis 12 -> budget 28 -> "fi w" (12+6+10=28) + 12 = 40.
        TextLayoutOptions se_opts = defaultOpts();
        se_opts.ellipsis_width = 12.F;
        const auto rse = AdvText::layoutShaped(
            std::span<const char>(s_shaped, 8U), glyphs,
            makeStyle(Render2D::UI::kWhiteSpaceNoWrap, Render2D::UI::kTextOverflowEllipsis),
            20.F, 14.F, 40.F, se_opts, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, rse.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].glyph_count, 3U); // "fi", ' ', 'w'
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 40.F));
        R2D_TEST_CHECK_EQ(ctx, lines[0].flags, Render2D::UI::kTextLineFlagEllipsized);
    }

    // --- S7: FontMatchSystem CSS Fonts 4 matching + fallback chain -----------
    {
        const std::array<FontFaceDescriptor, 5> catalog{
            FontFaceDescriptor{.font_id = 10U, .family_id = 1U, .weight = 300U, .style = Render2D::UI::kFontStyleNormal,  .codepoint_min = 0x0020U, .codepoint_max = 0x007FU},
            FontFaceDescriptor{.font_id = 11U, .family_id = 1U, .weight = 500U, .style = Render2D::UI::kFontStyleNormal,  .codepoint_min = 0x0020U, .codepoint_max = 0x007FU},
            FontFaceDescriptor{.font_id = 12U, .family_id = 1U, .weight = 700U, .style = Render2D::UI::kFontStyleNormal,  .codepoint_min = 0x0020U, .codepoint_max = 0x007FU},
            FontFaceDescriptor{.font_id = 13U, .family_id = 1U, .weight = 400U, .style = Render2D::UI::kFontStyleOblique, .codepoint_min = 0x0020U, .codepoint_max = 0x007FU},
            FontFaceDescriptor{.font_id = 20U, .family_id = 2U, .weight = 400U, .style = Render2D::UI::kFontStyleNormal,  .codepoint_min = 0x4E00U, .codepoint_max = 0x9FFFU}};
        const std::array<U32, 2> chain{1U, 2U};

        U32 matched = 0U;
        // Weight 400 with {300, 500, 700} available -> CSS Fonts 4 picks 500 before 300.
        const auto m1 = FontMatch::matchFallbackChain(chain, 400U, Render2D::UI::kFontStyleNormal, 'A', catalog, matched);
        R2D_TEST_CHECK_EQ(ctx, m1.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, matched, 11U);

        // Weight 600 -> prefers heavier (700) over lighter (500).
        const auto m2 = FontMatch::matchFallbackChain(chain, 600U, Render2D::UI::kFontStyleNormal, 'A', catalog, matched);
        R2D_TEST_CHECK_EQ(ctx, m2.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, matched, 12U);

        // Style Italic falls back to Oblique (13) before Normal.
        const auto m3 = FontMatch::matchFallbackChain(chain, 400U, Render2D::UI::kFontStyleItalic, 'A', catalog, matched);
        R2D_TEST_CHECK_EQ(ctx, m3.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, matched, 13U);

        // Codepoint U+4E2D ('中') misses family 1 (ASCII only) -> falls back to family 2 (font 20).
        const auto m4 = FontMatch::matchFallbackChain(chain, 400U, Render2D::UI::kFontStyleNormal, 0x4E2DU, catalog, matched);
        R2D_TEST_CHECK_EQ(ctx, m4.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, matched, 20U);

        // Missing codepoint -> write_count = 0, matched = 0.
        const auto m5 = FontMatch::matchFallbackChain(chain, 400U, Render2D::UI::kFontStyleNormal, 0x1F600U, catalog, matched);
        R2D_TEST_CHECK_EQ(ctx, m5.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, m5.write_count, 0U);
        R2D_TEST_CHECK_EQ(ctx, matched, 0U);
    }

    // --- S8: error and capacity guards ---------------------------------------
    {
        const char* const s = "ab";
        // Non-monotonic cluster -> InvalidInput
        const std::array<ShapedGlyph, 2> bad_clusters{
            ShapedGlyph{.glyph_id = 1U, .cluster = 1U, .x_advance = 10.F, .y_advance = 0.F, .x_offset = 0.F, .y_offset = 0.F, .font_id = 1U, .flags = 0U},
            ShapedGlyph{.glyph_id = 2U, .cluster = 0U, .x_advance = 10.F, .y_advance = 0.F, .x_offset = 0.F, .y_offset = 0.F, .font_id = 1U, .flags = 0U}};
        R2D_TEST_CHECK_EQ(ctx, AdvText::layoutShaped(std::span<const char>(s, 2U), bad_clusters,
                                                     makeStyle(), 20.F, 12.F, 100.F, defaultOpts(), lines, metrics).code,
                          Render2D::SystemStatusCode::InvalidInput);

        // Tiny output line buffer -> InsufficientCapacity
        const char* const two_lines = "a\nb";
        std::array<AdvancedTextLine, 1> tiny{};
        R2D_TEST_CHECK_EQ(ctx, AdvText::layoutAdvanced(std::span<const char>(two_lines, 3U),
                                                       makeStyle(), mono10(), 100.F, defaultOpts(), tiny, metrics).code,
                          Render2D::SystemStatusCode::InsufficientCapacity);
    }

    return ctx.result();
}
