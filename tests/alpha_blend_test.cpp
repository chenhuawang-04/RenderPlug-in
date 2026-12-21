// render2d.ui.alpha_blend -- the GPU half of the alpha-blending batch
// (decision UI_DESIGN.md #27): UiBlendRenderRuntime draws multiple quads in
// painter's order through the UI-owned premultiplied-alpha pipeline
// (srcColor ONE / dstColor ONE_MINUS_SRC_ALPHA) into one target; readback
// verifies the blended pixels against hand-computed source-over results.
//
// Scene (64x64, cleared to opaque blue):
//   quad A: opaque red,   NDC x[-1.0, 0.0] (left half)
//   quad B: green a=0.5,  NDC x[-0.5, 0.5] (middle half, overlaps A on [-0.5,0])
// Expected per region (UNORM, tolerance +/-2):
//   x<16   A only:   (255, 0, 0)
//   16..31 overlap:  green-over-red  = (127.5, 127.5, 0)
//   32..47 B only:   green-over-blue = (0, 127.5, 127.5)
//   x>=48  clear:    (0, 0, 255)
// Final alpha is 1 everywhere (B blends over an opaque base).
//
// Pass-without-a-GPU contract (same as sdf_render / image_upload): CPU guards
// always run; the GPU render runs only with a device + dynamic rendering.

#include <Render2D/UI/UI.hpp>
#include <Render2D/UI/Native/UiBlendRenderRuntime.hpp>

#include "support/TestHarness.hpp"
#include "support/VulkanSmokeContext.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <iostream>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Render2D::U8;
using Render2D::Usize;
namespace UI = Render2D::UI;
using Runtime = UI::UiBlendRenderRuntime<Provider, Dim>;

constexpr U32 kW = 64U;
constexpr U32 kH = 64U;

U8 channel(const std::array<U8, kW * kH * 4UZ>& px_, U32 x_, U32 y_, U32 c_) noexcept
{
    return px_[(static_cast<Usize>(y_) * kW + x_) * 4UZ + c_];
}

bool nearByte(U8 got_, U32 want_) noexcept
{
    const U32 g = got_;
    return g + 2U >= want_ && want_ + 2U >= g;
}

bool rgbNear(const std::array<U8, kW * kH * 4UZ>& px_, U32 x_, U32 y_,
             U32 r_, U32 g_, U32 b_) noexcept
{
    return nearByte(channel(px_, x_, y_, 0U), r_) &&
           nearByte(channel(px_, x_, y_, 1U), g_) &&
           nearByte(channel(px_, x_, y_, 2U), b_);
}

void runGpu(Render2D::TestSupport::TestContext& ctx_, const Render2DTest::VulkanSmokeContext& smoke_)
{
    Runtime runtime;
    const bool init_ok = runtime.initialize({
        .physical_device = smoke_.physical_device,
        .device = smoke_.device,
        .queue = smoke_.queue,
        .queue_family_index = smoke_.queue_family_index,
    }) == UI::UiBlendRenderStatus::Ok;
    R2D_TEST_CHECK(ctx_, init_ok);
    if (!init_ok) {
        return;
    }

    const std::array<UI::UiBlendQuad, 2U> quads{{
        {.ndc_x0 = -1.0F, .ndc_y0 = -1.0F, .ndc_x1 = 0.0F, .ndc_y1 = 1.0F,
         .r = 1.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F}, // A: opaque red, back
        {.ndc_x0 = -0.5F, .ndc_y0 = -1.0F, .ndc_x1 = 0.5F, .ndc_y1 = 1.0F,
         .r = 0.0F, .g = 1.0F, .b = 0.0F, .a = 0.5F}, // B: green 50%, front
    }};
    std::array<UI::UiBlendVertex, 12U> verts{};
    const float clear[4] = {0.0F, 0.0F, 1.0F, 1.0F}; // opaque blue
    std::array<U8, kW * kH * 4UZ> pixels{};
    const bool ok = runtime.renderQuads(std::span<const UI::UiBlendQuad>(quads),
                                        std::span<UI::UiBlendVertex>(verts),
                                        clear, kW, kH, std::span<U8>(pixels)) == UI::UiBlendRenderStatus::Ok;
    R2D_TEST_CHECK(ctx_, ok);
    if (!ok) {
        return;
    }

    // A-only region: untouched opaque red.
    R2D_TEST_CHECK(ctx_, rgbNear(pixels, 8U, 32U, 255U, 0U, 0U));
    // Overlap: green 50% over red -> (127.5, 127.5, 0).
    R2D_TEST_CHECK(ctx_, rgbNear(pixels, 24U, 32U, 128U, 128U, 0U));
    // B-only region: green 50% over blue -> (0, 127.5, 127.5).
    R2D_TEST_CHECK(ctx_, rgbNear(pixels, 40U, 32U, 0U, 128U, 128U));
    // Clear-only region: opaque blue.
    R2D_TEST_CHECK(ctx_, rgbNear(pixels, 56U, 32U, 0U, 0U, 255U));
    // Final alpha is opaque everywhere (B blended over an opaque base).
    R2D_TEST_CHECK(ctx_, nearByte(channel(pixels, 24U, 32U, 3U), 255U));
    R2D_TEST_CHECK(ctx_, nearByte(channel(pixels, 40U, 32U, 3U), 255U));

    // Painter's order proof: drawing B first then A must give the OPPOSITE
    // result in the overlap -- red (opaque, now front) fully covers green.
    const std::array<UI::UiBlendQuad, 2U> reversed{{quads[1], quads[0]}};
    std::array<U8, kW * kH * 4UZ> pixels2{};
    const bool ok2 = runtime.renderQuads(std::span<const UI::UiBlendQuad>(reversed),
                                         std::span<UI::UiBlendVertex>(verts),
                                         clear, kW, kH, std::span<U8>(pixels2)) == UI::UiBlendRenderStatus::Ok;
    R2D_TEST_CHECK(ctx_, ok2);
    if (ok2) {
        R2D_TEST_CHECK(ctx_, rgbNear(pixels2, 24U, 32U, 255U, 0U, 0U)); // red wins when on top
        R2D_TEST_CHECK(ctx_, rgbNear(pixels2, 40U, 32U, 0U, 128U, 128U)); // B-only unchanged
    }
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- CPU guards (no device needed) -----------------------------------------
    {
        Runtime runtime;
        const std::array<UI::UiBlendQuad, 1U> quads{{
            {.ndc_x0 = -1.0F, .ndc_y0 = -1.0F, .ndc_x1 = 1.0F, .ndc_y1 = 1.0F,
             .r = 1.0F, .g = 0.0F, .b = 0.0F, .a = 1.0F},
        }};
        std::array<UI::UiBlendVertex, 6U> verts{};
        const float clear[4] = {0.0F, 0.0F, 0.0F, 0.0F};
        std::array<U8, 16U> pixels{};
        // uninitialized runtime: InvalidInput, not a crash
        R2D_TEST_CHECK(ctx, runtime.renderQuads(std::span<const UI::UiBlendQuad>(quads),
                                                std::span<UI::UiBlendVertex>(verts),
                                                clear, 2U, 2U,
                                                std::span<U8>(pixels)) == UI::UiBlendRenderStatus::InvalidInput);
        // null device config: InvalidInput
        R2D_TEST_CHECK(ctx, runtime.initialize({}) == UI::UiBlendRenderStatus::InvalidInput);
        R2D_TEST_CHECK(ctx, !runtime.isInitialized());
    }

    Render2DTest::VulkanSmokeContext smoke{};
    if (Render2DTest::createVulkanSmokeContext(smoke)) {
        if (smoke.supports_dynamic_rendering) {
            runGpu(ctx, smoke);
        } else {
            std::cout << "render2d.ui.alpha_blend: no dynamic rendering; GPU render skipped (CPU guards validated)\n";
        }
        Render2DTest::destroyVulkanSmokeContext(smoke);
    } else {
        std::cout << "render2d.ui.alpha_blend: no Vulkan device; GPU render skipped (CPU guards validated)\n";
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.alpha_blend: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
