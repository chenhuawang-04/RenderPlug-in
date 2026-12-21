// render2d.ui.paint_sprite -- PaintSystem composes CSS inputs into a CORE Sprite.
//
// The sharpest proof of the no-bridge design: a UI system whose OUTPUT is the
// core Render2D::Sprite. Background color + texture, opacity folded into alpha,
// and visibility forcing alpha to zero -- written straight into the renderer's
// own component, no UI "background sprite" type in between.

#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Sprite.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Paint = Render2D::UI::PaintSystem<Provider, Dim>;
using CoreSprite = Render2D::Sprite<Provider, Dim>;

constexpr U32 kN = 3U;

Render2D::UI::Background<Provider, Dim> bg(U32 color_, U32 texture_ = 0U) noexcept
{
    return {.color_rgba8 = color_, .texture_id = texture_, .texture_generation = 0U,
            .repeat = 0U, .size_mode = 0U, .pos_x = 0.F, .pos_y = 0.F};
}
Render2D::UI::Opacity<Provider, Dim> op(float v_) noexcept { return {.value = v_}; }
Render2D::UI::Visibility<Provider, Dim> vis(U32 v_) noexcept { return {.visible = v_}; }

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // row0: opaque red, fully visible
    // row1: green at 50% opacity -> alpha 255*0.5 -> 128 (0x80)
    // row2: blue with a texture, hidden -> alpha forced to 0
    const std::array<Render2D::UI::Background<Provider, Dim>, kN> backgrounds{
        bg(0xFF0000FFU), bg(0x00FF00FFU), bg(0x0000FFFFU, 7U)};
    const std::array<Render2D::UI::Opacity<Provider, Dim>, kN> opacities{op(1.0F), op(0.5F), op(1.0F)};
    const std::array<Render2D::UI::Visibility<Provider, Dim>, kN> visibilities{vis(1U), vis(1U), vis(0U)};

    std::array<CoreSprite, kN> sprites{};

    const auto r = Paint::run(
        std::span<const Render2D::UI::Background<Provider, Dim>>(backgrounds),
        std::span<const Render2D::UI::Opacity<Provider, Dim>>(opacities),
        std::span<const Render2D::UI::Visibility<Provider, Dim>>(visibilities),
        std::span<CoreSprite>(sprites));

    R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, r.write_count, kN);

    // row0: unchanged opaque red
    R2D_TEST_CHECK_EQ(ctx, sprites[0].color_rgba8, 0xFF0000FFU);
    R2D_TEST_CHECK_EQ(ctx, sprites[0].source_id, 0U);

    // row1: 50% opacity folded into alpha (0xFF -> 0x80)
    R2D_TEST_CHECK_EQ(ctx, sprites[1].color_rgba8, 0x00FF0080U);

    // row2: hidden -> alpha 0; texture handle still carried through
    R2D_TEST_CHECK_EQ(ctx, sprites[2].color_rgba8, 0x0000FF00U);
    R2D_TEST_CHECK_EQ(ctx, sprites[2].texture_id, 7U);

    if (ctx.ok()) {
        std::cout << "render2d.ui.paint_sprite: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
