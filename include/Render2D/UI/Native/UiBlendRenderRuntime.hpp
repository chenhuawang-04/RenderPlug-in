#pragma once

// Render2D::UI -- UiBlendRenderRuntime: premultiplied-alpha blending of
// multiple quads IN PAINTER'S ORDER into one offscreen target (decision
// UI_DESIGN.md #27).
//
// WHY UI OWNS THIS PIPELINE: the core's VulkanGraphicsPipelineConfig has no
// blend-state field -- blendEnable is hardcoded VK_FALSE -- and the core is
// read-only (same situation as the SDF shader, decision #15). So the UI
// library creates its own VkGraphicsPipeline here with raw Vulkan calls,
// compositing only the core resource / command / sync / submit runtimes.
//
// BLEND STATE (premultiplied alpha, the 2D industry standard): srcColor ONE /
// dstColor ONE_MINUS_SRC_ALPHA / ADD on both color and alpha. The fragment
// (shaders/blend.frag, embedded in UiBlendShaders.hpp) therefore emits rgb
// already scaled by alpha. PNG inputs are premultiplied at decode time
// (PngDecodeRuntime), solid-color sprites at paint time (PaintSystem's
// premultiply fold). Quads blend in submission order -- Vulkan's
// rasterization-order guarantee applies blend operations per pixel in
// primitive order within the single instanced draw, which is exactly the
// painter's order PaintOrderSystem + PaintSystem::runOrdered produce.
//
// ISOLATION (UI_DESIGN.md §9): Vulkan-only face, lives behind the internal
// render2d_ui_vulkan_support target, NEVER reached from the umbrella UI.hpp.
//
// Scope: author/verify-grade synchronous one-shot (record -> submit -> wait),
// like UiSdfRenderRuntime. The production batched path (instanced draws fed by
// the core sprite instance stream) reuses the same blend state; wiring it is
// host work.

#include "Render2D/UI/Native/UiBlendShaders.hpp"

#include <Render2D/Core/Types.hpp>
#include <Render2D/Native/VulkanCommandRuntime.hpp>
#include <Render2D/Native/VulkanResourceRuntime.hpp>
#include <Render2D/Native/VulkanSubmitRuntime.hpp>
#include <Render2D/Native/VulkanSyncRuntime.hpp>

#include <vulkan/vulkan.h>

#include <array>
#include <span>

namespace Render2D::UI {

// Device handles the renderer binds to (mirrors UiSdfRenderConfig).
struct UiBlendRenderConfig {
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    U32 queue_family_index;
};

enum class UiBlendRenderStatus : U32 {
    Ok = 0U,
    InvalidInput, // not initialized / zero dims / spans too small
    DeviceError,  // a Vulkan / core-runtime call failed
};

// One quad vertex: clip position + straight RGBA (the shader premultiplies).
// Layout matches the vertex attribute descriptions below (stride 24).
struct UiBlendVertex {
    float ndc_x;
    float ndc_y;
    float r;
    float g;
    float b;
    float a;
};
static_assert(sizeof(UiBlendVertex) == 24U, "UiBlendVertex must be tightly packed (stride 24)");

// One axis-aligned quad in clip space with a uniform straight RGBA color.
// Quads blend in span order (painter's order: back to front).
struct UiBlendQuad {
    float ndc_x0;
    float ndc_y0;
    float ndc_x1;
    float ndc_y1;
    float r;
    float g;
    float b;
    float a;
};

template<class Provider, class Dim>
class UiBlendRenderRuntime {
public:
    UiBlendRenderRuntime() = default;
    UiBlendRenderRuntime(const UiBlendRenderRuntime&) = delete;
    UiBlendRenderRuntime& operator=(const UiBlendRenderRuntime&) = delete;
    UiBlendRenderRuntime(UiBlendRenderRuntime&&) = delete;
    UiBlendRenderRuntime& operator=(UiBlendRenderRuntime&&) = delete;

    ~UiBlendRenderRuntime() noexcept { shutdown(); }

    // Bring up the four core runtimes and create the blend pipeline (raw
    // Vulkan -- the core pipeline runtime cannot express a blend state).
    UiBlendRenderStatus initialize(const UiBlendRenderConfig& config_) noexcept
    {
        if (initialized ||
            config_.physical_device == VK_NULL_HANDLE ||
            config_.device == VK_NULL_HANDLE ||
            config_.queue == VK_NULL_HANDLE) {
            return UiBlendRenderStatus::InvalidInput;
        }
        device = config_.device;

        if (resource_runtime.initialize({.physical_device = config_.physical_device, .device = config_.device}).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.reserveImages(1U).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.reserveBuffers(kBufferCapacity).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiBlendRenderStatus::DeviceError;
        }
        if (command_runtime.initialize({
                .device = config_.device,
                .queue_family_index = config_.queue_family_index,
                .command_pool_flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            }).code != Render2D::NativeStatusCode::Ok ||
            command_runtime.reserveCommandBuffers(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiBlendRenderStatus::DeviceError;
        }
        if (sync_runtime.initialize({.device = config_.device, .fence_create_flags = 0U}).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.reserveFrameSyncs(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiBlendRenderStatus::DeviceError;
        }
        if (submit_runtime.initialize({.queue = config_.queue, .wait_stage_flags = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT}).code != Render2D::NativeStatusCode::Ok ||
            submit_runtime.reserveCommandBuffers(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiBlendRenderStatus::DeviceError;
        }
        if (!createPipeline() ||
            command_runtime.allocateCommandBufferRef(
                0U, Render2D::RangeU32{.first = 0U, .count = 0U}, Render2D::RangeU32{.first = 0U, .count = 0U}, 0U, command_ref).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.createFrameSync(0U, 0U, frame_sync).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiBlendRenderStatus::DeviceError;
        }

        initialized = true;
        return UiBlendRenderStatus::Ok;
    }

    void shutdown() noexcept
    {
        if (device != VK_NULL_HANDLE) {
            if (pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device, pipeline, nullptr);
                pipeline = VK_NULL_HANDLE;
            }
            if (pipeline_layout != VK_NULL_HANDLE) {
                vkDestroyPipelineLayout(device, pipeline_layout, nullptr);
                pipeline_layout = VK_NULL_HANDLE;
            }
            if (vertex_shader != VK_NULL_HANDLE) {
                vkDestroyShaderModule(device, vertex_shader, nullptr);
                vertex_shader = VK_NULL_HANDLE;
            }
            if (fragment_shader != VK_NULL_HANDLE) {
                vkDestroyShaderModule(device, fragment_shader, nullptr);
                fragment_shader = VK_NULL_HANDLE;
            }
        }
        submit_runtime.shutdown();
        sync_runtime.shutdown();
        command_runtime.shutdown();
        resource_runtime.shutdown();
        command_ref = {};
        frame_sync = {};
        device = VK_NULL_HANDLE;
        initialized = false;
    }

    // Draw quads_ (span order = painter's order) into a width_ x height_
    // R8G8B8A8_UNORM target cleared to clear_rgba_, then copy the pixels into
    // out_pixels_ (>= width_*height_*4 bytes, 0xRRGGBBAA byte order).
    // vertex_scratch_ must hold >= 6 * quads_.size() vertices.
    UiBlendRenderStatus renderQuads(
        std::span<const UiBlendQuad> quads_,
        std::span<UiBlendVertex> vertex_scratch_,
        const float (&clear_rgba_)[4],
        U32 width_,
        U32 height_,
        std::span<U8> out_pixels_) noexcept
    {
        return renderImpl(quads_, {}, vertex_scratch_, clear_rgba_, width_, height_, out_pixels_);
    }

    // Same, with one scissor rectangle per quad (CSS overflow clipping,
    // decision #28: ClipRect maps 1:1 to VkRect2D). scissors_[i] applies to
    // quads_[i]'s draw; rectangles are clamped to the target. One
    // vkCmdSetScissor + vkCmdDraw per quad -- batch-splitting at clip
    // boundaries is exactly what the production path does (imgui/Clay style).
    UiBlendRenderStatus renderQuadsClipped(
        std::span<const UiBlendQuad> quads_,
        std::span<const VkRect2D> scissors_,
        std::span<UiBlendVertex> vertex_scratch_,
        const float (&clear_rgba_)[4],
        U32 width_,
        U32 height_,
        std::span<U8> out_pixels_) noexcept
    {
        return renderImpl(quads_, scissors_, vertex_scratch_, clear_rgba_, width_, height_, out_pixels_);
    }

private:
    UiBlendRenderStatus renderImpl(
        std::span<const UiBlendQuad> quads_,
        std::span<const VkRect2D> scissors_,
        std::span<UiBlendVertex> vertex_scratch_,
        const float (&clear_rgba_)[4],
        U32 width_,
        U32 height_,
        std::span<U8> out_pixels_) noexcept
    {
        U64 byte_count = 0U;
        if (!initialized || !makeRgba8ByteCount(width_, height_, out_pixels_.size(), byte_count)) {
            return UiBlendRenderStatus::InvalidInput;
        }
        const Usize quad_count = quads_.size();
        if (vertex_scratch_.size() < quad_count * kVerticesPerQuad) {
            return UiBlendRenderStatus::InvalidInput;
        }
        if (!scissors_.empty() && scissors_.size() != quad_count) {
            return UiBlendRenderStatus::InvalidInput;
        }

        UiBlendVertex* const verts = vertex_scratch_.data();
        for (Usize i = 0U; i < quad_count; ++i) {
            const UiBlendQuad& q = quads_[i];
            UiBlendVertex* const v = verts + i * kVerticesPerQuad;
            const auto put = [&q](UiBlendVertex& d_, float x_, float y_) noexcept {
                d_ = {.ndc_x = x_, .ndc_y = y_, .r = q.r, .g = q.g, .b = q.b, .a = q.a};
            };
            put(v[0], q.ndc_x0, q.ndc_y0);
            put(v[1], q.ndc_x1, q.ndc_y0);
            put(v[2], q.ndc_x1, q.ndc_y1);
            put(v[3], q.ndc_x0, q.ndc_y0);
            put(v[4], q.ndc_x1, q.ndc_y1);
            put(v[5], q.ndc_x0, q.ndc_y1);
        }

        Render2D::ImageRef<Provider, Dim> color_target{};
        Render2D::BufferRef<Provider, Dim> vertex_buffer{};
        Render2D::BufferRef<Provider, Dim> readback_buffer{};
        UiBlendRenderStatus status = UiBlendRenderStatus::DeviceError;

        const auto vertex_bytes = static_cast<U64>(quad_count * kVerticesPerQuad * sizeof(UiBlendVertex));
        const bool transients_ok =
            resource_runtime.createImageRef(
                width_, height_, static_cast<U32>(VK_FORMAT_R8G8B8A8_UNORM),
                static_cast<U32>(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
                color_target).code == Render2D::NativeStatusCode::Ok &&
            resource_runtime.createBufferRef(
                vertex_bytes == 0U ? 4U : vertex_bytes, static_cast<U32>(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT),
                Render2D::NativeMemoryDomain::Upload, vertex_buffer).code == Render2D::NativeStatusCode::Ok &&
            (vertex_bytes == 0U ||
             resource_runtime.writeBuffer(vertex_buffer, verts, vertex_bytes, 0U).code == Render2D::NativeStatusCode::Ok) &&
            resource_runtime.createBufferRef(
                byte_count, static_cast<U32>(VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                Render2D::NativeMemoryDomain::Readback, readback_buffer).code == Render2D::NativeStatusCode::Ok;

        if (transients_ok) {
            status = recordAndFlush(color_target, vertex_buffer, readback_buffer, clear_rgba_,
                                    width_, height_, static_cast<U32>(quad_count),
                                    scissors_.empty() ? nullptr : scissors_.data());
            if (status == UiBlendRenderStatus::Ok &&
                resource_runtime.readBuffer(readback_buffer, out_pixels_.data(), byte_count, 0U).code != Render2D::NativeStatusCode::Ok) {
                status = UiBlendRenderStatus::DeviceError;
            }
        }

        (void)resource_runtime.releaseBufferRef(readback_buffer);
        (void)resource_runtime.releaseBufferRef(vertex_buffer);
        (void)resource_runtime.releaseImageRef(color_target);
        return status;
    }

public:
    bool isInitialized() const noexcept { return initialized; }

private:
    static constexpr U32 kBufferCapacity = 2U; // vertex + readback, recycled
    static constexpr U64 kFenceTimeoutNs = 5'000'000'000ULL;
    static constexpr Usize kVerticesPerQuad = 6U;

    static bool makeRgba8ByteCount(U32 width_, U32 height_, Usize available_, U64& out_byte_count_) noexcept
    {
        if (width_ == 0U || height_ == 0U) {
            return false;
        }
        const U64 pixels = static_cast<U64>(width_) * static_cast<U64>(height_);
        const U64 bytes = pixels * 4U;
        if (bytes / 4U != pixels || static_cast<U64>(available_) < bytes) {
            return false;
        }
        out_byte_count_ = bytes;
        return true;
    }

    // Intersect one scissor axis [offset_, offset_ + extent_) with [0, limit_).
    // A negative offset SHRINKS the extent (the window does not slide), and a
    // rectangle fully outside collapses to zero extent -- the draw then covers
    // nothing, which is the correct clipped-away behavior.
    static void clampScissorAxis(I32 offset_, U32 extent_, U32 limit_,
                                 I32& out_offset_, U32& out_extent_) noexcept
    {
        const I64 lo = offset_ < 0 ? I64{0} : static_cast<I64>(offset_);
        const I64 hi = static_cast<I64>(offset_) + static_cast<I64>(extent_);
        const I64 lim = static_cast<I64>(limit_);
        const I64 c0 = lo > lim ? lim : lo;
        const I64 c1 = hi < I64{0} ? I64{0} : (hi > lim ? lim : hi);
        out_offset_ = static_cast<I32>(c0);
        out_extent_ = c1 > c0 ? static_cast<U32>(c1 - c0) : 0U;
    }

    bool createPipeline() noexcept
    {
        const VkShaderModuleCreateInfo vert_info{
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .codeSize = kUiBlendVertSpv.size() * sizeof(Render2D::U32),
            .pCode = kUiBlendVertSpv.data(),
        };
        const VkShaderModuleCreateInfo frag_info{
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .codeSize = kUiBlendFragSpv.size() * sizeof(Render2D::U32),
            .pCode = kUiBlendFragSpv.data(),
        };
        if (vkCreateShaderModule(device, &vert_info, nullptr, &vertex_shader) != VK_SUCCESS ||
            vkCreateShaderModule(device, &frag_info, nullptr, &fragment_shader) != VK_SUCCESS) {
            return false;
        }

        const VkPipelineLayoutCreateInfo layout_info{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .setLayoutCount = 0U,
            .pSetLayouts = nullptr,
            .pushConstantRangeCount = 0U,
            .pPushConstantRanges = nullptr,
        };
        if (vkCreatePipelineLayout(device, &layout_info, nullptr, &pipeline_layout) != VK_SUCCESS) {
            return false;
        }

        const std::array<VkPipelineShaderStageCreateInfo, 2U> stages{{
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .pNext = nullptr, .flags = 0U, .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = vertex_shader, .pName = "main", .pSpecializationInfo = nullptr},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
             .pNext = nullptr, .flags = 0U, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = fragment_shader, .pName = "main", .pSpecializationInfo = nullptr},
        }};
        const VkVertexInputBindingDescription binding{
            .binding = 0U, .stride = sizeof(UiBlendVertex), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
        const std::array<VkVertexInputAttributeDescription, 2U> attributes{{
            {.location = 0U, .binding = 0U, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 0U},
            {.location = 1U, .binding = 0U, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 8U},
        }};
        const VkPipelineVertexInputStateCreateInfo vertex_input{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .vertexBindingDescriptionCount = 1U,
            .pVertexBindingDescriptions = &binding,
            .vertexAttributeDescriptionCount = static_cast<U32>(attributes.size()),
            .pVertexAttributeDescriptions = attributes.data(),
        };
        const VkPipelineInputAssemblyStateCreateInfo input_assembly{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            .primitiveRestartEnable = VK_FALSE,
        };
        const VkPipelineViewportStateCreateInfo viewport_state{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .viewportCount = 1U,
            .pViewports = nullptr, // dynamic
            .scissorCount = 1U,
            .pScissors = nullptr, // dynamic
        };
        const VkPipelineRasterizationStateCreateInfo rasterization{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .depthClampEnable = VK_FALSE,
            .rasterizerDiscardEnable = VK_FALSE,
            .polygonMode = VK_POLYGON_MODE_FILL,
            .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
            .depthBiasEnable = VK_FALSE,
            .depthBiasConstantFactor = 0.0F,
            .depthBiasClamp = 0.0F,
            .depthBiasSlopeFactor = 0.0F,
            .lineWidth = 1.0F,
        };
        const VkPipelineMultisampleStateCreateInfo multisample{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
            .sampleShadingEnable = VK_FALSE,
            .minSampleShading = 0.0F,
            .pSampleMask = nullptr,
            .alphaToCoverageEnable = VK_FALSE,
            .alphaToOneEnable = VK_FALSE,
        };
        // Premultiplied-alpha source-over (decision #27).
        const VkPipelineColorBlendAttachmentState blend_attachment{
            .blendEnable = VK_TRUE,
            .srcColorBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .colorBlendOp = VK_BLEND_OP_ADD,
            .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
            .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            .alphaBlendOp = VK_BLEND_OP_ADD,
            .colorWriteMask =
                VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
        };
        const VkPipelineColorBlendStateCreateInfo color_blend{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .logicOpEnable = VK_FALSE,
            .logicOp = VK_LOGIC_OP_COPY,
            .attachmentCount = 1U,
            .pAttachments = &blend_attachment,
            .blendConstants = {0.0F, 0.0F, 0.0F, 0.0F},
        };
        constexpr std::array<VkDynamicState, 2U> kDynamicStates{
            VK_DYNAMIC_STATE_VIEWPORT,
            VK_DYNAMIC_STATE_SCISSOR,
        };
        const VkPipelineDynamicStateCreateInfo dynamic_state{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .dynamicStateCount = static_cast<U32>(kDynamicStates.size()),
            .pDynamicStates = kDynamicStates.data(),
        };
        const auto color_format = static_cast<VkFormat>(VK_FORMAT_R8G8B8A8_UNORM);
        const VkPipelineRenderingCreateInfo rendering_info{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
            .pNext = nullptr,
            .viewMask = 0U,
            .colorAttachmentCount = 1U,
            .pColorAttachmentFormats = &color_format,
            .depthAttachmentFormat = VK_FORMAT_UNDEFINED,
            .stencilAttachmentFormat = VK_FORMAT_UNDEFINED,
        };
        const VkGraphicsPipelineCreateInfo create_info{
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .pNext = &rendering_info,
            .flags = 0U,
            .stageCount = static_cast<U32>(stages.size()),
            .pStages = stages.data(),
            .pVertexInputState = &vertex_input,
            .pInputAssemblyState = &input_assembly,
            .pTessellationState = nullptr,
            .pViewportState = &viewport_state,
            .pRasterizationState = &rasterization,
            .pMultisampleState = &multisample,
            .pDepthStencilState = nullptr,
            .pColorBlendState = &color_blend,
            .pDynamicState = &dynamic_state,
            .layout = pipeline_layout,
            .renderPass = VK_NULL_HANDLE,
            .subpass = 0U,
            .basePipelineHandle = VK_NULL_HANDLE,
            .basePipelineIndex = 0,
        };
        return vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1U, &create_info, nullptr, &pipeline) == VK_SUCCESS;
    }

    UiBlendRenderStatus recordAndFlush(
        const Render2D::ImageRef<Provider, Dim>& color_target_,
        const Render2D::BufferRef<Provider, Dim>& vertex_buffer_,
        const Render2D::BufferRef<Provider, Dim>& readback_buffer_,
        const float (&clear_rgba_)[4],
        U32 width_, U32 height_, U32 quad_count_,
        const VkRect2D* scissors_) noexcept
    {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (command_runtime.beginCommandBuffer(command_ref, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT).code != Render2D::NativeStatusCode::Ok ||
            command_runtime.resolveNativeCommandBuffer(command_ref, cmd).code != Render2D::NativeStatusCode::Ok) {
            return UiBlendRenderStatus::DeviceError;
        }

        VkImageView view = VK_NULL_HANDLE;
        VkImage color_image = VK_NULL_HANDLE;
        VkBuffer native_vertex = VK_NULL_HANDLE;
        if (resource_runtime.resolveNativeImage(color_target_, color_image, view).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.resolveNativeBuffer(vertex_buffer_, native_vertex).code != Render2D::NativeStatusCode::Ok) {
            (void)command_runtime.endCommandBuffer(command_ref);
            return UiBlendRenderStatus::DeviceError;
        }

        if (resource_runtime.transitionImageLayout(
                cmd, color_target_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                0U, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT).code != Render2D::NativeStatusCode::Ok) {
            (void)command_runtime.endCommandBuffer(command_ref);
            return UiBlendRenderStatus::DeviceError;
        }

        const VkRenderingAttachmentInfo color_attachment{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .pNext = nullptr,
            .imageView = view,
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .resolveMode = VK_RESOLVE_MODE_NONE,
            .resolveImageView = VK_NULL_HANDLE,
            .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = {.color = {.float32 = {clear_rgba_[0], clear_rgba_[1], clear_rgba_[2], clear_rgba_[3]}}},
        };
        const VkRenderingInfo rendering_info{
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .pNext = nullptr,
            .flags = 0U,
            .renderArea = {.offset = {0, 0}, .extent = {width_, height_}},
            .layerCount = 1U,
            .viewMask = 0U,
            .colorAttachmentCount = 1U,
            .pColorAttachments = &color_attachment,
            .pDepthAttachment = nullptr,
            .pStencilAttachment = nullptr,
        };
        vkCmdBeginRendering(cmd, &rendering_info);
        const VkViewport viewport{
            .x = 0.F, .y = 0.F,
            .width = static_cast<float>(width_), .height = static_cast<float>(height_),
            .minDepth = 0.F, .maxDepth = 1.F};
        const VkRect2D scissor{.offset = {0, 0}, .extent = {width_, height_}};
        vkCmdSetViewport(cmd, 0U, 1U, &viewport);
        vkCmdSetScissor(cmd, 0U, 1U, &scissor);
        if (quad_count_ > 0U) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            const VkDeviceSize offset = 0U;
            vkCmdBindVertexBuffers(cmd, 0U, 1U, &native_vertex, &offset);
            if (scissors_ == nullptr) {
                vkCmdDraw(cmd, quad_count_ * 6U, 1U, 0U, 0U);
            } else {
                // One scissor + draw per quad, in span order (painter's order);
                // rectangles clamped to the target.
                for (U32 i = 0U; i < quad_count_; ++i) {
                    const VkRect2D s = scissors_[i];
                    I32 cx = 0;
                    I32 cy = 0;
                    U32 cw = 0U;
                    U32 ch = 0U;
                    clampScissorAxis(s.offset.x, s.extent.width, width_, cx, cw);
                    clampScissorAxis(s.offset.y, s.extent.height, height_, cy, ch);
                    const VkRect2D clamped{.offset = {cx, cy}, .extent = {cw, ch}};
                    vkCmdSetScissor(cmd, 0U, 1U, &clamped);
                    vkCmdDraw(cmd, 6U, 1U, i * 6U, 0U);
                }
            }
        }
        vkCmdEndRendering(cmd);

        if (resource_runtime.transitionImageLayout(
                cmd, color_target_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.recordCopyImageToBuffer(cmd, color_target_, readback_buffer_).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.recordBufferBarrier(
                cmd, readback_buffer_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT).code != Render2D::NativeStatusCode::Ok) {
            (void)command_runtime.endCommandBuffer(command_ref);
            return UiBlendRenderStatus::DeviceError;
        }

        if (command_runtime.endCommandBuffer(command_ref).code != Render2D::NativeStatusCode::Ok) {
            return UiBlendRenderStatus::DeviceError;
        }
        const std::array<Render2D::NativeCommandBufferRef<Provider, Dim>, 1U> refs{command_ref};
        if (submit_runtime.submit(refs, frame_sync, command_runtime, sync_runtime, 0U).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.waitFence(frame_sync, kFenceTimeoutNs).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.resetFence(frame_sync).code != Render2D::NativeStatusCode::Ok) {
            return UiBlendRenderStatus::DeviceError;
        }
        return UiBlendRenderStatus::Ok;
    }

    Render2D::VulkanResourceRuntime<Provider, Dim> resource_runtime;
    Render2D::VulkanCommandRuntime<Provider, Dim> command_runtime;
    Render2D::VulkanSyncRuntime<Provider, Dim> sync_runtime;
    Render2D::VulkanSubmitRuntime<Provider, Dim> submit_runtime;
    Render2D::NativeCommandBufferRef<Provider, Dim> command_ref{};
    Render2D::FrameSync<Provider, Dim> frame_sync{};
    VkDevice device = VK_NULL_HANDLE;
    VkShaderModule vertex_shader = VK_NULL_HANDLE;
    VkShaderModule fragment_shader = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    bool initialized = false;
};

} // namespace Render2D::UI
