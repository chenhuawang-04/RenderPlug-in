// render2d.ui.flex_sizing -- percent base sizes + CSS min/max clamping in
// FlexLayoutSystem.
//
// Container content rect 300x100 at world (10,20), direction row, gap 0,
// align-items stretch.
//   A: width 50% of container main          -> 150
//   B: px 50, grow 1, max_w 60              -> grows by free 50, clamped to 60
//   C: px 30, stretch with max_h 40         -> cross clamped to 40
//   D: px 20, height 25%, align-self start  -> cross 25 at container top
// Main-axis x: A@10 (150), B@160 (60), C@220 (30), D@250 (20).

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

constexpr U32 kN = 4U;

BoxSize<Provider, Dim> pxWidth(float w_) noexcept
{
    return {.width = w_, .height = 0.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizeAuto};
}
FlexItem<Provider, Dim> item(float grow_) noexcept
{
    return {.grow = grow_, .shrink = 0.F, .basis = -1.F, .align_self = Render2D::UI::kAlignAuto, .order = 0U};
}
bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    const Render2D::UI::FlexContainer<Provider, Dim> container{
        .direction = Render2D::UI::kFlexRow, .justify = Render2D::UI::kJustifyStart,
        .align_items = Render2D::UI::kAlignStretch, .wrap = 0U, .gap_main = 0.F, .gap_cross = 0.F,
        .align_content = Render2D::UI::kAlignContentStretch};
    const Flex::ContentRect rect{.world_x = 10.F, .world_y = 20.F, .width = 300.F, .height = 100.F};

    std::array<BoxSize<Provider, Dim>, kN> boxes{};
    boxes[0] = pxWidth(0.F);
    boxes[0].width = 0.5F;
    boxes[0].width_mode = Render2D::UI::kSizePercent; // 50% of 300
    boxes[1] = pxWidth(50.F);
    boxes[1].max_w = 60.F;
    boxes[2] = pxWidth(30.F);
    boxes[2].max_h = 40.F;
    boxes[3] = pxWidth(20.F);
    boxes[3].height = 0.25F;
    boxes[3].height_mode = Render2D::UI::kSizePercent; // 25% of cross 100

    std::array<FlexItem<Provider, Dim>, kN> items{item(0.F), item(1.F), item(0.F), item(0.F)};
    items[3].align_self = Render2D::UI::kAlignStart;

    const std::array<Render2D::UI::Padding<Provider, Dim>, kN> pads{};
    const std::array<Render2D::UI::Margin<Provider, Dim>, kN> margins{};

    std::array<CoreTransform, kN> xf{};
    std::array<CoreBounds, kN> bounds{};
    std::array<float, 5UZ * kN> scratch{};

    const auto r = Flex::run(
        container, rect,
        std::span<const BoxSize<Provider, Dim>>(boxes),
        std::span<const FlexItem<Provider, Dim>>(items),
        std::span<const Render2D::UI::Padding<Provider, Dim>>(pads),
        std::span<const Render2D::UI::Margin<Provider, Dim>>(margins),
        std::span<const Render2D::UI::Border<Provider, Dim>>{},
        std::span<const Render2D::UI::LayoutMode<Provider, Dim>>{},
        std::span<const float>{},
        std::span<CoreTransform>(xf),
        std::span<CoreBounds>(bounds),
        std::span<float>(scratch));

    R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, r.write_count, kN);

    // main axis: percent base, grow clamped by max_w
    R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 10.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 150.F)); // 50% of 300
    R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 160.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 60.F)); // 50 + free 50 = 100 -> max_w 60
    R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 220.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 30.F));
    R2D_TEST_CHECK(ctx, approx(xf[3].position_x, 250.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[3]), 20.F));

    // cross axis: stretch, stretch clamped by max_h, percent with align-start
    R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 100.F));
    R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 100.F));
    R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 40.F)); // stretch 100 -> max_h 40
    R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 20.F));
    R2D_TEST_CHECK(ctx, approx(boxH(bounds[3]), 25.F)); // 25% of 100

    if (ctx.ok()) {
        std::cout << "render2d.ui.flex_sizing: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
