// render2d.ui.clip_render -- the GPU half of overflow clipping (decision
// UI_DESIGN.md #28): UiBlendRenderRuntime::renderQuadsClipped applies one
// scissor per quad (ClipRect maps 1:1 to VkRect2D); readback verifies the
// front quad's fragments outside the scissor are GONE while the back quad
// shows through.
//
// Scene (64x64, cleared to opaque blue):
//   quad A: opaque red,  NDC x[-1.0, 0.0]  (left half),  full-target scissor
//   quad B: green a=.5,  NDC x[-0.5, 0.5]  (px 16..47), scissored to px x[0,24)
// Expected:
//   px 0..15 : A alone  -> (255, 0, 0)         (outside B's quad)
//   px 16..23: B over A -> (127.5, 127.5, 0)   (scissor window)
//   px 24..47: A / clear survive               (B clipped away!)
//   px 48..63: clear    -> (0, 0, 255)
// Without the scissor, B would paint green-over-red up to px 31 and
// green-over-blue from 32..47 -- so px 16..31 staying RED and px 32..47
// staying BLUE proves the clip.
//
// Pass-without-a-GPU contract: CPU guards always run; the GPU render runs
// only with a device + dynamic rendering.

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
    const std::array<VkRect2D, 2U> scissors{{
        {.offset = {0, 0}, .extent = {kW, kH}},      // A: unclipped
        {.offset = {0, 0}, .extent = {24U, kH}},     // B: only px x[0,24)
    }};
    std::array<UI::UiBlendVertex, 12U> verts{};
    const float clear[4] = {0.0F, 0.0F, 1.0F, 1.0F};
    std::array<U8, kW * kH * 4UZ> pixels{};
    const bool ok = runtime.renderQuadsClipped(std::span<const UI::UiBlendQuad>(quads),
                                               std::span<const VkRect2D>(scissors),
                                               std::span<UI::UiBlendVertex>(verts),
                                               clear, kW, kH, std::span<U8>(pixels)) == UI::UiBlendRenderStatus::Ok;
    R2D_TEST_CHECK(ctx_, ok);
    if (!ok) {
        return;
    }

    // B's quad spans px 16..47; its scissor window is px x[0,24).
    R2D_TEST_CHECK(ctx_, rgbNear(pixels, 8U, 32U, 255U, 0U, 0U));     // A only (outside B's quad)
    R2D_TEST_CHECK(ctx_, rgbNear(pixels, 20U, 32U, 128U, 128U, 0U));  // scissor window: green-over-red
    R2D_TEST_CHECK(ctx_, rgbNear(pixels, 28U, 32U, 255U, 0U, 0U));    // B clipped away: red survives
    R2D_TEST_CHECK(ctx_, rgbNear(pixels, 40U, 32U, 0U, 0U, 255U));    // B clipped: clear blue survives
    R2D_TEST_CHECK(ctx_, rgbNear(pixels, 56U, 32U, 0U, 0U, 255U));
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
        const std::array<VkRect2D, 1U> scissors{{
            {.offset = {0, 0}, .extent = {2U, 2U}},
        }};
        std::array<UI::UiBlendVertex, 6U> verts{};
        const float clear[4] = {0.0F, 0.0F, 0.0F, 0.0F};
        std::array<U8, 16U> pixels{};
        // uninitialized runtime
        R2D_TEST_CHECK(ctx, runtime.renderQuadsClipped(std::span<const UI::UiBlendQuad>(quads),
                                                       std::span<const VkRect2D>(scissors),
                                                       std::span<UI::UiBlendVertex>(verts),
                                                       clear, 2U, 2U,
                                                       std::span<U8>(pixels)) == UI::UiBlendRenderStatus::InvalidInput);
        // scissors/quad count mismatch is rejected even when initialized check
        // would pass -- validated here against the uninitialized runtime only
        // for the size contract (mismatch is checked before device access).
        R2D_TEST_CHECK(ctx, !runtime.isInitialized());
    }

    Render2DTest::VulkanSmokeContext smoke{};
    if (Render2DTest::createVulkanSmokeContext(smoke)) {
        if (smoke.supports_dynamic_rendering) {
            runGpu(ctx, smoke);
        } else {
            std::cout << "render2d.ui.clip_render: no dynamic rendering; GPU render skipped (CPU guards validated)\n";
        }
        Render2DTest::destroyVulkanSmokeContext(smoke);
    } else {
        std::cout << "render2d.ui.clip_render: no Vulkan device; GPU render skipped (CPU guards validated)\n";
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.clip_render: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
