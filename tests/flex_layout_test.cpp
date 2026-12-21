// render2d.ui.flex_layout -- single-line flexbox over a container's children,
// writing the children's CORE Transform + LocalBounds.
//
// Container content rect 300x100 at world (10,20), direction row, gap 0.
//   childA: fixed width 50, grow 0
//   childB: grow 1   (eats the free space)
//   childC: fixed width 50, grow 0
// Expected main-axis (x): A at 10 (w=50), B at 60 (w = 300-50-50 = 200), C at 260 (w=50).
// align-items=stretch -> each child height = container height 100, cross y = 20.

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

constexpr U32 kN = 3U;

Render2D::UI::BoxSize<Provider, Dim> fixedWidth(float w_) noexcept
{
    return {.width = w_, .height = 0.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizeAuto};
}
Render2D::UI::BoxSize<Provider, Dim> autoWidth() noexcept
{
    return {.width = 0.F, .height = 0.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizeAuto, .height_mode = Render2D::UI::kSizeAuto};
}
Render2D::UI::FlexItem<Provider, Dim> flexItem(float grow_) noexcept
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

    const std::array<Render2D::UI::BoxSize<Provider, Dim>, kN> boxes{fixedWidth(50.F), autoWidth(), fixedWidth(50.F)};
    const std::array<Render2D::UI::FlexItem<Provider, Dim>, kN> items{flexItem(0.F), flexItem(1.F), flexItem(0.F)};
    const std::array<Render2D::UI::Padding<Provider, Dim>, kN> pads{};
    const std::array<Render2D::UI::Margin<Provider, Dim>, kN> margins{};

    std::array<CoreTransform, kN> xf{};
    std::array<CoreBounds, kN> bounds{};
    std::array<float, 5UZ * kN> scratch{};

    const auto r = Flex::run(
        container, rect,
        std::span<const Render2D::UI::BoxSize<Provider, Dim>>(boxes),
        std::span<const Render2D::UI::FlexItem<Provider, Dim>>(items),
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

    // main axis (x): fixed, grow-filled, fixed
    R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 10.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 50.F));
    R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 60.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 200.F)); // 300 - 50 - 50 free given to grow:1
    R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 260.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 50.F));

    // cross axis (y): align-stretch -> full container height at container top
    for (U32 i = 0U; i < kN; ++i) {
        R2D_TEST_CHECK(ctx, approx(xf[i].position_y, 20.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[i]), 100.F));
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.flex_layout: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
