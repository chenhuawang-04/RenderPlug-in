// render2d.ui.block_flow -- CSS block-flow correctness (decision #30):
// border widths as layout inputs, box_sizing domains, and vertical margin
// collapsing (CSS 2.1 section 8.3.1).
//
// S1 border participates (content-box): px width is the CONTENT; the border
//    box grows by padding + border; children offset by border + padding.
// S2 border-box sizing: px width/height set the border box directly.
// S3 sibling margin collapsing: max for same sign, sum for mixed, larger
//    negative wins for two negatives.
// S4 parent/first-child top collapsing: folded when nothing separates the
//    parent's top; blocked by a top border.
// S5 parent/last-child bottom collapsing: escapes out of an auto-height
//    parent, observable through the grandparent's stacking.
// S6 collapse-through empty box: its top+bottom margins join the sibling
//    chain; it keeps a zero border box.
// S7 BFC (overflow:hidden) blocks parent-child collapsing.
// S8 percent height against a definite parent content height, in both
//    box-sizing domains.
// S9 guards: wrong-size borders / short scratch are rejected.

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
BoxSize<Provider, Dim> autoH(float h_) noexcept // fill width, px height
{
    auto b = autoBox();
    b.height = h_;
    b.height_mode = UI::kSizePx;
    return b;
}
Padding<Provider, Dim> pad(float v_) noexcept { return {.top = v_, .right = v_, .bottom = v_, .left = v_}; }
Padding<Provider, Dim> noPad() noexcept { return pad(0.F); }
Margin<Provider, Dim> marTB(float t_, float b_) noexcept { return {.top = t_, .right = 0.F, .bottom = b_, .left = 0.F}; }
Margin<Provider, Dim> noMar() noexcept { return marTB(0.F, 0.F); }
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
LayoutMode<Provider, Dim> blockMode() noexcept
{
    return {.display = UI::kDisplayBlock, .position = UI::kPositionStatic,
            .box_sizing = UI::kBoxSizingContentBox, .overflow_x = UI::kOverflowVisible,
            .overflow_y = UI::kOverflowVisible};
}

// One-call convenience: run layout over a fully specified flat tree.
template<Render2D::Usize N>
Render2D::SystemResult flow(const std::array<U32, N>& parents_,
                            const std::array<BoxSize<Provider, Dim>, N>& boxes_,
                            const std::array<Padding<Provider, Dim>, N>& pads_,
                            const std::array<Margin<Provider, Dim>, N>& margins_,
                            const std::array<Border<Provider, Dim>, N>& borders_,
                            const std::array<LayoutMode<Provider, Dim>, N>& modes_,
                            Layout::Viewport viewport_,
                            std::array<CoreTransform, N>& xf_,
                            std::array<CoreBounds, N>& bounds_)
{
    const std::array<Offset<Provider, Dim>, N> offsets{};
    std::array<float, 6UZ * N> scratch{};
    return Layout::run(std::span<const U32>(parents_),
                       std::span<const BoxSize<Provider, Dim>>(boxes_),
                       std::span<const Padding<Provider, Dim>>(pads_),
                       std::span<const Margin<Provider, Dim>>(margins_),
                       std::span<const Border<Provider, Dim>>(borders_),
                       std::span<const LayoutMode<Provider, Dim>>(modes_),
                       std::span<const Offset<Provider, Dim>>(offsets),
                       std::span<const float>{},
                       std::span<const UI::IntrinsicSize>{},
                       std::span<const float>{},
                       viewport_,
                       std::span<CoreTransform>(xf_),
                       std::span<CoreBounds>(bounds_),
                       std::span<float>(scratch));
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1 border participates (content-box) ----------------------------------
    {
        constexpr U32 kN = 2U; // root(pad10, bor5) > child(px 100x20)
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{autoBox(), px(100.F, 20.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{pad(10.F), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{bor(5.F), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode()}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes,
                            {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F}, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 200.F)); // fill: border box = viewport
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 50.F));  // 20 content + 20 pad + 10 border
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 15.F)); // root border.left + pad.left
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 15.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 100.F)); // px = content (content-box)
    }

    // --- S2 border-box sizing ---------------------------------------------------
    {
        constexpr U32 kN = 2U; // root(px 100x40 border-box, pad10, bor5) > child
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{px(100.F, 40.F), px(50.F, 10.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{pad(10.F), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{bor(5.F), noBor()}};
        std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode()}};
        modes[0].box_sizing = UI::kBoxSizingBorderBox;
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes,
                            {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F}, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 100.F)); // px sets the BORDER box
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 40.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 15.F)); // content box still inset by border+pad
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 15.F));
    }

    // --- S3 sibling margin collapsing -------------------------------------------
    {
        // A(h20, b+20) B(h20, t+30 b-10) C(h20, t+20 b-5) D(h20, t-8 b-8)
        constexpr U32 kN = 5U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{autoBox(), autoH(20.F), autoH(20.F), autoH(20.F), autoH(20.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad(), noPad(), noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{
            noMar(), marTB(0.F, 20.F), marTB(30.F, -10.F), marTB(20.F, -5.F), marTB(-8.F, -8.F)}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor(), noBor(), noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode(), blockMode(), blockMode(), blockMode()}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes,
                            {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 0.F}, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 50.F));  // 20 + max(20, 30)
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 80.F));  // 70 + (-10 + 20)
        R2D_TEST_CHECK(ctx, approx(xf[4].position_y, 92.F));  // 100 + max-negative(-5, -8)
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 112.F));  // D's bottom; D's bottom margin escapes
    }

    // --- S4 parent/first-child top collapsing -----------------------------------
    {
        // case 1: nothing separates -> root margin 20 collapses with child's 30
        constexpr U32 kN = 2U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{autoBox(), autoH(10.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{marTB(20.F, 0.F), marTB(30.F, 0.F)}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode()}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        auto r = flow(parents, boxes, pads, margins, borders, modes,
                      {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 0.F}, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 30.F)); // collapsed chain above the root
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 30.F)); // child: no extra gap inside
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 10.F));

        // case 2: a top border separates -> child margin counts inside
        const std::array<Border<Provider, Dim>, kN> borders2{{bor(5.F), noBor()}};
        r = flow(parents, boxes, pads, margins, borders2, modes,
                 {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 0.F}, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 20.F)); // own margin only
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 55.F)); // 20 + 5 border.top + 30 margin
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 50.F));  // 10 + 30 + 5+5 border
    }

    // --- S5 parent/last-child bottom collapsing ----------------------------------
    {
        // GP > P(auto, b+25) > C(h10, b+15); S(h5) stacks after the folded chain
        constexpr U32 kN = 4U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 1U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{autoBox(), autoBox(), autoH(10.F), autoH(5.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad(), noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), marTB(0.F, 25.F), marTB(0.F, 15.F), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor(), noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode(), blockMode(), blockMode()}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes,
                            {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 0.F}, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 10.F)); // C's bottom margin escaped
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 35.F)); // 10 + max(25, 15)
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 40.F));  // 10 + 25 + 5
    }

    // --- S6 collapse-through empty box -------------------------------------------
    {
        // A(h10, b+20), E(empty, t+15 b+25), B(h10, t+30) -> chain folds to 30
        constexpr U32 kN = 4U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{autoBox(), autoH(10.F), autoBox(), autoH(10.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad(), noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), marTB(0.F, 20.F), marTB(15.F, 25.F), marTB(30.F, 0.F)}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor(), noBor(), noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode(), blockMode(), blockMode()}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes,
                            {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 0.F}, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 0.F));   // collapse-through: zero border box
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 35.F)); // sits in the folded margin band
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 40.F)); // 10 + max(20, 15, 25, 30)
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 50.F));
    }

    // --- S7 BFC blocks parent-child collapsing -----------------------------------
    {
        constexpr U32 kN = 2U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{autoBox(), autoH(10.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{marTB(20.F, 0.F), marTB(30.F, 0.F)}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor()}};
        std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode()}};
        modes[0].overflow_x = UI::kOverflowHidden; // BFC
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes,
                            {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 0.F}, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 20.F)); // own margin only
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 50.F)); // child margin trapped inside
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 40.F));  // 30 + 10
    }

    // --- S8 percent height + box-sizing domains -----------------------------------
    {
        // root(px h100 content-box, bor10) > c1(50% content-box) + c2(50% border-box)
        constexpr U32 kN = 3U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U}};
        std::array<BoxSize<Provider, Dim>, kN> boxes{{px(100.F, 100.F), autoBox(), autoBox()}};
        boxes[1].height = 0.5F;
        boxes[1].height_mode = UI::kSizePercent;
        boxes[2].height = 0.5F;
        boxes[2].height_mode = UI::kSizePercent;
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{bor(10.F), noBor(), noBor()}};
        std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode(), blockMode()}};
        modes[2].box_sizing = UI::kBoxSizingBorderBox;
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const auto r = flow(parents, boxes, pads, margins, borders, modes,
                            {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 0.F}, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 120.F)); // 100 content + 20 border
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 50.F));  // 50% of parent content 100
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 50.F));  // 50% sets the border box
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 10.F)); // root border.top
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 60.F));
    }

    // --- S9 guards ------------------------------------------------------------------
    {
        constexpr U32 kN = 2U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{autoBox(), autoH(10.F)}};
        const std::array<Padding<Provider, Dim>, kN> pads{{noPad(), noPad()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar()}};
        const std::array<Border<Provider, Dim>, kN> borders{{noBor(), noBor()}};
        const std::array<Border<Provider, Dim>, 1U> short_borders{{noBor()}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{blockMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        const Layout::Viewport vp{.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 0.F};

        std::array<float, 6UZ * kN> scratch{};
        const auto bad_borders = Layout::run(
            std::span<const U32>(parents), std::span<const BoxSize<Provider, Dim>>(boxes),
            std::span<const Padding<Provider, Dim>>(pads), std::span<const Margin<Provider, Dim>>(margins),
            std::span<const Border<Provider, Dim>>(short_borders),
            std::span<const LayoutMode<Provider, Dim>>(modes), std::span<const Offset<Provider, Dim>>(offsets),
            std::span<const float>{}, std::span<const UI::IntrinsicSize>{}, std::span<const float>{}, vp, std::span<CoreTransform>(xf), std::span<CoreBounds>(bounds),
            std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, bad_borders.code, Render2D::SystemStatusCode::InvalidInput);

        std::array<float, 5UZ> short_scratch{};
        const auto bad_scratch = Layout::run(
            std::span<const U32>(parents), std::span<const BoxSize<Provider, Dim>>(boxes),
            std::span<const Padding<Provider, Dim>>(pads), std::span<const Margin<Provider, Dim>>(margins),
            std::span<const Border<Provider, Dim>>(borders),
            std::span<const LayoutMode<Provider, Dim>>(modes), std::span<const Offset<Provider, Dim>>(offsets),
            std::span<const float>{}, std::span<const UI::IntrinsicSize>{}, std::span<const float>{}, vp, std::span<CoreTransform>(xf), std::span<CoreBounds>(bounds),
            std::span<float>(short_scratch));
        R2D_TEST_CHECK_EQ(ctx, bad_scratch.code, Render2D::SystemStatusCode::InvalidInput);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.block_flow: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
