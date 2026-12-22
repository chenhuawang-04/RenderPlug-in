// render2d.ui.scroll_engineering -- decision #39: scrollbar geometry + drag
// inversion, CSS scroll-snap (mandatory/proximity + start/center/end + padding),
// smooth scrolling (spring-damper & exponential settle), virtualized scroll
// windows (uniform O(1) & variable O(log N)), and incremental layout dirty
// propagation / selective relayout planning & commit.

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using ScrollbarSys = Render2D::UI::ScrollbarSystem<Provider, Dim>;
using SnapSys = Render2D::UI::ScrollSnapSystem<Provider, Dim>;
using SmoothSys = Render2D::UI::SmoothScrollSystem<Provider, Dim>;
using VirtualSys = Render2D::UI::VirtualScrollSystem<Provider, Dim>;
using IncLayoutSys = Render2D::UI::IncrementalLayoutSystem<Provider, Dim>;
using Render2D::UI::LayoutCacheEntry;
using Render2D::UI::LayoutDirty;
using Render2D::UI::ScrollbarMetrics;
using Render2D::UI::ScrollbarStyle;
using Render2D::UI::ScrollOffset;
using Render2D::UI::ScrollSnapConfig;
using Render2D::UI::ScrollSnapItem;
using Render2D::UI::SmoothScrollState;
using Render2D::UI::VirtualWindow;

static_assert(Render2D::UI::SupportedUiComponent<Provider, Dim, ScrollbarStyle<Provider, Dim>>);
static_assert(Render2D::UI::SupportedUiComponent<Provider, Dim, SmoothScrollState<Provider, Dim>>);
static_assert(Render2D::UI::SupportedUiComponent<Provider, Dim, ScrollSnapConfig<Provider, Dim>>);
static_assert(Render2D::UI::SupportedUiComponent<Provider, Dim, LayoutDirty<Provider, Dim>>);

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.05F && (b_ - a_) < 0.05F; }

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1: Scrollbar geometry, min thumb, auto-hide, drag inversion --------
    {
        const ScrollbarStyle<Provider, Dim> vstyle{
            .thickness = 12.F, .min_thumb_length = 24.F,
            .axis = Render2D::UI::kScrollAxisVertical, .auto_hide = 1U};
        const ScrollbarSys::ViewportRect vp{.world_x = 10.F, .world_y = 20.F, .width = 200.F, .height = 100.F};
        ScrollbarMetrics m{};

        // Content fits viewport -> hidden when auto_hide=1.
        R2D_TEST_CHECK_EQ(ctx, ScrollbarSys::compute(vstyle, vp, 80.F, 0.F, m).code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, m.visible, 0U);

        // Content = 400 over 100 viewport -> ratio 1/4 -> thumb_h = 25 (>= 24).
        // max_scroll = 300, scroll = 150 (halfway) -> travel = 75 -> thumb_y = 20 + 37.5 = 57.5.
        R2D_TEST_CHECK_EQ(ctx, ScrollbarSys::compute(vstyle, vp, 400.F, 150.F, m).code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, m.visible, 1U);
        R2D_TEST_CHECK(ctx, approx(m.track_x, 198.F)); // 10 + 200 - 12
        R2D_TEST_CHECK(ctx, approx(m.track_y, 20.F));
        R2D_TEST_CHECK(ctx, approx(m.thumb_h, 25.F));
        R2D_TEST_CHECK(ctx, approx(m.thumb_y, 57.5F));

        // Huge content -> clamped to min_thumb_length = 24.
        R2D_TEST_CHECK_EQ(ctx, ScrollbarSys::compute(vstyle, vp, 10000.F, 0.F, m).code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(m.thumb_h, 24.F));

        // Drag inversion: 15px thumb delta over travel 75px -> 15 * (300 / 75) = 60px scroll delta.
        const float scroll_delta = ScrollbarSys::thumbDeltaToScrollDelta(100.F, 25.F, 100.F, 400.F, 15.F);
        R2D_TEST_CHECK(ctx, approx(scroll_delta, 60.F));
    }

    // --- S2: Scroll-snap (mandatory, proximity, start/center/end, padding) ---
    {
        const std::array<ScrollSnapItem, 3> items{
            ScrollSnapItem{.start = 0.F,   .size = 100.F, .align = Render2D::UI::kScrollSnapAlignStart},
            ScrollSnapItem{.start = 100.F, .size = 100.F, .align = Render2D::UI::kScrollSnapAlignCenter},
            ScrollSnapItem{.start = 200.F, .size = 100.F, .align = Render2D::UI::kScrollSnapAlignEnd}};
        float snapped = 0.F;

        // Mandatory start/center/end on viewport=100, content=300:
        // item0 target=0, item1 target=100+50-50=100, item2 target=200+100-100=200.
        const ScrollSnapConfig<Provider, Dim> mand{
            .strictness = Render2D::UI::kScrollSnapMandatory, .proximity_threshold = 0.F,
            .padding_start = 0.F, .padding_end = 0.F};
        const auto r1 = SnapSys::resolve(mand, 100.F, 300.F, 118.F, items, snapped);
        R2D_TEST_CHECK_EQ(ctx, r1.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r1.write_count, 1U);
        R2D_TEST_CHECK(ctx, approx(snapped, 100.F));

        // Proximity threshold = 15px: at 130 (dist 30 > 15) -> does NOT snap; at 110 (dist 10 <= 15) -> snaps to 100.
        const ScrollSnapConfig<Provider, Dim> prox{
            .strictness = Render2D::UI::kScrollSnapProximity, .proximity_threshold = 15.F,
            .padding_start = 0.F, .padding_end = 0.F};
        const auto r2 = SnapSys::resolve(prox, 100.F, 300.F, 130.F, items, snapped);
        R2D_TEST_CHECK_EQ(ctx, r2.write_count, 0U);
        R2D_TEST_CHECK(ctx, approx(snapped, 130.F));

        const auto r3 = SnapSys::resolve(prox, 100.F, 300.F, 110.F, items, snapped);
        R2D_TEST_CHECK_EQ(ctx, r3.write_count, 1U);
        R2D_TEST_CHECK(ctx, approx(snapped, 100.F));

        // scroll-padding-start = 20 shifts item1 start target to 100 - 20 = 80.
        const std::array<ScrollSnapItem, 1> pad_item{
            ScrollSnapItem{.start = 100.F, .size = 100.F, .align = Render2D::UI::kScrollSnapAlignStart}};
        const ScrollSnapConfig<Provider, Dim> padded{
            .strictness = Render2D::UI::kScrollSnapMandatory, .proximity_threshold = 0.F,
            .padding_start = 20.F, .padding_end = 0.F};
        R2D_TEST_CHECK_EQ(ctx, SnapSys::resolve(padded, 100.F, 300.F, 95.F, pad_item, snapped).write_count, 1U);
        R2D_TEST_CHECK(ctx, approx(snapped, 80.F));
    }

    // --- S3: Smooth scrolling (spring-damper & exponential convergence) ------
    {
        std::array<ScrollOffset<Provider, Dim>, 2> offsets{
            ScrollOffset<Provider, Dim>{.x = 0.F, .y = 0.F},
            ScrollOffset<Provider, Dim>{.x = 0.F, .y = 0.F}};
        std::array<SmoothScrollState<Provider, Dim>, 2> states{
            SmoothScrollState<Provider, Dim>{.target_x = 0.F, .target_y = 200.F,
                                             .velocity_x = 0.F, .velocity_y = 0.F,
                                             .stiffness = 144.F, .damping = 0.F, .active = 1U}, // spring
            SmoothScrollState<Provider, Dim>{.target_x = 100.F, .target_y = 0.F,
                                             .velocity_x = 0.F, .velocity_y = 0.F,
                                             .stiffness = 0.F, .damping = 0.F, .active = 1U}};  // exponential

        const auto first_step = SmoothSys::step(0.016F, offsets, states);
        R2D_TEST_CHECK_EQ(ctx, first_step.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, first_step.write_count, 2U);
        R2D_TEST_CHECK(ctx, offsets[0].y > 0.F && offsets[0].y < 200.F);
        R2D_TEST_CHECK(ctx, offsets[1].x > 0.F && offsets[1].x < 100.F);

        for (U32 frame = 0U; frame < 180U; ++frame) {
            (void)SmoothSys::step(0.016F, offsets, states);
        }
        R2D_TEST_CHECK_EQ(ctx, states[0].active, 0U);
        R2D_TEST_CHECK_EQ(ctx, states[1].active, 0U);
        R2D_TEST_CHECK(ctx, approx(offsets[0].y, 200.F));
        R2D_TEST_CHECK(ctx, approx(offsets[1].x, 100.F));
        // Settled rows perform zero work.
        R2D_TEST_CHECK_EQ(ctx, SmoothSys::step(0.016F, offsets, states).write_count, 0U);
    }

    // --- S4: Virtual scroll (uniform 100,000 rows & variable prefix-sum) -----
    {
        // Uniform: 100,000 items, height=40, gap=10 (stride=50), viewport=200, scroll=25000 (item 500), overscan=2.
        VirtualWindow vw{};
        const auto ru = VirtualSys::computeUniform(100000U, 40.F, 10.F, 200.F, 25000.F, 2U, vw);
        R2D_TEST_CHECK_EQ(ctx, ru.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, vw.first_index, 498U);
        R2D_TEST_CHECK_EQ(ctx, vw.visible_count, 9U); // 500..504 (5) + 2 before + 2 after = 9
        R2D_TEST_CHECK(ctx, approx(vw.first_offset, 498.F * 50.F));
        R2D_TEST_CHECK(ctx, approx(vw.content_extent, 100000.F * 40.F + 99999.F * 10.F));

        // Variable heights: [20, 50, 30, 100, 40], gap=10 ->
        //   0: [0, 20), 1: [30, 80), 2: [90, 120), 3: [130, 230), 4: [240, 280).
        // Viewport=80 at scroll=85 -> intersects items 2 ([90,120)) and 3 ([130,230)); with overscan=1 -> 1..4 (4 items).
        const std::array<float, 5> extents{20.F, 50.F, 30.F, 100.F, 40.F};
        std::array<float, 5> prefix{};
        R2D_TEST_CHECK_EQ(ctx, VirtualSys::buildPrefixOffsets(extents, 10.F, prefix).code,
                          Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(prefix[4], 280.F));

        const auto rv = VirtualSys::computeVariable(prefix, 10.F, 80.F, 85.F, 1U, vw);
        R2D_TEST_CHECK_EQ(ctx, rv.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, vw.first_index, 1U);
        R2D_TEST_CHECK_EQ(ctx, vw.visible_count, 4U); // indices 1, 2, 3, 4
        R2D_TEST_CHECK(ctx, approx(vw.first_offset, 30.F));
        R2D_TEST_CHECK(ctx, approx(vw.content_extent, 280.F));
    }

    // --- S5: Incremental layout dirty propagation, clean skip & commit -------
    {
        // Tree: 0 (root) -> 1 (branch A) -> 2 (leaf A1), 3 (branch B) -> 4 (leaf B1)
        const std::array<U32, 5> parents{IncLayoutSys::kNoRow, 0U, 1U, 0U, 3U};
        std::array<float, 5> avail_w{400.F, 200.F, 200.F, 200.F, 200.F};
        std::array<float, 5> avail_h{300.F, 150.F, 50.F, 150.F, 50.F};
        std::array<U32, 5> hashes{10U, 20U, 30U, 40U, 50U};
        std::array<LayoutCacheEntry, 5> cache{};
        std::array<LayoutDirty<Provider, Dim>, 5> dirty{};

        // Frame 1: cold cache -> all 5 rows need relayout.
        const auto p1 = IncLayoutSys::planRelayout(parents, avail_w, avail_h, hashes, cache, dirty);
        R2D_TEST_CHECK_EQ(ctx, p1.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, p1.write_count, 5U);
        const auto c1 = IncLayoutSys::commitRelayout(avail_w, avail_h, hashes, cache, dirty);
        R2D_TEST_CHECK_EQ(ctx, c1.write_count, 5U);
        R2D_TEST_CHECK_EQ(ctx, dirty[4].generation, 1U);

        // Frame 2: nothing changed -> 0 rows relaid out!
        const auto p2 = IncLayoutSys::planRelayout(parents, avail_w, avail_h, hashes, cache, dirty);
        R2D_TEST_CHECK_EQ(ctx, p2.write_count, 0U);

        // Frame 3: mutate ONLY leaf A1 (row 2) hash -> rows 0, 1, 2 flagged kDirtyRelayout;
        // clean branch B (rows 3, 4) skipped completely!
        hashes[2] = 31U;
        const auto p3 = IncLayoutSys::planRelayout(parents, avail_w, avail_h, hashes, cache, dirty);
        R2D_TEST_CHECK_EQ(ctx, p3.write_count, 3U);
        R2D_TEST_CHECK(ctx, (dirty[0].flags & Render2D::UI::kDirtyRelayout) != 0U);
        R2D_TEST_CHECK(ctx, (dirty[1].flags & Render2D::UI::kDirtyRelayout) != 0U);
        R2D_TEST_CHECK(ctx, (dirty[2].flags & Render2D::UI::kDirtyRelayout) != 0U);
        R2D_TEST_CHECK(ctx, (dirty[3].flags & Render2D::UI::kDirtyRelayout) == 0U);
        R2D_TEST_CHECK(ctx, (dirty[4].flags & Render2D::UI::kDirtyRelayout) == 0U);

        const auto c3 = IncLayoutSys::commitRelayout(avail_w, avail_h, hashes, cache, dirty);
        R2D_TEST_CHECK_EQ(ctx, c3.write_count, 3U);
        R2D_TEST_CHECK_EQ(ctx, dirty[2].generation, 2U);
        R2D_TEST_CHECK_EQ(ctx, dirty[4].generation, 1U); // untouched clean branch

        // Frame 4: mutate branch B (row 3) available width -> cascades to its child row 4 + ancestor root 0,
        // while branch A (rows 1, 2) stays untouched!
        avail_w[3] = 240.F;
        const auto p4 = IncLayoutSys::planRelayout(parents, avail_w, avail_h, hashes, cache, dirty);
        R2D_TEST_CHECK_EQ(ctx, p4.write_count, 3U);
        R2D_TEST_CHECK(ctx, (dirty[0].flags & Render2D::UI::kDirtyRelayout) != 0U);
        R2D_TEST_CHECK(ctx, (dirty[1].flags & Render2D::UI::kDirtyRelayout) == 0U);
        R2D_TEST_CHECK(ctx, (dirty[2].flags & Render2D::UI::kDirtyRelayout) == 0U);
        R2D_TEST_CHECK(ctx, (dirty[3].flags & Render2D::UI::kDirtyRelayout) != 0U);
        R2D_TEST_CHECK(ctx, (dirty[4].flags & Render2D::UI::kDirtyRelayout) != 0U);

        // Guard: non-preorder parent_rows (parent >= child) -> InvalidInput.
        const std::array<U32, 2> bad_parents{1U, IncLayoutSys::kNoRow};
        std::array<float, 2> bw{};
        std::array<U32, 2> bh{};
        std::array<LayoutCacheEntry, 2> bc{};
        std::array<LayoutDirty<Provider, Dim>, 2> bd{};
        R2D_TEST_CHECK_EQ(ctx, IncLayoutSys::planRelayout(bad_parents, bw, bw, bh, bc, bd).code,
                          Render2D::SystemStatusCode::InvalidInput);
    }

    return ctx.result();
}
