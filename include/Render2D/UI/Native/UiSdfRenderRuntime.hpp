#pragma once

// Render2D::UI -- UiSdfRenderRuntime: render a CSS box (rounded rect + border +
// shadow + gradient) from an SdfMaterial, offscreen, via the SDF shader.
//
// The GPU half of the SDF material path (UI_DESIGN.md §10, decision #15). It is
// the analogue of UiImageUploadRuntime: it composes the core Vulkan resource /
// pipeline / descriptor / command / sync / submit runtimes -- the core has no SDF
// shader and is read-only, so the UI library owns this pipeline. The per-element
// SdfMaterial (resolved by MaterialResolveSystem) is uploaded verbatim into a
// std430 storage buffer the fragment shader reads at set 0, binding 1.
//
// ISOLATION (UI_DESIGN.md §9): this is a Vulkan-only face. It includes
// <vulkan/vulkan.h> + the core Native runtimes + the embedded SPIR-V, so it lives
// behind the internal render2d_ui_vulkan_support target and is NEVER reached from
// the umbrella UI.hpp. The lean (fast_math-only) build never compiles this header.
//
// Scope (first GPU landing): one element per call, centred in the target, drawn
// with a FULL-SCREEN quad whose per-vertex `local` coordinate is the pixel offset
// from the element box centre (+x right, +y down). The fragment composites shadow
// + fill/gradient + border analytically. Blending is off in the core pipeline, so
// the quad covers every pixel and clears to transparent. Multi-element instanced
// batching is a documented future refinement. Render is synchronous one-shot
// (record -> submit -> waitFence): an author/verify operation, not a per-frame path.

#include "Render2D/UI/Component/Material.hpp"
#include "Render2D/UI/Native/UiSdfShaders.hpp"

#include <Render2D/Core/Types.hpp>
#include <Render2D/Native/VulkanCommandRuntime.hpp>
#include <Render2D/Native/VulkanDescriptorRuntime.hpp>
#include <Render2D/Native/VulkanPipelineRuntime.hpp>
#include <Render2D/Native/VulkanResourceRuntime.hpp>
#include <Render2D/Native/VulkanSubmitRuntime.hpp>
#include <Render2D/Native/VulkanSyncRuntime.hpp>

#include <vulkan/vulkan.h>

#include <array>
#include <span>

namespace Render2D::UI {

// Device handles the renderer binds to (mirrors VulkanSmokeContext's fields).
struct UiSdfRenderConfig {
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    U32 queue_family_index;
};

enum class UiSdfRenderStatus : U32 {
    Ok = 0U,
    InvalidInput, // not initialized / zero dims / output span too small
    DeviceError,  // a Vulkan / core-runtime call failed
};

// One quad vertex: clip position, element-centred pixel coord, params index.
// Layout matches the vertex attribute descriptions below (stride 20).
struct UiSdfVertex {
    float ndc_x;
    float ndc_y;
    float local_x;
    float local_y;
    U32   index;
};
static_assert(sizeof(UiSdfVertex) == 20U, "UiSdfVertex must be tightly packed (stride 20)");

template<class Provider, class Dim>
class UiSdfRenderRuntime {
public:
    UiSdfRenderRuntime() = default;
    UiSdfRenderRuntime(const UiSdfRenderRuntime&) = delete;
    UiSdfRenderRuntime& operator=(const UiSdfRenderRuntime&) = delete;
    UiSdfRenderRuntime(UiSdfRenderRuntime&&) = delete;
    UiSdfRenderRuntime& operator=(UiSdfRenderRuntime&&) = delete;

    ~UiSdfRenderRuntime() noexcept { shutdown(); }

    // Bring up the six core runtimes, create the SDF pipeline, and allocate the
    // recycled command buffer + fence + descriptor set. DeviceError on any failure.
    UiSdfRenderStatus initialize(const UiSdfRenderConfig& config_) noexcept
    {
        if (initialized ||
            config_.physical_device == VK_NULL_HANDLE ||
            config_.device == VK_NULL_HANDLE ||
            config_.queue == VK_NULL_HANDLE) {
            return UiSdfRenderStatus::InvalidInput;
        }

        if (resource_runtime.initialize({.physical_device = config_.physical_device, .device = config_.device}).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.reserveImages(2U).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.reserveBuffers(kBufferCapacity).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiSdfRenderStatus::DeviceError;
        }
        if (command_runtime.initialize({
                .device = config_.device,
                .queue_family_index = config_.queue_family_index,
                .command_pool_flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            }).code != Render2D::NativeStatusCode::Ok ||
            command_runtime.reserveCommandBuffers(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiSdfRenderStatus::DeviceError;
        }
        if (sync_runtime.initialize({.device = config_.device, .fence_create_flags = 0U}).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.reserveFrameSyncs(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiSdfRenderStatus::DeviceError;
        }
        if (submit_runtime.initialize({.queue = config_.queue, .wait_stage_flags = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT}).code != Render2D::NativeStatusCode::Ok ||
            submit_runtime.reserveCommandBuffers(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiSdfRenderStatus::DeviceError;
        }
        // Storage-buffer-only descriptor: binding 1 (the sampler slot 0 is unused).
        if (descriptor_runtime.initialize({
                .device = config_.device,
                .max_descriptor_sets = 1U,
                .combined_image_sampler_count = 0U,
                .storage_buffer_count = 1U,
                .descriptor_pool_flags = 0U,
                .descriptor_set_layout_flags = 0U,
                .combined_image_sampler_binding_flags = 0U,
                .storage_buffer_binding_flags = 0U,
            }).code != Render2D::NativeStatusCode::Ok ||
            descriptor_runtime.reserveDescriptorSets(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiSdfRenderStatus::DeviceError;
        }
        if (pipeline_runtime.initialize({.device = config_.device, .pipeline_cache_flags = 0U}).code != Render2D::NativeStatusCode::Ok ||
            pipeline_runtime.reservePipelines(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiSdfRenderStatus::DeviceError;
        }
        if (!createPipeline()) {
            shutdown();
            return UiSdfRenderStatus::DeviceError;
        }
        if (command_runtime.allocateCommandBufferRef(
                0U, Render2D::RangeU32{.first = 0U, .count = 0U}, Render2D::RangeU32{.first = 0U, .count = 0U}, 0U, command_ref).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.createFrameSync(0U, 0U, frame_sync).code != Render2D::NativeStatusCode::Ok ||
            descriptor_runtime.allocateDescriptorSlice(0U, 1U, descriptor_slice).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiSdfRenderStatus::DeviceError;
        }

        initialized = true;
        return UiSdfRenderStatus::Ok;
    }

    void shutdown() noexcept
    {
        if (pipeline_live) {
            (void)pipeline_runtime.releasePipelineRef(pipeline_ref);
            pipeline_live = false;
        }
        pipeline_runtime.shutdown();
        descriptor_runtime.shutdown();
        submit_runtime.shutdown();
        sync_runtime.shutdown();
        command_runtime.shutdown();
        resource_runtime.shutdown();
        command_ref = {};
        frame_sync = {};
        descriptor_slice = {};
        pipeline_ref = {};
        initialized = false;
    }

    // Render one element (centred) into a width_ x height_ R8G8B8A8_UNORM target and
    // copy the pixels into out_pixels_ (>= width_*height_*4 bytes, 0xRRGGBBAA order).
    UiSdfRenderStatus renderRoundedRect(
        const SdfMaterial<Provider, Dim>& material_,
        U32 width_,
        U32 height_,
        std::span<U8> out_pixels_) noexcept
    {
        U64 byte_count = 0U;
        if (!initialized || !makeRgba8ByteCount(width_, height_, out_pixels_.size(), byte_count)) {
            return UiSdfRenderStatus::InvalidInput;
        }

        Render2D::ImageRef<Provider, Dim> color_target{};
        Render2D::BufferRef<Provider, Dim> params_buffer{};
        Render2D::BufferRef<Provider, Dim> vertex_buffer{};
        Render2D::BufferRef<Provider, Dim> readback_buffer{};
        UiSdfRenderStatus status = UiSdfRenderStatus::DeviceError;

        if (createTransients(material_, width_, height_, byte_count, color_target, params_buffer, vertex_buffer, readback_buffer)) {
            status = recordAndFlush(color_target, vertex_buffer, readback_buffer, width_, height_);
            if (status == UiSdfRenderStatus::Ok &&
                resource_runtime.readBuffer(readback_buffer, out_pixels_.data(), byte_count, 0U).code != Render2D::NativeStatusCode::Ok) {
                status = UiSdfRenderStatus::DeviceError;
            }
        }

        (void)resource_runtime.releaseBufferRef(readback_buffer);
        (void)resource_runtime.releaseBufferRef(vertex_buffer);
        (void)resource_runtime.releaseBufferRef(params_buffer);
        (void)resource_runtime.releaseImageRef(color_target);
        return status;
    }

    bool isInitialized() const noexcept { return initialized; }

private:
    static constexpr U32 kBufferCapacity = 4U; // params + vertex + readback, recycled
    static constexpr U64 kFenceTimeoutNs = 5'000'000'000ULL;
    static constexpr U32 kVertexCount = 6U;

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

    bool createPipeline() noexcept
    {
        VkShaderModule vertex_shader = VK_NULL_HANDLE;
        VkShaderModule fragment_shader = VK_NULL_HANDLE;
        if (pipeline_runtime.createShaderModule(kUiSdfVertSpv, vertex_shader).code != Render2D::NativeStatusCode::Ok ||
            pipeline_runtime.createShaderModule(kUiSdfFragSpv, fragment_shader).code != Render2D::NativeStatusCode::Ok) {
            (void)pipeline_runtime.destroyShaderModule(vertex_shader);
            (void)pipeline_runtime.destroyShaderModule(fragment_shader);
            return false;
        }

        const VkVertexInputBindingDescription binding{
            .binding = 0U, .stride = sizeof(UiSdfVertex), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
        const std::array<VkVertexInputAttributeDescription, 3U> attributes{{
            {.location = 0U, .binding = 0U, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 0U},
            {.location = 1U, .binding = 0U, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 8U},
            {.location = 2U, .binding = 0U, .format = VK_FORMAT_R32_UINT, .offset = 16U},
        }};
        const VkDescriptorSetLayout set_layout = descriptor_runtime.nativeDescriptorSetLayout();
        const VulkanGraphicsPipelineConfig config{
            .vertex_shader = vertex_shader,
            .fragment_shader = fragment_shader,
            .descriptor_set_layouts = &set_layout,
            .descriptor_set_layout_count = 1U,
            .color_format = static_cast<U32>(VK_FORMAT_R8G8B8A8_UNORM),
            .topology = static_cast<U32>(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST),
            .cull_mode = static_cast<U32>(VK_CULL_MODE_NONE),
            .front_face = static_cast<U32>(VK_FRONT_FACE_COUNTER_CLOCKWISE),
            .polygon_mode = static_cast<U32>(VK_POLYGON_MODE_FILL),
            .sample_count = static_cast<U32>(VK_SAMPLE_COUNT_1_BIT),
            .flags = 0U,
            .vertex_binding_descriptions = &binding,
            .vertex_attribute_descriptions = attributes.data(),
            .vertex_binding_description_count = 1U,
            .vertex_attribute_description_count = static_cast<U32>(attributes.size()),
        };
        const bool ok = pipeline_runtime.createGraphicsPipelineRef(config, pipeline_ref).code == Render2D::NativeStatusCode::Ok;
        pipeline_live = ok;
        // The pipeline retains its own shader copies; the modules can go now.
        (void)pipeline_runtime.destroyShaderModule(vertex_shader);
        (void)pipeline_runtime.destroyShaderModule(fragment_shader);
        return ok;
    }

    bool createTransients(
        const SdfMaterial<Provider, Dim>& material_, U32 width_, U32 height_, U64 readback_bytes_,
        Render2D::ImageRef<Provider, Dim>& color_target_,
        Render2D::BufferRef<Provider, Dim>& params_buffer_,
        Render2D::BufferRef<Provider, Dim>& vertex_buffer_,
        Render2D::BufferRef<Provider, Dim>& readback_buffer_) noexcept
    {
        if (resource_runtime.createImageRef(
                width_, height_, static_cast<U32>(VK_FORMAT_R8G8B8A8_UNORM),
                static_cast<U32>(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
                color_target_).code != Render2D::NativeStatusCode::Ok) {
            return false;
        }
        if (resource_runtime.createBufferRef(
                sizeof(SdfMaterial<Provider, Dim>), static_cast<U32>(VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
                Render2D::NativeMemoryDomain::Upload, params_buffer_).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.writeBuffer(params_buffer_, &material_, sizeof(SdfMaterial<Provider, Dim>), 0U).code != Render2D::NativeStatusCode::Ok) {
            return false;
        }

        const float hw = static_cast<float>(width_) * 0.5F;
        const float hh = static_cast<float>(height_) * 0.5F;
        const std::array<UiSdfVertex, kVertexCount> vertices{{
            {.ndc_x = -1.F, .ndc_y = -1.F, .local_x = -hw, .local_y = -hh, .index = 0U},
            {.ndc_x = 1.F, .ndc_y = -1.F, .local_x = hw, .local_y = -hh, .index = 0U},
            {.ndc_x = 1.F, .ndc_y = 1.F, .local_x = hw, .local_y = hh, .index = 0U},
            {.ndc_x = -1.F, .ndc_y = -1.F, .local_x = -hw, .local_y = -hh, .index = 0U},
            {.ndc_x = 1.F, .ndc_y = 1.F, .local_x = hw, .local_y = hh, .index = 0U},
            {.ndc_x = -1.F, .ndc_y = 1.F, .local_x = -hw, .local_y = hh, .index = 0U},
        }};
        const auto vertex_bytes = static_cast<U64>(sizeof(vertices));
        if (resource_runtime.createBufferRef(
                vertex_bytes, static_cast<U32>(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT),
                Render2D::NativeMemoryDomain::Upload, vertex_buffer_).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.writeBuffer(vertex_buffer_, vertices.data(), vertex_bytes, 0U).code != Render2D::NativeStatusCode::Ok) {
            return false;
        }
        if (resource_runtime.createBufferRef(
                readback_bytes_, static_cast<U32>(VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                Render2D::NativeMemoryDomain::Readback, readback_buffer_).code != Render2D::NativeStatusCode::Ok) {
            return false;
        }
        // Point the persistent descriptor set at this call's params buffer.
        return descriptor_runtime.updateStorageBuffer(
                   descriptor_slice, 0U, params_buffer_, resource_runtime, 0U, sizeof(SdfMaterial<Provider, Dim>))
                   .code == Render2D::NativeStatusCode::Ok;
    }

    UiSdfRenderStatus recordAndFlush(
        const Render2D::ImageRef<Provider, Dim>& color_target_,
        const Render2D::BufferRef<Provider, Dim>& vertex_buffer_,
        const Render2D::BufferRef<Provider, Dim>& readback_buffer_,
        U32 width_, U32 height_) noexcept
    {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (command_runtime.beginCommandBuffer(command_ref, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT).code != Render2D::NativeStatusCode::Ok ||
            command_runtime.resolveNativeCommandBuffer(command_ref, cmd).code != Render2D::NativeStatusCode::Ok) {
            return UiSdfRenderStatus::DeviceError;
        }

        VkImageView view = VK_NULL_HANDLE;
        VkImage color_image = VK_NULL_HANDLE;
        VkBuffer native_vertex = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
        VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
        if (resource_runtime.resolveNativeImage(color_target_, color_image, view).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.resolveNativeBuffer(vertex_buffer_, native_vertex).code != Render2D::NativeStatusCode::Ok ||
            pipeline_runtime.resolveNativePipeline(pipeline_ref, pipeline, pipeline_layout).code != Render2D::NativeStatusCode::Ok ||
            descriptor_runtime.resolveNativeDescriptorSet(descriptor_slice, descriptor_set).code != Render2D::NativeStatusCode::Ok) {
            (void)command_runtime.endCommandBuffer(command_ref);
            return UiSdfRenderStatus::DeviceError;
        }

        if (resource_runtime.transitionImageLayout(
                cmd, color_target_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                0U, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT).code != Render2D::NativeStatusCode::Ok) {
            (void)command_runtime.endCommandBuffer(command_ref);
            return UiSdfRenderStatus::DeviceError;
        }

        recordDraw(cmd, view, pipeline, pipeline_layout, descriptor_set, native_vertex, width_, height_);

        if (resource_runtime.transitionImageLayout(
                cmd, color_target_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.recordCopyImageToBuffer(cmd, color_target_, readback_buffer_).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.recordBufferBarrier(
                cmd, readback_buffer_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT).code != Render2D::NativeStatusCode::Ok) {
            (void)command_runtime.endCommandBuffer(command_ref);
            return UiSdfRenderStatus::DeviceError;
        }

        if (command_runtime.endCommandBuffer(command_ref).code != Render2D::NativeStatusCode::Ok) {
            return UiSdfRenderStatus::DeviceError;
        }
        const std::array<Render2D::NativeCommandBufferRef<Provider, Dim>, 1U> refs{command_ref};
        if (submit_runtime.submit(refs, frame_sync, command_runtime, sync_runtime, 0U).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.waitFence(frame_sync, kFenceTimeoutNs).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.resetFence(frame_sync).code != Render2D::NativeStatusCode::Ok) {
            return UiSdfRenderStatus::DeviceError;
        }
        return UiSdfRenderStatus::Ok;
    }

    static void recordDraw(
        VkCommandBuffer cmd_, VkImageView view_, VkPipeline pipeline_, VkPipelineLayout layout_,
        VkDescriptorSet descriptor_set_, VkBuffer vertex_buffer_, U32 width_, U32 height_) noexcept
    {
        const VkRenderingAttachmentInfo color_attachment{
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .pNext = nullptr,
            .imageView = view_,
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .resolveMode = VK_RESOLVE_MODE_NONE,
            .resolveImageView = VK_NULL_HANDLE,
            .resolveImageLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = {.color = {.float32 = {0.F, 0.F, 0.F, 0.F}}},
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
        vkCmdBeginRendering(cmd_, &rendering_info);

        const VkViewport viewport{
            .x = 0.F, .y = 0.F,
            .width = static_cast<float>(width_), .height = static_cast<float>(height_),
            .minDepth = 0.F, .maxDepth = 1.F};
        const VkRect2D scissor{.offset = {0, 0}, .extent = {width_, height_}};
        vkCmdSetViewport(cmd_, 0U, 1U, &viewport);
        vkCmdSetScissor(cmd_, 0U, 1U, &scissor);
        vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
        vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0U, 1U, &descriptor_set_, 0U, nullptr);
        const VkDeviceSize offset = 0U;
        vkCmdBindVertexBuffers(cmd_, 0U, 1U, &vertex_buffer_, &offset);
        vkCmdDraw(cmd_, kVertexCount, 1U, 0U, 0U);
        vkCmdEndRendering(cmd_);
    }

    Render2D::VulkanResourceRuntime<Provider, Dim> resource_runtime;
    Render2D::VulkanCommandRuntime<Provider, Dim> command_runtime;
    Render2D::VulkanSyncRuntime<Provider, Dim> sync_runtime;
    Render2D::VulkanSubmitRuntime<Provider, Dim> submit_runtime;
    Render2D::VulkanDescriptorRuntime<Provider, Dim> descriptor_runtime;
    Render2D::VulkanPipelineRuntime<Provider, Dim> pipeline_runtime;
    Render2D::NativeCommandBufferRef<Provider, Dim> command_ref{};
    Render2D::FrameSync<Provider, Dim> frame_sync{};
    Render2D::DescriptorSlice<Provider, Dim> descriptor_slice{};
    Render2D::PipelineRef<Provider, Dim> pipeline_ref{};
    bool pipeline_live = false;
    bool initialized = false;
};

} // namespace Render2D::UI
