// render2d.ui.flex_spec -- decision #33 flex details: box-model consumption
// (padding/border/box-sizing/margins), CSS freeze-and-redistribute for
// grow/shrink, align-content, and first-baseline alignment.
//
// S1: box-sizing domain. Item width px 50 + padding 5/5 + border 2/2.
//     content-box -> border-box width 50+10+4=64; border-box -> 50.
// S2: margins take part in the free-space math (no collapsing in flex).
// S3: shrink freeze-and-redistribute (A clamped at min, B/C re-split).
// S4: grow freeze-and-redistribute (A clamped at max, B absorbs the rest).
// S5: sum of grow factors < 1 distributes only that fraction of the free space.
// S6: align-content {stretch,start,center,end,space-between} over two lines.
// S7: first-baseline alignment from host-fed baselines; no baselines -> start.
// S8: span/scratch size guards -> InvalidInput.

#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Render2D::Usize;
using Flex = Render2D::UI::FlexLayoutSystem<Provider, Dim>;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;
using Render2D::UI::BoxSize;
using Render2D::UI::Border;
using Render2D::UI::FlexContainer;
using Render2D::UI::FlexItem;
using Render2D::UI::LayoutMode;
using Render2D::UI::Margin;
using Render2D::UI::Padding;

BoxSize<Provider, Dim> pxBox(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx};
}
FlexItem<Provider, Dim> item(float grow_, float shrink_) noexcept
{
    return {.grow = grow_, .shrink = shrink_, .basis = -1.F, .align_self = Render2D::UI::kAlignAuto, .order = 0U};
}
Padding<Provider, Dim> noPadding() noexcept { return {.top = 0.F, .right = 0.F, .bottom = 0.F, .left = 0.F}; }
Margin<Provider, Dim> noMargin() noexcept { return {.top = 0.F, .right = 0.F, .bottom = 0.F, .left = 0.F}; }
LayoutMode<Provider, Dim> boxMode(U32 box_sizing_) noexcept
{
    return {.display = Render2D::UI::kDisplayBlock, .position = Render2D::UI::kPositionStatic,
            .box_sizing = box_sizing_, .overflow_x = Render2D::UI::kOverflowVisible,
            .overflow_y = Render2D::UI::kOverflowVisible};
}
bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }

FlexContainer<Provider, Dim> container(U32 wrap_, U32 align_items_, U32 align_content_) noexcept
{
    return {.direction = Render2D::UI::kFlexRow, .justify = Render2D::UI::kJustifyStart,
            .align_items = align_items_, .wrap = wrap_,
            .gap_main = 0.F, .gap_cross = 0.F, .align_content = align_content_};
}

// One-call runner for the common row/nowrap/pad-less case. Returns code.
template<Usize kN>
Render2D::SystemResult runFlex(
    const FlexContainer<Provider, Dim>& container_,
    const Flex::ContentRect& rect_,
    const std::array<BoxSize<Provider, Dim>, kN>& boxes_,
    const std::array<FlexItem<Provider, Dim>, kN>& items_,
    const std::array<Padding<Provider, Dim>, kN>& pads_,
    const std::array<Margin<Provider, Dim>, kN>& margins_,
    std::span<const Border<Provider, Dim>> borders_,
    std::span<const LayoutMode<Provider, Dim>> modes_,
    std::span<const float> baselines_,
    std::array<CoreTransform, kN>& xf_,
    std::array<CoreBounds, kN>& bounds_,
    std::array<float, 5UZ * kN>& scratch_) noexcept
{
    return Flex::run(container_, rect_,
                     std::span<const BoxSize<Provider, Dim>>(boxes_),
                     std::span<const FlexItem<Provider, Dim>>(items_),
                     std::span<const Padding<Provider, Dim>>(pads_),
                     std::span<const Margin<Provider, Dim>>(margins_),
                     borders_, modes_, baselines_,
                     std::span<CoreTransform>(xf_), std::span<CoreBounds>(bounds_),
                     std::span<float>(scratch_));
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1: box-sizing domain ------------------------------------------------
    {
        constexpr U32 kN = 2U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 100.F};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(50.F, 20.F), pxBox(50.F, 20.F)};
        const std::array<FlexItem<Provider, Dim>, kN> items{item(0.F, 0.F), item(0.F, 0.F)};
        const std::array<Padding<Provider, Dim>, kN> pads{
            Padding<Provider, Dim>{.top = 0.F, .right = 5.F, .bottom = 0.F, .left = 5.F},
            Padding<Provider, Dim>{.top = 0.F, .right = 5.F, .bottom = 0.F, .left = 5.F}};
        const std::array<Margin<Provider, Dim>, kN> margins{noMargin(), noMargin()};
        const std::array<Border<Provider, Dim>, kN> borders{
            Border<Provider, Dim>{.width_top = 0.F, .width_right = 2.F, .width_bottom = 0.F, .width_left = 2.F,
                                  .color_rgba8 = 0U, .style = Render2D::UI::kBorderStyleSolid, .dash_len = 0.F},
            Border<Provider, Dim>{.width_top = 0.F, .width_right = 2.F, .width_bottom = 0.F, .width_left = 2.F,
                                  .color_rgba8 = 0U, .style = Render2D::UI::kBorderStyleSolid, .dash_len = 0.F}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{
            boxMode(Render2D::UI::kBoxSizingContentBox), boxMode(Render2D::UI::kBoxSizingBorderBox)};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        const auto r = runFlex(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignStart,
                                         Render2D::UI::kAlignContentStretch),
                               rect, boxes, items, pads, margins,
                               std::span<const Border<Provider, Dim>>(borders),
                               std::span<const LayoutMode<Provider, Dim>>(modes),
                               std::span<const float>{}, xf, bounds, scratch);

        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 64.F)); // content-box: 50 + pad 10 + border 4
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 50.F)); // border-box: 50 already spans the border box
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 64.F));
    }

    // --- S2: margins consume free space ---------------------------------------
    {
        constexpr U32 kN = 2U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 100.F};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(50.F, 20.F), pxBox(50.F, 20.F)};
        const std::array<FlexItem<Provider, Dim>, kN> items{item(0.F, 0.F), item(0.F, 0.F)};
        const std::array<Padding<Provider, Dim>, kN> pads{noPadding(), noPadding()};
        const std::array<Margin<Provider, Dim>, kN> margins{
            Margin<Provider, Dim>{.top = 0.F, .right = 50.F, .bottom = 0.F, .left = 0.F}, noMargin()};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        const auto r = runFlex(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignStart,
                                         Render2D::UI::kAlignContentStretch),
                               rect, boxes, items, pads, margins,
                               std::span<const Border<Provider, Dim>>{},
                               std::span<const LayoutMode<Provider, Dim>>{},
                               std::span<const float>{}, xf, bounds, scratch);

        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 50.F)); // margin is outside the border box
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 100.F)); // 50 border box + 50 margin
    }

    // --- S3: shrink freeze-and-redistribute ------------------------------------
    {
        constexpr U32 kN = 3U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 50.F};
        std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(100.F, 50.F), pxBox(100.F, 50.F), pxBox(100.F, 50.F)};
        boxes[0].min_w = 40.F;
        const std::array<FlexItem<Provider, Dim>, kN> items{item(0.F, 1.F), item(0.F, 1.F), item(0.F, 1.F)};
        const std::array<Padding<Provider, Dim>, kN> pads{noPadding(), noPadding(), noPadding()};
        const std::array<Margin<Provider, Dim>, kN> margins{noMargin(), noMargin(), noMargin()};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        const auto r = runFlex(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignStart,
                                         Render2D::UI::kAlignContentStretch),
                               rect, boxes, items, pads, margins,
                               std::span<const Border<Provider, Dim>>{},
                               std::span<const LayoutMode<Provider, Dim>>{},
                               std::span<const float>{}, xf, bounds, scratch);

        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // pass 1: deficit 200 split evenly -> 33.3 each, A clamps to min 40
        // and freezes; pass 2: remaining -140 re-split between B and C -> 30.
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 40.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 30.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 30.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 40.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 70.F));
    }

    // --- S4: grow freeze-and-redistribute --------------------------------------
    {
        constexpr U32 kN = 2U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 50.F};
        std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(50.F, 50.F), pxBox(50.F, 50.F)};
        boxes[0].max_w = 60.F;
        const std::array<FlexItem<Provider, Dim>, kN> items{item(1.F, 0.F), item(1.F, 0.F)};
        const std::array<Padding<Provider, Dim>, kN> pads{noPadding(), noPadding()};
        const std::array<Margin<Provider, Dim>, kN> margins{noMargin(), noMargin()};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        const auto r = runFlex(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignStart,
                                         Render2D::UI::kAlignContentStretch),
                               rect, boxes, items, pads, margins,
                               std::span<const Border<Provider, Dim>>{},
                               std::span<const LayoutMode<Provider, Dim>>{},
                               std::span<const float>{}, xf, bounds, scratch);

        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // pass 1: +50 each -> A clamps to max 60 and freezes;
        // pass 2: remaining 90 goes to B alone -> 140.
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 60.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 140.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 60.F));
    }

    // --- S5: sum of grow factors < 1 -------------------------------------------
    {
        constexpr U32 kN = 2U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 50.F};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(0.F, 50.F), pxBox(0.F, 50.F)};
        std::array<FlexItem<Provider, Dim>, kN> items{item(0.25F, 0.F), item(0.25F, 0.F)};
        items[0].basis = 0.F;
        items[1].basis = 0.F;
        const std::array<Padding<Provider, Dim>, kN> pads{noPadding(), noPadding()};
        const std::array<Margin<Provider, Dim>, kN> margins{noMargin(), noMargin()};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        const auto r = runFlex(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignStart,
                                         Render2D::UI::kAlignContentStretch),
                               rect, boxes, items, pads, margins,
                               std::span<const Border<Provider, Dim>>{},
                               std::span<const LayoutMode<Provider, Dim>>{},
                               std::span<const float>{}, xf, bounds, scratch);

        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // only 0.5 of the 200 free is distributed: each gets 50, 100 stays leftover.
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 50.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 50.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 50.F));
    }

    // --- S6: align-content over two wrapped lines ------------------------------
    {
        constexpr U32 kN = 4U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 160.F};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(80.F, 30.F), pxBox(80.F, 30.F),
                                                           pxBox(80.F, 30.F), pxBox(80.F, 30.F)};
        const std::array<FlexItem<Provider, Dim>, kN> items{item(0.F, 0.F), item(0.F, 0.F), item(0.F, 0.F), item(0.F, 0.F)};
        const std::array<Padding<Provider, Dim>, kN> pads{noPadding(), noPadding(), noPadding(), noPadding()};
        const std::array<Margin<Provider, Dim>, kN> margins{noMargin(), noMargin(), noMargin(), noMargin()};
        // two lines of cross 30 each, free cross = 100.
        const struct AlignContentCase { U32 mode; float line1_y; float line2_y; } cases[] = {
            {.mode = Render2D::UI::kAlignContentStretch, .line1_y = 0.F, .line2_y = 80.F},   // +50 per line
            {.mode = Render2D::UI::kAlignContentStart, .line1_y = 0.F, .line2_y = 30.F},
            {.mode = Render2D::UI::kAlignContentCenter, .line1_y = 50.F, .line2_y = 80.F},
            {.mode = Render2D::UI::kAlignContentEnd, .line1_y = 100.F, .line2_y = 130.F},
            {.mode = Render2D::UI::kAlignContentSpaceBetween, .line1_y = 0.F, .line2_y = 130.F},
        };
        for (const auto& c : cases) {
            std::array<CoreTransform, kN> xf{};
            std::array<CoreBounds, kN> bounds{};
            std::array<float, 5UZ * kN> scratch{};
            const auto r = runFlex(container(Render2D::UI::kFlexWrap, Render2D::UI::kAlignStart, c.mode),
                                   rect, boxes, items, pads, margins,
                                   std::span<const Border<Provider, Dim>>{},
                                   std::span<const LayoutMode<Provider, Dim>>{},
                                   std::span<const float>{}, xf, bounds, scratch);
            R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
            R2D_TEST_CHECK(ctx, approx(xf[0].position_y, c.line1_y));
            R2D_TEST_CHECK(ctx, approx(xf[2].position_y, c.line2_y));
        }
    }

    // --- S7: first-baseline alignment ------------------------------------------
    {
        constexpr U32 kN = 2U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 100.F};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(50.F, 40.F), pxBox(50.F, 20.F)};
        const std::array<FlexItem<Provider, Dim>, kN> items{item(0.F, 0.F), item(0.F, 0.F)};
        const std::array<Padding<Provider, Dim>, kN> pads{noPadding(), noPadding()};
        const std::array<Margin<Provider, Dim>, kN> margins{noMargin(), noMargin()};
        const std::array<float, kN> baselines{30.F, 10.F};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        const auto r = runFlex(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignBaseline,
                                         Render2D::UI::kAlignContentStretch),
                               rect, boxes, items, pads, margins,
                               std::span<const Border<Provider, Dim>>{},
                               std::span<const LayoutMode<Provider, Dim>>{},
                               std::span<const float>(baselines), xf, bounds, scratch);

        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // line ascent = max baseline 30: A sits at 30-30=0, B at 30-10=20.
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 20.F));

        // no baseline span -> baseline alignment collapses to start.
        std::array<CoreTransform, kN> xf2{};
        std::array<CoreBounds, kN> bounds2{};
        std::array<float, 5UZ * kN> scratch2{};
        const auto r2 = runFlex(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignBaseline,
                                          Render2D::UI::kAlignContentStretch),
                                rect, boxes, items, pads, margins,
                                std::span<const Border<Provider, Dim>>{},
                                std::span<const LayoutMode<Provider, Dim>>{},
                                std::span<const float>{}, xf2, bounds2, scratch2);
        R2D_TEST_CHECK_EQ(ctx, r2.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf2[1].position_y, 0.F));
    }

    // --- S8: guards -------------------------------------------------------------
    {
        constexpr U32 kN = 2U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 50.F};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(10.F, 10.F), pxBox(10.F, 10.F)};
        const std::array<FlexItem<Provider, Dim>, kN> items{item(0.F, 0.F), item(0.F, 0.F)};
        const std::array<Padding<Provider, Dim>, kN> pads{noPadding(), noPadding()};
        const std::array<Margin<Provider, Dim>, kN> margins{noMargin(), noMargin()};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        // wrong paddings span size
        {
            const std::array<Padding<Provider, Dim>, 1> short_pads{noPadding()};
            const auto r = Flex::run(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignStart,
                                               Render2D::UI::kAlignContentStretch),
                                     rect,
                                     std::span<const BoxSize<Provider, Dim>>(boxes),
                                     std::span<const FlexItem<Provider, Dim>>(items),
                                     std::span<const Padding<Provider, Dim>>(short_pads),
                                     std::span<const Margin<Provider, Dim>>(margins),
                                     std::span<const Border<Provider, Dim>>{},
                                     std::span<const LayoutMode<Provider, Dim>>{},
                                     std::span<const float>{},
                                     std::span<CoreTransform>(xf), std::span<CoreBounds>(bounds),
                                     std::span<float>(scratch));
            R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::InvalidInput);
        }
        // short scratch
        {
            std::array<float, 5UZ * kN - 1UZ> short_scratch{};
            const auto r = Flex::run(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignStart,
                                               Render2D::UI::kAlignContentStretch),
                                     rect,
                                     std::span<const BoxSize<Provider, Dim>>(boxes),
                                     std::span<const FlexItem<Provider, Dim>>(items),
                                     std::span<const Padding<Provider, Dim>>(pads),
                                     std::span<const Margin<Provider, Dim>>(margins),
                                     std::span<const Border<Provider, Dim>>{},
                                     std::span<const LayoutMode<Provider, Dim>>{},
                                     std::span<const float>{},
                                     std::span<CoreTransform>(xf), std::span<CoreBounds>(bounds),
                                     std::span<float>(short_scratch));
            R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::InvalidInput);
        }
        // non-empty optional span with the wrong size
        {
            const std::array<Border<Provider, Dim>, 1> short_borders{
                Border<Provider, Dim>{.width_top = 0.F, .width_right = 0.F, .width_bottom = 0.F, .width_left = 0.F,
                                      .color_rgba8 = 0U, .style = Render2D::UI::kBorderStyleNone, .dash_len = 0.F}};
            const auto r = Flex::run(container(Render2D::UI::kFlexNoWrap, Render2D::UI::kAlignStart,
                                               Render2D::UI::kAlignContentStretch),
                                     rect,
                                     std::span<const BoxSize<Provider, Dim>>(boxes),
                                     std::span<const FlexItem<Provider, Dim>>(items),
                                     std::span<const Padding<Provider, Dim>>(pads),
                                     std::span<const Margin<Provider, Dim>>(margins),
                                     std::span<const Border<Provider, Dim>>(short_borders),
                                     std::span<const LayoutMode<Provider, Dim>>{},
                                     std::span<const float>{},
                                     std::span<CoreTransform>(xf), std::span<CoreBounds>(bounds),
                                     std::span<float>(scratch));
            R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::InvalidInput);
        }
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.flex_spec: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
