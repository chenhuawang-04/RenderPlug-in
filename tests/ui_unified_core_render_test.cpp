// render2d.ui.unified_core_render -- Stage 33 end-to-end proof: UI layout +
// clip-rect + SDF styling lowered straight into Render2D core's Stage 28
// VulkanUnifiedUberRuntime (SSBO vertex pulling + shader soft-clip + analytical
// SDF rounded box/gradient/border) and rendered in ONE vkCmdDrawIndirect call
// on real Vulkan hardware. Graceful-skips without a GPU.

#include <Render2D/Render2D.hpp>
#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>
#include <support/VulkanSmokeContext.hpp>

#include <vulkan/vulkan.h>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Render2D::U8;
using UnifiedInstance = Render2D::UnifiedPrimitiveInstance<Provider, Dim>;
using UnifiedPayload = Render2D::UnifiedPayload<Provider, Dim>;
using UnifiedClip = Render2D::UnifiedClipRect<Provider, Dim>;
using UnifiedBatch = Render2D::UnifiedIndirectBatch<Provider, Dim>;
using UnifiedSys = Render2D::UnifiedPrimitiveSystem<Provider, Dim>;

bool nearCh(U8 a_, U8 b_, int tol_ = 3) noexcept
{
    const int d = static_cast<int>(a_) - static_cast<int>(b_);
    return d >= -tol_ && d <= tol_;
}

void runGpuUnifiedUiRender(
    Render2D::TestSupport::TestContext& ctx_,
    const Render2DTest::VulkanSmokeContext& vk_ctx_,
    std::span<const Render2D::Transform<Provider, Dim>> transforms_,
    std::span<const Render2D::LocalBounds<Provider, Dim>> bounds_,
    std::span<const Render2D::UI::ClipRect> ui_clips_)
{
    constexpr U32 kW = 64U;
    constexpr U32 kH = 64U;
    constexpr Render2D::U64 kBytes = static_cast<Render2D::U64>(kW) * kH * 4U;

    Render2D::VulkanResourceRuntime<Provider, Dim> res_rt;
    R2D_TEST_CHECK_EQ(ctx_, res_rt.initialize({.physical_device = vk_ctx_.physical_device, .device = vk_ctx_.device}).code,
                      Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, res_rt.reserveImages(1U).code, Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, res_rt.reserveBuffers(8U).code, Render2D::NativeStatusCode::Ok);

    Render2D::ImageRef<Provider, Dim> target{};
    R2D_TEST_CHECK_EQ(ctx_, res_rt.createImageRef(
        kW, kH, VK_FORMAT_R8G8B8A8_UNORM,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, target).code,
        Render2D::NativeStatusCode::Ok);
    Render2D::BufferRef<Provider, Dim> readback{};
    R2D_TEST_CHECK_EQ(ctx_, res_rt.createBufferRef(
        kBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Render2D::NativeMemoryDomain::Readback, readback).code,
        Render2D::NativeStatusCode::Ok);

    Render2D::VulkanPipelineRuntime<Provider, Dim> pipe_rt;
    R2D_TEST_CHECK_EQ(ctx_, pipe_rt.initialize({.device = vk_ctx_.device, .pipeline_cache_flags = 0U}).code,
                      Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, pipe_rt.reservePipelines(4U).code, Render2D::NativeStatusCode::Ok);

    Render2D::VulkanUnifiedUberRuntime<Provider, Dim> uber;
    R2D_TEST_CHECK_EQ(ctx_, uber.initialize(
        {.device = vk_ctx_.device, .color_format = VK_FORMAT_R8G8B8A8_UNORM,
         .max_instances = 8U, .max_payloads = 4U, .max_clips = 4U, .max_indirect_commands = 4U},
        res_rt, pipe_rt).code, Render2D::NativeStatusCode::Ok);

    const auto w0 = Render2D::aabb2Max(bounds_[0].bounds).x - Render2D::aabb2Min(bounds_[0].bounds).x;
    const auto h0 = Render2D::aabb2Max(bounds_[0].bounds).y - Render2D::aabb2Min(bounds_[0].bounds).y;
    const auto w1 = Render2D::aabb2Max(bounds_[1].bounds).x - Render2D::aabb2Min(bounds_[1].bounds).x;
    const auto h1 = Render2D::aabb2Max(bounds_[1].bounds).y - Render2D::aabb2Min(bounds_[1].bounds).y;

    const std::array<UnifiedClip, 1> clips{{
        {.x0 = ui_clips_[1].x0, .y0 = ui_clips_[1].y0, .x1 = ui_clips_[1].x1, .y1 = ui_clips_[1].y1,
         .radius_tl = 0.F, .radius_tr = 0.F, .radius_br = 0.F, .radius_bl = 0.F},
    }};
    const std::array<UnifiedPayload, 1> payloads{{
        {.p0 = {10.F, 10.F, 10.F, 10.F}, .p1 = {0.F, 0.5F, 0.F, 0.F},
         .p2 = {0.F, 0.F, 0.F, 0.F}, .p3 = {0.F, 0.F, 0.F, -1.F}},
    }};
    const std::array<UnifiedInstance, 2> instances{{
        UnifiedSys::makeAxisAligned(transforms_[0].position_x, transforms_[0].position_y, w0, h0,
                                    Render2D::packUnifiedPremulRgba8(20U, 30U, 50U, 255U),
                                    Render2D::kUnifiedPrimitiveQuad),
        UnifiedSys::makeAxisAligned(transforms_[1].position_x, transforms_[1].position_y, w1, h1,
                                    Render2D::packUnifiedPremulRgba8(0U, 220U, 120U, 255U),
                                    Render2D::kUnifiedPrimitiveSdfBox,
                                    Render2D::kUnifiedNoTexture, 0U, 0U, 0U),
    }};
    const std::array<U32, 2> blends{
        Render2D::kVulkanBlendModePremultipliedAlpha,
        Render2D::kVulkanBlendModePremultipliedAlpha,
    };
    std::array<UnifiedBatch, 2> batches{};
    std::array<VkDrawIndirectCommand, 2> indirect{};
    const auto br = UnifiedSys::buildIndirectBatches(blends, batches, indirect);
    R2D_TEST_CHECK_EQ(ctx_, br.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, br.write_count, 1U); // Root + rounded SDF UI card in 1 DrawCall!

    R2D_TEST_CHECK_EQ(ctx_, uber.uploadStreams(
        res_rt, instances, payloads, clips,
        std::span<const VkDrawIndirectCommand>(indirect.data(), br.write_count)).code,
        Render2D::NativeStatusCode::Ok);

    Render2D::VulkanCommandRuntime<Provider, Dim> cmd_rt;
    R2D_TEST_CHECK_EQ(ctx_, cmd_rt.initialize({
        .device = vk_ctx_.device, .queue_family_index = vk_ctx_.queue_family_index,
        .command_pool_flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT}).code, Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, cmd_rt.reserveCommandBuffers(1U).code, Render2D::NativeStatusCode::Ok);
    Render2D::NativeCommandBufferRef<Provider, Dim> cmd_ref{};
    R2D_TEST_CHECK_EQ(ctx_, cmd_rt.allocateCommandBufferRef(0U, {.first = 0U, .count = 1U}, {.first = 0U, .count = 0U}, 0U, cmd_ref).code,
                      Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, cmd_rt.beginCommandBuffer(cmd_ref, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT).code,
                      Render2D::NativeStatusCode::Ok);

    R2D_TEST_CHECK_EQ(ctx_, uber.recordIndirectPass(
        cmd_ref, target, std::span<const UnifiedBatch>(batches.data(), br.write_count),
        cmd_rt, res_rt, pipe_rt,
        {.width = kW, .height = kH, .clear_color_rgba8 = 0x000000FFU,
         .load_op = Render2D::kVulkanFrameLoadOpClear,
         .final_layout = static_cast<U32>(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL), .flags = 0U}).code,
        Render2D::NativeStatusCode::Ok);

    VkCommandBuffer native_cmd = VK_NULL_HANDLE;
    R2D_TEST_CHECK_EQ(ctx_, cmd_rt.resolveNativeCommandBuffer(cmd_ref, native_cmd).code, Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, res_rt.recordCopyImageToBuffer(native_cmd, target, readback).code, Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, res_rt.recordBufferBarrier(
        native_cmd, readback, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT).code, Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, cmd_rt.endCommandBuffer(cmd_ref).code, Render2D::NativeStatusCode::Ok);

    Render2D::VulkanSyncRuntime<Provider, Dim> sync_rt;
    R2D_TEST_CHECK_EQ(ctx_, sync_rt.initialize({.device = vk_ctx_.device, .fence_create_flags = 0U}).code, Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, sync_rt.reserveFrameSyncs(1U).code, Render2D::NativeStatusCode::Ok);
    Render2D::FrameSync<Provider, Dim> sync{};
    R2D_TEST_CHECK_EQ(ctx_, sync_rt.createFrameSync(0U, 0U, sync).code, Render2D::NativeStatusCode::Ok);

    Render2D::VulkanSubmitRuntime<Provider, Dim> sub_rt;
    R2D_TEST_CHECK_EQ(ctx_, sub_rt.initialize({.queue = vk_ctx_.queue, .wait_stage_flags = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT}).code,
                      Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, sub_rt.reserveCommandBuffers(1U).code, Render2D::NativeStatusCode::Ok);
    const std::array<Render2D::NativeCommandBufferRef<Provider, Dim>, 1> sub_cmds{cmd_ref};
    R2D_TEST_CHECK_EQ(ctx_, sub_rt.submit(sub_cmds, sync, cmd_rt, sync_rt, 0U).code, Render2D::NativeStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, sync_rt.waitFence(sync, 1'000'000'000ULL).code, Render2D::NativeStatusCode::Ok);

    std::array<U8, kBytes> pixels{};
    R2D_TEST_CHECK_EQ(ctx_, res_rt.readBuffer(readback, pixels.data(), pixels.size(), 0U).code, Render2D::NativeStatusCode::Ok);

    const auto px = [&](U32 x_, U32 y_) noexcept -> const U8* {
        return &pixels[(static_cast<Render2D::Usize>(y_) * kW + x_) * 4U];
    };
    // Center (32, 32): inside rounded green UI card -> (0, 220, 120)
    R2D_TEST_CHECK(ctx_, nearCh(px(32U, 32U)[0], 0U) && nearCh(px(32U, 32U)[1], 220U) && nearCh(px(32U, 32U)[2], 120U));
    // Card corner (12, 12): clipped by 10px SDF radius -> root backdrop (20, 30, 50)
    R2D_TEST_CHECK(ctx_, nearCh(px(12U, 12U)[0], 20U) && nearCh(px(12U, 12U)[1], 30U) && nearCh(px(12U, 12U)[2], 50U));

    uber.shutdown();
    sub_rt.shutdown();
    sync_rt.shutdown();
    cmd_rt.shutdown();
    pipe_rt.shutdown();
    res_rt.shutdown();
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // 1. Run UI LayoutSystem on a 2-node tree (root panel 64x64 + child card 40x40 at padding 12).
    const std::array<U32, 2> parents{Render2D::UI::LayoutSystem<Provider, Dim>::kNoRow, 0U};
    const std::array<Render2D::UI::BoxSize<Provider, Dim>, 2> sizes{{
        {.width = 64.F, .height = 64.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
         .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx},
        {.width = 40.F, .height = 40.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
         .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx},
    }};
    const std::array<Render2D::UI::Padding<Provider, Dim>, 2> pads{{
        {.top = 12.F, .right = 12.F, .bottom = 12.F, .left = 12.F},
        {.top = 0.F, .right = 0.F, .bottom = 0.F, .left = 0.F},
    }};
    const std::array<Render2D::UI::Margin<Provider, Dim>, 2> margins{};
    const std::array<Render2D::UI::Border<Provider, Dim>, 2> borders{};
    const std::array<Render2D::UI::LayoutMode<Provider, Dim>, 2> modes{{
        {.display = Render2D::UI::kDisplayBlock, .position = Render2D::UI::kPositionStatic,
         .box_sizing = Render2D::UI::kBoxSizingBorderBox,
         .overflow_x = Render2D::UI::kOverflowHidden, .overflow_y = Render2D::UI::kOverflowHidden},
        {.display = Render2D::UI::kDisplayBlock, .position = Render2D::UI::kPositionStatic,
         .box_sizing = Render2D::UI::kBoxSizingBorderBox,
         .overflow_x = Render2D::UI::kOverflowVisible, .overflow_y = Render2D::UI::kOverflowVisible},
    }};
    const std::array<Render2D::UI::Offset<Provider, Dim>, 2> offsets{};
    std::array<float, 12> scratch{};
    std::array<Render2D::Transform<Provider, Dim>, 2> transforms{};
    std::array<Render2D::LocalBounds<Provider, Dim>, 2> bounds{};

    const auto lr = Render2D::UI::LayoutSystem<Provider, Dim>::run(
        parents, sizes, pads, margins, borders, modes, offsets, {}, {}, {},
        {.world_x = 0.F, .world_y = 0.F, .width = 64.F, .height = 64.F},
        transforms, bounds, scratch);
    R2D_TEST_CHECK_EQ(ctx, lr.code, Render2D::SystemStatusCode::Ok);

    // 2. Compute UI ClipRects.
    std::array<Render2D::UI::ClipRect, 2> ui_clips{};
    const auto cr = Render2D::UI::ClipRectSystem<Provider, Dim>::run(
        parents, modes, transforms, bounds,
        {.x0 = 0.F, .y0 = 0.F, .x1 = 64.F, .y1 = 64.F}, ui_clips);
    R2D_TEST_CHECK_EQ(ctx, cr.code, Render2D::SystemStatusCode::Ok);

    Render2DTest::VulkanSmokeContext vk_ctx{};
    if (Render2DTest::createVulkanSmokeContext(vk_ctx)) {
        if (vk_ctx.supports_dynamic_rendering) {
            runGpuUnifiedUiRender(ctx, vk_ctx, transforms, bounds, ui_clips);
        }
        Render2DTest::destroyVulkanSmokeContext(vk_ctx);
    }

    return ctx.result();
}
