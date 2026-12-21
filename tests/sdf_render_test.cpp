// render2d.ui.sdf_render -- the GPU half of the SDF material path (UI_DESIGN.md
// §10, decision #15). Mirrors render2d.ui.image_upload's two layers:
//
//   CPU (always runs): MaterialResolveSystem flattens a CSS box (background +
//   border-radius) into an SdfMaterial -- no device needed. (The full CPU surface
//   is covered by render2d.ui.sdf_material; here it is a smoke + the input the GPU
//   half consumes.)
//
//   GPU (skipped without a device / dynamic rendering): UiSdfRenderRuntime renders
//   the resolved material offscreen with the SDF shader and reads the pixels back.
//   Asserts the rounded-rect coverage (centre filled, the rounded corner cut to
//   transparent, a straight edge filled) and that a linear gradient ramps red->blue
//   across the box -- i.e. the shader actually consumed the resolved parameters.

#include <Render2D/UI/UI.hpp>
#include <Render2D/UI/Native/UiSdfRenderRuntime.hpp>

#include "support/TestHarness.hpp"
#include "support/VulkanSmokeContext.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U8;
using Render2D::U32;
using Render2D::Usize;
namespace UI = Render2D::UI;

using Bg = UI::Background<Provider, Dim>;
using Bd = UI::Border<Provider, Dim>;
using Rad = UI::BorderRadius<Provider, Dim>;
using Sh = UI::BoxShadow<Provider, Dim>;
using Grad = UI::Gradient<Provider, Dim>;
using LB = Render2D::LocalBounds<Provider, Dim>;
using Sdf = UI::SdfMaterial<Provider, Dim>;
using ResolveSys = UI::MaterialResolveSystem<Provider, Dim>;
using Runtime = UI::UiSdfRenderRuntime<Provider, Dim>;

constexpr U32 kW = 64U;
constexpr U32 kH = 64U;
constexpr U32 kRed = 0xFF0000FFU;
constexpr U32 kBlue = 0x0000FFFFU;

Bg bg(U32 c_) noexcept
{
    return {.color_rgba8 = c_, .texture_id = 0U, .texture_generation = 0U,
            .repeat = 0U, .size_mode = 0U, .pos_x = 0.F, .pos_y = 0.F};
}
Bd noBorder() noexcept
{
    return {.width_top = 0.F, .width_right = 0.F, .width_bottom = 0.F, .width_left = 0.F,
            .color_rgba8 = 0U, .style = UI::kBorderStyleNone, .dash_len = 0.F};
}
Rad noRadius() noexcept { return {.tl = 0.F, .tr = 0.F, .br = 0.F, .bl = 0.F, .flags = 0U}; }
Sh noShadow() noexcept
{
    return {.offset_x = 0.F, .offset_y = 0.F, .blur = 0.F, .spread = 0.F, .color_rgba8 = 0U, .flags = 0U};
}
Grad noGrad() noexcept
{
    return {.type = UI::kGradientNone, .angle = 0.F, .stop_color = {0U, 0U, 0U, 0U},
            .stop_pos = {0.F, 0.F, 0.F, 0.F}, .stop_count = 0U};
}
// A 56x56 box (-> half-extents 28) centred in the 64x64 target.
LB box56() noexcept { return {.source_id = 0U, .bounds = Render2D::makeAabb2(0.F, 0.F, 56.F, 56.F)}; }

// Resolve one CSS box into its SdfMaterial.
Sdf resolveOne(const Bg& b_, const Bd& bd_, const Rad& r_, const Grad& g_) noexcept
{
    const std::array<Bg, 1> ab{b_};
    const std::array<Bd, 1> abd{bd_};
    const std::array<Rad, 1> ar{r_};
    const std::array<Sh, 1> as{noShadow()};
    const std::array<Grad, 1> ag{g_};
    const std::array<LB, 1> alb{box56()};
    std::array<Sdf, 1> out{};
    std::array<U32, 1> m{};
    (void)ResolveSys::resolve(
        std::span<const Bg>(ab), std::span<const Bd>(abd), std::span<const Rad>(ar),
        std::span<const Sh>(as), std::span<const Grad>(ag), std::span<const LB>(alb),
        std::span<Sdf>(out), std::span<U32>(m));
    return out[0];
}

U8 channel(const std::array<U8, kW * kH * 4U>& px_, U32 x_, U32 y_, U32 c_) noexcept
{
    return px_[(static_cast<Usize>(y_) * kW + x_) * 4U + c_];
}

void runGpu(Render2D::TestSupport::TestContext& ctx_, const Render2DTest::VulkanSmokeContext& smoke_)
{
    Runtime runtime;
    const bool init_ok = runtime.initialize({
        .physical_device = smoke_.physical_device,
        .device = smoke_.device,
        .queue = smoke_.queue,
        .queue_family_index = smoke_.queue_family_index,
    }) == UI::UiSdfRenderStatus::Ok;
    R2D_TEST_CHECK(ctx_, init_ok);
    if (!init_ok) {
        return;
    }

    // --- solid red rounded rect (radius 20 on a 56x56 box) ---
    {
        const Sdf material = resolveOne(bg(kRed), noBorder(), {.tl = 20.F, .tr = 20.F, .br = 20.F, .bl = 20.F, .flags = 0U}, noGrad());
        std::array<U8, kW * kH * 4U> pixels{};
        const bool ok = runtime.renderRoundedRect(material, kW, kH, std::span<U8>(pixels)) == UI::UiSdfRenderStatus::Ok;
        R2D_TEST_CHECK(ctx_, ok);
        if (ok) {
            // centre: solid red, opaque.
            R2D_TEST_CHECK(ctx_, channel(pixels, 32U, 32U, 0U) > 200U); // R
            R2D_TEST_CHECK(ctx_, channel(pixels, 32U, 32U, 1U) < 60U);  // G
            R2D_TEST_CHECK(ctx_, channel(pixels, 32U, 32U, 2U) < 60U);  // B
            R2D_TEST_CHECK(ctx_, channel(pixels, 32U, 32U, 3U) > 200U); // A
            // a straight-edge interior point: still filled.
            R2D_TEST_CHECK(ctx_, channel(pixels, 32U, 12U, 0U) > 200U && channel(pixels, 32U, 12U, 3U) > 200U);
            // the rounded corner (inside the 56x56 bounding box, but cut away): transparent.
            R2D_TEST_CHECK(ctx_, channel(pixels, 6U, 6U, 3U) < 60U);
        }
    }

    // --- horizontal linear gradient red->blue (no radius) ---
    {
        const Grad g{.type = UI::kGradientLinear, .angle = 0.F, .stop_color = {kRed, kBlue, 0U, 0U},
                     .stop_pos = {0.F, 1.F, 0.F, 0.F}, .stop_count = 2U};
        const Sdf material = resolveOne(bg(0x000000FFU), noBorder(), noRadius(), g);
        std::array<U8, kW * kH * 4U> pixels{};
        const bool ok = runtime.renderRoundedRect(material, kW, kH, std::span<U8>(pixels)) == UI::UiSdfRenderStatus::Ok;
        R2D_TEST_CHECK(ctx_, ok);
        if (ok) {
            // left half leans red, right half leans blue; both opaque.
            const U8 left_r = channel(pixels, 16U, 32U, 0U);
            const U8 left_b = channel(pixels, 16U, 32U, 2U);
            const U8 right_r = channel(pixels, 48U, 32U, 0U);
            const U8 right_b = channel(pixels, 48U, 32U, 2U);
            R2D_TEST_CHECK(ctx_, left_r > left_b + 40U);
            R2D_TEST_CHECK(ctx_, right_b > right_r + 40U);
            R2D_TEST_CHECK(ctx_, channel(pixels, 16U, 32U, 3U) > 200U && channel(pixels, 48U, 32U, 3U) > 200U);
        }
    }

    // --- dashed border: dashes and gaps along the ring -----------------------
    {
        Bd dashed = noBorder();
        dashed.width_top = 4.F;
        dashed.width_right = 4.F;
        dashed.width_bottom = 4.F;
        dashed.width_left = 4.F;
        dashed.color_rgba8 = kRed;
        dashed.style = UI::kBorderStyleDashed; // default 12-on / 8-off, fitted
        const Sdf material = resolveOne(bg(0x00000000U), dashed, noRadius(), noGrad());
        std::array<U8, kW * kH * 4U> pixels{};
        const bool ok = runtime.renderRoundedRect(material, kW, kH, std::span<U8>(pixels)) == UI::UiSdfRenderStatus::Ok;
        R2D_TEST_CHECK(ctx_, ok);
        if (ok) {
            // top edge midline (y=6): first dash covers s in [0, ~12.2] from x=4.
            R2D_TEST_CHECK(ctx_, channel(pixels, 10U, 6U, 0U) > 200U && channel(pixels, 10U, 6U, 3U) > 200U); // in-dash: red
            R2D_TEST_CHECK(ctx_, channel(pixels, 20U, 6U, 3U) < 60U); // in-gap: transparent
            R2D_TEST_CHECK(ctx_, channel(pixels, 32U, 32U, 3U) < 60U); // hollow body (no fill)
        }
    }

    // --- dotted border: dots on the ring midline ------------------------------
    {
        Bd dotted = noBorder();
        dotted.width_top = 4.F;
        dotted.width_right = 4.F;
        dotted.width_bottom = 4.F;
        dotted.width_left = 4.F;
        dotted.color_rgba8 = kRed;
        dotted.style = UI::kBorderStyleDotted; // default 2x width spacing
        const Sdf material = resolveOne(bg(0x00000000U), dotted, noRadius(), noGrad());
        std::array<U8, kW * kH * 4U> pixels{};
        const bool ok = runtime.renderRoundedRect(material, kW, kH, std::span<U8>(pixels)) == UI::UiSdfRenderStatus::Ok;
        R2D_TEST_CHECK(ctx_, ok);
        if (ok) {
            // spacing fits to 8px on the 224 perimeter; dot centres at s = k*8
            // (x = 4 + s on the top edge midline). The s=0 dot sits exactly on
            // the zero-radius corner seam -- a degenerate spot, not asserted.
            R2D_TEST_CHECK(ctx_, channel(pixels, 12U, 6U, 0U) > 200U && channel(pixels, 12U, 6U, 3U) > 200U); // s=8: dot
            R2D_TEST_CHECK(ctx_, channel(pixels, 20U, 6U, 0U) > 200U && channel(pixels, 20U, 6U, 3U) > 200U); // s=16: dot
            R2D_TEST_CHECK(ctx_, channel(pixels, 8U, 6U, 3U) < 60U);  // s=4: between dots
            R2D_TEST_CHECK(ctx_, channel(pixels, 32U, 32U, 3U) < 60U); // hollow body
        }
    }

    std::cout << "render2d.ui.sdf_render: SDF rounded-rect + gradient + dashed/dotted border rendered on GPU; pixels verified\n";
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // CPU-always: the resolve produces an active material the GPU half consumes.
    {
        const Sdf m = resolveOne(bg(kRed), noBorder(), {.tl = 20.F, .tr = 20.F, .br = 20.F, .bl = 20.F, .flags = 0U}, noGrad());
        R2D_TEST_CHECK(ctx, (m.flags & UI::kSdfMatActive) != 0U && (m.flags & UI::kSdfMatHasRadius) != 0U);
        R2D_TEST_CHECK(ctx, m.half_w > 27.9F && m.half_w < 28.1F);
        R2D_TEST_CHECK_EQ(ctx, m.fill_color_rgba8, kRed);
    }

    Render2DTest::VulkanSmokeContext smoke{};
    if (Render2DTest::createVulkanSmokeContext(smoke)) {
        if (smoke.supports_dynamic_rendering) {
            runGpu(ctx, smoke);
        } else {
            std::cout << "render2d.ui.sdf_render: no dynamic rendering; GPU render skipped (CPU resolve validated)\n";
        }
        Render2DTest::destroyVulkanSmokeContext(smoke);
    } else {
        std::cout << "render2d.ui.sdf_render: no Vulkan device; GPU render skipped (CPU resolve validated)\n";
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.sdf_render: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
