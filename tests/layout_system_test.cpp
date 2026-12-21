// render2d.ui.layout_block -- vertical block flow that writes CORE components.
//
// Tree (nesting lives only in parent_rows): root > { childA, childB }.
// Proves LayoutSystem populates the renderer's own input contract -- core
// Render2D::Transform (world placement) + Render2D::LocalBounds (element box) --
// directly, with no UI geometry type and no bridge. The unchanged core pipeline
// would consume these as-is.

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
using Layout = Render2D::UI::LayoutSystem<Provider, Dim>;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;

constexpr U32 kRoot = 0U, kChildA = 1U, kChildB = 2U, kN = 3U;

Render2D::UI::BoxSize<Provider, Dim> autoBox() noexcept
{
    return {.width = 0.F, .height = 0.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizeAuto, .height_mode = Render2D::UI::kSizeAuto};
}
Render2D::UI::BoxSize<Provider, Dim> fixedHeight(float h_) noexcept
{
    auto b = autoBox();
    b.height = h_;
    b.height_mode = Render2D::UI::kSizePx;
    return b;
}
Render2D::UI::Padding<Provider, Dim> pad(float v_) noexcept { return {.top = v_, .right = v_, .bottom = v_, .left = v_}; }
Render2D::UI::Margin<Provider, Dim> marTB(float v_) noexcept { return {.top = v_, .right = 0.F, .bottom = v_, .left = 0.F}; }
Render2D::UI::LayoutMode<Provider, Dim> block() noexcept
{
    return {.display = Render2D::UI::kDisplayBlock, .position = Render2D::UI::kPositionStatic,
            .box_sizing = Render2D::UI::kBoxSizingContentBox, .overflow_x = Render2D::UI::kOverflowVisible,
            .overflow_y = Render2D::UI::kOverflowVisible};
}

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    const std::array<U32, kN> parents{Layout::kNoRow, kRoot, kRoot};
    const std::array<Render2D::UI::BoxSize<Provider, Dim>, kN> boxes{autoBox(), fixedHeight(30.F), fixedHeight(40.F)};
    const std::array<Render2D::UI::Padding<Provider, Dim>, kN> pads{pad(10.F), pad(0.F), pad(0.F)};
    const std::array<Render2D::UI::Margin<Provider, Dim>, kN> margins{marTB(0.F), marTB(5.F), marTB(0.F)};
    const std::array<Render2D::UI::Border<Provider, Dim>, kN> borders{};
    const std::array<Render2D::UI::LayoutMode<Provider, Dim>, kN> modes{block(), block(), block()};
    const std::array<Render2D::UI::Offset<Provider, Dim>, kN> offsets{};

    std::array<CoreTransform, kN> xf{};
    std::array<CoreBounds, kN> bounds{};
    std::array<float, 6UZ * kN> scratch{};

    const Layout::Viewport viewport{.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F};

    const auto r = Layout::run(
        std::span<const U32>(parents),
        std::span<const Render2D::UI::BoxSize<Provider, Dim>>(boxes),
        std::span<const Render2D::UI::Padding<Provider, Dim>>(pads),
        std::span<const Render2D::UI::Margin<Provider, Dim>>(margins),
        std::span<const Render2D::UI::Border<Provider, Dim>>(borders),
        std::span<const Render2D::UI::LayoutMode<Provider, Dim>>(modes),
        std::span<const Render2D::UI::Offset<Provider, Dim>>(offsets),
        std::span<const float>{},
        std::span<const Render2D::UI::IntrinsicSize>{},
        std::span<const float>{},
        viewport,
        std::span<CoreTransform>(xf),
        std::span<CoreBounds>(bounds),
        std::span<float>(scratch));

    R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, r.write_count, kN);

    // root: fills viewport width 200; auto height = pad(20) + childA outer(40) + childB(40) = 100
    R2D_TEST_CHECK(ctx, approx(xf[kRoot].position_x, 0.F));
    R2D_TEST_CHECK(ctx, approx(xf[kRoot].position_y, 0.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[kRoot]), 200.F));
    R2D_TEST_CHECK(ctx, approx(boxH(bounds[kRoot]), 100.F));
    R2D_TEST_CHECK(ctx, approx(xf[kRoot].scale_x, 1.F)); // identity TRS

    // childA: fills root content width (200 - 20 padding = 180); world (10, 0+10+5)
    R2D_TEST_CHECK(ctx, approx(xf[kChildA].position_x, 10.F));
    R2D_TEST_CHECK(ctx, approx(xf[kChildA].position_y, 15.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[kChildA]), 180.F));
    R2D_TEST_CHECK(ctx, approx(boxH(bounds[kChildA]), 30.F));

    // childB: stacked below childA's outer box (15 + 30 + 5 = 50)
    R2D_TEST_CHECK(ctx, approx(xf[kChildB].position_x, 10.F));
    R2D_TEST_CHECK(ctx, approx(xf[kChildB].position_y, 50.F));
    R2D_TEST_CHECK(ctx, approx(boxW(bounds[kChildB]), 180.F));
    R2D_TEST_CHECK(ctx, approx(boxH(bounds[kChildB]), 40.F));

    if (ctx.ok()) {
        std::cout << "render2d.ui.layout_block: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
