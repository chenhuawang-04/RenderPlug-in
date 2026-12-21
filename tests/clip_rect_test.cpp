// render2d.ui.clip_rect -- overflow clipping (ClipRectSystem) and scroll
// containers (ScrollShiftSystem), decision UI_DESIGN.md #28.
//
// S1 nested hidden clipping: a child's clip is the INTERSECTION of all
//    clipping ancestors' boxes; overflow:visible ancestors pass through.
// S2 per-axis independence: overflow-x:hidden clips only x.
// S3 scroll clamp + shift: an oversized offset clamps to the scrollable
//    excess; descendants shift by -offset, the container does not move;
//    non-scrollable axes force the offset to 0.
// S4 nested scroll containers compose (offsets accumulate).
// S5 guards: size mismatch / short scratch are rejected.
// S6 position:fixed escapes ancestor clipping (containing block = viewport).
// S7 position:fixed under a scroll container: not shifted by the ancestor's
//    offset, and its box does not extend the ancestor's scrollable union.
// S8 HitTestSystem consumes clip rects: a point inside a node's world box but
//    clipped away by an ancestor's overflow does NOT hit it.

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
using UI::ClipRect;
using UI::LayoutMode;
using UI::ScrollOffset;
using ClipRects = UI::ClipRectSystem<Provider, Dim>;
using Scroll = UI::ScrollShiftSystem<Provider, Dim>;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }

CoreTransform xfAt(U32 id_, float x_, float y_) noexcept
{
    return {.source_id = id_, .position_x = x_, .position_y = y_,
            .rotation_radians = 0.F, .scale_x = 1.F, .scale_y = 1.F};
}
CoreBounds boxOf(U32 id_, float w_, float h_) noexcept
{
    return {.source_id = id_, .bounds = Render2D::makeAabb2(0.F, 0.F, w_, h_)};
}
LayoutMode<Provider, Dim> mode2(U32 ox_, U32 oy_) noexcept
{
    return {.display = UI::kDisplayBlock, .position = UI::kPositionStatic,
            .box_sizing = UI::kBoxSizingContentBox, .overflow_x = ox_, .overflow_y = oy_};
}
Render2D::WorldBounds<Provider, Dim> worldRect(U32 id_, float x_, float y_, float w_, float h_) noexcept
{
    return {.source_id = id_, .bounds = Render2D::makeAabb2(x_, y_, x_ + w_, y_ + h_)};
}
UI::Interactable<Provider, Dim> hittable() noexcept
{
    return {.pointer_events = UI::kPointerEventsAuto, .hit_shape = UI::kHitShapeRect, .flags = 0U};
}
} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;
    const ClipRect viewport{.x0 = 0.F, .y0 = 0.F, .x1 = 960.F, .y1 = 640.F};

    // --- S1 nested clipping -----------------------------------------------------
    {
        // root(visible) > panel(hidden, 100,100 200x200) > child(150,250 100x100)
        constexpr U32 kN = 3U;
        const std::array<U32, kN> parents{{ClipRects::kNoRow, 0U, 1U}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            mode2(UI::kOverflowVisible, UI::kOverflowVisible),
            mode2(UI::kOverflowHidden, UI::kOverflowHidden),
            mode2(UI::kOverflowVisible, UI::kOverflowVisible)}};
        const std::array<CoreTransform, kN> xf{{xfAt(0U, 0.F, 0.F), xfAt(1U, 100.F, 100.F), xfAt(2U, 150.F, 250.F)}};
        const std::array<CoreBounds, kN> bounds{{boxOf(0U, 960.F, 640.F), boxOf(1U, 200.F, 200.F), boxOf(2U, 100.F, 100.F)}};
        std::array<ClipRect, kN> clips{};
        const auto r = ClipRects::run(std::span<const U32>(parents),
                                      std::span<const LayoutMode<Provider, Dim>>(modes),
                                      std::span<const CoreTransform>(xf),
                                      std::span<const CoreBounds>(bounds),
                                      viewport, std::span<ClipRect>(clips));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(clips[0].x1, 960.F)); // root: viewport
        R2D_TEST_CHECK(ctx, approx(clips[1].x0, 0.F));   // panel: root does not clip
        R2D_TEST_CHECK(ctx, approx(clips[2].x0, 100.F)); // child: clipped to the panel box
        R2D_TEST_CHECK(ctx, approx(clips[2].x1, 300.F));
        R2D_TEST_CHECK(ctx, approx(clips[2].y0, 100.F));
        R2D_TEST_CHECK(ctx, approx(clips[2].y1, 300.F));
    }

    // --- S2 per-axis -------------------------------------------------------------
    {
        // parent overflow-x:hidden only: child x clipped, y passes through
        constexpr U32 kN = 2U;
        const std::array<U32, kN> parents{{ClipRects::kNoRow, 0U}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            mode2(UI::kOverflowHidden, UI::kOverflowVisible),
            mode2(UI::kOverflowVisible, UI::kOverflowVisible)}};
        const std::array<CoreTransform, kN> xf{{xfAt(0U, 50.F, 60.F), xfAt(1U, 0.F, 0.F)}};
        const std::array<CoreBounds, kN> bounds{{boxOf(0U, 100.F, 100.F), boxOf(1U, 500.F, 500.F)}};
        std::array<ClipRect, kN> clips{};
        const auto r = ClipRects::run(std::span<const U32>(parents),
                                      std::span<const LayoutMode<Provider, Dim>>(modes),
                                      std::span<const CoreTransform>(xf),
                                      std::span<const CoreBounds>(bounds),
                                      viewport, std::span<ClipRect>(clips));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(clips[1].x0, 50.F));  // x clipped to the parent
        R2D_TEST_CHECK(ctx, approx(clips[1].x1, 150.F));
        R2D_TEST_CHECK(ctx, approx(clips[1].y0, 0.F));   // y untouched (viewport)
        R2D_TEST_CHECK(ctx, approx(clips[1].y1, 640.F));
    }

    // --- S3 scroll clamp + shift ---------------------------------------------------
    {
        // container(scroll, 0,0 100x100) > child(0,0 100x300) > grand(0,10 50x50)
        constexpr U32 kN = 3U;
        const std::array<U32, kN> parents{{ClipRects::kNoRow, 0U, 1U}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            mode2(UI::kOverflowVisible, UI::kOverflowScroll), // x NOT scrollable
            mode2(UI::kOverflowVisible, UI::kOverflowVisible),
            mode2(UI::kOverflowVisible, UI::kOverflowVisible)}};
        std::array<ScrollOffset<Provider, Dim>, kN> offsets{{
            {.x = 500.F, .y = 1000.F}, {.x = 0.F, .y = 0.F}, {.x = 0.F, .y = 0.F}}};
        std::array<CoreTransform, kN> xf{{xfAt(0U, 0.F, 0.F), xfAt(1U, 0.F, 0.F), xfAt(2U, 0.F, 10.F)}};
        const std::array<CoreBounds, kN> bounds{{boxOf(0U, 100.F, 100.F), boxOf(1U, 100.F, 300.F), boxOf(2U, 50.F, 50.F)}};
        std::array<float, 6UZ * kN> scratch{};
        const auto r = Scroll::run(std::span<const U32>(parents),
                                   std::span<const LayoutMode<Provider, Dim>>(modes),
                                   std::span<ScrollOffset<Provider, Dim>>(offsets),
                                   std::span<CoreTransform>(xf),
                                   std::span<const CoreBounds>(bounds),
                                   std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // content extent: union bottom = max(100, 300, 60) = 300 -> max scroll 200
        R2D_TEST_CHECK(ctx, approx(offsets[0].y, 200.F)); // clamped from 1000
        R2D_TEST_CHECK(ctx, approx(offsets[0].x, 0.F));   // x not scrollable: forced 0
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 0.F));  // container unmoved
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, -200.F)); // child shifted by -offset
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, -190.F)); // grandchild too (10 - 200)
    }

    // --- S4 nested scroll containers ------------------------------------------------
    {
        // outer(scroll, off 10) > inner(scroll, off 5, at 0,20) > leaf(0,0 10x10)
        constexpr U32 kN = 3U;
        const std::array<U32, kN> parents{{ClipRects::kNoRow, 0U, 1U}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            mode2(UI::kOverflowVisible, UI::kOverflowScroll),
            mode2(UI::kOverflowVisible, UI::kOverflowScroll),
            mode2(UI::kOverflowVisible, UI::kOverflowVisible)}};
        std::array<ScrollOffset<Provider, Dim>, kN> offsets{{
            {.x = 0.F, .y = 10.F}, {.x = 0.F, .y = 5.F}, {.x = 0.F, .y = 0.F}}};
        std::array<CoreTransform, kN> xf{{xfAt(0U, 0.F, 0.F), xfAt(1U, 0.F, 20.F), xfAt(2U, 0.F, 0.F)}};
        const std::array<CoreBounds, kN> bounds{{boxOf(0U, 100.F, 100.F), boxOf(1U, 100.F, 100.F), boxOf(2U, 10.F, 10.F)}};
        std::array<float, 6UZ * kN> scratch{};
        const auto r = Scroll::run(std::span<const U32>(parents),
                                   std::span<const LayoutMode<Provider, Dim>>(modes),
                                   std::span<ScrollOffset<Provider, Dim>>(offsets),
                                   std::span<CoreTransform>(xf),
                                   std::span<const CoreBounds>(bounds),
                                   std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // outer content: union bottom = max(100, 120, ...) = 120 -> max 20, 10 fits
        R2D_TEST_CHECK(ctx, approx(offsets[0].y, 10.F));
        // inner (unshifted y=20, h=100; content bottom max(120, ...)=20+... leaf at 0
        //   inner union = [20,120] U [leaf shifted? no: unshifted] -> max scroll 0+?
        //   inner extent: union bottom max(120, 10) = 120, container bottom 120 -> 0
        R2D_TEST_CHECK(ctx, approx(offsets[1].y, 0.F)); // no scrollable excess: clamped to 0
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 10.F)); // 20 - outer 10
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, -10.F)); // 0 - outer 10 - inner 0
    }

    // --- S6 position:fixed escapes ancestor clipping ----------------------------------
    {
        // root(hidden 0,0 100x100) > fixed(200,200 50x50) > child(210,210 10x10)
        constexpr U32 kN = 3U;
        const std::array<U32, kN> parents{{ClipRects::kNoRow, 0U, 1U}};
        std::array<LayoutMode<Provider, Dim>, kN> modes{{
            mode2(UI::kOverflowHidden, UI::kOverflowHidden),
            mode2(UI::kOverflowVisible, UI::kOverflowVisible),
            mode2(UI::kOverflowVisible, UI::kOverflowVisible)}};
        modes[1].position = UI::kPositionFixed;
        const std::array<CoreTransform, kN> xf{{xfAt(0U, 0.F, 0.F), xfAt(1U, 200.F, 200.F), xfAt(2U, 210.F, 210.F)}};
        const std::array<CoreBounds, kN> bounds{{boxOf(0U, 100.F, 100.F), boxOf(1U, 50.F, 50.F), boxOf(2U, 10.F, 10.F)}};
        std::array<ClipRect, kN> clips{};
        const auto r = ClipRects::run(std::span<const U32>(parents),
                                      std::span<const LayoutMode<Provider, Dim>>(modes),
                                      std::span<const CoreTransform>(xf),
                                      std::span<const CoreBounds>(bounds),
                                      viewport, std::span<ClipRect>(clips));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(clips[1].x0, 0.F));   // fixed: viewport, NOT the root box
        R2D_TEST_CHECK(ctx, approx(clips[1].x1, 960.F));
        R2D_TEST_CHECK(ctx, approx(clips[2].x1, 960.F)); // child of the fixed row inherits the escape
    }

    // --- S7 position:fixed under a scroll container ------------------------------------
    {
        // container(scroll-y, 0,0 100x100) > child(0,0 100x300) + fixed(300,300 50x50)
        constexpr U32 kN = 3U;
        const std::array<U32, kN> parents{{Scroll::kNoRow, 0U, 0U}};
        std::array<LayoutMode<Provider, Dim>, kN> modes{{
            mode2(UI::kOverflowVisible, UI::kOverflowScroll),
            mode2(UI::kOverflowVisible, UI::kOverflowVisible),
            mode2(UI::kOverflowVisible, UI::kOverflowVisible)}};
        modes[2].position = UI::kPositionFixed;
        std::array<ScrollOffset<Provider, Dim>, kN> offsets{{
            {.x = 0.F, .y = 1000.F}, {.x = 0.F, .y = 0.F}, {.x = 0.F, .y = 0.F}}};
        std::array<CoreTransform, kN> xf{{xfAt(0U, 0.F, 0.F), xfAt(1U, 0.F, 0.F), xfAt(2U, 300.F, 300.F)}};
        const std::array<CoreBounds, kN> bounds{{boxOf(0U, 100.F, 100.F), boxOf(1U, 100.F, 300.F), boxOf(2U, 50.F, 50.F)}};
        std::array<float, 6UZ * kN> scratch{};
        const auto r = Scroll::run(std::span<const U32>(parents),
                                   std::span<const LayoutMode<Provider, Dim>>(modes),
                                   std::span<ScrollOffset<Provider, Dim>>(offsets),
                                   std::span<CoreTransform>(xf),
                                   std::span<const CoreBounds>(bounds),
                                   std::span<float>(scratch));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // scrollable excess = 300 - 100 = 200; if the fixed box (bottom 350)
        // polluted the union the clamp would be 250 instead.
        R2D_TEST_CHECK(ctx, approx(offsets[0].y, 200.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, -200.F)); // scrolled content moves
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 300.F));  // fixed: unmoved
    }

    // --- S8 hit testing consumes clip rects -------------------------------------------
    {
        // panel(10,10 100x100) > button(50,50 100x100): the button's world box
        // extends past the panel; its clip rect is the panel box, so the part
        // an ancestor's overflow painted away must not be clickable.
        using HitTest = UI::HitTestSystem<Provider, Dim>;
        constexpr U32 kN = 2U;
        const std::array<Render2D::WorldBounds<Provider, Dim>, kN> world{{
            worldRect(0U, 10.F, 10.F, 100.F, 100.F),
            worldRect(1U, 50.F, 50.F, 100.F, 100.F)}};
        const std::array<UI::Interactable<Provider, Dim>, kN> interactables{{hittable(), hittable()}};
        const std::array<U32, kN> order{{0U, 1U}};
        const std::array<ClipRect, kN> clips{{
            {.x0 = 0.F, .y0 = 0.F, .x1 = 960.F, .y1 = 640.F},      // panel: viewport
            {.x0 = 10.F, .y0 = 10.F, .x1 = 110.F, .y1 = 110.F}}};  // button: panel box
        U32 target = HitTest::kNoRow;
        const auto inside = HitTest::hitTest(
            std::span<const Render2D::WorldBounds<Provider, Dim>>(world),
            std::span<const UI::Interactable<Provider, Dim>>(interactables),
            std::span<const U32>(order),
            std::span<const ClipRect>(clips),
            60.F, 60.F, target);
        R2D_TEST_CHECK_EQ(ctx, inside.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, target, 1U); // visible part of the button: hit

        const auto clipped_away = HitTest::hitTest(
            std::span<const Render2D::WorldBounds<Provider, Dim>>(world),
            std::span<const UI::Interactable<Provider, Dim>>(interactables),
            std::span<const U32>(order),
            std::span<const ClipRect>(clips),
            120.F, 60.F, target);
        R2D_TEST_CHECK_EQ(ctx, clipped_away.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, target, HitTest::kNoRow); // inside the box but clipped away

        const auto legacy = HitTest::hitTest(
            std::span<const Render2D::WorldBounds<Provider, Dim>>(world),
            std::span<const UI::Interactable<Provider, Dim>>(interactables),
            std::span<const U32>(order),
            std::span<const ClipRect>{},
            120.F, 60.F, target);
        R2D_TEST_CHECK_EQ(ctx, legacy.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, target, 1U); // empty clip span: legacy clip-unaware behavior

        const std::array<ClipRect, 1U> short_clips{{
            {.x0 = 0.F, .y0 = 0.F, .x1 = 1.F, .y1 = 1.F}}};
        const auto bad = HitTest::hitTest(
            std::span<const Render2D::WorldBounds<Provider, Dim>>(world),
            std::span<const UI::Interactable<Provider, Dim>>(interactables),
            std::span<const U32>(order),
            std::span<const ClipRect>(short_clips),
            60.F, 60.F, target);
        R2D_TEST_CHECK_EQ(ctx, bad.code, Render2D::SystemStatusCode::InvalidInput);
    }

    // --- S5 guards --------------------------------------------------------------------
    {
        constexpr U32 kN = 2U;
        const std::array<U32, kN> parents{{ClipRects::kNoRow, 0U}};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{{
            mode2(UI::kOverflowVisible, UI::kOverflowVisible),
            mode2(UI::kOverflowVisible, UI::kOverflowVisible)}};
        std::array<ScrollOffset<Provider, Dim>, kN> offsets{{
            {.x = 0.F, .y = 0.F}, {.x = 0.F, .y = 0.F}}};
        std::array<CoreTransform, kN> xf{{xfAt(0U, 0.F, 0.F), xfAt(1U, 0.F, 0.F)}};
        const std::array<CoreBounds, kN> bounds{{boxOf(0U, 10.F, 10.F), boxOf(1U, 10.F, 10.F)}};
        std::array<ClipRect, 1U> short_clips{};
        const auto bad1 = ClipRects::run(std::span<const U32>(parents),
                                         std::span<const LayoutMode<Provider, Dim>>(modes),
                                         std::span<const CoreTransform>(xf),
                                         std::span<const CoreBounds>(bounds),
                                         viewport, std::span<ClipRect>(short_clips));
        R2D_TEST_CHECK_EQ(ctx, bad1.code, Render2D::SystemStatusCode::InvalidInput);

        std::array<float, 5U> short_scratch{};
        const auto bad2 = Scroll::run(std::span<const U32>(parents),
                                      std::span<const LayoutMode<Provider, Dim>>(modes),
                                      std::span<ScrollOffset<Provider, Dim>>(offsets),
                                      std::span<CoreTransform>(xf),
                                      std::span<const CoreBounds>(bounds),
                                      std::span<float>(short_scratch));
        R2D_TEST_CHECK_EQ(ctx, bad2.code, Render2D::SystemStatusCode::InvalidInput);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.clip_rect: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
