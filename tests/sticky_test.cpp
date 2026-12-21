// render2d.ui.sticky -- position:sticky constraint shifts (decision #32),
// exercised through the real pipeline order: LayoutSystem -> ScrollShiftSystem
// (clamps offsets, shifts the tree) -> StickySystem (constraint shift).
//
// S1 top-sticky sticks at the scrollport top once scrolled past.
// S2 before the threshold: no shift.
// S3 containing-block clamp: the box never escapes its parent.
// S4 bottom-sticky sticks to the visible bottom edge; releases when scrolled
//    past.
// S5 horizontal left-sticky.
// S6 nested scroll containers: the NEAREST scroller owns the threshold.
// S7 a fixed ancestor breaks the scroller chain (viewport fallback, no shift).
// S8 the stuck row's whole subtree translates with it.
// S9 non-block sticky and root-level sticky are ignored.
// S10 guards: wrong-size spans / short scratch / bad row order are rejected.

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
using UI::ScrollOffset;
using Layout = UI::LayoutSystem<Provider, Dim>;
using ScrollShift = UI::ScrollShiftSystem<Provider, Dim>;
using Sticky = UI::StickySystem<Provider, Dim>;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }

BoxSize<Provider, Dim> px(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = UI::kSizePx, .height_mode = UI::kSizePx};
}
Margin<Provider, Dim> marL(float l_) noexcept { return {.top = 0.F, .right = 0.F, .bottom = 0.F, .left = l_}; }
Margin<Provider, Dim> noMar() noexcept { return marL(0.F); }
LayoutMode<Provider, Dim> mode(U32 display_, U32 position_, U32 overflow_x_, U32 overflow_y_) noexcept
{
    return {.display = display_, .position = position_, .box_sizing = UI::kBoxSizingContentBox,
            .overflow_x = overflow_x_, .overflow_y = overflow_y_};
}
LayoutMode<Provider, Dim> blockMode() noexcept
{
    return mode(UI::kDisplayBlock, UI::kPositionStatic, UI::kOverflowVisible, UI::kOverflowVisible);
}
LayoutMode<Provider, Dim> scrollY() noexcept
{
    return mode(UI::kDisplayBlock, UI::kPositionStatic, UI::kOverflowVisible, UI::kOverflowScroll);
}
LayoutMode<Provider, Dim> scrollX() noexcept
{
    return mode(UI::kDisplayBlock, UI::kPositionStatic, UI::kOverflowScroll, UI::kOverflowVisible);
}
LayoutMode<Provider, Dim> stickyMode() noexcept
{
    return mode(UI::kDisplayBlock, UI::kPositionSticky, UI::kOverflowVisible, UI::kOverflowVisible);
}
Offset<Provider, Dim> offTop(float t_) noexcept
{
    return {.top = t_, .right = 0.F, .bottom = 0.F, .left = 0.F, .edge_flags = UI::kEdgeTop};
}
Offset<Provider, Dim> offBottom(float b_) noexcept
{
    return {.top = 0.F, .right = 0.F, .bottom = b_, .left = 0.F, .edge_flags = UI::kEdgeBottom};
}
Offset<Provider, Dim> offLeft(float l_) noexcept
{
    return {.top = 0.F, .right = 0.F, .bottom = 0.F, .left = l_, .edge_flags = UI::kEdgeLeft};
}
Offset<Provider, Dim> noOffset() noexcept
{
    return {.top = 0.F, .right = 0.F, .bottom = 0.F, .left = 0.F, .edge_flags = 0U};
}

// The real pipeline: block layout -> scroll clamp+shift -> sticky constraint.
template<Render2D::Usize N>
void pipe(const std::array<U32, N>& parents_,
          const std::array<BoxSize<Provider, Dim>, N>& boxes_,
          const std::array<LayoutMode<Provider, Dim>, N>& modes_,
          const std::array<Offset<Provider, Dim>, N>& offsets_,
          const std::array<Margin<Provider, Dim>, N>& margins_,
          std::array<ScrollOffset<Provider, Dim>, N>& scroll_,
          std::array<CoreTransform, N>& xf_,
          std::array<CoreBounds, N>& bounds_)
{
    const std::array<Padding<Provider, Dim>, N> pads{};
    const std::array<Border<Provider, Dim>, N> borders{};
    std::array<float, 6UZ * N> scratch{};
    const auto lr = Layout::run(std::span<const U32>(parents_),
                                std::span<const BoxSize<Provider, Dim>>(boxes_),
                                std::span<const Padding<Provider, Dim>>(pads),
                                std::span<const Margin<Provider, Dim>>(margins_),
                                std::span<const Border<Provider, Dim>>(borders),
                                std::span<const LayoutMode<Provider, Dim>>(modes_),
                                std::span<const Offset<Provider, Dim>>(offsets_),
                                std::span<const float>{},
                                std::span<const UI::IntrinsicSize>{},
                                std::span<const float>{},
                                {.world_x = 0.F, .world_y = 0.F, .width = 500.F, .height = 500.F},
                                std::span<CoreTransform>(xf_),
                                std::span<CoreBounds>(bounds_),
                                std::span<float>(scratch));
    (void)lr; // valid by construction
    const auto sr = ScrollShift::run(std::span<const U32>(parents_),
                                     std::span<const LayoutMode<Provider, Dim>>(modes_),
                                     std::span<ScrollOffset<Provider, Dim>>(scroll_),
                                     std::span<CoreTransform>(xf_),
                                     std::span<const CoreBounds>(bounds_),
                                     std::span<float>(scratch));
    (void)sr;
    const auto tr = Sticky::run(std::span<const U32>(parents_),
                                std::span<const LayoutMode<Provider, Dim>>(modes_),
                                std::span<const Offset<Provider, Dim>>(offsets_),
                                std::span<const Padding<Provider, Dim>>(pads),
                                std::span<const Border<Provider, Dim>>(borders),
                                std::span<const ScrollOffset<Provider, Dim>>(scroll_),
                                {.world_x = 0.F, .world_y = 0.F, .width = 500.F, .height = 500.F},
                                std::span<CoreTransform>(xf_),
                                std::span<const CoreBounds>(bounds_),
                                std::span<float>(scratch));
    (void)tr;
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1 top-sticky sticks at the scrollport top ----------------------------
    {
        // scroller 100x100 > c1(50) > sticky(20, top:0) > c3(200)
        constexpr U32 kN = 4U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            px(100.F, 100.F), px(100.F, 50.F), px(100.F, 20.F), px(100.F, 200.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            scrollY(), blockMode(), stickyMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), noOffset(), offTop(0.F), noOffset()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar(), noMar()}};
        std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        scroll[0].y = 60.F; // sticky flow 50 -> threshold 60: sticks
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
        R2D_TEST_CHECK(ctx, approx(scroll[0].y, 60.F));  // clamp keeps it (excess 170)
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 0.F)); // stuck at the scrollport top
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, -60.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 10.F)); // tail only scrolls
    }

    // --- S2 before the threshold: no shift -------------------------------------
    {
        constexpr U32 kN = 4U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            px(100.F, 100.F), px(100.F, 50.F), px(100.F, 20.F), px(100.F, 200.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            scrollY(), blockMode(), stickyMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), noOffset(), offTop(0.F), noOffset()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar(), noMar()}};
        std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        scroll[0].y = 30.F; // threshold 30 < flow 50: plain scroll, no stick
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 20.F)); // 50 - 30
    }

    // --- S3 containing-block clamp ----------------------------------------------
    {
        // scroller > wrapper(c1 40 + sticky 20 -> 0..60) > tail(200)
        constexpr U32 kN = 5U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 1U, 1U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            px(100.F, 100.F), px(100.F, 0.F), px(100.F, 40.F), px(100.F, 20.F), px(100.F, 200.F)}};
        std::array<BoxSize<Provider, Dim>, kN> bs = boxes;
        bs[1].height_mode = UI::kSizeAuto; // wrapper fits children
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            scrollY(), blockMode(), blockMode(), stickyMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), noOffset(), noOffset(), offTop(0.F), noOffset()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar(), noMar(), noMar()}};
        std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        scroll[0].y = 100.F;
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        pipe(parents, bs, modes, offsets, margins, scroll, xf, bounds);
        // target shift 100-40=60, clamped to parent bottom 60-20-40=0: no stick,
        // the box scrolls away with its parent.
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, -60.F)); // 40 - 100
    }

    // --- S4 bottom-sticky ---------------------------------------------------------
    {
        // scroller > c1(150) > sticky(20, bottom:5) > tail(200)
        constexpr U32 kN = 4U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            px(100.F, 100.F), px(100.F, 150.F), px(100.F, 20.F), px(100.F, 200.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            scrollY(), blockMode(), stickyMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), noOffset(), offBottom(5.F), noOffset()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar(), noMar()}};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        {
            std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
            pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
            // flow 150..170, visible bottom 100, line 95: sticks up to y=75.
            R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 75.F));
        }
        {
            std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
            scroll[0].y = 200.F; // excess = 370-100 = 270: stays
            pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
            // visible bottom 300 > box bottom 170: released, plain scroll.
            R2D_TEST_CHECK(ctx, approx(xf[2].position_y, -50.F)); // 150 - 200
        }
    }

    // --- S5 horizontal left-sticky --------------------------------------------
    {
        // scroller 100 wide > sticky(margin-left 50, w 20, left:0) > wide(300)
        constexpr U32 kN = 3U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            px(100.F, 100.F), px(20.F, 20.F), px(300.F, 10.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            scrollX(), stickyMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), offLeft(0.F), noOffset()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), marL(50.F), noMar()}};
        std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        scroll[0].x = 60.F; // excess_x = 300-100 = 200: stays
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 0.F));  // stuck at the left edge
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, -60.F)); // wide row only scrolls
    }

    // --- S6 nested scroll containers: nearest wins ------------------------------
    {
        // outer(scroll) > oc1(100) > inner(scroll, 100x100) > ic1(30) > sticky(20) > tail(200)
        //   > outer_tail(100)
        constexpr U32 kN = 7U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U, 2U, 2U, 2U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            px(200.F, 200.F), px(200.F, 100.F), px(100.F, 100.F), px(100.F, 30.F),
            px(100.F, 20.F), px(100.F, 200.F), px(200.F, 100.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            scrollY(), blockMode(), scrollY(), blockMode(), stickyMode(), blockMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), noOffset(), noOffset(), noOffset(), offTop(0.F), noOffset(), noOffset()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{
            noMar(), noMar(), noMar(), noMar(), noMar(), noMar(), noMar()}};
        std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        scroll[0].y = 50.F;  // outer: excess 300-200 = 100
        scroll[2].y = 40.F;  // inner: excess 250-100 = 150
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
        // inner scrollport visual top = 100 - 50 = 50; sticky sticks there
        // (outer offset scrolls scroller + sticky together; only inner's 40
        // counts for the threshold).
        R2D_TEST_CHECK(ctx, approx(xf[4].position_y, 50.F));
    }

    // --- S7 a fixed ancestor breaks the chain ------------------------------------
    {
        // scroller > fixed(100x100) > sticky(20, top:0); tail(200) under scroller
        constexpr U32 kN = 4U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 1U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            px(100.F, 100.F), px(100.F, 100.F), px(100.F, 20.F), px(100.F, 200.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            scrollY(),
            mode(UI::kDisplayBlock, UI::kPositionFixed, UI::kOverflowVisible, UI::kOverflowVisible),
            stickyMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), noOffset(), offTop(0.F), noOffset()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar(), noMar()}};
        std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        scroll[0].y = 60.F;
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 0.F)); // fixed: not scrolled
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 0.F)); // chain broken: viewport, no stick
    }

    // --- S8 the subtree translates with the stuck row -----------------------------
    {
        // scroller > sticky(40, top:0) > gc(10); tail(200)
        constexpr U32 kN = 4U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 1U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            px(100.F, 100.F), px(100.F, 40.F), px(10.F, 10.F), px(100.F, 200.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            scrollY(), stickyMode(), blockMode(), blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), offTop(0.F), noOffset(), noOffset()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar(), noMar()}};
        std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        scroll[0].y = 50.F; // excess 240-100 = 140
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 0.F));  // stuck
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 0.F));  // child rides along
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, -10.F)); // tail untouched by the shift
    }

    // --- S9 non-block sticky and root sticky are ignored --------------------------
    {
        // inline-level sticky: skipped (InlineLayoutSystem owns its placement)
        constexpr U32 kN = 3U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U, 0U}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{
            px(100.F, 100.F), px(50.F, 20.F), px(100.F, 200.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            scrollY(),
            mode(UI::kDisplayInline, UI::kPositionSticky, UI::kOverflowVisible, UI::kOverflowVisible),
            blockMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{
            noOffset(), offTop(0.F), noOffset()}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar(), noMar(), noMar()}};
        std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        scroll[0].y = 50.F;
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, -50.F)); // scroll shift only
    }
    {
        // root-level sticky: containing block = scrollport = the viewport.
        // The threshold holds even at scroll 0: top:10 pushes the box from
        // its flow position (0) down to the threshold (10) -- the CSS
        // "smallest offset satisfying the constraint" rule.
        constexpr U32 kN = 1U;
        const std::array<U32, kN> parents{{Layout::kNoRow}};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{{px(100.F, 100.F)}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{stickyMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{offTop(10.F)}};
        const std::array<Margin<Provider, Dim>, kN> margins{{noMar()}};
        std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        pipe(parents, boxes, modes, offsets, margins, scroll, xf, bounds);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 10.F));
    }

    // --- S10 guards ---------------------------------------------------------------
    {
        constexpr U32 kN = 2U;
        const std::array<U32, kN> parents{{Layout::kNoRow, 0U}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{scrollY(), stickyMode()}};
        const std::array<Offset<Provider, Dim>, kN> offsets{{noOffset(), offTop(0.F)}};
        const std::array<Offset<Provider, Dim>, 1> short_off{{noOffset()}};
        const std::array<Padding<Provider, Dim>, kN> pads{};
        const std::array<Border<Provider, Dim>, kN> borders{};
        const std::array<Border<Provider, Dim>, 1> short_bor{};
        const std::array<ScrollOffset<Provider, Dim>, kN> scroll{};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        std::array<float, 6UZ * kN> scratch{};
        const Sticky::Viewport vp{.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 100.F};
        const auto bad_off = Sticky::run(
            std::span<const U32>(parents), std::span<const LayoutMode<Provider, Dim>>(modes),
            std::span<const Offset<Provider, Dim>>(short_off), std::span<const Padding<Provider, Dim>>(pads),
            std::span<const Border<Provider, Dim>>(borders), std::span<const ScrollOffset<Provider, Dim>>(scroll),
            vp, std::span<CoreTransform>(xf), std::span<const CoreBounds>(bounds), std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, bad_off.code, Render2D::SystemStatusCode::InvalidInput);
        const auto bad_bor = Sticky::run(
            std::span<const U32>(parents), std::span<const LayoutMode<Provider, Dim>>(modes),
            std::span<const Offset<Provider, Dim>>(offsets), std::span<const Padding<Provider, Dim>>(pads),
            std::span<const Border<Provider, Dim>>(short_bor), std::span<const ScrollOffset<Provider, Dim>>(scroll),
            vp, std::span<CoreTransform>(xf), std::span<const CoreBounds>(bounds), std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, bad_bor.code, Render2D::SystemStatusCode::InvalidInput);
        std::array<float, 2UZ> tiny{};
        const auto bad_scratch = Sticky::run(
            std::span<const U32>(parents), std::span<const LayoutMode<Provider, Dim>>(modes),
            std::span<const Offset<Provider, Dim>>(offsets), std::span<const Padding<Provider, Dim>>(pads),
            std::span<const Border<Provider, Dim>>(borders), std::span<const ScrollOffset<Provider, Dim>>(scroll),
            vp, std::span<CoreTransform>(xf), std::span<const CoreBounds>(bounds), std::span<float>(tiny));
        R2D_TEST_CHECK_EQ(ctx, bad_scratch.code, Render2D::SystemStatusCode::InvalidInput);
        const std::array<U32, kN> bad_parents{{1U, 1U}}; // child before parent
        const auto bad_order = Sticky::run(
            std::span<const U32>(bad_parents), std::span<const LayoutMode<Provider, Dim>>(modes),
            std::span<const Offset<Provider, Dim>>(offsets), std::span<const Padding<Provider, Dim>>(pads),
            std::span<const Border<Provider, Dim>>(borders), std::span<const ScrollOffset<Provider, Dim>>(scroll),
            vp, std::span<CoreTransform>(xf), std::span<const CoreBounds>(bounds), std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, bad_order.code, Render2D::SystemStatusCode::InvalidInput);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.sticky: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
