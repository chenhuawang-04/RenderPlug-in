// render2d.ui.flex_wrap -- multi-line flex (wrap) and flex-shrink.
//
// Scenario 1 (wrap): container 200x100 at (10,20), row, wrap, gap_main 10,
// gap_cross 5. Four items, px 80 wide; heights 30/30/40/40. Line 1 = {A,B}
// (80+10+80=170, a third 80 would exceed 200), line 2 = {C,D}. Line crosses:
// max(30,30)=30 and max(40,40)=40. align-content defaults to STRETCH (CSS
// initial), so the free cross 100-30-40-5=25 is split between the two lines
// (+12.5 each) -> line 2 starts at 20+42.5+5=67.5.
//
// Scenario 2 (shrink, nowrap): container 200, three items px 100, shrink 1 ->
// overflow 100 split evenly (scaled factors 100/100/100) -> 66.67 each.
//
// Scenario 3 (weighted shrink + min clamp + CSS freeze-and-redistribute):
// A px 100 shrink 1, B px 100 shrink 3 with min_w 50, C px 100 shrink 0.
// First pass splits the overflow 100 as 1:3 (A -25 -> 75, B -75 -> 25 ->
// clamped to min 50 and FROZEN); the unabsorbed -25 is then redistributed
// to the surviving flexible items -> A 50. Final: A 50, B 50, C 100.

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
using Flex = Render2D::UI::FlexLayoutSystem<Provider, Dim>;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;
using Render2D::UI::BoxSize;
using Render2D::UI::FlexItem;

BoxSize<Provider, Dim> pxBox(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx};
}
FlexItem<Provider, Dim> item(float grow_, float shrink_) noexcept
{
    return {.grow = grow_, .shrink = shrink_, .basis = -1.F, .align_self = Render2D::UI::kAlignAuto, .order = 0U};
}
bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

Render2D::UI::FlexContainer<Provider, Dim> container(U32 wrap_, float gap_main_, float gap_cross_) noexcept
{
    return {.direction = Render2D::UI::kFlexRow, .justify = Render2D::UI::kJustifyStart,
            .align_items = Render2D::UI::kAlignStart, .wrap = wrap_,
            .gap_main = gap_main_, .gap_cross = gap_cross_,
            .align_content = Render2D::UI::kAlignContentStretch};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- Scenario 1: wrap into two lines ------------------------------------
    {
        constexpr U32 kN = 4U;
        const Flex::ContentRect rect{.world_x = 10.F, .world_y = 20.F, .width = 200.F, .height = 100.F};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(80.F, 30.F), pxBox(80.F, 30.F),
                                                           pxBox(80.F, 40.F), pxBox(80.F, 40.F)};
        const std::array<FlexItem<Provider, Dim>, kN> items{item(0.F, 0.F), item(0.F, 0.F), item(0.F, 0.F), item(0.F, 0.F)};
        const std::array<Render2D::UI::Padding<Provider, Dim>, kN> pads{};
        const std::array<Render2D::UI::Margin<Provider, Dim>, kN> margins{};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        const auto r = Flex::run(container(Render2D::UI::kFlexWrap, 10.F, 5.F), rect,
                                 std::span<const BoxSize<Provider, Dim>>(boxes),
                                 std::span<const FlexItem<Provider, Dim>>(items),
                                 std::span<const Render2D::UI::Padding<Provider, Dim>>(pads),
                                 std::span<const Render2D::UI::Margin<Provider, Dim>>(margins),
                                 std::span<const Render2D::UI::Border<Provider, Dim>>{},
                                 std::span<const Render2D::UI::LayoutMode<Provider, Dim>>{},
                                 std::span<const float>{},
                                 std::span<CoreTransform>(xf), std::span<CoreBounds>(bounds),
                                 std::span<float>(scratch));

        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);

        // line 1: A@(10,20) 80x30, B@(100,20) 80x30 (align start inside the stretched 42.5 line)
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 10.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 20.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 30.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 100.F)); // 10 + 80 + gap 10
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 20.F));
        // line 2: C@(10,67.5) 80x40, D@(100,67.5) -- align-content stretch: 20 + (30+12.5) + 5
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 10.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 67.5F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 40.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_x, 100.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 67.5F));
    }

    // --- Scenario 2: even shrink on overflow ---------------------------------
    {
        constexpr U32 kN = 3U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 50.F};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(100.F, 50.F), pxBox(100.F, 50.F), pxBox(100.F, 50.F)};
        const std::array<FlexItem<Provider, Dim>, kN> items{item(0.F, 1.F), item(0.F, 1.F), item(0.F, 1.F)};
        const std::array<Render2D::UI::Padding<Provider, Dim>, kN> pads{};
        const std::array<Render2D::UI::Margin<Provider, Dim>, kN> margins{};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        const auto r = Flex::run(container(Render2D::UI::kFlexNoWrap, 0.F, 0.F), rect,
                                 std::span<const BoxSize<Provider, Dim>>(boxes),
                                 std::span<const FlexItem<Provider, Dim>>(items),
                                 std::span<const Render2D::UI::Padding<Provider, Dim>>(pads),
                                 std::span<const Render2D::UI::Margin<Provider, Dim>>(margins),
                                 std::span<const Render2D::UI::Border<Provider, Dim>>{},
                                 std::span<const Render2D::UI::LayoutMode<Provider, Dim>>{},
                                 std::span<const float>{},
                                 std::span<CoreTransform>(xf), std::span<CoreBounds>(bounds),
                                 std::span<float>(scratch));

        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        const float shrunk = 200.F / 3.F; // 66.67
        for (U32 i = 0U; i < kN; ++i) {
            R2D_TEST_CHECK(ctx, approx(boxW(bounds[i]), shrunk));
            R2D_TEST_CHECK(ctx, approx(xf[i].position_x, shrunk * static_cast<float>(i)));
        }
    }

    // --- Scenario 3: weighted shrink + min_w clamp ---------------------------
    {
        constexpr U32 kN = 3U;
        const Flex::ContentRect rect{.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 50.F};
        std::array<BoxSize<Provider, Dim>, kN> boxes{pxBox(100.F, 50.F), pxBox(100.F, 50.F), pxBox(100.F, 50.F)};
        boxes[1].min_w = 50.F;
        const std::array<FlexItem<Provider, Dim>, kN> items{item(0.F, 1.F), item(0.F, 3.F), item(0.F, 0.F)};
        const std::array<Render2D::UI::Padding<Provider, Dim>, kN> pads{};
        const std::array<Render2D::UI::Margin<Provider, Dim>, kN> margins{};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 5UZ * kN> scratch{};

        const auto r = Flex::run(container(Render2D::UI::kFlexNoWrap, 0.F, 0.F), rect,
                                 std::span<const BoxSize<Provider, Dim>>(boxes),
                                 std::span<const FlexItem<Provider, Dim>>(items),
                                 std::span<const Render2D::UI::Padding<Provider, Dim>>(pads),
                                 std::span<const Render2D::UI::Margin<Provider, Dim>>(margins),
                                 std::span<const Render2D::UI::Border<Provider, Dim>>{},
                                 std::span<const Render2D::UI::LayoutMode<Provider, Dim>>{},
                                 std::span<const float>{},
                                 std::span<CoreTransform>(xf), std::span<CoreBounds>(bounds),
                                 std::span<float>(scratch));

        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 50.F));  // -25 then -25 redistributed after B froze
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 50.F));  // -75 -> 25, clamped to min_w and frozen
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 100.F)); // shrink 0: untouched
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 50.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 100.F)); // 50 + 50
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.flex_wrap: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
