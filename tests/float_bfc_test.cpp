// render2d.ui.float_bfc -- decision #37: CSS 2.1 §9.5 floats, clearance, and
// Block Formatting Context (BFC) avoidance & float containment.
//
// S1: left + right floats side-by-side and drop past shorter float when narrow.
// S2: float top monotonicity (rule 5) + clear on a float.
// S3: clear: left / right / both on in-flow blocks.
// S4: BFC avoidance (overflow:hidden auto-width shrinks beside float; fixed-width
//     kBfcRoot drops below float) vs non-BFC behind float + availableBandAt query.
// S5: container BFC float containment vs non-BFC collapse.
// S6: margins/box-model + Strict POD static_assert + capacity/input guards.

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
using FloatSys = Render2D::UI::FloatLayoutSystem<Provider, Dim>;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;
using Render2D::UI::BoxSize;
using Render2D::UI::FloatBand;
using Render2D::UI::FloatExclusion;
using Render2D::UI::FloatStyle;
using Render2D::UI::LayoutMode;
using Render2D::UI::Margin;
using Render2D::UI::Padding;

static_assert(Render2D::UI::SupportedUiComponent<Provider, Dim, FloatStyle<Provider, Dim>>);

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

BoxSize<Provider, Dim> pxBox(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx};
}
BoxSize<Provider, Dim> autoWBox(float h_) noexcept
{
    return {.width = 0.F, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizeAuto, .height_mode = Render2D::UI::kSizePx};
}
FloatStyle<Provider, Dim> makeFloat(U32 f_, U32 c_ = Render2D::UI::kClearNone, U32 bfc_ = Render2D::UI::kBfcNone) noexcept
{
    return {.float_mode = f_, .clear_mode = c_, .bfc_flags = bfc_};
}
LayoutMode<Provider, Dim> makeMode(U32 overflow_ = Render2D::UI::kOverflowVisible) noexcept
{
    return {.display = Render2D::UI::kDisplayBlock, .position = Render2D::UI::kPositionStatic,
            .box_sizing = Render2D::UI::kBoxSizingContentBox,
            .overflow_x = overflow_, .overflow_y = overflow_};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1: left + right floats & drop past shorter float -------------------
    {
        // Container width = 300 at (10, 20):
        //   0: float left  100x60 -> (10, 20)
        //   1: float right  80x40 -> (230, 20)  [remaining band at y=20 is 120px]
        //   2: float left  150x30 -> doesn't fit 120px -> drops past right float (y=60),
        //      where band is [110, 310) = 200px >= 150px -> placed at (110, 60)!
        const std::array<BoxSize<Provider, Dim>, 3> boxes{pxBox(100.F, 60.F), pxBox(80.F, 40.F), pxBox(150.F, 30.F)};
        const std::array<FloatStyle<Provider, Dim>, 3> fstyles{
            makeFloat(Render2D::UI::kFloatLeft),
            makeFloat(Render2D::UI::kFloatRight),
            makeFloat(Render2D::UI::kFloatLeft)};
        std::array<FloatExclusion, 4> excl{};
        std::array<CoreTransform, 3> xf{};
        std::array<CoreBounds, 3> bounds{};
        U32 excl_count = 0U;
        float content_h = 0.F;

        const auto r = FloatSys::run(
            {.world_x = 10.F, .world_y = 20.F, .width = 300.F, .establishes_bfc = true},
            boxes, fstyles, {}, {}, {}, {}, excl, xf, bounds, excl_count, content_h);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, excl_count, 3U);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 10.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 20.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 230.F)); // 10 + 300 - 80
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 20.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 110.F)); // beside float 0
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 60.F));  // dropped past float 1 (20+40)
        R2D_TEST_CHECK(ctx, approx(content_h, 70.F));         // 60+30 - 20 = 70
    }

    // --- S2: float monotonicity (rule 5) + clear on a float ------------------
    {
        // Container width = 200:
        //   0: float left 120x50 -> (0, 0)
        //   1: float left 100x30 -> doesn't fit 80px -> drops to (0, 50)
        //   2: float right 50x20 -> even though right side at y=0 is free, CSS rule 5
        //      forbids rising above earlier float 1's top (y=50) -> placed at (150, 50)!
        //   3: float left 40x20 with clear:left -> drops below max_left_bottom (80) -> (0, 80)!
        const std::array<BoxSize<Provider, Dim>, 4> boxes{
            pxBox(120.F, 50.F), pxBox(100.F, 30.F), pxBox(50.F, 20.F), pxBox(40.F, 20.F)};
        const std::array<FloatStyle<Provider, Dim>, 4> fstyles{
            makeFloat(Render2D::UI::kFloatLeft),
            makeFloat(Render2D::UI::kFloatLeft),
            makeFloat(Render2D::UI::kFloatRight),
            makeFloat(Render2D::UI::kFloatLeft, Render2D::UI::kClearLeft)};
        std::array<FloatExclusion, 4> excl{};
        std::array<CoreTransform, 4> xf{};
        std::array<CoreBounds, 4> bounds{};
        U32 excl_count = 0U;
        float content_h = 0.F;

        const auto r = FloatSys::run(
            {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .establishes_bfc = true},
            boxes, fstyles, {}, {}, {}, {}, excl, xf, bounds, excl_count, content_h);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 50.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 150.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 50.F)); // rule 5 monotonic top
        R2D_TEST_CHECK(ctx, approx(xf[3].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 80.F)); // cleared left floats
    }

    // --- S3: clear: left / right / both on in-flow blocks --------------------
    {
        //   0: float left  60x80 -> y=[0, 80)
        //   1: float right 60x50 -> y=[0, 50)
        //   2: block clear:right h=10 -> y=50 (clears right float, stays beside left float)
        //   3: block clear:both  h=20 -> y=80 (clears left float)
        const std::array<BoxSize<Provider, Dim>, 4> boxes{
            pxBox(60.F, 80.F), pxBox(60.F, 50.F), autoWBox(10.F), autoWBox(20.F)};
        const std::array<FloatStyle<Provider, Dim>, 4> fstyles{
            makeFloat(Render2D::UI::kFloatLeft),
            makeFloat(Render2D::UI::kFloatRight),
            makeFloat(Render2D::UI::kFloatNone, Render2D::UI::kClearRight),
            makeFloat(Render2D::UI::kFloatNone, Render2D::UI::kClearBoth)};
        std::array<FloatExclusion, 4> excl{};
        std::array<CoreTransform, 4> xf{};
        std::array<CoreBounds, 4> bounds{};
        U32 excl_count = 0U;
        float content_h = 0.F;

        const auto r = FloatSys::run(
            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .establishes_bfc = false},
            boxes, fstyles, {}, {}, {}, {}, excl, xf, bounds, excl_count, content_h);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 50.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 80.F));
        R2D_TEST_CHECK(ctx, approx(content_h, 100.F));
    }

    // --- S4: BFC avoidance vs non-BFC + availableBandAt ----------------------
    {
        // Container width = 300:
        //   0: float left 100x60 -> x=[0,100), y=[0,60)
        //   1: non-BFC block auto-w h=20 -> slides behind float: x=0, y=0, w=300
        //   2: BFC block (overflow:hidden) auto-w h=20 -> avoids float: x=100, y=20, w=200
        //   3: BFC block (kBfcRoot) fixed w=250 h=30 -> doesn't fit 200px at y=40 ->
        //      drops below float to y=60, x=0, w=250!
        const std::array<BoxSize<Provider, Dim>, 4> boxes{
            pxBox(100.F, 60.F), autoWBox(20.F), autoWBox(20.F), pxBox(250.F, 30.F)};
        const std::array<FloatStyle<Provider, Dim>, 4> fstyles{
            makeFloat(Render2D::UI::kFloatLeft),
            makeFloat(Render2D::UI::kFloatNone),
            makeFloat(Render2D::UI::kFloatNone),
            makeFloat(Render2D::UI::kFloatNone, Render2D::UI::kClearNone, Render2D::UI::kBfcRoot)};
        const std::array<LayoutMode<Provider, Dim>, 4> modes{
            makeMode(Render2D::UI::kOverflowVisible),
            makeMode(Render2D::UI::kOverflowVisible),
            makeMode(Render2D::UI::kOverflowHidden),
            makeMode(Render2D::UI::kOverflowVisible)};
        std::array<FloatExclusion, 4> excl{};
        std::array<CoreTransform, 4> xf{};
        std::array<CoreBounds, 4> bounds{};
        U32 excl_count = 0U;
        float content_h = 0.F;

        const FloatSys::ContainerRect crect{.world_x = 0.F, .world_y = 0.F, .width = 300.F, .establishes_bfc = true};
        const auto r = FloatSys::run(crect, boxes, fstyles, {}, {}, {}, modes, excl, xf, bounds, excl_count, content_h);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        // Non-BFC block behind float
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 300.F));
        // Auto-width BFC block shrinks beside float
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 100.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 20.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 200.F));
        // Fixed-width BFC block drops below float
        R2D_TEST_CHECK(ctx, approx(xf[3].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 60.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[3]), 250.F));

        // availableBandAt query for inline line boxes
        const FloatBand beside = FloatSys::availableBandAt(
            crect, std::span<const FloatExclusion>(excl.data(), excl_count), 10.F, 15.F);
        R2D_TEST_CHECK(ctx, approx(beside.left_x, 100.F));
        R2D_TEST_CHECK(ctx, approx(beside.right_x, 300.F));
        R2D_TEST_CHECK(ctx, approx(beside.width, 200.F));
        const FloatBand below = FloatSys::availableBandAt(
            crect, std::span<const FloatExclusion>(excl.data(), excl_count), 60.F, 15.F);
        R2D_TEST_CHECK(ctx, approx(below.left_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(below.width, 300.F));
    }

    // --- S5: container BFC float containment vs non-BFC collapse -------------
    {
        const std::array<BoxSize<Provider, Dim>, 1> boxes{pxBox(80.F, 90.F)};
        const std::array<FloatStyle<Provider, Dim>, 1> fstyles{makeFloat(Render2D::UI::kFloatLeft)};
        std::array<FloatExclusion, 2> excl{};
        std::array<CoreTransform, 1> xf{};
        std::array<CoreBounds, 1> bounds{};
        U32 excl_count = 0U;
        float h_bfc = 0.F;
        float h_non = 0.F;

        R2D_TEST_CHECK_EQ(ctx, FloatSys::run(
            {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .establishes_bfc = true},
            boxes, fstyles, {}, {}, {}, {}, excl, xf, bounds, excl_count, h_bfc).code,
            Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(h_bfc, 90.F));

        R2D_TEST_CHECK_EQ(ctx, FloatSys::run(
            {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .establishes_bfc = false},
            boxes, fstyles, {}, {}, {}, {}, excl, xf, bounds, excl_count, h_non).code,
            Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(h_non, 0.F));
    }

    // --- S6: float margins + guards ------------------------------------------
    {
        // Float left 60x40 with margins (t=5, r=10, b=7, l=8) -> exclusion [0, 78) x [0, 52),
        // border box at (8, 5), size 60x40; second left float starts at x = 78.
        const std::array<BoxSize<Provider, Dim>, 2> boxes{pxBox(60.F, 40.F), pxBox(50.F, 30.F)};
        const std::array<FloatStyle<Provider, Dim>, 2> fstyles{
            makeFloat(Render2D::UI::kFloatLeft), makeFloat(Render2D::UI::kFloatLeft)};
        const std::array<Margin<Provider, Dim>, 2> margins{
            Margin<Provider, Dim>{.top = 5.F, .right = 10.F, .bottom = 7.F, .left = 8.F},
            Margin<Provider, Dim>{.top = 0.F, .right = 0.F, .bottom = 0.F, .left = 0.F}};
        std::array<FloatExclusion, 2> excl{};
        std::array<CoreTransform, 2> xf{};
        std::array<CoreBounds, 2> bounds{};
        U32 excl_count = 0U;
        float content_h = 0.F;

        const auto r = FloatSys::run(
            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .establishes_bfc = true},
            boxes, fstyles, {}, margins, {}, {}, excl, xf, bounds, excl_count, content_h);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 8.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 5.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 40.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 78.F)); // 8 + 60 + 10
        R2D_TEST_CHECK(ctx, approx(content_h, 52.F));       // 5 + 40 + 7

        // Exclusion buffer too small -> InsufficientCapacity
        std::array<FloatExclusion, 1> tiny_excl{};
        R2D_TEST_CHECK_EQ(ctx, FloatSys::run(
            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .establishes_bfc = true},
            boxes, fstyles, {}, margins, {}, {}, tiny_excl, xf, bounds, excl_count, content_h).code,
            Render2D::SystemStatusCode::InsufficientCapacity);
    }

    return ctx.result();
}
