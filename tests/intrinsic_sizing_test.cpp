// render2d.ui.intrinsic_sizing -- intrinsic sizing (decision #31):
// min/max-content width keywords, shrink-to-fit, aspect-ratio, and
// TextMetrics.min_content_width.
//
// S1 host-measured min/max-content keywords size the content box.
// S2 keywords ignore box-sizing (CSS Box 3 section 11): the border box grows
//    by padding + border under BOTH sizings; min/max clamp in the property's
//    domain.
// S3 children-derived intrinsic widths: a parent's min/max-content is the max
//    of its in-flow children's margin-box widths (a px child is definite).
// S4 shrink-to-fit on out-of-flow auto width: min(max(min, available), max),
//    the available width in the content domain; border-box subtracts the
//    extras from the available width, not from the result.
// S5 inline-block auto width shrink-to-fits too.
// S6 aspect-ratio: width -> preferred auto height; taller content wins;
//    border-box applies the ratio to the border box; definite height ignores
//    it; entry <= 0 is "unset".
// S7 TextLayoutSystem min_content_width: longest word, hard-broken long word,
//    CJK per-character, NoWrap whole line, Pre breaks at '\n' only, empty.
// S8 guards: wrong-size content_widths_ / aspect_ratios_ are rejected.
// S9 a host measurement wins over children-derived intrinsic sizes.

#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <iostream>
#include <span>
#include <string_view>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
namespace UI = Render2D::UI;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;
using UI::Border;
using UI::BoxSize;
using UI::LayoutMode;
using UI::Margin;
using UI::Offset;
using UI::Padding;
using Layout = UI::LayoutSystem<Provider, Dim>;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

BoxSize<Provider, Dim> autoBox() noexcept
{
    return {.width = 0.F, .height = 0.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = UI::kSizeAuto, .height_mode = UI::kSizeAuto};
}
BoxSize<Provider, Dim> px(float w_, float h_) noexcept
{
    auto b = autoBox();
    b.width = w_;
    b.height = h_;
    b.width_mode = UI::kSizePx;
    b.height_mode = UI::kSizePx;
    return b;
}
BoxSize<Provider, Dim> pxW(float w_) noexcept // px width, auto height
{
    auto b = autoBox();
    b.width = w_;
    b.width_mode = UI::kSizePx;
    return b;
}
BoxSize<Provider, Dim> kwW(U32 kw_, float h_) noexcept // intrinsic keyword width, px height
{
    auto b = autoBox();
    b.width_mode = kw_;
    b.height = h_;
    b.height_mode = UI::kSizePx;
    return b;
}
BoxSize<Provider, Dim> minW(BoxSize<Provider, Dim> b_, float min_w_) noexcept
{
    b_.min_w = min_w_;
    return b_;
}
Padding<Provider, Dim> pad(float v_) noexcept { return {.top = v_, .right = v_, .bottom = v_, .left = v_}; }
Padding<Provider, Dim> noPad() noexcept { return pad(0.F); }
Margin<Provider, Dim> mar(float t_, float r_, float b_, float l_) noexcept
{
    return {.top = t_, .right = r_, .bottom = b_, .left = l_};
}
Margin<Provider, Dim> noMar() noexcept { return mar(0.F, 0.F, 0.F, 0.F); }
Border<Provider, Dim> bor(float w_) noexcept
{
    return {.width_top = w_, .width_right = w_, .width_bottom = w_, .width_left = w_,
            .color_rgba8 = 0U, .style = UI::kBorderStyleSolid, .dash_len = 0.F};
}
Border<Provider, Dim> noBor() noexcept
{
    return {.width_top = 0.F, .width_right = 0.F, .width_bottom = 0.F, .width_left = 0.F,
            .color_rgba8 = 0U, .style = UI::kBorderStyleNone, .dash_len = 0.F};
}
LayoutMode<Provider, Dim> mode(U32 display_, U32 position_, U32 sizing_) noexcept
{
    return {.display = display_, .position = position_, .box_sizing = sizing_,
            .overflow_x = UI::kOverflowVisible, .overflow_y = UI::kOverflowVisible};
}
LayoutMode<Provider, Dim> blockMode() noexcept
{
    return mode(UI::kDisplayBlock, UI::kPositionStatic, UI::kBoxSizingContentBox);
}
Offset<Provider, Dim> offset(U32 flags_, float t_, float l_) noexcept
{
    return {.top = t_, .right = 0.F, .bottom = 0.F, .left = l_, .edge_flags = flags_};
}
Offset<Provider, Dim> noOffset() noexcept { return offset(0U, 0.F, 0.F); }

// One-call convenience: run layout over a fully specified flat tree.
template<Render2D::Usize N>
Render2D::SystemResult flow(const std::array<U32, N>& parents_,
                            const std::array<BoxSize<Provider, Dim>, N>& boxes_,
                            const std::array<Padding<Provider, Dim>, N>& pads_,
                            const std::array<Margin<Provider, Dim>, N>& margins_,
                            const std::array<Border<Provider, Dim>, N>& borders_,
                            const std::array<LayoutMode<Provider, Dim>, N>& modes_,
                            const std::array<Offset<Provider, Dim>, N>& offsets_,
                            std::span<const UI::IntrinsicSize> content_widths_,
                            std::span<const float> aspect_ratios_,
                            Layout::Viewport viewport_,
                            std::array<CoreTransform, N>& xf_,
                            std::array<CoreBounds, N>& bounds_)
{
    std::array<float, 6UZ * N> scratch{};
    return Layout::run(std::span<const U32>(parents_),
                       std::span<const BoxSize<Provider, Dim>>(boxes_),
                       std::span<const Padding<Provider, Dim>>(pads_),
                       std::span<const Margin<Provider, Dim>>(margins_),
                       std::span<const Border<Provider, Dim>>(borders_),
                       std::span<const LayoutMode<Provider, Dim>>(modes_),
                       std::span<const Offset<Provider, Dim>>(offsets_),
                       std::span<const float>{},
                       content_widths_,
                       aspect_ratios_,
                       viewport_,
                       std::span<CoreTransform>(xf_),
                       std::span<CoreBounds>(bounds_),
                       std::span<float>(scratch));
}

// --- text section helpers (synthetic monospace font: ASCII 8px, CJK 16px) ---
using UI::FontMetricsView;
using UI::TextLine;
using UI::TextMetrics;
using UI::TextStyle;
using TextLayout = UI::TextLayoutSystem<Provider, Dim>;

TextStyle<Provider, Dim> textStyle(U32 white_space_) noexcept
{
    return {.font_id = 1U, .pixel_size = 16.F, .weight = 400U, .style = Render2D::UI::kFontStyleNormal,
            .color_rgba8 = 0xFFFFFFFFU, .line_height = 0.F, .letter_spacing = 0.F, .word_spacing = 0.F,
            .align = Render2D::UI::kTextAlignLeft, .decoration = 0U, .transform = 0U,
            .white_space = white_space_, .overflow = 0U};
}
FontMetricsView mono() noexcept
{
    static const std::array<float, 128> kAdv = [] {
        std::array<float, 128> a{};
        for (auto& v : a) { v = 8.F; }
        return a;
    }();
    return {.advances = kAdv.data(), .advance_count = 128U, .fallback_advance = 16.F,
            .ascent = 13.F, .line_gap = 20.F};
}
float minContent(std::string_view text_, U32 white_space_, float width_) noexcept
{
    std::array<TextLine, 8> lines{};
    TextMetrics m{};
    const auto r = TextLayout::layout(std::span<const char>(text_.data(), text_.size()),
                                      textStyle(white_space_), mono(), width_,
                                      std::span<TextLine>(lines), m);
    return r.code == Render2D::SystemStatusCode::Ok ? m.min_content_width : -1.F;
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1 host-measured min/max-content keywords ---------------------------
    {
        constexpr U32 kN = 3U; // root, minc, maxc
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            autoBox(), kwW(UI::kSizeMinContent, 10.F), kwW(UI::kSizeMaxContent, 10.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{noOffset(), noOffset(), noOffset()}};
        const std::array<UI::IntrinsicSize, kN> cw{{
            {.min_w = -1.F, .max_w = -1.F}, {.min_w = 40.F, .max_w = 120.F}, {.min_w = 40.F, .max_w = 120.F}}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes, offsets,
                            std::span<const UI::IntrinsicSize>(cw), std::span<const float>{},
                            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 300.F},
                            xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 40.F));  // min-content
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 120.F)); // max-content
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 20.F));  // two 10px children stack
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 10.F));
    }

    // --- S2 keywords ignore box-sizing; clamps in the property domain ---------
    {
        constexpr U32 kN = 5U; // root, cb, bb, bb+min, cb+min
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            autoBox(), kwW(UI::kSizeMinContent, 10.F), kwW(UI::kSizeMinContent, 10.F),
            minW(kwW(UI::kSizeMinContent, 10.F), 60.F), minW(kwW(UI::kSizeMinContent, 10.F), 60.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), pad(5.F), pad(5.F), pad(5.F), pad(5.F)}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar(), noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), bor(2.F), bor(2.F), bor(2.F), bor(2.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            blockMode(), blockMode(),
            mode(UI::kDisplayBlock, UI::kPositionStatic, UI::kBoxSizingBorderBox),
            mode(UI::kDisplayBlock, UI::kPositionStatic, UI::kBoxSizingBorderBox),
            blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{noOffset(), noOffset(), noOffset(), noOffset(), noOffset()}};
        const std::array<UI::IntrinsicSize, kN> cw{{
            {.min_w = -1.F, .max_w = -1.F}, {.min_w = 40.F, .max_w = 120.F}, {.min_w = 40.F, .max_w = 120.F},
            {.min_w = 40.F, .max_w = 120.F}, {.min_w = 40.F, .max_w = 120.F}}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes, offsets,
                            std::span<const UI::IntrinsicSize>(cw), std::span<const float>{},
                            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 300.F},
                            xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // 40 content + 10 padding + 4 border = 54 under BOTH sizings.
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 54.F)); // content-box
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 54.F)); // border-box: keyword ignores it
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[3]), 60.F)); // border-box min clamps the border box
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[4]), 74.F)); // content-box min clamps content: 60+14
    }

    // --- S3 children-derived intrinsic widths ---------------------------------
    {
        constexpr U32 kN = 5U; // root, p1, c1, p2, c2
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 1U, 0U, 3U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            autoBox(), kwW(UI::kSizeMinContent, 0.F), px(80.F, 10.F),
            kwW(UI::kSizeMaxContent, 0.F), px(50.F, 10.F)}};
        std::array<BoxSize<Provider, Dim>, kN> auto_h = boxes;
        auto_h[1].height_mode = UI::kSizeAuto; // fit the child
        auto_h[3].height_mode = UI::kSizeAuto;
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad(), noPad(), noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{
            noMar(), noMar(), mar(0.F, 15.F, 0.F, 5.F), noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor(), noBor(), noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            blockMode(), blockMode(), blockMode(), blockMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), noOffset(), noOffset(), noOffset(), noOffset()}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, auto_h, pads, margins, borders, modes, offsets,
                            std::span<const UI::IntrinsicSize>{}, std::span<const float>{},
                            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 300.F},
                            xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 100.F)); // 80 + 5 + 15 margin-box
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[3]), 50.F));  // 50 + 0 margins
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 10.F));  // auto height fits the child
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 5.F));  // child offset by its left margin
    }

    // --- S4 shrink-to-fit on out-of-flow auto width ---------------------------
    {
        constexpr U32 kN = 4U; // root(50 wide), abs1, abs2, abs3(border-box)
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{px(50.F, 100.F), autoBox(), autoBox(), autoBox()}};
        std::array<BoxSize<Provider, Dim>, kN> bs = boxes;
        bs[1].height = 10.F;
        bs[1].height_mode = UI::kSizePx;
        bs[2].height = 10.F;
        bs[2].height_mode = UI::kSizePx;
        bs[3].height = 10.F;
        bs[3].height_mode = UI::kSizePx;
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad(), noPad(), pad(5.F)}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor(), noBor(), bor(2.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            blockMode(), mode(UI::kDisplayBlock, UI::kPositionAbsolute, UI::kBoxSizingContentBox),
            mode(UI::kDisplayBlock, UI::kPositionAbsolute, UI::kBoxSizingContentBox),
            mode(UI::kDisplayBlock, UI::kPositionAbsolute, UI::kBoxSizingBorderBox)}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), offset(UI::kEdgeLeft | UI::kEdgeTop, 0.F, 10.F),
            offset(UI::kEdgeLeft | UI::kEdgeTop, 20.F, 10.F),
            offset(UI::kEdgeLeft | UI::kEdgeTop, 40.F, 10.F)}};
        const std::array<UI::IntrinsicSize, kN> cw{{
            {.min_w = -1.F, .max_w = -1.F}, {.min_w = 30.F, .max_w = 100.F},
            {.min_w = 45.F, .max_w = 100.F}, {.min_w = 30.F, .max_w = 100.F}}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, bs, pads, margins, borders, modes, offsets,
                            std::span<const UI::IntrinsicSize>(cw), std::span<const float>{},
                            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 300.F},
                            xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // available = 50 - 10 (left) = 40; stf = min(max(30, 40), 100) = 40.
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 40.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 10.F));
        // available 40 < min 45: min wins (the box overflows, per CSS).
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 45.F));
        // border-box: available content = 50 - 14 - 10 = 26; stf content 30; bb = 44.
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[3]), 44.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 40.F));
    }

    // --- S5 inline-block auto width shrink-to-fits ----------------------------
    {
        constexpr U32 kN = 3U; // root, ib(measured), ib2(empty)
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{autoBox(), kwW(UI::kSizeAuto, 10.F), kwW(UI::kSizeAuto, 10.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            blockMode(), mode(UI::kDisplayInlineBlock, UI::kPositionStatic, UI::kBoxSizingContentBox),
            mode(UI::kDisplayInlineBlock, UI::kPositionStatic, UI::kBoxSizingContentBox)}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{noOffset(), noOffset(), noOffset()}};
        const std::array<UI::IntrinsicSize, kN> cw{{
            {.min_w = -1.F, .max_w = -1.F}, {.min_w = 40.F, .max_w = 120.F}, {.min_w = -1.F, .max_w = -1.F}}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes, offsets,
                            std::span<const UI::IntrinsicSize>(cw), std::span<const float>{},
                            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 300.F},
                            xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // available 300 > max 120: stf = 120.
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 120.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 0.F)); // empty inline-block: 0
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 0.F)); // inline rows leave the block stack
    }

    // --- S6 aspect-ratio -------------------------------------------------------
    {
        constexpr U32 kN = 7U; // root, a1, a2(+child g), g, a3(border-box), a4(definite h), a5(unset)
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 2U, 0U, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            autoBox(), pxW(100.F), pxW(100.F), px(10.F, 80.F), pxW(100.F), px(100.F, 70.F), pxW(100.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{
            noPad(), noPad(), noPad(), noPad(), pad(5.F), noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{
            noMar(), noMar(), noMar(), noMar(), noMar(), noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{
            noBor(), noBor(), noBor(), noBor(), noBor(), noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            blockMode(), blockMode(), blockMode(), blockMode(),
            mode(UI::kDisplayBlock, UI::kPositionStatic, UI::kBoxSizingBorderBox),
            blockMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), noOffset(), noOffset(), noOffset(), noOffset(), noOffset(), noOffset()}};
        const std::array<float, kN> aspect{{0.F, 2.F, 2.F, 0.F, 2.F, 2.F, 0.F}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes, offsets,
                            std::span<const UI::IntrinsicSize>{}, std::span<const float>(aspect),
                            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 300.F},
                            xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 50.F));  // 100 / 2
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 80.F));  // taller content wins
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[4]), 50.F));  // border-box: ratio on the border box
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[5]), 70.F));  // definite height ignores the ratio
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[6]), 0.F));   // ratio 0 = unset
        R2D_TEST_CHECK(ctx, approx(xf[4].position_y, 130.F)); // 50 + 80 stack
    }

    // --- S7 TextLayoutSystem min_content_width ---------------------------------
    {
        // longest word wins: "bbbb" = 4 x 8
        R2D_TEST_CHECK(ctx, approx(minContent("aaa bbbb cc", UI::kWhiteSpaceNormal, 60.F), 32.F));
        // a hard-broken long word still counts whole: 10 x 8
        R2D_TEST_CHECK(ctx, approx(minContent("aaaaaaaaaa", UI::kWhiteSpaceNormal, 60.F), 80.F));
        // CJK breaks per character: 16 each
        R2D_TEST_CHECK(ctx, approx(minContent("\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C",
                                              UI::kWhiteSpaceNormal, 40.F), 16.F));
        // NoWrap: no break opportunities -> the whole line is one segment
        R2D_TEST_CHECK(ctx, approx(minContent("aaa bbbb", UI::kWhiteSpaceNoWrap, 0.F), 64.F));
        // Pre: breaks at '\n' only; spaces are content: "aa  bb" = 6 x 8
        R2D_TEST_CHECK(ctx, approx(minContent("aa  bb\nccc", UI::kWhiteSpacePre, 0.F), 48.F));
        // empty input: 0
        R2D_TEST_CHECK(ctx, approx(minContent("", UI::kWhiteSpaceNormal, 60.F), 0.F));
    }

    // --- S8 guards --------------------------------------------------------------
    {
        constexpr U32 kN = 2U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{autoBox(), kwW(UI::kSizeMinContent, 10.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{noOffset(), noOffset()}};
        const std::array<UI::IntrinsicSize, 1> short_cw{{{.min_w = 1.F, .max_w = 1.F}}};
        const std::array<float, 1> short_ar{{1.F}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto bad_cw = flow(parents, boxes, pads, margins, borders, modes, offsets,
                                 std::span<const UI::IntrinsicSize>(short_cw), std::span<const float>{},
                                 {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 100.F},
                                 xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, bad_cw.code, Render2D::SystemStatusCode::InvalidInput);
        const auto bad_ar = flow(parents, boxes, pads, margins, borders, modes, offsets,
                                 std::span<const UI::IntrinsicSize>{}, std::span<const float>(short_ar),
                                 {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 100.F},
                                 xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, bad_ar.code, Render2D::SystemStatusCode::InvalidInput);
    }

    // --- S9 a host measurement wins over children-derived sizes -----------------
    {
        constexpr U32 kN = 3U; // root, p(host-measured), c(px 80)
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 1U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            autoBox(), kwW(UI::kSizeMinContent, 10.F), px(80.F, 10.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{noOffset(), noOffset(), noOffset()}};
        const std::array<UI::IntrinsicSize, kN> cw{{
            {.min_w = -1.F, .max_w = -1.F}, {.min_w = 30.F, .max_w = 50.F}, {.min_w = -1.F, .max_w = -1.F}}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes, offsets,
                            std::span<const UI::IntrinsicSize>(cw), std::span<const float>{},
                            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 300.F},
                            xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 30.F)); // host 30, not child-derived 80
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.intrinsic_sizing: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
