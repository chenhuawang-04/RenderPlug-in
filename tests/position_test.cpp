// render2d.ui.position -- position:relative / absolute / fixed in the block
// LayoutSystem (decision UI_DESIGN.md #23).
//
// S1 absolute: root > {a(h30), overlay(abs, left10 top5, 50x20), b(h40)}.
//   overlay placed at (10,5) against the root box; b stacks under a as if the
//   overlay did not exist (y=30); root auto height ignores the overlay (70).
// S2 absolute right/bottom + stretch: in a 100x100 root, abs child anchored
//   right10 bottom10 (20x20) -> (70,70); abs child with left10 right10 and
//   auto width -> x=10 w=80.
// S3 fixed: deep child fixed left20 top30 lands at viewport (20,30) even
//   though its parent sits at y=50.
// S4 relative: in-flow child shifted by left5 top3; its sibling still stacks
//   by the UNSHIFTED box.
// S5 absolute static fallback + own children: abs box (no edges) after a
//   sibling keeps the flow y but does not advance it; its own child lays out
//   relative to the abs box.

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
using Render2D::UI::BoxSize;
using Render2D::UI::Padding;
using Render2D::UI::Margin;
using Render2D::UI::LayoutMode;
using Render2D::UI::Offset;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

BoxSize<Provider, Dim> px(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx};
}
BoxSize<Provider, Dim> autoBox() noexcept
{
    return {.width = 0.F, .height = 0.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizeAuto, .height_mode = Render2D::UI::kSizeAuto};
}
Offset<Provider, Dim> offset(U32 flags_, float t_, float r_, float b_, float l_) noexcept
{
    return {.top = t_, .right = r_, .bottom = b_, .left = l_, .edge_flags = flags_};
}
Offset<Provider, Dim> noOffset() noexcept { return offset(0U, 0.F, 0.F, 0.F, 0.F); }
LayoutMode<Provider, Dim> mode(U32 position_) noexcept
{
    return {.display = Render2D::UI::kDisplayBlock, .position = position_,
            .box_sizing = Render2D::UI::kBoxSizingContentBox, .overflow_x = Render2D::UI::kOverflowVisible,
            .overflow_y = Render2D::UI::kOverflowVisible};
}

template<Render2D::Usize N>
void runLayout(const std::array<U32, N>& parents_,
               const std::array<BoxSize<Provider, Dim>, N>& boxes_,
               const std::array<LayoutMode<Provider, Dim>, N>& modes_,
               const std::array<Offset<Provider, Dim>, N>& offsets_,
               Layout::Viewport viewport_,
               std::array<CoreTransform, N>& xf_,
               std::array<CoreBounds, N>& bounds_)
{
    const std::array<Padding<Provider, Dim>, N> pads{};
    const std::array<Margin<Provider, Dim>, N> margins{};
    const std::array<Render2D::UI::Border<Provider, Dim>, N> borders{};
    std::array<float, 6UZ * N> scratch{};
    const auto r = Layout::run(
        std::span<const U32>(parents_),
        std::span<const BoxSize<Provider, Dim>>(boxes_),
        std::span<const Padding<Provider, Dim>>(pads),
        std::span<const Margin<Provider, Dim>>(margins),
        std::span<const Render2D::UI::Border<Provider, Dim>>(borders),
        std::span<const LayoutMode<Provider, Dim>>(modes_),
        std::span<const Offset<Provider, Dim>>(offsets_),
        std::span<const float>{},
        std::span<const Render2D::UI::IntrinsicSize>{},
        std::span<const float>{},
        viewport_,
        std::span<CoreTransform>(xf_),
        std::span<CoreBounds>(bounds_),
        std::span<float>(scratch));
    (void)r;
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;
    constexpr U32 kStatic = Render2D::UI::kPositionStatic;
    constexpr U32 kAbs = Render2D::UI::kPositionAbsolute;
    constexpr U32 kFix = Render2D::UI::kPositionFixed;
    constexpr U32 kRel = Render2D::UI::kPositionRelative;

    // --- S1: absolute leaves the flow ---------------------------------------
    {
        constexpr U32 kN = 4U; // root, a, overlay, b
        const std::array<U32, kN> parents{Layout::kNoRow, 0U, 0U, 0U};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{autoBox(), px(0.F, 30.F), px(50.F, 20.F), px(0.F, 40.F)};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{mode(kStatic), mode(kStatic), mode(kAbs), mode(kStatic)};
        const std::array<Offset<Provider, Dim>, kN> offsets{
            noOffset(), noOffset(),
            offset(Render2D::UI::kEdgeLeft | Render2D::UI::kEdgeTop, 5.F, 0.F, 0.F, 10.F), noOffset()};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        runLayout(parents, boxes, modes, offsets,
                  {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F}, xf, bounds);

        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 10.F) && approx(xf[2].position_y, 5.F)); // anchored
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 50.F) && approx(boxH(bounds[2]), 20.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 0.F));  // a first
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 30.F)); // b stacks under a (overlay skipped)
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 70.F));  // root fits a+b only
    }

    // --- S2: absolute right/bottom anchor + left+right stretch ---------------
    {
        constexpr U32 kN = 3U; // root, anchored, stretched
        const std::array<U32, kN> parents{Layout::kNoRow, 0U, 0U};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{px(100.F, 100.F), px(20.F, 20.F), px(0.F, 10.F)};
        std::array<BoxSize<Provider, Dim>, kN> grow_boxes = boxes;
        grow_boxes[2].width_mode = Render2D::UI::kSizeAuto; // auto width + both edges -> stretch
        const std::array<LayoutMode<Provider, Dim>, kN> modes{mode(kStatic), mode(kAbs), mode(kAbs)};
        const std::array<Offset<Provider, Dim>, kN> offsets{
            noOffset(),
            offset(Render2D::UI::kEdgeRight | Render2D::UI::kEdgeBottom, 0.F, 10.F, 10.F, 0.F),
            offset(Render2D::UI::kEdgeLeft | Render2D::UI::kEdgeRight, 0.F, 10.F, 0.F, 10.F)};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        runLayout(parents, grow_boxes, modes, offsets,
                  {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F}, xf, bounds);

        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 70.F) && approx(xf[1].position_y, 70.F)); // 100-10-20
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 10.F) && approx(boxW(bounds[2]), 80.F));  // stretched
    }

    // --- S3: fixed against the viewport ---------------------------------------
    {
        constexpr U32 kN = 3U; // root, parent(h50 px at y=50 via margin? no: stack), fixed child
        const std::array<U32, kN> parents{Layout::kNoRow, 0U, 1U};
        std::array<BoxSize<Provider, Dim>, kN> boxes{autoBox(), px(0.F, 50.F), px(10.F, 10.F)};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{mode(kStatic), mode(kStatic), mode(kFix)};
        const std::array<Offset<Provider, Dim>, kN> offsets{
            noOffset(), noOffset(),
            offset(Render2D::UI::kEdgeLeft | Render2D::UI::kEdgeTop, 30.F, 0.F, 0.F, 20.F)};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        runLayout(parents, boxes, modes, offsets,
                  {.world_x = 7.F, .world_y = 9.F, .width = 200.F, .height = 300.F}, xf, bounds);

        // viewport origin (7,9): fixed lands at (7+20, 9+30), ignoring the parent.
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 27.F) && approx(xf[2].position_y, 39.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 50.F)); // parent unaffected
    }

    // --- S4: relative shifts visually, siblings stack unshifted ----------------
    {
        constexpr U32 kN = 3U; // root, shifted, sibling
        const std::array<U32, kN> parents{Layout::kNoRow, 0U, 0U};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{autoBox(), px(0.F, 30.F), px(0.F, 10.F)};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{mode(kStatic), mode(kRel), mode(kStatic)};
        const std::array<Offset<Provider, Dim>, kN> offsets{
            noOffset(),
            offset(Render2D::UI::kEdgeLeft | Render2D::UI::kEdgeTop, 3.F, 0.F, 0.F, 5.F), noOffset()};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        runLayout(parents, boxes, modes, offsets,
                  {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F}, xf, bounds);

        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 5.F) && approx(xf[1].position_y, 3.F)); // shifted
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 30.F)); // sibling stacks by the unshifted box
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 40.F));  // root height unaffected by the shift
    }

    // --- S5: absolute static fallback + children of an abs box -----------------
    {
        constexpr U32 kN = 4U; // root, a(h30), abs(no edges, auto h), child of abs (h25)
        const std::array<U32, kN> parents{Layout::kNoRow, 0U, 0U, 2U};
        const std::array<BoxSize<Provider, Dim>, kN> boxes{autoBox(), px(0.F, 30.F), autoBox(), px(0.F, 25.F)};
        const std::array<LayoutMode<Provider, Dim>, kN> modes{mode(kStatic), mode(kStatic), mode(kAbs), mode(kStatic)};
        const std::array<Offset<Provider, Dim>, kN> offsets{noOffset(), noOffset(), noOffset(), noOffset()};
        std::array<CoreTransform, kN> xf{};
        std::array<CoreBounds, kN> bounds{};
        runLayout(parents, boxes, modes, offsets,
                  {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F}, xf, bounds);

        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 30.F)); // static y = flow cursor, not advanced
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 25.F));  // auto height fits its own child
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 30.F)); // child inside the abs box
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 30.F));  // root fits only a
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.position: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
