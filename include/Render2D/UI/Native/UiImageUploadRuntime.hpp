#pragma once

// Render2D::UI -- UiImageUploadRuntime: decoded RGBA8 pixels -> sampled VkImage.
//
// The GPU half of the image pipeline (UI_DESIGN.md §9.1). It composes the core
// Vulkan resource / command / sync / submit runtimes and turns a block of
// tightly-packed RGBA8 pixels (exactly what PngDecodeRuntime produced) into a
// shader-sampled VkImage, handing back the core ImageRef (id + generation).
// fillReady() then stamps that onto an ImagePng (texture_id/generation +
// kImageReady); the lean ImageBindSystem carries it onto the element's Sprite.
//
// ISOLATION (UI_DESIGN.md §9): this is the Vulkan-only face of the UI library. It
// includes <vulkan/vulkan.h> and the core Native runtimes, so it lives behind the
// internal render2d_ui_vulkan_support target and is NEVER reached from the public
// umbrella UI.hpp -- exactly as the single libpng TU stays out of it. The lean
// (fast_math-only) build never compiles this header.
//
// Upload is SYNCHRONOUS one-shot (record -> submit -> waitFence): an
// asset-load-time operation, not a per-frame hot path. One command buffer + one
// fence are allocated once and recycled per call; the staging / readback buffers
// are released after each call, so a single uploader can stream many textures
// within its configured image capacity. The texture format is R8G8B8A8_UNORM so a
// readback round-trips the decoded bytes exactly; a host wanting sRGB sampling can
// layer that on later.

#include "Render2D/UI/Component/Media.hpp"

#include <Render2D/Core/Types.hpp>
#include <Render2D/Native/VulkanCommandRuntime.hpp>
#include <Render2D/Native/VulkanResourceRuntime.hpp>
#include <Render2D/Native/VulkanSubmitRuntime.hpp>
#include <Render2D/Native/VulkanSyncRuntime.hpp>

#include <vulkan/vulkan.h>

#include <array>
#include <span>

namespace Render2D::UI {

// Device handles the uploader binds to (mirrors VulkanSmokeContext's fields).
struct UiImageUploadConfig {
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    U32 queue_family_index;
    U32 image_capacity; // max simultaneously-resident textures (0 -> default)
};

// Outcome of an upload / readback call.
enum class UiImageUploadStatus : U32 {
    Ok = 0U,
    InvalidInput, // not initialized / zero dims / pixel span too small
    DeviceError,  // a Vulkan / core-runtime call failed
};

template<class Provider, class Dim>
class UiImageUploadRuntime {
public:
    UiImageUploadRuntime() = default;
    UiImageUploadRuntime(const UiImageUploadRuntime&) = delete;
    UiImageUploadRuntime& operator=(const UiImageUploadRuntime&) = delete;
    UiImageUploadRuntime(UiImageUploadRuntime&&) = delete;
    UiImageUploadRuntime& operator=(UiImageUploadRuntime&&) = delete;

    ~UiImageUploadRuntime() noexcept
    {
        shutdown();
    }

    // Bring up the four core runtimes and allocate the recycled command buffer +
    // fence. Returns DeviceError if any device-side bring-up fails.
    UiImageUploadStatus initialize(const UiImageUploadConfig& config_) noexcept
    {
        if (initialized ||
            config_.physical_device == VK_NULL_HANDLE ||
            config_.device == VK_NULL_HANDLE ||
            config_.queue == VK_NULL_HANDLE) {
            return UiImageUploadStatus::InvalidInput;
        }

        const U32 image_capacity = config_.image_capacity == 0U ? kDefaultImageCapacity : config_.image_capacity;

        if (resource_runtime.initialize({.physical_device = config_.physical_device, .device = config_.device}).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.reserveImages(image_capacity).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.reserveBuffers(kBufferCapacity).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiImageUploadStatus::DeviceError;
        }

        if (command_runtime.initialize({
                .device = config_.device,
                .queue_family_index = config_.queue_family_index,
                .command_pool_flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            }).code != Render2D::NativeStatusCode::Ok ||
            command_runtime.reserveCommandBuffers(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiImageUploadStatus::DeviceError;
        }

        if (sync_runtime.initialize({.device = config_.device, .fence_create_flags = 0U}).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.reserveFrameSyncs(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiImageUploadStatus::DeviceError;
        }

        if (submit_runtime.initialize({.queue = config_.queue, .wait_stage_flags = VK_PIPELINE_STAGE_TRANSFER_BIT}).code != Render2D::NativeStatusCode::Ok ||
            submit_runtime.reserveCommandBuffers(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiImageUploadStatus::DeviceError;
        }

        if (command_runtime.allocateCommandBufferRef(
                0U, Render2D::RangeU32{.first = 0U, .count = 0U}, Render2D::RangeU32{.first = 0U, .count = 0U}, 0U, command_ref).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.createFrameSync(0U, 0U, frame_sync).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiImageUploadStatus::DeviceError;
        }

        initialized = true;
        return UiImageUploadStatus::Ok;
    }

    void shutdown() noexcept
    {
        // The core runtimes' destructors free their own objects; their shutdown is
        // idempotent, so a partial initialize cleans up correctly too.
        submit_runtime.shutdown();
        sync_runtime.shutdown();
        command_runtime.shutdown();
        resource_runtime.shutdown();
        command_ref = {};
        frame_sync = {};
        initialized = false;
    }

    // Upload tightly-packed RGBA8 (width*height*4 bytes) to a freshly-created,
    // shader-sampled VkImage. On Ok, out_image_ref_ owns the resident texture
    // (id + generation); the caller keeps it (e.g. via fillReady) and the uploader
    // can be reused for the next texture.
    UiImageUploadStatus uploadRgba8(
        std::span<const U8> rgba8_pixels_,
        U32 width_,
        U32 height_,
        Render2D::ImageRef<Provider, Dim>& out_image_ref_) noexcept
    {
        U64 byte_count = 0U;
        if (!initialized || !makeRgba8ByteCount(width_, height_, rgba8_pixels_.size(), byte_count)) {
            return UiImageUploadStatus::InvalidInput;
        }

        Render2D::ImageRef<Provider, Dim> image{};
        if (resource_runtime.createImageRef(
                width_, height_, static_cast<U32>(VK_FORMAT_R8G8B8A8_UNORM),
                static_cast<U32>(VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
                image).code != Render2D::NativeStatusCode::Ok) {
            return UiImageUploadStatus::DeviceError;
        }

        Render2D::BufferRef<Provider, Dim> staging{};
        if (resource_runtime.createBufferRef(
                byte_count, static_cast<U32>(VK_BUFFER_USAGE_TRANSFER_SRC_BIT),
                Render2D::NativeMemoryDomain::Upload, staging).code != Render2D::NativeStatusCode::Ok) {
            (void)resource_runtime.releaseImageRef(image);
            return UiImageUploadStatus::DeviceError;
        }

        UiImageUploadStatus status = UiImageUploadStatus::DeviceError;
        if (resource_runtime.writeBuffer(staging, rgba8_pixels_.data(), byte_count, 0U).code == Render2D::NativeStatusCode::Ok) {
            status = recordUpload(image, staging);
        }

        (void)resource_runtime.releaseBufferRef(staging);
        if (status != UiImageUploadStatus::Ok) {
            (void)resource_runtime.releaseImageRef(image);
            return status;
        }

        out_image_ref_ = image;
        return UiImageUploadStatus::Ok;
    }

    // Stamp an uploaded texture onto an ImagePng: texture_id/generation become
    // valid and load_state flips to kImageReady. Static -- it touches no device.
    static void fillReady(
        ImagePng<Provider, Dim>& image_,
        const Render2D::ImageRef<Provider, Dim>& ref_,
        U32 natural_width_,
        U32 natural_height_) noexcept
    {
        image_.texture_id = ref_.image_id;
        image_.texture_generation = ref_.generation;
        image_.natural_width = natural_width_;
        image_.natural_height = natural_height_;
        image_.load_state = kImageReady;
    }

    // Stamp a freshly-uploaded VIDEO frame texture onto a VideoMp4 (UI_DESIGN.md §10,
    // batch 3, stage 3): texture_id/texture_generation become the current frame's, so the
    // downstream VideoBindSystem carries them onto the element's Sprite. The decode/upload
    // produces a fresh ImageRef per presented frame, so texture_generation changes every
    // frame and the core's id+generation invalidation re-samples. load_state is left as
    // the caller set it (kVideoReady); this only refreshes the texture handle. Static --
    // it touches no device, mirroring fillReady for the image path.
    static void fillReadyVideo(
        VideoMp4<Provider, Dim>& video_,
        const Render2D::ImageRef<Provider, Dim>& ref_) noexcept
    {
        video_.texture_id = ref_.image_id;
        video_.texture_generation = ref_.generation;
    }

    // Test/verification helper: copy a resident texture's pixels back into a
    // caller buffer (>= width*height*4). Leaves the image in SHADER_READ so it
    // stays samplable. Not a hot path -- it exists to prove the upload landed.
    UiImageUploadStatus readbackRgba8(
        const Render2D::ImageRef<Provider, Dim>& image_ref_,
        std::span<U8> out_pixels_) noexcept
    {
        U64 byte_count = 0U;
        if (!initialized || !makeRgba8ByteCount(image_ref_.width, image_ref_.height, out_pixels_.size(), byte_count)) {
            return UiImageUploadStatus::InvalidInput;
        }

        Render2D::BufferRef<Provider, Dim> readback{};
        if (resource_runtime.createBufferRef(
                byte_count, static_cast<U32>(VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                Render2D::NativeMemoryDomain::Readback, readback).code != Render2D::NativeStatusCode::Ok) {
            return UiImageUploadStatus::DeviceError;
        }

        UiImageUploadStatus status = recordReadback(image_ref_, readback);
        if (status == UiImageUploadStatus::Ok &&
            resource_runtime.readBuffer(readback, out_pixels_.data(), byte_count, 0U).code != Render2D::NativeStatusCode::Ok) {
            status = UiImageUploadStatus::DeviceError;
        }

        (void)resource_runtime.releaseBufferRef(readback);
        return status;
    }

    bool isInitialized() const noexcept
    {
        return initialized;
    }

private:
    static constexpr U32 kDefaultImageCapacity = 256U;
    static constexpr U32 kBufferCapacity = 4U; // staging + readback, released each call
    static constexpr U64 kFenceTimeoutNs = 5'000'000'000ULL;

    // width*height*4, range-checked, and >= the available span. False on overflow
    // or a too-small span.
    static bool makeRgba8ByteCount(U32 width_, U32 height_, Usize available_, U64& out_byte_count_) noexcept
    {
        if (width_ == 0U || height_ == 0U) {
            return false;
        }
        const U64 pixels = static_cast<U64>(width_) * static_cast<U64>(height_);
        const U64 bytes = pixels * 4U;
        if (bytes / 4U != pixels) { // overflow guard
            return false;
        }
        if (static_cast<U64>(available_) < bytes) {
            return false;
        }
        out_byte_count_ = bytes;
        return true;
    }

    // begin (implicitly resets, pool has RESET_COMMAND_BUFFER_BIT) + resolve the
    // native handle for recording.
    Render2D::NativeStatusCode beginRecording(VkCommandBuffer& out_command_buffer_) noexcept
    {
        const Render2D::NativeResult begin_result =
            command_runtime.beginCommandBuffer(command_ref, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        if (begin_result.code != Render2D::NativeStatusCode::Ok) {
            return begin_result.code;
        }
        return command_runtime.resolveNativeCommandBuffer(command_ref, out_command_buffer_).code;
    }

    // end + submit + waitFence + resetFence (so the fence is ready for the next op).
    Render2D::NativeStatusCode endAndFlush() noexcept
    {
        if (command_runtime.endCommandBuffer(command_ref).code != Render2D::NativeStatusCode::Ok) {
            return Render2D::NativeStatusCode::InvalidInput;
        }
        const std::array<Render2D::NativeCommandBufferRef<Provider, Dim>, 1U> refs{command_ref};
        if (submit_runtime.submit(refs, frame_sync, command_runtime, sync_runtime, 0U).code != Render2D::NativeStatusCode::Ok) {
            return Render2D::NativeStatusCode::DeviceLost;
        }
        if (sync_runtime.waitFence(frame_sync, kFenceTimeoutNs).code != Render2D::NativeStatusCode::Ok) {
            return Render2D::NativeStatusCode::DeviceLost;
        }
        return sync_runtime.resetFence(frame_sync).code;
    }

    // UNDEFINED -> TRANSFER_DST -> copy staging -> SHADER_READ, one submit.
    UiImageUploadStatus recordUpload(
        const Render2D::ImageRef<Provider, Dim>& image_,
        const Render2D::BufferRef<Provider, Dim>& staging_) noexcept
    {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (beginRecording(cmd) != Render2D::NativeStatusCode::Ok) {
            return UiImageUploadStatus::DeviceError;
        }

        if (resource_runtime.transitionImageLayout(
                cmd, image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                0U, VK_ACCESS_TRANSFER_WRITE_BIT).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.recordCopyBufferToImage(cmd, staging_, image_).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.transitionImageLayout(
                cmd, image_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT).code != Render2D::NativeStatusCode::Ok) {
            (void)command_runtime.endCommandBuffer(command_ref);
            return UiImageUploadStatus::DeviceError;
        }

        return endAndFlush() == Render2D::NativeStatusCode::Ok
            ? UiImageUploadStatus::Ok
            : UiImageUploadStatus::DeviceError;
    }

    // SHADER_READ -> TRANSFER_SRC -> copy to buffer -> back to SHADER_READ, one submit.
    UiImageUploadStatus recordReadback(
        const Render2D::ImageRef<Provider, Dim>& image_,
        const Render2D::BufferRef<Provider, Dim>& readback_) noexcept
    {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (beginRecording(cmd) != Render2D::NativeStatusCode::Ok) {
            return UiImageUploadStatus::DeviceError;
        }

        if (resource_runtime.transitionImageLayout(
                cmd, image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.recordCopyImageToBuffer(cmd, image_, readback_).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.recordBufferBarrier(
                cmd, readback_, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.transitionImageLayout(
                cmd, image_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT).code != Render2D::NativeStatusCode::Ok) {
            (void)command_runtime.endCommandBuffer(command_ref);
            return UiImageUploadStatus::DeviceError;
        }

        return endAndFlush() == Render2D::NativeStatusCode::Ok
            ? UiImageUploadStatus::Ok
            : UiImageUploadStatus::DeviceError;
    }

    Render2D::VulkanResourceRuntime<Provider, Dim> resource_runtime;
    Render2D::VulkanCommandRuntime<Provider, Dim> command_runtime;
    Render2D::VulkanSyncRuntime<Provider, Dim> sync_runtime;
    Render2D::VulkanSubmitRuntime<Provider, Dim> submit_runtime;
    Render2D::NativeCommandBufferRef<Provider, Dim> command_ref{};
    Render2D::FrameSync<Provider, Dim> frame_sync{};
    bool initialized = false;
};

} // namespace Render2D::UI
