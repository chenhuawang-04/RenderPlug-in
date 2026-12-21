// render2d.ui.text_layout -- multi-line text layout: greedy wrapping, break
// opportunities (space / CJK / '\n'), white_space modes, text-align offsets,
// and the content measurement that feeds block layout.
//
// Synthetic monospace font: every ASCII codepoint advances 8px, everything
// else (CJK) falls back to 16px; pixel_size 16, line_gap 20, ascent 13.

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>
#include <string_view>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Render2D::UI::FontMetricsView;
using Render2D::UI::TextLine;
using Render2D::UI::TextMetrics;
using Render2D::UI::TextStyle;
using Layout = Render2D::UI::TextLayoutSystem<Provider, Dim>;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }

TextStyle<Provider, Dim> style(U32 align_, U32 white_space_) noexcept
{
    return {.font_id = 1U, .pixel_size = 16.F, .weight = 400U, .style = Render2D::UI::kFontStyleNormal,
            .color_rgba8 = 0xFFFFFFFFU, .line_height = 0.F, .letter_spacing = 0.F, .word_spacing = 0.F,
            .align = align_, .decoration = 0U, .transform = 0U, .white_space = white_space_, .overflow = 0U};
}

FontMetricsView mono() noexcept
{
    // static: 128 ASCII entries at 8px; CJK falls back to 16px.
    static const std::array<float, 128> kAdv = [] {
        std::array<float, 128> a{};
        for (auto& v : a) { v = 8.F; }
        return a;
    }();
    return {.advances = kAdv.data(), .advance_count = 128U, .fallback_advance = 16.F,
            .ascent = 13.F, .line_gap = 20.F};
}

TextMetrics run(std::string_view text_, const TextStyle<Provider, Dim>& style_, float width_,
                std::span<TextLine> lines_, Render2D::SystemStatusCode& code_) noexcept
{
    TextMetrics m{};
    const auto r = Layout::layout(std::span<const char>(text_.data(), text_.size()), style_, mono(),
                                  width_, lines_, m);
    code_ = r.code;
    return m;
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;
    Render2D::SystemStatusCode code{};
    std::array<TextLine, 8> lines{};

    // --- A) wrap at spaces ----------------------------------------------------
    {
        // "aaa bbb ccc" in a 60px box: "aaa bbb" = 56 fits, next space overflows.
        const TextMetrics m = run("aaa bbb ccc", style(Render2D::UI::kTextAlignLeft, Render2D::UI::kWhiteSpaceNormal),
                                  60.F, std::span<TextLine>(lines), code);
        R2D_TEST_CHECK_EQ(ctx, code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, m.line_count, 2U);
        R2D_TEST_CHECK(ctx, approx(m.content_height, 40.F)); // 2 x 20
        R2D_TEST_CHECK(ctx, approx(m.line_height, 20.F));
        R2D_TEST_CHECK(ctx, approx(m.ascent, 13.F));
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_offset, 0U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 7U);   // "aaa bbb"
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 56.F));
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 8U);  // "ccc"
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 3U);
        R2D_TEST_CHECK(ctx, approx(lines[1].width, 24.F));
        R2D_TEST_CHECK(ctx, approx(m.max_line_width, 56.F));
    }

    // --- B) text-align offsets -------------------------------------------------
    {
        const TextMetrics mc = run("aaa", style(Render2D::UI::kTextAlignCenter, Render2D::UI::kWhiteSpaceNormal),
                                   60.F, std::span<TextLine>(lines), code);
        R2D_TEST_CHECK(ctx, approx(lines[0].x_offset, 18.F)); // (60-24)/2
        (void)mc;
        const TextMetrics mr = run("aaa", style(Render2D::UI::kTextAlignRight, Render2D::UI::kWhiteSpaceNormal),
                                   60.F, std::span<TextLine>(lines), code);
        R2D_TEST_CHECK(ctx, approx(lines[0].x_offset, 36.F)); // 60-24
        (void)mr;
    }

    // --- C) explicit newline + nowrap ------------------------------------------
    {
        const TextMetrics m = run("aa\nbbbbb", style(Render2D::UI::kTextAlignLeft, Render2D::UI::kWhiteSpaceNoWrap),
                                  24.F, std::span<TextLine>(lines), code); // 24px box: still no wrap
        R2D_TEST_CHECK_EQ(ctx, m.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 3U);
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_count, 5U);
        R2D_TEST_CHECK(ctx, approx(lines[1].width, 40.F)); // overflows the box, unbroken
    }

    // --- D) CJK per-character breaking -----------------------------------------
    {
        // 4 CJK chars x 16px = 64 in a 40px box -> 2 per line (fallback advance).
        const TextMetrics m = run("\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C", // 你好世界
                                  style(Render2D::UI::kTextAlignLeft, Render2D::UI::kWhiteSpaceNormal),
                                  40.F, std::span<TextLine>(lines), code);
        R2D_TEST_CHECK_EQ(ctx, m.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 6U);  // two 3-byte codepoints
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 32.F));
        R2D_TEST_CHECK_EQ(ctx, lines[1].byte_offset, 6U);
    }

    // --- E) long word hard-breaks at the box edge -------------------------------
    {
        const TextMetrics m = run("aaaaaaaaaa", style(Render2D::UI::kTextAlignLeft, Render2D::UI::kWhiteSpaceNormal),
                                  40.F, std::span<TextLine>(lines), code); // 10 x 8 = 80 -> 5 + 5
        R2D_TEST_CHECK_EQ(ctx, m.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 5U);
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 40.F));
    }

    // --- F) pre preserves spaces; empty input; capacity guard -------------------
    {
        const TextMetrics m = run("  aa", style(Render2D::UI::kTextAlignLeft, Render2D::UI::kWhiteSpacePre),
                                  100.F, std::span<TextLine>(lines), code);
        R2D_TEST_CHECK_EQ(ctx, m.line_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, lines[0].byte_count, 4U); // leading spaces kept
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 32.F));

        const TextMetrics empty = run("", style(Render2D::UI::kTextAlignLeft, Render2D::UI::kWhiteSpaceNormal),
                                      100.F, std::span<TextLine>(lines), code);
        R2D_TEST_CHECK_EQ(ctx, empty.line_count, 0U);
        R2D_TEST_CHECK(ctx, approx(empty.content_height, 0.F));

        std::array<TextLine, 1> one{};
        TextMetrics m2{};
        const auto r = Layout::layout(std::span<const char>("aaa bbb ccc", 11),
                                      style(Render2D::UI::kTextAlignLeft, Render2D::UI::kWhiteSpaceNormal),
                                      mono(), 60.F, std::span<TextLine>(one), m2);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::InsufficientCapacity);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.text_layout: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
