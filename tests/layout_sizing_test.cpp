// render2d.ui.layout_sizing -- percent sizes + CSS min/max clamping in the
// block LayoutSystem.
//
// Scenario 1 (percent width, min/max width): root > { a, b, c, d } in a 200px
// viewport. a: width 50% -> 100. b: fill with max_w 120 -> 120. c: px 50 with
// min_w 80 -> 80. d: 75% with max_w 100 -> min(150, 100) = 100.
//
// Scenario 2 (percent height against a definite parent): root height px 100
// with padding 10 -> content 80. e: height 50% -> 40. f: 50% with max_h 30
// -> 30. g: 50% against... no -- g lives in scenario 3.
//
// Scenario 3 (percent height against an AUTO parent falls back to auto):
// root auto height; child h percent 50% with padding 5 -> height = 10.
//
// Scenario 4 (percent chain through a percent parent): viewport height 200;
// root height 50% -> 100; child i height 50% -> 50; child j 50% with min_h 80
// -> 80.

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
using Layout = Render2D::UI::LayoutSystem<Provider, Dim>;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;
using Render2D::UI::BoxSize;
using Render2D::UI::Padding;
using Render2D::UI::Margin;
using Render2D::UI::LayoutMode;

BoxSize<Provider, Dim> box(float w_, float h_, U32 wm_, U32 hm_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = wm_, .height_mode = hm_};
}
BoxSize<Provider, Dim> autoBox() noexcept
{
    return box(0.F, 0.F, Render2D::UI::kSizeAuto, Render2D::UI::kSizeAuto);
}
Padding<Provider, Dim> pad(float v_) noexcept { return {.top = v_, .right = v_, .bottom = v_, .left = v_}; }

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

template<Usize N>
void runLayout(const std::array<U32, N>& parents_,
               const std::array<BoxSize<Provider, Dim>, N>& boxes_,
               const std::array<Padding<Provider, Dim>, N>& pads_,
               Layout::Viewport viewport_,
               std::array<CoreTransform, N>& xf_,
               std::array<CoreBounds, N>& bounds_)
{
    // Zero-init is exactly what we need: Margin{0,0,0,0}, LayoutMode{block,
    // static, content-box, visible} and Offset{0 edges} are all zero-valued.
    const std::array<Margin<Provider, Dim>, N> margins{};
    const std::array<Render2D::UI::Border<Provider, Dim>, N> borders{};
    const std::array<LayoutMode<Provider, Dim>, N> modes{};
    const std::array<Render2D::UI::Offset<Provider, Dim>, N> offsets{};
    std::array<float, 6UZ * N> scratch{};
    const auto r = Layout::run(
        std::span<const U32>(parents_),
        std::span<const BoxSize<Provider, Dim>>(boxes_),
        std::span<const Padding<Provider, Dim>>(pads_),
        std::span<const Margin<Provider, Dim>>(margins),
        std::span<const Render2D::UI::Border<Provider, Dim>>(borders),
        std::span<const LayoutMode<Provider, Dim>>(modes),
        std::span<const Render2D::UI::Offset<Provider, Dim>>(offsets),
        std::span<const float>{},
        std::span<const Render2D::UI::IntrinsicSize>{},
        std::span<const float>{},
        viewport_,
        std::span<CoreTransform>(xf_),
        std::span<CoreBounds>(bounds_),
        std::span<float>(scratch));
    (void)r; // caller asserts sizes; run() input is valid by construction
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- Scenario 1: percent width + min/max width clamps -------------------
    {
        constexpr U32 kN = 5U; // root, a, b, c, d
        const std::array<U32, kN> parents{Layout::kNoRow, 0U, 0U, 0U, 0U};
        std::array<BoxSize<Provider, Dim>, kN> boxes{};
        boxes[0] = autoBox();
        boxes[1] = box(0.5F, 10.F, Render2D::UI::kSizePercent, Render2D::UI::kSizePx);
        boxes[2] = autoBox();
        boxes[2].height = 10.F;
        boxes[2].height_mode = Render2D::UI::kSizePx;
        boxes[2].max_w = 120.F;
        boxes[3] = box(50.F, 10.F, Render2D::UI::kSizePx, Render2D::UI::kSizePx);
        boxes[3].min_w = 80.F;
        boxes[4] = box(0.75F, 10.F, Render2D::UI::kSizePercent, Render2D::UI::kSizePx);
        boxes[4].max_w = 100.F;
        const std::array<Padding<Provider, Dim>, kN> pads{pad(0.F), pad(0.F), pad(0.F), pad(0.F), pad(0.F)};

        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        runLayout(parents, boxes, pads, {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F}, xf, bounds);

        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 100.F)); // 50% of 200
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 120.F)); // fill 200 clamped to max_w
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[3]), 80.F));  // px 50 raised to min_w
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[4]), 100.F)); // 75% = 150 clamped to max_w
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 40.F));  // 4 children x 10
    }

    // --- Scenario 2: percent height against a definite parent ---------------
    {
        constexpr U32 kN = 3U; // root, e, f
        const std::array<U32, kN> parents{Layout::kNoRow, 0U, 0U};
        std::array<BoxSize<Provider, Dim>, kN> boxes{};
        boxes[0] = box(0.F, 100.F, Render2D::UI::kSizeAuto, Render2D::UI::kSizePx);
        boxes[1] = box(0.F, 0.5F, Render2D::UI::kSizeAuto, Render2D::UI::kSizePercent);
        boxes[2] = box(0.F, 0.5F, Render2D::UI::kSizeAuto, Render2D::UI::kSizePercent);
        boxes[2].max_h = 30.F;
        const std::array<Padding<Provider, Dim>, kN> pads{pad(10.F), pad(0.F), pad(0.F)};

        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        runLayout(parents, boxes, pads, {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F}, xf, bounds);

        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 50.F)); // 50% of content 100 (px height = content, content-box)
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 30.F)); // clamped to max_h
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 60.F)); // stacked below e: 10 + 50
    }

    // --- Scenario 3: percent height against an auto parent -> auto fallback -
    {
        constexpr U32 kN = 2U; // root, h
        const std::array<U32, kN> parents{Layout::kNoRow, 0U};
        std::array<BoxSize<Provider, Dim>, kN> boxes{};
        boxes[0] = autoBox();
        boxes[1] = box(0.F, 0.5F, Render2D::UI::kSizeAuto, Render2D::UI::kSizePercent);
        const std::array<Padding<Provider, Dim>, kN> pads{pad(0.F), pad(5.F)};

        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        runLayout(parents, boxes, pads, {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F}, xf, bounds);

        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 10.F)); // auto fallback: pad 5+5
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 10.F)); // root fits the child
    }

    // --- Scenario 4: percent chain through a percent parent -----------------
    {
        constexpr U32 kN = 3U; // root, i, j
        const std::array<U32, kN> parents{Layout::kNoRow, 0U, 0U};
        std::array<BoxSize<Provider, Dim>, kN> boxes{};
        boxes[0] = box(0.F, 0.5F, Render2D::UI::kSizeAuto, Render2D::UI::kSizePercent);
        boxes[1] = box(0.F, 0.5F, Render2D::UI::kSizeAuto, Render2D::UI::kSizePercent);
        boxes[2] = box(0.F, 0.5F, Render2D::UI::kSizeAuto, Render2D::UI::kSizePercent);
        boxes[2].min_h = 80.F;
        const std::array<Padding<Provider, Dim>, kN> pads{pad(0.F), pad(0.F), pad(0.F)};

        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        runLayout(parents, boxes, pads, {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 200.F}, xf, bounds);

        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 100.F)); // 50% of viewport 200
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 50.F));  // 50% of root content 100
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 80.F));  // 50 raised to min_h
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.layout_sizing: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
