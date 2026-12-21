#pragma once

// Render2D::UI -- UiVideoTextureRing: a ring of REUSABLE sampled VkImages for decoded
// video frames (UI_DESIGN.md §10, batch 3 -- the "每帧新建 VkImage(纹理环复用)" deferred
// item made good).
//
// THE PROBLEM IT SOLVES. The first-cut video GPU path reused UiImageUploadRuntime, which
// creates a FRESH VkImage (allocate + bind memory + create view) for EVERY presented
// frame and releases it after -- fine for a one-shot asset load, but per-frame allocation
// churn at 24/30/60 fps. This runtime pre-creates a small ring of same-sized textures
// ONCE and, per frame, copies the new pixels into the NEXT slot in round-robin order,
// reusing the VkImage/view/memory. No per-frame create/destroy; the hot path is just a
// buffer write + a copy + two layout transitions.
//
// WHY ROUND-ROBIN IS ALSO CORRECT SYNC. Consecutive frames land in DIFFERENT slots, so
// (a) the ImageRef the host stamps onto the Sprite changes every frame (its image_id
// cycles through the ring), which drives the core's id+generation re-sampling exactly as
// a fresh upload did; and (b) a slot is not overwritten until ring_capacity frames later,
// so with a ring larger than the compositor's in-flight depth we never clobber a texture
// the GPU is still sampling. The default capacity is 3 (double-buffered present + 1); the
// host raises it if it holds more frames in flight.
//
// UNIFORM DIMENSIONS. A video track's frames share one width/height (the same assumption
// Mp4DecodeRuntime's frame ring makes), so the ring is sized once at initialize() and
// every uploadFrame() feeds exactly width*height*4 RGBA8 bytes. A differently-sized clip
// re-initializes (or uses a second ring). One persistent staging buffer is written and
// reused each frame -- the upload is synchronous (submit + waitFence), so there is no
// cross-frame hazard on it.
//
// ISOLATION (UI_DESIGN.md §9). Like UiImageUploadRuntime / UiSdfRenderRuntime, this is a
// Vulkan-only face behind render2d_ui_vulkan_support; it composes the same four core
// runtimes and is NEVER reached from the umbrella UI.hpp. The lean (fast_math-only) build
// never compiles it. Format is R8G8B8A8_UNORM so a readback round-trips bytes exactly.

#include <Render2D/Core/Types.hpp>
#include <Render2D/Native/VulkanCommandRuntime.hpp>
#include <Render2D/Native/VulkanResourceRuntime.hpp>
#include <Render2D/Native/VulkanSubmitRuntime.hpp>
#include <Render2D/Native/VulkanSyncRuntime.hpp>

#include <vulkan/vulkan.h>

#include <array>
#include <span>

namespace Render2D::UI {

// Device handles + ring geometry the texture ring binds to (mirrors VulkanSmokeContext).
struct UiVideoTextureRingConfig {
    VkPhysicalDevice physical_device;
    VkDevice device;
    VkQueue queue;
    U32 queue_family_index;
    U32 ring_capacity; // reusable textures; 0 -> default, clamped to [2, kMaxRingCapacity]
    U32 width;         // the clip's uniform frame dimensions
    U32 height;
};

// Outcome of a ring call.
enum class UiVideoTextureRingStatus : U32 {
    Ok = 0U,
    InvalidInput, // not initialized / zero or too-large dims / pixel span too small
    DeviceError,  // a Vulkan / core-runtime call failed
};

template<class Provider, class Dim>
class UiVideoTextureRing {
public:
    UiVideoTextureRing() = default;
    UiVideoTextureRing(const UiVideoTextureRing&) = delete;
    UiVideoTextureRing& operator=(const UiVideoTextureRing&) = delete;
    UiVideoTextureRing(UiVideoTextureRing&&) = delete;
    UiVideoTextureRing& operator=(UiVideoTextureRing&&) = delete;

    ~UiVideoTextureRing() noexcept
    {
        shutdown();
    }

    // Bring up the four core runtimes, pre-create ring_capacity sampled textures of the
    // configured size, and allocate the persistent staging buffer + recycled command
    // buffer + fence. Returns DeviceError on any device-side failure, InvalidInput on bad
    // handles / zero dims.
    UiVideoTextureRingStatus initialize(const UiVideoTextureRingConfig& config_) noexcept
    {
        if (initialized ||
            config_.physical_device == VK_NULL_HANDLE ||
            config_.device == VK_NULL_HANDLE ||
            config_.queue == VK_NULL_HANDLE ||
            config_.width == 0U || config_.height == 0U) {
            return UiVideoTextureRingStatus::InvalidInput;
        }

        U64 frame_bytes = 0U;
        if (!makeRgba8ByteCount(config_.width, config_.height, frame_bytes)) {
            return UiVideoTextureRingStatus::InvalidInput;
        }

        U32 capacity = config_.ring_capacity == 0U ? kDefaultRingCapacity : config_.ring_capacity;
        if (capacity < kMinRingCapacity) {
            capacity = kMinRingCapacity;
        }
        if (capacity > kMaxRingCapacity) {
            capacity = kMaxRingCapacity;
        }

        if (resource_runtime.initialize({.physical_device = config_.physical_device, .device = config_.device}).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.reserveImages(capacity).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.reserveBuffers(kBufferCapacity).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiVideoTextureRingStatus::DeviceError;
        }

        if (command_runtime.initialize({
                .device = config_.device,
                .queue_family_index = config_.queue_family_index,
                .command_pool_flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            }).code != Render2D::NativeStatusCode::Ok ||
            command_runtime.reserveCommandBuffers(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiVideoTextureRingStatus::DeviceError;
        }

        if (sync_runtime.initialize({.device = config_.device, .fence_create_flags = 0U}).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.reserveFrameSyncs(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiVideoTextureRingStatus::DeviceError;
        }

        if (submit_runtime.initialize({.queue = config_.queue, .wait_stage_flags = VK_PIPELINE_STAGE_TRANSFER_BIT}).code != Render2D::NativeStatusCode::Ok ||
            submit_runtime.reserveCommandBuffers(1U).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiVideoTextureRingStatus::DeviceError;
        }

        if (command_runtime.allocateCommandBufferRef(
                0U, Render2D::RangeU32{.first = 0U, .count = 0U}, Render2D::RangeU32{.first = 0U, .count = 0U}, 0U, command_ref).code != Render2D::NativeStatusCode::Ok ||
            sync_runtime.createFrameSync(0U, 0U, frame_sync).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiVideoTextureRingStatus::DeviceError;
        }

        // Pre-create the ring's reusable textures (UNDEFINED layout; primed on first use).
        for (U32 i = 0U; i < capacity; ++i) {
            Render2D::ImageRef<Provider, Dim> image{};
            if (resource_runtime.createImageRef(
                    config_.width, config_.height, static_cast<U32>(VK_FORMAT_R8G8B8A8_UNORM),
                    static_cast<U32>(VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
                    image).code != Render2D::NativeStatusCode::Ok) {
                shutdown();
                return UiVideoTextureRingStatus::DeviceError;
            }
            ring_slots[i] = {.ref = image, .primed = false};
        }

        // One persistent staging buffer, written + reused each frame.
        if (resource_runtime.createBufferRef(
                frame_bytes, static_cast<U32>(VK_BUFFER_USAGE_TRANSFER_SRC_BIT),
                Render2D::NativeMemoryDomain::Upload, staging).code != Render2D::NativeStatusCode::Ok) {
            shutdown();
            return UiVideoTextureRingStatus::DeviceError;
        }

        ring_capacity = capacity;
        next_slot = 0U;
        frame_width = config_.width;
        frame_height = config_.height;
        frame_byte_count = frame_bytes;
        initialized = true;
        return UiVideoTextureRingStatus::Ok;
    }

    void shutdown() noexcept
    {
        // The core runtimes' destructors free the images/buffers/command buffer/fence they
        // own; their shutdown is idempotent, so a partial initialize cleans up correctly.
        submit_runtime.shutdown();
        sync_runtime.shutdown();
        command_runtime.shutdown();
        resource_runtime.shutdown();
        for (RingSlot& slot : ring_slots) {
            slot = {};
        }
        staging = {};
        command_ref = {};
        frame_sync = {};
        ring_capacity = 0U;
        next_slot = 0U;
        frame_width = 0U;
        frame_height = 0U;
        frame_byte_count = 0U;
        initialized = false;
    }

    // Upload one tightly-packed RGBA8 frame (width*height*4 bytes) into the NEXT ring slot,
    // reusing that slot's VkImage in place (no create). On Ok, out_image_ref_ is the slot's
    // live, shader-sampled ImageRef (id + generation) -- the caller stamps it onto the
    // VideoMp4 (UiImageUploadRuntime::fillReadyVideo) and VideoBindSystem carries it onto
    // the Sprite. Successive calls return different slots' refs (see the header).
    UiVideoTextureRingStatus uploadFrame(
        std::span<const U8> rgba8_pixels_,
        Render2D::ImageRef<Provider, Dim>& out_image_ref_) noexcept
    {
        if (!initialized || static_cast<U64>(rgba8_pixels_.size()) < frame_byte_count) {
            return UiVideoTextureRingStatus::InvalidInput;
        }

        RingSlot& slot = ring_slots[next_slot];
        if (resource_runtime.writeBuffer(staging, rgba8_pixels_.data(), frame_byte_count, 0U).code != Render2D::NativeStatusCode::Ok) {
            return UiVideoTextureRingStatus::DeviceError;
        }

        const UiVideoTextureRingStatus status = recordReupload(slot);
        if (status != UiVideoTextureRingStatus::Ok) {
            return status;
        }

        slot.primed = true;
        next_slot = (next_slot + 1U) % ring_capacity;
        out_image_ref_ = slot.ref;
        return UiVideoTextureRingStatus::Ok;
    }

    // Test/verification helper: copy a ring texture's pixels back into a caller buffer
    // (>= width*height*4). Leaves the image in SHADER_READ so it stays samplable. Not a
    // hot path -- it exists to prove the ring upload landed (mirrors UiImageUploadRuntime).
    UiVideoTextureRingStatus readbackRgba8(
        const Render2D::ImageRef<Provider, Dim>& image_ref_,
        std::span<U8> out_pixels_) noexcept
    {
        if (!initialized || static_cast<U64>(out_pixels_.size()) < frame_byte_count) {
            return UiVideoTextureRingStatus::InvalidInput;
        }

        Render2D::BufferRef<Provider, Dim> readback{};
        if (resource_runtime.createBufferRef(
                frame_byte_count, static_cast<U32>(VK_BUFFER_USAGE_TRANSFER_DST_BIT),
                Render2D::NativeMemoryDomain::Readback, readback).code != Render2D::NativeStatusCode::Ok) {
            return UiVideoTextureRingStatus::DeviceError;
        }

        UiVideoTextureRingStatus status = recordReadback(image_ref_, readback);
        if (status == UiVideoTextureRingStatus::Ok &&
            resource_runtime.readBuffer(readback, out_pixels_.data(), frame_byte_count, 0U).code != Render2D::NativeStatusCode::Ok) {
            status = UiVideoTextureRingStatus::DeviceError;
        }

        (void)resource_runtime.releaseBufferRef(readback);
        return status;
    }

    [[nodiscard]] U32 capacity() const noexcept { return ring_capacity; }
    [[nodiscard]] bool isInitialized() const noexcept { return initialized; }

private:
    static constexpr U32 kMinRingCapacity = 2U;     // >=2 so consecutive frames differ
    static constexpr U32 kDefaultRingCapacity = 3U; // double-buffered present + 1
    static constexpr U32 kMaxRingCapacity = 8U;
    static constexpr U32 kBufferCapacity = 4U;      // persistent staging + transient readback
    static constexpr U64 kFenceTimeoutNs = 5'000'000'000ULL;

    struct RingSlot {
        Render2D::ImageRef<Provider, Dim> ref;
        bool primed; // false until the first upload (image still UNDEFINED)
    };

    // width*height*4, range-checked. False on zero dims or overflow.
    static bool makeRgba8ByteCount(U32 width_, U32 height_, U64& out_byte_count_) noexcept
    {
        if (width_ == 0U || height_ == 0U) {
            return false;
        }
        const U64 pixels = static_cast<U64>(width_) * static_cast<U64>(height_);
        const U64 bytes = pixels * 4U;
        if (bytes / 4U != pixels) { // overflow guard
            return false;
        }
        out_byte_count_ = bytes;
        return true;
    }

    Render2D::NativeStatusCode beginRecording(VkCommandBuffer& out_command_buffer_) noexcept
    {
        const Render2D::NativeResult begin_result =
            command_runtime.beginCommandBuffer(command_ref, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        if (begin_result.code != Render2D::NativeStatusCode::Ok) {
            return begin_result.code;
        }
        return command_runtime.resolveNativeCommandBuffer(command_ref, out_command_buffer_).code;
    }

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

    // (UNDEFINED|SHADER_READ) -> TRANSFER_DST -> copy staging -> SHADER_READ, one submit.
    // First use of a slot transitions from UNDEFINED (no prior access); every reuse from
    // SHADER_READ (the layout the previous upload left it in, tracked by the resource
    // runtime), so the source barrier waits on the fragment shader that sampled it.
    UiVideoTextureRingStatus recordReupload(const RingSlot& slot_) noexcept
    {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (beginRecording(cmd) != Render2D::NativeStatusCode::Ok) {
            return UiVideoTextureRingStatus::DeviceError;
        }

        const VkPipelineStageFlags src_stage = slot_.primed ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        const VkAccessFlags src_access = slot_.primed ? VK_ACCESS_SHADER_READ_BIT : 0U;

        if (resource_runtime.transitionImageLayout(
                cmd, slot_.ref, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                src_stage, VK_PIPELINE_STAGE_TRANSFER_BIT,
                src_access, VK_ACCESS_TRANSFER_WRITE_BIT).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.recordCopyBufferToImage(cmd, staging, slot_.ref).code != Render2D::NativeStatusCode::Ok ||
            resource_runtime.transitionImageLayout(
                cmd, slot_.ref, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT).code != Render2D::NativeStatusCode::Ok) {
            (void)command_runtime.endCommandBuffer(command_ref);
            return UiVideoTextureRingStatus::DeviceError;
        }

        return endAndFlush() == Render2D::NativeStatusCode::Ok
            ? UiVideoTextureRingStatus::Ok
            : UiVideoTextureRingStatus::DeviceError;
    }

    // SHADER_READ -> TRANSFER_SRC -> copy to buffer -> back to SHADER_READ, one submit.
    UiVideoTextureRingStatus recordReadback(
        const Render2D::ImageRef<Provider, Dim>& image_,
        const Render2D::BufferRef<Provider, Dim>& readback_) noexcept
    {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        if (beginRecording(cmd) != Render2D::NativeStatusCode::Ok) {
            return UiVideoTextureRingStatus::DeviceError;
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
            return UiVideoTextureRingStatus::DeviceError;
        }

        return endAndFlush() == Render2D::NativeStatusCode::Ok
            ? UiVideoTextureRingStatus::Ok
            : UiVideoTextureRingStatus::DeviceError;
    }

    Render2D::VulkanResourceRuntime<Provider, Dim> resource_runtime;
    Render2D::VulkanCommandRuntime<Provider, Dim> command_runtime;
    Render2D::VulkanSyncRuntime<Provider, Dim> sync_runtime;
    Render2D::VulkanSubmitRuntime<Provider, Dim> submit_runtime;
    Render2D::NativeCommandBufferRef<Provider, Dim> command_ref{};
    Render2D::FrameSync<Provider, Dim> frame_sync{};
    std::array<RingSlot, kMaxRingCapacity> ring_slots{};
    Render2D::BufferRef<Provider, Dim> staging{};
    U32 ring_capacity = 0U;
    U32 next_slot = 0U;
    U32 frame_width = 0U;
    U32 frame_height = 0U;
    U64 frame_byte_count = 0U;
    bool initialized = false;
};

} // namespace Render2D::UI
