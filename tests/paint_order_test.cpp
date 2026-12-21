// render2d.ui.paint_order -- stacking order + effective opacity
// (PaintOrderSystem) and painter's-order sprite emission
// (PaintSystem::runOrdered), decision UI_DESIGN.md #27.
//
// S1 sibling z reorder: root + children z={0, +5, -1} paint back-to-front as
//    root, z-1, z0, z+5.
// S2 subtree grouping + nested opacity product: a z-raised child's whole
//    subtree stays contiguous; effective opacity multiplies down the chain.
// S3 equal z is stable (row order); multiple roots keep their relative order.
// S4 guards: wrong sizes / short scratch / bad parent are rejected.
// S5 PaintSystem::runOrdered: slot i is built from paint_order_[i] with
//    source_id preserved; effective opacity folds into alpha; premultiply
//    scales RGB by A (and zeroes RGB at alpha 0).

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <iostream>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::I32;
using Render2D::U32;
using Render2D::UI::Background;
using Render2D::UI::Opacity;
using Render2D::UI::Visibility;
using Render2D::UI::ZIndex;
using PaintOrder = Render2D::UI::PaintOrderSystem<Provider, Dim>;
using Paint = Render2D::UI::PaintSystem<Provider, Dim>;
using CoreSprite = Render2D::Sprite<Provider, Dim>;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }

ZIndex<Provider, Dim> z(I32 v_) noexcept { return {.value = v_}; }
Opacity<Provider, Dim> op(float v_) noexcept { return {.value = v_}; }
Visibility<Provider, Dim> vis(U32 v_) noexcept { return {.visible = v_}; }
Background<Provider, Dim> bg(U32 color_) noexcept
{
    return {.color_rgba8 = color_, .texture_id = 0U, .texture_generation = 0U,
            .repeat = 0U, .size_mode = 0U, .pos_x = 0.F, .pos_y = 0.F};
}

U32 channel(U32 color_, U32 shift_) noexcept { return (color_ >> shift_) & 0xFFU; }

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1 sibling z reorder ---------------------------------------------------
    {
        constexpr U32 kN = 4U; // root + a(z0) + b(z+5) + c(z-1)
        const std::array<U32, kN> parents{{PaintOrder::kNoRow, 0U, 0U, 0U}};
        const std::array<ZIndex<Provider, Dim>, kN> zs{{z(0), z(0), z(5), z(-1)}};
        const std::array<Opacity<Provider, Dim>, kN> ops{{op(1.F), op(1.F), op(1.F), op(1.F)}};
        std::array<U32, kN> order{};
        std::array<float, kN> eff{};
        std::array<U32, 3UZ * kN> scratch{};
        const auto r = PaintOrder::run(std::span<const U32>(parents),
                                       std::span<const ZIndex<Provider, Dim>>(zs),
                                       std::span<const Opacity<Provider, Dim>>(ops),
                                       std::span<U32>(order),
                                       std::span<float>(eff),
                                       std::span<U32>(scratch));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 4U);
        R2D_TEST_CHECK_EQ(ctx, order[0], 0U); // root first (paints at the back)
        R2D_TEST_CHECK_EQ(ctx, order[1], 3U); // z-1
        R2D_TEST_CHECK_EQ(ctx, order[2], 1U); // z0
        R2D_TEST_CHECK_EQ(ctx, order[3], 2U); // z+5
        R2D_TEST_CHECK(ctx, approx(eff[0], 1.F));
    }

    // --- S2 subtree grouping + opacity product -----------------------------------
    {
        // root(op .5) > a(z5, op .5) > grand(op .5); root > b(z-1).
        // Paint: root, b, a, grand -- a's subtree stays whole despite b's lower z.
        constexpr U32 kN = 4U;
        const std::array<U32, kN> parents{{PaintOrder::kNoRow, 0U, 1U, 0U}};
        const std::array<ZIndex<Provider, Dim>, kN> zs{{z(0), z(5), z(0), z(-1)}};
        const std::array<Opacity<Provider, Dim>, kN> ops{{op(0.5F), op(0.5F), op(0.5F), op(1.F)}};
        std::array<U32, kN> order{};
        std::array<float, kN> eff{};
        std::array<U32, 3UZ * kN> scratch{};
        const auto r = PaintOrder::run(std::span<const U32>(parents),
                                       std::span<const ZIndex<Provider, Dim>>(zs),
                                       std::span<const Opacity<Provider, Dim>>(ops),
                                       std::span<U32>(order),
                                       std::span<float>(eff),
                                       std::span<U32>(scratch));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, order[0], 0U);
        R2D_TEST_CHECK_EQ(ctx, order[1], 3U); // b (z-1) before a's subtree
        R2D_TEST_CHECK_EQ(ctx, order[2], 1U); // a
        R2D_TEST_CHECK_EQ(ctx, order[3], 2U); // grand, contiguous with a
        R2D_TEST_CHECK(ctx, approx(eff[1], 0.25F));  // .5 * .5
        R2D_TEST_CHECK(ctx, approx(eff[2], 0.125F)); // .5 * .5 * .5
        R2D_TEST_CHECK(ctx, approx(eff[3], 0.5F));   // .5 * 1
    }

    // --- S3 stability + multiple roots -------------------------------------------
    {
        constexpr U32 kN = 5U; // two roots, children with equal z keep row order
        const std::array<U32, kN> parents{{PaintOrder::kNoRow, PaintOrder::kNoRow, 1U, 1U, 1U}};
        const std::array<ZIndex<Provider, Dim>, kN> zs{{z(0), z(0), z(2), z(2), z(0)}};
        const std::array<Opacity<Provider, Dim>, kN> ops{{op(1.F), op(1.F), op(1.F), op(1.F), op(1.F)}};
        std::array<U32, kN> order{};
        std::array<float, kN> eff{};
        std::array<U32, 3UZ * kN> scratch{};
        const auto r = PaintOrder::run(std::span<const U32>(parents),
                                       std::span<const ZIndex<Provider, Dim>>(zs),
                                       std::span<const Opacity<Provider, Dim>>(ops),
                                       std::span<U32>(order),
                                       std::span<float>(eff),
                                       std::span<U32>(scratch));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, order[0], 0U); // root A
        R2D_TEST_CHECK_EQ(ctx, order[1], 1U); // root B
        R2D_TEST_CHECK_EQ(ctx, order[2], 4U); // z0 child first
        R2D_TEST_CHECK_EQ(ctx, order[3], 2U); // equal z=2: row 2 before row 3
        R2D_TEST_CHECK_EQ(ctx, order[4], 3U);
    }

    // --- S4 guards -----------------------------------------------------------------
    {
        constexpr U32 kN = 2U;
        const std::array<U32, kN> parents{{PaintOrder::kNoRow, 0U}};
        const std::array<ZIndex<Provider, Dim>, kN> zs{{z(0), z(0)}};
        const std::array<Opacity<Provider, Dim>, kN> ops{{op(1.F), op(1.F)}};
        std::array<U32, kN> order{};
        std::array<float, kN> eff{};
        std::array<U32, 3U> short_scratch{}; // needs 3*n = 6
        const auto bad1 = PaintOrder::run(std::span<const U32>(parents),
                                          std::span<const ZIndex<Provider, Dim>>(zs),
                                          std::span<const Opacity<Provider, Dim>>(ops),
                                          std::span<U32>(order),
                                          std::span<float>(eff),
                                          std::span<U32>(short_scratch));
        R2D_TEST_CHECK_EQ(ctx, bad1.code, Render2D::SystemStatusCode::InvalidInput);

        const std::array<U32, kN> bad_parents{{PaintOrder::kNoRow, 1U}}; // parent >= row
        std::array<U32, 3UZ * kN> scratch{};
        const auto bad2 = PaintOrder::run(std::span<const U32>(bad_parents),
                                          std::span<const ZIndex<Provider, Dim>>(zs),
                                          std::span<const Opacity<Provider, Dim>>(ops),
                                          std::span<U32>(order),
                                          std::span<float>(eff),
                                          std::span<U32>(scratch));
        R2D_TEST_CHECK_EQ(ctx, bad2.code, Render2D::SystemStatusCode::InvalidInput);
    }

    // --- S5 PaintSystem::runOrdered -------------------------------------------------
    {
        constexpr U32 kN = 2U;
        const std::array<Background<Provider, Dim>, kN> bgs{{
            bg(0xFF0000FFU), // row 0: opaque red
            bg(0x00FF0080U), // row 1: green at alpha 0x80
        }};
        const std::array<Opacity<Provider, Dim>, kN> eff_ops{{op(1.F), op(0.5F)}};
        const std::array<Visibility<Provider, Dim>, kN> vs{{vis(1U), vis(1U)}};
        const std::array<U32, kN> order{{1U, 0U}}; // row 1 paints first
        std::array<CoreSprite, kN> sprites{};

        const auto r = Paint::runOrdered(std::span<const Background<Provider, Dim>>(bgs),
                                         std::span<const Opacity<Provider, Dim>>(eff_ops),
                                         std::span<const Visibility<Provider, Dim>>(vs),
                                         std::span<const U32>(order),
                                         false,
                                         std::span<CoreSprite>(sprites));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, sprites[0].source_id, 1U); // paint slot 0 = row 1
        R2D_TEST_CHECK_EQ(ctx, sprites[1].source_id, 0U);
        // green 0x80 folded by effective 0.5 -> 0x40
        R2D_TEST_CHECK_EQ(ctx, channel(sprites[0].color_rgba8, 0U), 0x40U);
        R2D_TEST_CHECK_EQ(ctx, channel(sprites[0].color_rgba8, 16U), 0xFFU); // straight: RGB kept

        // premultiplied: RGB scaled by A
        const auto r2 = Paint::runOrdered(std::span<const Background<Provider, Dim>>(bgs),
                                          std::span<const Opacity<Provider, Dim>>(eff_ops),
                                          std::span<const Visibility<Provider, Dim>>(vs),
                                          std::span<const U32>(order),
                                          true,
                                          std::span<CoreSprite>(sprites));
        R2D_TEST_CHECK_EQ(ctx, r2.code, Render2D::SystemStatusCode::Ok);
        // green 0xFF * (0x40/255) ~= 64.2 -> 64; alpha stays 0x40
        R2D_TEST_CHECK_EQ(ctx, channel(sprites[0].color_rgba8, 16U), 64U);
        R2D_TEST_CHECK_EQ(ctx, channel(sprites[0].color_rgba8, 0U), 0x40U);

        // hidden + premultiply: RGB must zero out with alpha
        const std::array<Visibility<Provider, Dim>, kN> hidden{{vis(1U), vis(0U)}};
        const auto r3 = Paint::runOrdered(std::span<const Background<Provider, Dim>>(bgs),
                                          std::span<const Opacity<Provider, Dim>>(eff_ops),
                                          std::span<const Visibility<Provider, Dim>>(hidden),
                                          std::span<const U32>(order),
                                          true,
                                          std::span<CoreSprite>(sprites));
        R2D_TEST_CHECK_EQ(ctx, r3.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, sprites[0].color_rgba8, 0U);

        // order index out of range is rejected
        const std::array<U32, kN> bad_order{{1U, 7U}};
        const auto r4 = Paint::runOrdered(std::span<const Background<Provider, Dim>>(bgs),
                                          std::span<const Opacity<Provider, Dim>>(eff_ops),
                                          std::span<const Visibility<Provider, Dim>>(vs),
                                          std::span<const U32>(bad_order),
                                          false,
                                          std::span<CoreSprite>(sprites));
        R2D_TEST_CHECK_EQ(ctx, r4.code, Render2D::SystemStatusCode::InvalidInput);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.paint_order: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
