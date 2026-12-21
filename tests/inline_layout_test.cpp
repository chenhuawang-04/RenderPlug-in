// render2d.ui.inline_layout -- atomic inline flow (InlineLayoutSystem) and the
// LayoutSystem side of display:inline / measured content heights (decision
// UI_DESIGN.md #26).
//
// S1 mixed baseline/bottom atoms: icon 16x16 bottom + text run (ascent 12,
//    h16) baseline + small icon 8x8 ascent 6 baseline -> line height 16,
//    baseline 12; x advances by atom width.
// S2 greedy wrap + content height: 4 x (40x10) atoms in a 100px container
//    -> two lines of two atoms.
// S3 an atom wider than the container gets a line of its own and overflows.
// S4 top/middle alignment inside a tall line.
// S5 empty span is a legal no-op; mismatched output spans are rejected.
// S6 LayoutSystem: display:inline children EXIT the block stack -- no parent
//    auto-height contribution, no stack-cursor advance.
// S7 LayoutSystem: content_heights_ overrides auto height (>= 0 wins over the
//    children-stack sum, a negative entry falls back to stacking).

#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <iostream>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using InlineLayout = Render2D::UI::InlineLayoutSystem<Provider, Dim>;
using Layout = Render2D::UI::LayoutSystem<Provider, Dim>;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;
using Render2D::UI::Border;
using Render2D::UI::BoxSize;
using Render2D::UI::InlineBox;
using Render2D::UI::LayoutMode;
using Render2D::UI::Margin;
using Render2D::UI::Offset;
using Render2D::UI::Padding;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

InlineBox atom(float w_, float h_, float ascent_, U32 align_) noexcept
{
    return {.width = w_, .height = h_, .ascent = ascent_, .vertical_align = align_};
}

BoxSize<Provider, Dim> px(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx};
}
BoxSize<Provider, Dim> autoBox() noexcept
{
    return {.width = 0.F, .height = 0.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizeAuto, .height_mode = Render2D::UI::kSizeAuto};
}
LayoutMode<Provider, Dim> mode(U32 display_) noexcept
{
    return {.display = display_, .position = Render2D::UI::kPositionStatic,
            .box_sizing = Render2D::UI::kBoxSizingContentBox, .overflow_x = Render2D::UI::kOverflowVisible,
            .overflow_y = Render2D::UI::kOverflowVisible};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1 mixed baseline/bottom ----------------------------------------------
    {
        const std::array<InlineBox, 3> atoms{{
            atom(16.F, 16.F, 0.F,  Render2D::UI::kVerticalAlignBottom),   // icon
            atom(48.F, 16.F, 12.F, Render2D::UI::kVerticalAlignBaseline), // text run
            atom(8.F,  8.F,  6.F,  Render2D::UI::kVerticalAlignBaseline), // small icon
        }};
        std::array<CoreTransform, 3> xf{};
        std::array<CoreBounds, 3> bounds{};
        float content_height = -1.F;
        const auto r = InlineLayout::run({.world_x = 10.F, .world_y = 20.F, .width = 200.F},
                                         std::span<const InlineBox>(atoms),
                                         std::span<CoreTransform>(xf),
                                         std::span<CoreBounds>(bounds),
                                         content_height);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.read_count, 3U);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 3U);
        // line height = 16 (max height), baseline = 12 (max baseline ascent)
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 10.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 20.F)); // bottom: 20 + 16 - 16
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 26.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 20.F)); // baseline: 20 + 12 - 12
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 74.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 26.F)); // baseline: 20 + 12 - 6
        R2D_TEST_CHECK(ctx, approx(content_height, 16.F));
        R2D_TEST_CHECK_EQ(ctx, bounds[1].source_id, 1U);
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 48.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 16.F));
    }

    // --- S2 greedy wrap ---------------------------------------------------------
    {
        const std::array<InlineBox, 4> atoms{{
            atom(40.F, 10.F, 8.F, Render2D::UI::kVerticalAlignBaseline),
            atom(40.F, 10.F, 8.F, Render2D::UI::kVerticalAlignBaseline),
            atom(40.F, 10.F, 8.F, Render2D::UI::kVerticalAlignBaseline),
            atom(40.F, 10.F, 8.F, Render2D::UI::kVerticalAlignBaseline),
        }};
        std::array<CoreTransform, 4> xf{};
        std::array<CoreBounds, 4> bounds{};
        float content_height = -1.F;
        const auto r = InlineLayout::run({.world_x = 0.F, .world_y = 0.F, .width = 100.F},
                                         std::span<const InlineBox>(atoms),
                                         std::span<CoreTransform>(xf),
                                         std::span<CoreBounds>(bounds),
                                         content_height);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 40.F)); // same line
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 0.F));  // wrapped
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 10.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_x, 40.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 10.F));
        R2D_TEST_CHECK(ctx, approx(content_height, 20.F));
    }

    // --- S3 oversized atom ------------------------------------------------------
    {
        const std::array<InlineBox, 2> atoms{{
            atom(150.F, 10.F, 8.F, Render2D::UI::kVerticalAlignBaseline),
            atom(20.F,  10.F, 8.F, Render2D::UI::kVerticalAlignBaseline),
        }};
        std::array<CoreTransform, 2> xf{};
        std::array<CoreBounds, 2> bounds{};
        float content_height = -1.F;
        const auto r = InlineLayout::run({.world_x = 0.F, .world_y = 0.F, .width = 100.F},
                                         std::span<const InlineBox>(atoms),
                                         std::span<CoreTransform>(xf),
                                         std::span<CoreBounds>(bounds),
                                         content_height);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 0.F));  // overflows its line
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 150.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 10.F)); // pushed to line 2
        R2D_TEST_CHECK(ctx, approx(content_height, 20.F));
    }

    // --- S4 top/middle in a tall line -------------------------------------------
    {
        const std::array<InlineBox, 3> atoms{{
            atom(10.F, 20.F, 0.F, Render2D::UI::kVerticalAlignBottom),
            atom(10.F, 10.F, 0.F, Render2D::UI::kVerticalAlignMiddle),
            atom(10.F, 8.F,  0.F, Render2D::UI::kVerticalAlignTop),
        }};
        std::array<CoreTransform, 3> xf{};
        std::array<CoreBounds, 3> bounds{};
        float content_height = -1.F;
        const auto r = InlineLayout::run({.world_x = 0.F, .world_y = 5.F, .width = 100.F},
                                         std::span<const InlineBox>(atoms),
                                         std::span<CoreTransform>(xf),
                                         std::span<CoreBounds>(bounds),
                                         content_height);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 5.F));  // bottom: 5 + 20 - 20
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 10.F)); // middle: 5 + (20-10)/2
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 5.F));  // top: line top
        R2D_TEST_CHECK(ctx, approx(content_height, 20.F));
    }

    // --- S5 empty + guards -------------------------------------------------------
    {
        std::array<InlineBox, 1> atoms{{atom(10.F, 10.F, 0.F, Render2D::UI::kVerticalAlignTop)}};
        std::array<CoreTransform, 1> xf{};
        std::array<CoreBounds, 1> bounds{};
        float content_height = -1.F;
        const auto empty = InlineLayout::run({.world_x = 0.F, .world_y = 0.F, .width = 100.F},
                                             std::span<const InlineBox>{},
                                             std::span<CoreTransform>{},
                                             std::span<CoreBounds>{},
                                             content_height);
        R2D_TEST_CHECK_EQ(ctx, empty.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, empty.read_count, 0U);
        R2D_TEST_CHECK(ctx, approx(content_height, 0.F));

        const auto bad = InlineLayout::run({.world_x = 0.F, .world_y = 0.F, .width = 100.F},
                                           std::span<const InlineBox>(atoms),
                                           std::span<CoreTransform>{},
                                           std::span<CoreBounds>(bounds),
                                           content_height);
        R2D_TEST_CHECK_EQ(ctx, bad.code, Render2D::SystemStatusCode::InvalidInput);
        const auto bad_w = InlineLayout::run({.world_x = 0.F, .world_y = 0.F, .width = -1.F},
                                             std::span<const InlineBox>(atoms),
                                             std::span<CoreTransform>(xf),
                                             std::span<CoreBounds>(bounds),
                                             content_height);
        R2D_TEST_CHECK_EQ(ctx, bad_w.code, Render2D::SystemStatusCode::InvalidInput);
    }

    // --- S6 display:inline exits the block stack ---------------------------------
    {
        constexpr U32 kN = 4U; // root, block a, inline b, block c
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            autoBox(), px(50.F, 10.F), px(50.F, 50.F), px(50.F, 10.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            mode(Render2D::UI::kDisplayBlock), mode(Render2D::UI::kDisplayBlock),
            mode(Render2D::UI::kDisplayInline), mode(Render2D::UI::kDisplayBlock)}};
        const std::array<Padding<Provider, Dim>, kN> pads{};
        const std::array<Margin<Provider, Dim>, kN> margins{};
        const std::array<Border<Provider, Dim>, kN> borders{};
        const std::array<Offset<Provider, Dim>, kN> offsets{};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 6UZ * kN> scratch{};
        const auto r = Layout::run(std::span<const U32>(parents),
                                   std::span<const BoxSize<Provider, Dim>>(boxes),
                                   std::span<const Padding<Provider, Dim>>(pads),
                                   std::span<const Margin<Provider, Dim>>(margins),
                                   std::span<const Border<Provider, Dim>>(borders),
                                   std::span<const LayoutMode<Provider, Dim>>(modes),
                                   std::span<const Offset<Provider, Dim>>(offsets),
                                   std::span<const float>{},
                                   std::span<const Render2D::UI::IntrinsicSize>{},
                                   std::span<const float>{},
                                   {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 200.F},
                                   std::span<CoreTransform>(xf),
                                   std::span<CoreBounds>(bounds),
                                   std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // root auto height counts only the two block children (10 + 10)
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 20.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 0.F));  // block a
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 10.F)); // inline b at the flow position
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 10.F)); // block c: cursor NOT advanced by b
    }

    // --- S7 content_heights_ overrides auto height --------------------------------
    {
        constexpr U32 kN = 4U; // root, ch1 (auto, measured 42), ch2 (auto, stacks), grandchild (h7)
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 2U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            autoBox(), autoBox(), autoBox(), px(50.F, 7.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            mode(Render2D::UI::kDisplayBlock), mode(Render2D::UI::kDisplayBlock),
            mode(Render2D::UI::kDisplayBlock), mode(Render2D::UI::kDisplayBlock)}};
        const std::array<Padding<Provider, Dim>, kN> pads{};
        const std::array<Margin<Provider, Dim>, kN> margins{};
        const std::array<Border<Provider, Dim>, kN> borders{};
        const std::array<Offset<Provider, Dim>, kN> offsets{};
        const std::array<float, kN> content_heights{{-1.F, 42.F, -1.F, -1.F}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 6UZ * kN> scratch{};
        const auto r = Layout::run(std::span<const U32>(parents),
                                   std::span<const BoxSize<Provider, Dim>>(boxes),
                                   std::span<const Padding<Provider, Dim>>(pads),
                                   std::span<const Margin<Provider, Dim>>(margins),
                                   std::span<const Border<Provider, Dim>>(borders),
                                   std::span<const LayoutMode<Provider, Dim>>(modes),
                                   std::span<const Offset<Provider, Dim>>(offsets),
                                   std::span<const float>(content_heights),
                                   std::span<const Render2D::UI::IntrinsicSize>{},
                                   std::span<const float>{},
                                   {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 200.F},
                                   std::span<CoreTransform>(xf),
                                   std::span<CoreBounds>(bounds),
                                   std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 42.F));      // measured content wins
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 7.F));       // negative entry: stack sum
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 49.F));      // 42 + 7
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 42.F));     // stacks after ch1

        // wrong-size content_heights_ is rejected
        const std::array<float, 1> short_ch{{1.F}};
        const auto bad = Layout::run(std::span<const U32>(parents),
                                     std::span<const BoxSize<Provider, Dim>>(boxes),
                                     std::span<const Padding<Provider, Dim>>(pads),
                                     std::span<const Margin<Provider, Dim>>(margins),
                                     std::span<const Border<Provider, Dim>>(borders),
                                     std::span<const LayoutMode<Provider, Dim>>(modes),
                                     std::span<const Offset<Provider, Dim>>(offsets),
                                     std::span<const float>(short_ch),
                                     std::span<const Render2D::UI::IntrinsicSize>{},
                                     std::span<const float>{},
                                     {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 200.F},
                                     std::span<CoreTransform>(xf),
                                     std::span<CoreBounds>(bounds),
                                     std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, bad.code, Render2D::SystemStatusCode::InvalidInput);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.inline_layout: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
