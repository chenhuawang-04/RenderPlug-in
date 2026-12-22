// render2d.ui.ifc_layout -- decision #35 full Inline Formatting Context (IFC):
// text fragmentation around inline atomic boxes, non-replaced inline boxes
// (<span> padding/border/margin with CSS slice wrapping), and the CSS 2.1
// §10.8.1 strut line-height model.
//
// S1: text wrapping around an atomic inline box (icon) with fragment coalescing.
// S2: atomic box wrap trims trailing space on the preceding text fragment.
// S3: non-replaced inline box (<span>) sliced across two lines (left edges on
//     first line only, right edges on last line only; vertical pad/border does
//     not grow line height).
// S4: unstarted inline box moves cleanly to the next line without an empty stub.
// S5: CSS 2.1 §10.8.1 strut line-height model + vertical-align + atomic margins.
// S6: text-align (center/right), CJK per-char wrap, explicit '\n', hard-break.
// S7: validation and capacity guards.

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <cstring>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Ifc = Render2D::UI::IfcLayoutSystem<Provider, Dim>;
using Render2D::UI::FontMetricsView;
using Render2D::UI::IfcContainer;
using Render2D::UI::IfcFragment;
using Render2D::UI::IfcItem;
using Render2D::UI::IfcLineBox;
using Render2D::UI::IfcMetrics;
using Render2D::UI::TextStyle;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }

TextStyle<Provider, Dim> makeStyle(float px_, float lh_ = 0.F, U32 ws_ = Render2D::UI::kWhiteSpaceNormal) noexcept
{
    return {.font_id = 1U, .pixel_size = px_, .weight = 400U, .style = Render2D::UI::kFontStyleNormal,
            .color_rgba8 = 0xFFFFFFFFU, .line_height = lh_, .letter_spacing = 0.F, .word_spacing = 0.F,
            .align = Render2D::UI::kTextAlignLeft, .decoration = Render2D::UI::kTextDecorationNone,
            .transform = 0U, .white_space = ws_, .overflow = 0U};
}

FontMetricsView makeMonoFont(float advance_, float ascent_, float line_gap_) noexcept
{
    return {.advances = nullptr, .advance_count = 0U, .fallback_advance = advance_,
            .ascent = ascent_, .line_gap = line_gap_};
}

IfcItem textItem(U32 source_id_, U32 off_, U32 len_, U32 style_ = 0U, U32 font_ = 0U) noexcept
{
    return {.kind = Render2D::UI::kIfcItemText, .source_id = source_id_,
            .byte_offset = off_, .byte_count = len_, .style_index = style_, .font_index = font_,
            .width = 0.F, .height = 0.F, .ascent = 0.F, .vertical_align = Render2D::UI::kVerticalAlignBaseline,
            .margin_left = 0.F, .margin_right = 0.F, .margin_top = 0.F, .margin_bottom = 0.F,
            .padding_left = 0.F, .padding_right = 0.F, .padding_top = 0.F, .padding_bottom = 0.F,
            .border_left = 0.F, .border_right = 0.F, .border_top = 0.F, .border_bottom = 0.F};
}

IfcItem atomicItem(U32 source_id_, float w_, float h_, float asc_, U32 valign_,
                   float ml_ = 0.F, float mr_ = 0.F, float mt_ = 0.F, float mb_ = 0.F) noexcept
{
    return {.kind = Render2D::UI::kIfcItemAtomic, .source_id = source_id_,
            .byte_offset = 0U, .byte_count = 0U, .style_index = 0U, .font_index = 0U,
            .width = w_, .height = h_, .ascent = asc_, .vertical_align = valign_,
            .margin_left = ml_, .margin_right = mr_, .margin_top = mt_, .margin_bottom = mb_,
            .padding_left = 0.F, .padding_right = 0.F, .padding_top = 0.F, .padding_bottom = 0.F,
            .border_left = 0.F, .border_right = 0.F, .border_top = 0.F, .border_bottom = 0.F};
}

IfcItem inlineStart(U32 source_id_, float ml_, float mr_, float pl_, float pr_, float pt_, float pb_,
                    float bl_, float br_, float bt_, float bb_, U32 style_ = 0U, U32 font_ = 0U) noexcept
{
    return {.kind = Render2D::UI::kIfcItemInlineStart, .source_id = source_id_,
            .byte_offset = 0U, .byte_count = 0U, .style_index = style_, .font_index = font_,
            .width = 0.F, .height = 0.F, .ascent = 0.F, .vertical_align = Render2D::UI::kVerticalAlignBaseline,
            .margin_left = ml_, .margin_right = mr_, .margin_top = 0.F, .margin_bottom = 0.F,
            .padding_left = pl_, .padding_right = pr_, .padding_top = pt_, .padding_bottom = pb_,
            .border_left = bl_, .border_right = br_, .border_top = bt_, .border_bottom = bb_};
}

IfcItem inlineEnd(U32 source_id_) noexcept
{
    return {.kind = Render2D::UI::kIfcItemInlineEnd, .source_id = source_id_,
            .byte_offset = 0U, .byte_count = 0U, .style_index = 0U, .font_index = 0U,
            .width = 0.F, .height = 0.F, .ascent = 0.F, .vertical_align = Render2D::UI::kVerticalAlignBaseline,
            .margin_left = 0.F, .margin_right = 0.F, .margin_top = 0.F, .margin_bottom = 0.F,
            .padding_left = 0.F, .padding_right = 0.F, .padding_top = 0.F, .padding_bottom = 0.F,
            .border_left = 0.F, .border_right = 0.F, .border_top = 0.F, .border_bottom = 0.F};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1: text wrapping around an atomic inline box (icon) ----------------
    {
        // "Hello " (0..6) + [ICON 30x20, margin 5/5 -> outer 40] + " world today" (6..18)
        // Mono 10px/char, container width = 110 at world (10, 20):
        // Line 0: "Hello " (60) + [ICON at x=10+60+5=75, w=30] -> trimmed width = 100.
        // Line 1: "world today" (leading space collapsed -> 11 chars = 110, coalesced into 1 frag).
        const char* const text = "Hello  world today";
        const std::array<TextStyle<Provider, Dim>, 1> styles{makeStyle(16.F, 20.F)};
        const std::array<FontMetricsView, 1> fonts{makeMonoFont(10.F, 12.F, 20.F)};
        const std::array<IfcItem, 3> items{
            textItem(10U, 0U, 6U),
            atomicItem(20U, 30.F, 20.F, 16.F, Render2D::UI::kVerticalAlignBaseline, 5.F, 5.F),
            textItem(30U, 6U, 12U)};
        std::array<IfcFragment, 16> frags{};
        std::array<IfcLineBox, 8> lines{};
        IfcMetrics metrics{};

        const auto r = Ifc::layout(
            {.world_x = 10.F, .world_y = 20.F, .width = 110.F,
             .strut_line_height = 0.F, .strut_ascent = 0.F, .text_align = Render2D::UI::kTextAlignLeft},
            std::span<const char>(text, std::strlen(text)), items, styles, fonts, frags, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, metrics.fragment_count, 3U);
        // Line 0: "Hello " + ICON
        R2D_TEST_CHECK_EQ(ctx, lines[0].fragment_count, 2U);
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 100.F));
        R2D_TEST_CHECK_EQ(ctx, frags[0].kind, Render2D::UI::kIfcFragText);
        R2D_TEST_CHECK_EQ(ctx, frags[0].byte_offset, 0U);
        R2D_TEST_CHECK_EQ(ctx, frags[0].byte_count, 6U);
        R2D_TEST_CHECK(ctx, approx(frags[0].x, 10.F));
        R2D_TEST_CHECK_EQ(ctx, frags[1].kind, Render2D::UI::kIfcFragAtomic);
        R2D_TEST_CHECK_EQ(ctx, frags[1].source_id, 20U);
        R2D_TEST_CHECK(ctx, approx(frags[1].x, 75.F)); // 10 + 60 + margin_left(5)
        // Line 1: "world today" coalesced into one fragment starting at byte 7 ("world today")
        R2D_TEST_CHECK_EQ(ctx, lines[1].fragment_count, 1U);
        R2D_TEST_CHECK(ctx, approx(lines[1].width, 110.F));
        R2D_TEST_CHECK_EQ(ctx, frags[2].byte_offset, 7U);
        R2D_TEST_CHECK_EQ(ctx, frags[2].byte_count, 11U);
        R2D_TEST_CHECK(ctx, approx(frags[2].x, 10.F));
    }

    // --- S2: atomic wrap trims trailing space on preceding text --------------
    {
        const char* const text = "Hello ";
        const std::array<TextStyle<Provider, Dim>, 1> styles{makeStyle(10.F, 12.F)};
        const std::array<FontMetricsView, 1> fonts{makeMonoFont(10.F, 8.F, 12.F)};
        const std::array<IfcItem, 2> items{
            textItem(1U, 0U, 6U),
            atomicItem(2U, 60.F, 12.F, 10.F, Render2D::UI::kVerticalAlignBaseline)};
        std::array<IfcFragment, 8> frags{};
        std::array<IfcLineBox, 4> lines{};
        IfcMetrics metrics{};

        const auto r = Ifc::layout(
            {.world_x = 0.F, .world_y = 0.F, .width = 100.F,
             .strut_line_height = 0.F, .strut_ascent = 0.F, .text_align = Render2D::UI::kTextAlignLeft},
            std::span<const char>(text, 6U), items, styles, fonts, frags, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, frags[0].byte_count, 5U); // space trimmed!
        R2D_TEST_CHECK(ctx, approx(frags[0].width, 50.F));
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 50.F));
        R2D_TEST_CHECK_EQ(ctx, frags[1].line_index, 1U);
        R2D_TEST_CHECK(ctx, approx(frags[1].x, 0.F));
    }

    // --- S3: non-replaced inline box (<span>) sliced across 2 lines ----------
    {
        // "Go " (0..3) + <span ml=4 mr=6 bl=2 br=2 pl=3 pr=3 pt=10 pb=10 bt=5 bb=5>
        //   "alpha beta" (3..13)
        // </span> + " end" (13..17)
        // Width = 100, mono 10px/char, style px=16, lh=20:
        // Line 0: "Go " (30) + ml(4) -> span start_x=34 + bl+pl(5) -> text at 39 + "alpha"(50) = 89.
        //         " " hangs (trimmed on wrap). Span frag0: x=34, w=89-34=55.
        //         Vertical pad/border (pt=10,pb=10,bt=5,bb=5) makes span visual h=16+30=46
        //         WITHOUT growing line 0 height (remains 20)!
        // Line 1: "beta" at x=0..40 (no repeated left margin/border/pad), then pr+br(5) -> end_x=45,
        //         span frag1: x=0, w=45; then mr(6) -> x=51; then " end" (40) -> x=91.
        const char* const text = "Go alpha beta end";
        const std::array<TextStyle<Provider, Dim>, 1> styles{makeStyle(16.F, 20.F)};
        const std::array<FontMetricsView, 1> fonts{makeMonoFont(10.F, 12.F, 20.F)};
        const std::array<IfcItem, 5> items{
            textItem(1U, 0U, 3U),
            inlineStart(2U, 4.F, 6.F, 3.F, 3.F, 10.F, 10.F, 2.F, 2.F, 5.F, 5.F),
            textItem(3U, 3U, 10U),
            inlineEnd(2U),
            textItem(4U, 13U, 4U)};
        std::array<IfcFragment, 16> frags{};
        std::array<IfcLineBox, 4> lines{};
        IfcMetrics metrics{};

        const auto r = Ifc::layout(
            {.world_x = 0.F, .world_y = 0.F, .width = 100.F,
             .strut_line_height = 0.F, .strut_ascent = 0.F, .text_align = Render2D::UI::kTextAlignLeft},
            std::span<const char>(text, std::strlen(text)), items, styles, fonts, frags, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        // Line height stays 20 (vertical padding/border on <span> does NOT grow line height).
        R2D_TEST_CHECK(ctx, approx(lines[0].height, 20.F));
        R2D_TEST_CHECK(ctx, approx(lines[1].height, 20.F));
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 89.F));
        R2D_TEST_CHECK(ctx, approx(lines[1].width, 91.F));

        // Find the two kIfcFragInlineBox fragments for source_id=2.
        U32 box_found = 0U;
        std::array<IfcFragment, 2> boxes{};
        for (U32 f = 0U; f < metrics.fragment_count; ++f) {
            if (frags[f].kind == Render2D::UI::kIfcFragInlineBox) {
                if (box_found < 2U) { boxes[box_found] = frags[f]; }
                ++box_found;
            }
        }
        R2D_TEST_CHECK_EQ(ctx, box_found, 2U);
        R2D_TEST_CHECK_EQ(ctx, boxes[0].line_index, 0U);
        R2D_TEST_CHECK(ctx, approx(boxes[0].x, 34.F));
        R2D_TEST_CHECK(ctx, approx(boxes[0].width, 55.F));
        R2D_TEST_CHECK(ctx, approx(boxes[0].height, 46.F));
        R2D_TEST_CHECK_EQ(ctx, boxes[1].line_index, 1U);
        R2D_TEST_CHECK(ctx, approx(boxes[1].x, 0.F));
        R2D_TEST_CHECK(ctx, approx(boxes[1].width, 45.F));
    }

    // --- S4: unstarted inline box moves cleanly to next line (no empty stub) -
    {
        // "Hello " (60) + <span pl=10 pr=10>"world"</span> (70) in width 100.
        // "Hello" stays on line 0; <span> + "world" starts cleanly at x=0 on line 1.
        const char* const text = "Hello world";
        const std::array<TextStyle<Provider, Dim>, 1> styles{makeStyle(12.F, 16.F)};
        const std::array<FontMetricsView, 1> fonts{makeMonoFont(10.F, 10.F, 16.F)};
        const std::array<IfcItem, 4> items{
            textItem(1U, 0U, 6U),
            inlineStart(2U, 0.F, 0.F, 10.F, 10.F, 0.F, 0.F, 0.F, 0.F, 0.F, 0.F),
            textItem(3U, 6U, 5U),
            inlineEnd(2U)};
        std::array<IfcFragment, 16> frags{};
        std::array<IfcLineBox, 4> lines{};
        IfcMetrics metrics{};

        const auto r = Ifc::layout(
            {.world_x = 0.F, .world_y = 0.F, .width = 100.F,
             .strut_line_height = 0.F, .strut_ascent = 0.F, .text_align = Render2D::UI::kTextAlignLeft},
            std::span<const char>(text, std::strlen(text)), items, styles, fonts, frags, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        // Line 0 has ONLY the "Hello" text fragment (no empty inline-box stub!).
        R2D_TEST_CHECK_EQ(ctx, lines[0].fragment_count, 1U);
        R2D_TEST_CHECK(ctx, approx(lines[0].width, 50.F));
        // Line 1 has "world" at x=10 and inline-box covering [0, 70].
        R2D_TEST_CHECK_EQ(ctx, lines[1].fragment_count, 2U);
        R2D_TEST_CHECK(ctx, approx(lines[1].width, 70.F));
        R2D_TEST_CHECK(ctx, approx(frags[1].x, 10.F)); // text after pad_left=10
        R2D_TEST_CHECK_EQ(ctx, frags[2].kind, Render2D::UI::kIfcFragInlineBox);
        R2D_TEST_CHECK(ctx, approx(frags[2].x, 0.F));
        R2D_TEST_CHECK(ctx, approx(frags[2].width, 70.F));
    }

    // --- S5: strut line-height model + vertical-align + atomic margins -------
    {
        // Strut: line_height=30, ascent=22 -> above=22, below=8.
        // Small text: px=10, lh=12, font_asc=8 -> half_leading=1 -> above=9, below=3.
        // Strut wins -> line height 30, baseline 22!
        const char* const text = "hi";
        const std::array<TextStyle<Provider, Dim>, 1> styles{makeStyle(10.F, 12.F)};
        const std::array<FontMetricsView, 1> fonts{makeMonoFont(8.F, 8.F, 12.F)};
        {
            const std::array<IfcItem, 1> items{textItem(1U, 0U, 2U)};
            std::array<IfcFragment, 4> frags{};
            std::array<IfcLineBox, 2> lines{};
            IfcMetrics metrics{};
            const auto r = Ifc::layout(
                {.world_x = 0.F, .world_y = 10.F, .width = 200.F,
                 .strut_line_height = 30.F, .strut_ascent = 22.F, .text_align = Render2D::UI::kTextAlignLeft},
                std::span<const char>(text, 2U), items, styles, fonts, frags, lines, metrics);
            R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
            R2D_TEST_CHECK(ctx, approx(lines[0].height, 30.F));
            R2D_TEST_CHECK(ctx, approx(lines[0].baseline, 22.F));
            R2D_TEST_CHECK(ctx, approx(metrics.first_baseline, 22.F));
            // text y = line_top(10) + baseline(22) - text_ascent(9) = 23
            R2D_TEST_CHECK(ctx, approx(frags[0].y, 23.F));
        }

        // Tall baseline atomic (h=24, asc=20, mt=6, mb=4 -> above=26, below=8) +
        // top (h=10, mt=2), middle (h=14), bottom (h=10, mb=3).
        // line_h = max(26+8=34) = 34, baseline = 26.
        {
            const std::array<IfcItem, 4> items{
                atomicItem(1U, 20.F, 24.F, 20.F, Render2D::UI::kVerticalAlignBaseline, 0.F, 0.F, 6.F, 4.F),
                atomicItem(2U, 10.F, 10.F, 0.F, Render2D::UI::kVerticalAlignTop, 0.F, 0.F, 2.F, 0.F),
                atomicItem(3U, 10.F, 14.F, 0.F, Render2D::UI::kVerticalAlignMiddle),
                atomicItem(4U, 10.F, 10.F, 0.F, Render2D::UI::kVerticalAlignBottom, 0.F, 0.F, 0.F, 3.F)};
            std::array<IfcFragment, 8> frags{};
            std::array<IfcLineBox, 2> lines{};
            IfcMetrics metrics{};
            const auto r = Ifc::layout(
                {.world_x = 0.F, .world_y = 0.F, .width = 200.F,
                 .strut_line_height = 30.F, .strut_ascent = 22.F, .text_align = Render2D::UI::kTextAlignLeft},
                {}, items, styles, fonts, frags, lines, metrics);
            R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
            R2D_TEST_CHECK(ctx, approx(lines[0].height, 34.F));
            R2D_TEST_CHECK(ctx, approx(lines[0].baseline, 26.F));
            R2D_TEST_CHECK(ctx, approx(frags[0].y, 6.F));  // 26 - 20 = 6
            R2D_TEST_CHECK(ctx, approx(frags[1].y, 2.F));  // top + mt(2)
            R2D_TEST_CHECK(ctx, approx(frags[2].y, 10.F)); // (34 - 14) / 2
            R2D_TEST_CHECK(ctx, approx(frags[3].y, 21.F)); // 34 - 10 - mb(3)
        }
    }

    // --- S6: center/right align, CJK wrap, explicit '\n', overlong hard-break -
    {
        const std::array<TextStyle<Provider, Dim>, 1> styles{makeStyle(10.F, 15.F)};
        const std::array<FontMetricsView, 1> fonts{makeMonoFont(10.F, 8.F, 15.F)};

        // Center alignment + explicit '\n': "ab\ncdef" in width 100 -> line0 x=40 (w=20), line1 x=30 (w=40)
        const char* const multiline = "ab\ncdef";
        const std::array<IfcItem, 1> items{textItem(1U, 0U, 7U)};
        std::array<IfcFragment, 8> frags{};
        std::array<IfcLineBox, 4> lines{};
        IfcMetrics metrics{};
        const auto rc = Ifc::layout(
            {.world_x = 0.F, .world_y = 0.F, .width = 100.F,
             .strut_line_height = 0.F, .strut_ascent = 0.F, .text_align = Render2D::UI::kTextAlignCenter},
            std::span<const char>(multiline, 7U), items, styles, fonts, frags, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, rc.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK(ctx, approx(frags[0].x, 40.F));
        R2D_TEST_CHECK(ctx, approx(frags[1].x, 30.F));

        // CJK per-character breaking: 3 CJK chars (30px) in width 25 -> 2 + 1
        const char* const cjk = "\xE4\xB8\xAD\xE6\x96\x87\xE5\xAD\x97"; // "中文字"
        const std::array<IfcItem, 1> cjk_items{textItem(1U, 0U, 9U)};
        const auto rk = Ifc::layout(
            {.world_x = 0.F, .world_y = 0.F, .width = 25.F,
             .strut_line_height = 0.F, .strut_ascent = 0.F, .text_align = Render2D::UI::kTextAlignRight},
            std::span<const char>(cjk, 9U), cjk_items, styles, fonts, frags, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, rk.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, frags[0].byte_count, 6U);
        R2D_TEST_CHECK(ctx, approx(frags[0].x, 5.F));  // right-aligned: 25 - 20
        R2D_TEST_CHECK_EQ(ctx, frags[1].byte_count, 3U);
        R2D_TEST_CHECK(ctx, approx(frags[1].x, 15.F)); // right-aligned: 25 - 10

        // Overlong word hard-break: "abcdef" (60px) in width 25 -> "ab", "cd", "ef"
        const char* const word = "abcdef";
        const std::array<IfcItem, 1> w_items{textItem(1U, 0U, 6U)};
        const auto rw = Ifc::layout(
            {.world_x = 0.F, .world_y = 0.F, .width = 25.F,
             .strut_line_height = 0.F, .strut_ascent = 0.F, .text_align = Render2D::UI::kTextAlignLeft},
            std::span<const char>(word, 6U), w_items, styles, fonts, frags, lines, metrics);
        R2D_TEST_CHECK_EQ(ctx, rw.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, metrics.line_count, 3U);
        R2D_TEST_CHECK_EQ(ctx, frags[0].byte_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, frags[1].byte_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, frags[2].byte_count, 2U);
    }

    // --- S7: validation and capacity guards ----------------------------------
    {
        const std::array<TextStyle<Provider, Dim>, 1> styles{makeStyle(12.F, 16.F)};
        const std::array<FontMetricsView, 1> fonts{makeMonoFont(10.F, 10.F, 16.F)};
        std::array<IfcFragment, 4> frags{};
        std::array<IfcLineBox, 4> lines{};
        IfcMetrics metrics{};
        const IfcContainer box{.world_x = 0.F, .world_y = 0.F, .width = 100.F,
                               .strut_line_height = 0.F, .strut_ascent = 0.F,
                               .text_align = Render2D::UI::kTextAlignLeft};

        // Unmatched InlineEnd -> InvalidInput
        const std::array<IfcItem, 1> bad_end{inlineEnd(1U)};
        R2D_TEST_CHECK_EQ(ctx, Ifc::layout(box, {}, bad_end, styles, fonts, frags, lines, metrics).code,
                          Render2D::SystemStatusCode::InvalidInput);

        // Unclosed InlineStart -> InvalidInput
        const std::array<IfcItem, 1> bad_open{inlineStart(1U, 0.F, 0.F, 0.F, 0.F, 0.F, 0.F, 0.F, 0.F, 0.F, 0.F)};
        R2D_TEST_CHECK_EQ(ctx, Ifc::layout(box, {}, bad_open, styles, fonts, frags, lines, metrics).code,
                          Render2D::SystemStatusCode::InvalidInput);

        // Out-of-bounds UTF-8 slice -> InvalidInput
        const char* const tiny = "hi";
        const std::array<IfcItem, 1> bad_slice{textItem(1U, 1U, 5U)};
        R2D_TEST_CHECK_EQ(ctx, Ifc::layout(box, std::span<const char>(tiny, 2U), bad_slice, styles, fonts, frags, lines, metrics).code,
                          Render2D::SystemStatusCode::InvalidInput);

        // Insufficient fragment buffer -> InsufficientCapacity
        const std::array<IfcItem, 2> two_atoms{
            atomicItem(1U, 20.F, 10.F, 8.F, Render2D::UI::kVerticalAlignBaseline),
            atomicItem(2U, 20.F, 10.F, 8.F, Render2D::UI::kVerticalAlignBaseline)};
        std::array<IfcFragment, 1> tiny_frags{};
        R2D_TEST_CHECK_EQ(ctx, Ifc::layout(box, {}, two_atoms, styles, fonts, tiny_frags, lines, metrics).code,
                          Render2D::SystemStatusCode::InsufficientCapacity);
    }

    return ctx.result();
}
