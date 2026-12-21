#pragma once

// Render2D::UI -- VulkanVideoDecodeRuntime: the REAL H.264 decoder, on the GPU.
//
// The drop-in the whole video pipeline was built around (UI_DESIGN.md §10): where
// Mp4DecodeRuntime::synthesizeYuv420 stands a deterministic pattern in for the codec,
// THIS turns a compressed H.264 access unit into a decoded YUV frame using the
// hardware video-decode engine via Vulkan Video (VK_KHR_video_decode_h264) -- the
// modern, high-performance choice: the GPU does the entropy decode + reconstruction,
// the frame never leaves device memory, and it composes with the Vulkan stack the UI
// already pulls in for image upload. It is the AudioRuntime move finished: own the
// resource (a VkVideoSessionKHR + its DPB), defer nothing.
//
// ISOLATION (UI_DESIGN.md §9): this is Vulkan-only, so -- like UiImageUploadRuntime --
// it lives behind render2d_ui_vulkan_support and is NEVER reached from the umbrella
// UI.hpp. It consumes ONLY neutral POD from the lean parser (Native/H264Bitstream.hpp),
// translating H264Sps/H264Pps into the StdVideoH264* structures Vulkan Video wants; the
// parser stays device-free and unit-tested on its own.
//
// DEVICE OWNERSHIP: the core VulkanSmokeContext device has no video-decode queue and is
// a read-only submodule, so this runtime brings up its OWN instance + device with the
// video-decode queue family (+ a graphics/transfer family to copy the decoded image
// out). Its images/buffers carry the video profile in pNext and use video-specific
// usage flags the core VulkanResourceRuntime does not model, so -- and ONLY here, in
// this gated leaf -- it manages VkDeviceMemory directly; the core allocator cannot
// create video resources and must not be modified.
//
// TESTABILITY: initialize() returns NoDevice when no video-decode device is present, so
// the test skips cleanly (the project's pass-without-a-GPU contract). Where a decoder
// IS present, the render2d.ui.video_decode_hw test feeds it an encoder-free I_PCM
// keyframe (tests/H264TestStream.hpp) and asserts the decoded NV12 equals the written
// samples byte-for-byte -- real hardware decode, verified exactly, with no ffmpeg.

#include "Render2D/UI/Native/H264Bitstream.hpp"

#include <Render2D/Core/Types.hpp>

#include <vulkan/vulkan.h>
#include <vk_video/vulkan_video_codec_h264std.h>
#include <vk_video/vulkan_video_codec_h264std_decode.h>

#include <array>
#include <span>
#include <string_view>

namespace Render2D::UI {

enum class VideoHwStatus : U32 {
    Ok = 0U,
    NoDevice,      // no Vulkan instance / no video-decode-capable device (skip, don't fail)
    Unsupported,   // device present but the requested H.264 profile isn't decodable
    InvalidInput,  // bad arguments / not initialized / not configured
    DeviceError,   // a Vulkan call failed
};

// H.264 8-bit 4:2:0 decode capabilities of the chosen device (queried per profile).
struct VideoHwDecodeCaps {
    U32 min_width;
    U32 min_height;
    U32 max_width;
    U32 max_height;
    U32 max_dpb_slots;
    U32 max_active_refs;
    U32 picture_access_granularity_w;
    U32 picture_access_granularity_h;
    U64 bitstream_offset_alignment;
    U64 bitstream_size_alignment;
    bool coincide;                 // DPB image doubles as the decode output
    VkFormat picture_format;       // decode output format (typically NV12)
    VkExtensionProperties std_header_version;
};

class VulkanVideoDecodeRuntime {
public:
    VulkanVideoDecodeRuntime() = default;
    VulkanVideoDecodeRuntime(const VulkanVideoDecodeRuntime&) = delete;
    VulkanVideoDecodeRuntime& operator=(const VulkanVideoDecodeRuntime&) = delete;
    VulkanVideoDecodeRuntime(VulkanVideoDecodeRuntime&&) = delete;
    VulkanVideoDecodeRuntime& operator=(VulkanVideoDecodeRuntime&&) = delete;
    ~VulkanVideoDecodeRuntime() noexcept { shutdown(); }

    // Bring up a private instance + device with a video-decode queue and a
    // graphics/transfer queue, and load the KHR video entry points. Returns NoDevice
    // (not an error) when nothing suitable exists, so callers skip gracefully.
    VideoHwStatus initialize(bool enable_validation_ = false) noexcept;

    // Query H.264 8-bit 4:2:0 decode capabilities for a given profile_idc (66/77/100),
    // WITHOUT configuring -- so a caller can size its coded picture (and the matching
    // bitstream's SPS) to the device's min/max coded extent before configureH264.
    VideoHwStatus queryH264Caps(U8 profile_idc_, VideoHwDecodeCaps& out_) noexcept;

    // Query + configure for one H.264 sequence: create the video session, upload the
    // SPS/PPS as session parameters, and allocate the DPB / output / bitstream
    // resources for coded_w_ x coded_h_ (16-aligned; must fit the device caps).
    VideoHwStatus configureH264(
        const H264Sps& sps_, const H264Pps& pps_, U32 coded_w_, U32 coded_h_) noexcept;

    // Decode a single IDR access unit (one slice NAL, Annex-B framed: a 00 00 01 start
    // code then the NAL) into the output image. Intra, no references.
    VideoHwStatus decodeIdrFrame(
        const H264SliceHeader& slice_, std::span<const U8> slice_nal_annexb_) noexcept;

    // Copy the decoded output image's planes into out_ as tightly-packed NV12:
    // Y[w*h] then interleaved CbCr[(w/2)*(h/2)*2]. Requires w*h*3/2 bytes.
    VideoHwStatus readbackNv12(std::span<U8> out_) noexcept;

    void shutdown() noexcept;

    [[nodiscard]] bool isInitialized() const noexcept { return device_ != VK_NULL_HANDLE; }
    [[nodiscard]] bool isConfigured() const noexcept { return session_ != VK_NULL_HANDLE; }
    [[nodiscard]] const VideoHwDecodeCaps& caps() const noexcept { return caps_; }
    [[nodiscard]] U32 codedWidth() const noexcept { return coded_w_; }
    [[nodiscard]] U32 codedHeight() const noexcept { return coded_h_; }

private:
    static constexpr U32 kMaxDpb = 17U;

    // --- small helpers ---
    [[nodiscard]] bool findMemoryType(U32 type_bits_, VkMemoryPropertyFlags props_, U32& out_index_) const noexcept;
    void buildProfile() noexcept; // fills profile_/h264_profile_/profile_list_ from sps facts

    struct BackedImage {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };
    VideoHwStatus createVideoImage(
        VkImageUsageFlags usage_, bool concurrent_, VkFormat format_, BackedImage& out_) noexcept;
    void destroyImage(BackedImage& img_) noexcept;

    VideoHwStatus recordAndSubmitDecode(std::span<const U8> slice_nal_annexb_, const H264SliceHeader& slice_) noexcept;

    // --- owned Vulkan objects ---
    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    U32 video_family_ = 0U;
    U32 gfx_family_ = 0U;
    VkQueue video_queue_ = VK_NULL_HANDLE;
    VkQueue gfx_queue_ = VK_NULL_HANDLE;

    VkVideoSessionKHR session_ = VK_NULL_HANDLE;
    VkVideoSessionParametersKHR session_params_ = VK_NULL_HANDLE;
    std::array<VkDeviceMemory, 8> session_memory_{};
    U32 session_memory_count_ = 0U;

    BackedImage dpb_{};
    BackedImage output_{};   // distinct-mode output; in coincide mode aliases dpb_
    VkBuffer bitstream_ = VK_NULL_HANDLE;
    VkDeviceMemory bitstream_memory_ = VK_NULL_HANDLE;
    VkDeviceSize bitstream_capacity_ = 0U;

    VkCommandPool video_pool_ = VK_NULL_HANDLE;
    VkCommandPool gfx_pool_ = VK_NULL_HANDLE;
    VkCommandBuffer video_cmd_ = VK_NULL_HANDLE;
    VkCommandBuffer gfx_cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;

    // profile structs kept alive across create calls
    VkVideoDecodeH264ProfileInfoKHR h264_profile_{};
    VkVideoProfileInfoKHR profile_{};
    VkVideoProfileListInfoKHR profile_list_{};

    VideoHwDecodeCaps caps_{};
    H264Sps sps_{};
    H264Pps pps_{};
    U32 coded_w_ = 0U;
    U32 coded_h_ = 0U;
    bool first_decode_done_ = false;

    // loaded KHR video entry points
    PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR pfnGetVideoCaps_ = nullptr;
    PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR pfnGetVideoFormatProps_ = nullptr;
    PFN_vkCreateVideoSessionKHR pfnCreateSession_ = nullptr;
    PFN_vkDestroyVideoSessionKHR pfnDestroySession_ = nullptr;
    PFN_vkGetVideoSessionMemoryRequirementsKHR pfnGetSessionMemReq_ = nullptr;
    PFN_vkBindVideoSessionMemoryKHR pfnBindSessionMem_ = nullptr;
    PFN_vkCreateVideoSessionParametersKHR pfnCreateSessionParams_ = nullptr;
    PFN_vkDestroyVideoSessionParametersKHR pfnDestroySessionParams_ = nullptr;
    PFN_vkCmdBeginVideoCodingKHR pfnCmdBegin_ = nullptr;
    PFN_vkCmdEndVideoCodingKHR pfnCmdEnd_ = nullptr;
    PFN_vkCmdControlVideoCodingKHR pfnCmdControl_ = nullptr;
    PFN_vkCmdDecodeVideoKHR pfnCmdDecode_ = nullptr;
};

// ============================ implementation ==============================

inline VideoHwStatus VulkanVideoDecodeRuntime::initialize(bool enable_validation_) noexcept
{
    if (device_ != VK_NULL_HANDLE) {
        return VideoHwStatus::InvalidInput;
    }

    // --- instance ---
    U32 loader_version = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion(&loader_version) != VK_SUCCESS || loader_version < VK_API_VERSION_1_3) {
        return VideoHwStatus::NoDevice; // Vulkan Video needs the 1.3 baseline
    }
    const VkApplicationInfo app{
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pNext = nullptr,
        .pApplicationName = "Render2D UI Video", .applicationVersion = 0U,
        .pEngineName = "Render2D", .engineVersion = 0U, .apiVersion = VK_API_VERSION_1_3};

    const char* const validation_layer = "VK_LAYER_KHRONOS_validation";
    U32 layer_count = 0U;
    bool have_validation = false;
    if (enable_validation_ && vkEnumerateInstanceLayerProperties(&layer_count, nullptr) == VK_SUCCESS && layer_count != 0U) {
        std::array<VkLayerProperties, 64> layers{};
        const U32 want = layer_count < 64U ? layer_count : 64U;
        U32 got = want;
        if (vkEnumerateInstanceLayerProperties(&got, layers.data()) == VK_SUCCESS) {
            for (U32 i = 0U; i < got; ++i) {
                if (std::string_view(layers[i].layerName) == validation_layer) {
                    have_validation = true;
                }
            }
        }
    }
    const VkInstanceCreateInfo ici{
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pNext = nullptr, .flags = 0U,
        .pApplicationInfo = &app,
        .enabledLayerCount = have_validation ? 1U : 0U,
        .ppEnabledLayerNames = have_validation ? &validation_layer : nullptr,
        .enabledExtensionCount = 0U, .ppEnabledExtensionNames = nullptr};
    if (vkCreateInstance(&ici, nullptr, &instance_) != VK_SUCCESS) {
        return VideoHwStatus::NoDevice;
    }

    // --- pick a physical device with a video-decode queue + a graphics queue ---
    U32 dev_count = 0U;
    if (vkEnumeratePhysicalDevices(instance_, &dev_count, nullptr) != VK_SUCCESS || dev_count == 0U) {
        shutdown();
        return VideoHwStatus::NoDevice;
    }
    std::array<VkPhysicalDevice, 16> devices{};
    dev_count = dev_count < 16U ? dev_count : 16U;
    vkEnumeratePhysicalDevices(instance_, &dev_count, devices.data());

    bool found = false;
    for (U32 d = 0U; d < dev_count && !found; ++d) {
        U32 qf_count = 0U;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[d], &qf_count, nullptr);
        if (qf_count == 0U) {
            continue;
        }
        std::array<VkQueueFamilyProperties, 16> qfs{};
        qf_count = qf_count < 16U ? qf_count : 16U;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[d], &qf_count, qfs.data());
        U32 vf = qf_count;
        U32 gf = qf_count;
        for (U32 q = 0U; q < qf_count; ++q) {
            if ((qfs[q].queueFlags & VK_QUEUE_VIDEO_DECODE_BIT_KHR) != 0U && vf == qf_count) {
                vf = q;
            }
            if ((qfs[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0U && gf == qf_count) {
                gf = q;
            }
        }
        if (vf != qf_count && gf != qf_count) {
            phys_ = devices[d];
            video_family_ = vf;
            gfx_family_ = gf;
            found = true;
        }
    }
    if (!found) {
        shutdown();
        return VideoHwStatus::NoDevice;
    }

    // --- device with both queues + the video extensions ---
    const float priority = 1.0F;
    std::array<VkDeviceQueueCreateInfo, 2> qcis{};
    U32 qci_count = 0U;
    qcis[qci_count++] = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .pNext = nullptr,
                         .flags = 0U, .queueFamilyIndex = gfx_family_, .queueCount = 1U, .pQueuePriorities = &priority};
    if (video_family_ != gfx_family_) {
        qcis[qci_count++] = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .pNext = nullptr,
                             .flags = 0U, .queueFamilyIndex = video_family_, .queueCount = 1U, .pQueuePriorities = &priority};
    }
    const std::array<const char*, 3> dev_exts{
        VK_KHR_VIDEO_QUEUE_EXTENSION_NAME,
        VK_KHR_VIDEO_DECODE_QUEUE_EXTENSION_NAME,
        VK_KHR_VIDEO_DECODE_H264_EXTENSION_NAME};
    // Vulkan Video's decode barriers use vkCmdPipelineBarrier2, which needs the
    // synchronization2 feature explicitly enabled (core in 1.3, but opt-in).
    VkPhysicalDeviceSynchronization2Features sync2{};
    sync2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES;
    sync2.synchronization2 = VK_TRUE;
    const VkDeviceCreateInfo dci{
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &sync2, .flags = 0U,
        .queueCreateInfoCount = qci_count, .pQueueCreateInfos = qcis.data(),
        .enabledLayerCount = 0U, .ppEnabledLayerNames = nullptr,
        .enabledExtensionCount = static_cast<U32>(dev_exts.size()), .ppEnabledExtensionNames = dev_exts.data(),
        .pEnabledFeatures = nullptr};
    if (vkCreateDevice(phys_, &dci, nullptr, &device_) != VK_SUCCESS) {
        device_ = VK_NULL_HANDLE;
        shutdown();
        return VideoHwStatus::NoDevice;
    }
    vkGetDeviceQueue(device_, gfx_family_, 0U, &gfx_queue_);
    vkGetDeviceQueue(device_, video_family_, 0U, &video_queue_);

    // --- load KHR video entry points ---
    auto load = [&](const char* name_) { return vkGetDeviceProcAddr(device_, name_); };
    pfnCreateSession_ = reinterpret_cast<PFN_vkCreateVideoSessionKHR>(load("vkCreateVideoSessionKHR"));
    pfnDestroySession_ = reinterpret_cast<PFN_vkDestroyVideoSessionKHR>(load("vkDestroyVideoSessionKHR"));
    pfnGetSessionMemReq_ = reinterpret_cast<PFN_vkGetVideoSessionMemoryRequirementsKHR>(load("vkGetVideoSessionMemoryRequirementsKHR"));
    pfnBindSessionMem_ = reinterpret_cast<PFN_vkBindVideoSessionMemoryKHR>(load("vkBindVideoSessionMemoryKHR"));
    pfnCreateSessionParams_ = reinterpret_cast<PFN_vkCreateVideoSessionParametersKHR>(load("vkCreateVideoSessionParametersKHR"));
    pfnDestroySessionParams_ = reinterpret_cast<PFN_vkDestroyVideoSessionParametersKHR>(load("vkDestroyVideoSessionParametersKHR"));
    pfnCmdBegin_ = reinterpret_cast<PFN_vkCmdBeginVideoCodingKHR>(load("vkCmdBeginVideoCodingKHR"));
    pfnCmdEnd_ = reinterpret_cast<PFN_vkCmdEndVideoCodingKHR>(load("vkCmdEndVideoCodingKHR"));
    pfnCmdControl_ = reinterpret_cast<PFN_vkCmdControlVideoCodingKHR>(load("vkCmdControlVideoCodingKHR"));
    pfnCmdDecode_ = reinterpret_cast<PFN_vkCmdDecodeVideoKHR>(load("vkCmdDecodeVideoKHR"));
    pfnGetVideoCaps_ = reinterpret_cast<PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR>(vkGetInstanceProcAddr(instance_, "vkGetPhysicalDeviceVideoCapabilitiesKHR"));
    pfnGetVideoFormatProps_ = reinterpret_cast<PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR>(vkGetInstanceProcAddr(instance_, "vkGetPhysicalDeviceVideoFormatPropertiesKHR"));
    if (pfnCreateSession_ == nullptr || pfnCmdDecode_ == nullptr || pfnGetVideoCaps_ == nullptr ||
        pfnGetVideoFormatProps_ == nullptr || pfnBindSessionMem_ == nullptr) {
        shutdown();
        return VideoHwStatus::NoDevice;
    }

    // --- command pools / buffers / fence ---
    const VkCommandPoolCreateInfo vp{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .pNext = nullptr,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = video_family_};
    const VkCommandPoolCreateInfo gp{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .pNext = nullptr,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = gfx_family_};
    if (vkCreateCommandPool(device_, &vp, nullptr, &video_pool_) != VK_SUCCESS ||
        vkCreateCommandPool(device_, &gp, nullptr, &gfx_pool_) != VK_SUCCESS) {
        shutdown();
        return VideoHwStatus::DeviceError;
    }
    VkCommandBufferAllocateInfo cbai{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .pNext = nullptr,
        .commandPool = video_pool_, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1U};
    if (vkAllocateCommandBuffers(device_, &cbai, &video_cmd_) != VK_SUCCESS) {
        shutdown();
        return VideoHwStatus::DeviceError;
    }
    cbai.commandPool = gfx_pool_;
    if (vkAllocateCommandBuffers(device_, &cbai, &gfx_cmd_) != VK_SUCCESS) {
        shutdown();
        return VideoHwStatus::DeviceError;
    }
    const VkFenceCreateInfo fci{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .pNext = nullptr, .flags = 0U};
    if (vkCreateFence(device_, &fci, nullptr, &fence_) != VK_SUCCESS) {
        shutdown();
        return VideoHwStatus::DeviceError;
    }
    return VideoHwStatus::Ok;
}

inline VideoHwStatus VulkanVideoDecodeRuntime::queryH264Caps(U8 profile_idc_, VideoHwDecodeCaps& out_) noexcept
{
    if (phys_ == VK_NULL_HANDLE || pfnGetVideoCaps_ == nullptr) {
        return VideoHwStatus::NoDevice;
    }
    VkVideoDecodeH264ProfileInfoKHR hp{.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_PROFILE_INFO_KHR, .pNext = nullptr,
        .stdProfileIdc = static_cast<StdVideoH264ProfileIdc>(profile_idc_),
        .pictureLayout = VK_VIDEO_DECODE_H264_PICTURE_LAYOUT_PROGRESSIVE_KHR};
    VkVideoProfileInfoKHR prof{.sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, .pNext = &hp,
        .videoCodecOperation = VK_VIDEO_CODEC_OPERATION_DECODE_H264_BIT_KHR,
        .chromaSubsampling = VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR,
        .lumaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR,
        .chromaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR};
    VkVideoDecodeH264CapabilitiesKHR h264_caps{};
    h264_caps.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_CAPABILITIES_KHR;
    VkVideoDecodeCapabilitiesKHR decode_caps{};
    decode_caps.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR;
    decode_caps.pNext = &h264_caps;
    VkVideoCapabilitiesKHR vcaps{};
    vcaps.sType = VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR;
    vcaps.pNext = &decode_caps;
    if (pfnGetVideoCaps_(phys_, &prof, &vcaps) != VK_SUCCESS) {
        return VideoHwStatus::Unsupported;
    }
    out_ = {};
    out_.min_width = vcaps.minCodedExtent.width;
    out_.min_height = vcaps.minCodedExtent.height;
    out_.max_width = vcaps.maxCodedExtent.width;
    out_.max_height = vcaps.maxCodedExtent.height;
    out_.max_dpb_slots = vcaps.maxDpbSlots;
    out_.max_active_refs = vcaps.maxActiveReferencePictures;
    out_.bitstream_offset_alignment = vcaps.minBitstreamBufferOffsetAlignment;
    out_.bitstream_size_alignment = vcaps.minBitstreamBufferSizeAlignment;
    out_.coincide = (decode_caps.flags & VK_VIDEO_DECODE_CAPABILITY_DPB_AND_OUTPUT_COINCIDE_BIT_KHR) != 0U;
    out_.std_header_version = vcaps.stdHeaderVersion;
    return VideoHwStatus::Ok;
}

inline bool VulkanVideoDecodeRuntime::findMemoryType(U32 type_bits_, VkMemoryPropertyFlags props_, U32& out_index_) const noexcept
{
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(phys_, &mp);
    for (U32 i = 0U; i < mp.memoryTypeCount; ++i) {
        if ((type_bits_ & (1U << i)) != 0U && (mp.memoryTypes[i].propertyFlags & props_) == props_) {
            out_index_ = i;
            return true;
        }
    }
    return false;
}

inline void VulkanVideoDecodeRuntime::buildProfile() noexcept
{
    h264_profile_ = {.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_PROFILE_INFO_KHR, .pNext = nullptr,
        .stdProfileIdc = static_cast<StdVideoH264ProfileIdc>(sps_.profile_idc),
        .pictureLayout = VK_VIDEO_DECODE_H264_PICTURE_LAYOUT_PROGRESSIVE_KHR};
    profile_ = {.sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, .pNext = &h264_profile_,
        .videoCodecOperation = VK_VIDEO_CODEC_OPERATION_DECODE_H264_BIT_KHR,
        .chromaSubsampling = VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR,
        .lumaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR,
        .chromaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR};
    profile_list_ = {.sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR, .pNext = nullptr,
        .profileCount = 1U, .pProfiles = &profile_};
}

inline VideoHwStatus VulkanVideoDecodeRuntime::createVideoImage(
    VkImageUsageFlags usage_, bool concurrent_, VkFormat format_, BackedImage& out_) noexcept
{
    const std::array<U32, 2> families{gfx_family_, video_family_};
    VkImageCreateInfo ici{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &profile_list_, .flags = 0U,
        .imageType = VK_IMAGE_TYPE_2D, .format = format_,
        .extent = {coded_w_, coded_h_, 1U}, .mipLevels = 1U, .arrayLayers = 1U,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage_,
        .sharingMode = concurrent_ && video_family_ != gfx_family_ ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = concurrent_ && video_family_ != gfx_family_ ? 2U : 0U,
        .pQueueFamilyIndices = concurrent_ && video_family_ != gfx_family_ ? families.data() : nullptr,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (vkCreateImage(device_, &ici, nullptr, &out_.image) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, out_.image, &req);
    U32 mt = 0U;
    if (!findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, mt)) {
        return VideoHwStatus::DeviceError;
    }
    const VkMemoryAllocateInfo mai{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = nullptr,
        .allocationSize = req.size, .memoryTypeIndex = mt};
    if (vkAllocateMemory(device_, &mai, nullptr, &out_.memory) != VK_SUCCESS ||
        vkBindImageMemory(device_, out_.image, out_.memory, 0U) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    const VkImageViewCreateInfo vci{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .pNext = nullptr, .flags = 0U,
        .image = out_.image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format_,
        .components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U}};
    if (vkCreateImageView(device_, &vci, nullptr, &out_.view) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    return VideoHwStatus::Ok;
}

inline void VulkanVideoDecodeRuntime::destroyImage(BackedImage& img_) noexcept
{
    if (img_.view != VK_NULL_HANDLE) { vkDestroyImageView(device_, img_.view, nullptr); }
    if (img_.image != VK_NULL_HANDLE) { vkDestroyImage(device_, img_.image, nullptr); }
    if (img_.memory != VK_NULL_HANDLE) { vkFreeMemory(device_, img_.memory, nullptr); }
    img_ = {};
}

inline VideoHwStatus VulkanVideoDecodeRuntime::configureH264(
    const H264Sps& sps_in_, const H264Pps& pps_in_, U32 coded_w_in_, U32 coded_h_in_) noexcept
{
    if (device_ == VK_NULL_HANDLE) {
        return VideoHwStatus::InvalidInput;
    }
    if (session_ != VK_NULL_HANDLE) {
        return VideoHwStatus::InvalidInput; // one sequence per runtime instance (for now)
    }
    if (sps_in_.valid == 0U || pps_in_.valid == 0U || coded_w_in_ == 0U || coded_h_in_ == 0U) {
        return VideoHwStatus::InvalidInput;
    }
    sps_ = sps_in_;
    pps_ = pps_in_;
    coded_w_ = coded_w_in_;
    coded_h_ = coded_h_in_;
    buildProfile();

    // --- capabilities for this profile ---
    VkVideoDecodeH264CapabilitiesKHR h264_caps{};
    h264_caps.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_CAPABILITIES_KHR;
    VkVideoDecodeCapabilitiesKHR decode_caps{};
    decode_caps.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR;
    decode_caps.pNext = &h264_caps;
    VkVideoCapabilitiesKHR vcaps{};
    vcaps.sType = VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR;
    vcaps.pNext = &decode_caps;
    if (pfnGetVideoCaps_(phys_, &profile_, &vcaps) != VK_SUCCESS) {
        return VideoHwStatus::Unsupported;
    }
    caps_.min_width = vcaps.minCodedExtent.width;
    caps_.min_height = vcaps.minCodedExtent.height;
    caps_.max_width = vcaps.maxCodedExtent.width;
    caps_.max_height = vcaps.maxCodedExtent.height;
    caps_.max_dpb_slots = vcaps.maxDpbSlots;
    caps_.max_active_refs = vcaps.maxActiveReferencePictures;
    caps_.picture_access_granularity_w = vcaps.pictureAccessGranularity.width;
    caps_.picture_access_granularity_h = vcaps.pictureAccessGranularity.height;
    caps_.bitstream_offset_alignment = vcaps.minBitstreamBufferOffsetAlignment;
    caps_.bitstream_size_alignment = vcaps.minBitstreamBufferSizeAlignment;
    // Prefer DISTINCT output (a separate output image) when the device offers it --
    // it is the more widely-reliable hardware path; fall back to COINCIDE otherwise.
    const bool has_distinct = (decode_caps.flags & VK_VIDEO_DECODE_CAPABILITY_DPB_AND_OUTPUT_DISTINCT_BIT_KHR) != 0U;
    const bool has_coincide = (decode_caps.flags & VK_VIDEO_DECODE_CAPABILITY_DPB_AND_OUTPUT_COINCIDE_BIT_KHR) != 0U;
    caps_.coincide = has_coincide && !has_distinct;
    caps_.std_header_version = vcaps.stdHeaderVersion;
    if (coded_w_ < caps_.min_width || coded_h_ < caps_.min_height ||
        coded_w_ > caps_.max_width || coded_h_ > caps_.max_height || caps_.max_dpb_slots == 0U) {
        return VideoHwStatus::Unsupported;
    }

    // --- output/DPB format ---
    VkPhysicalDeviceVideoFormatInfoKHR fmt_info{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_FORMAT_INFO_KHR,
        .pNext = &profile_list_, .imageUsage = VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    U32 fmt_count = 0U;
    if (pfnGetVideoFormatProps_(phys_, &fmt_info, &fmt_count, nullptr) != VK_SUCCESS || fmt_count == 0U) {
        // fall back to querying DST-only (DISTINCT devices report DPB separately)
        fmt_info.imageUsage = VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (pfnGetVideoFormatProps_(phys_, &fmt_info, &fmt_count, nullptr) != VK_SUCCESS || fmt_count == 0U) {
            return VideoHwStatus::Unsupported;
        }
    }
    std::array<VkVideoFormatPropertiesKHR, 8> fmts{};
    for (auto& f : fmts) { f.sType = VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR; }
    fmt_count = fmt_count < 8U ? fmt_count : 8U;
    if (pfnGetVideoFormatProps_(phys_, &fmt_info, &fmt_count, fmts.data()) != VK_SUCCESS || fmt_count == 0U) {
        return VideoHwStatus::Unsupported;
    }
    caps_.picture_format = fmts[0].format; // typically VK_FORMAT_G8_B8R8_2PLANE_420_UNORM (NV12)

    // --- video session ---
    const U32 dpb_slots = caps_.max_dpb_slots < kMaxDpb ? caps_.max_dpb_slots : kMaxDpb;
    VkVideoSessionCreateInfoKHR sci{.sType = VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR, .pNext = nullptr,
        .queueFamilyIndex = video_family_, .flags = 0U, .pVideoProfile = &profile_,
        .pictureFormat = caps_.picture_format, .maxCodedExtent = {coded_w_, coded_h_},
        .referencePictureFormat = caps_.picture_format,
        .maxDpbSlots = dpb_slots,
        .maxActiveReferencePictures = caps_.max_active_refs < 1U ? 1U : (caps_.max_active_refs < 16U ? caps_.max_active_refs : 16U),
        .pStdHeaderVersion = &caps_.std_header_version};
    if (pfnCreateSession_(device_, &sci, nullptr, &session_) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }

    // --- bind session memory (some drivers report 0 -- they manage it internally) ---
    U32 mem_req_count = 0U;
    if (pfnGetSessionMemReq_(device_, session_, &mem_req_count, nullptr) != VK_SUCCESS || mem_req_count > 8U) {
        return VideoHwStatus::DeviceError;
    }
    if (mem_req_count != 0U) {
        std::array<VkVideoSessionMemoryRequirementsKHR, 8> mreqs{};
        for (auto& m : mreqs) { m.sType = VK_STRUCTURE_TYPE_VIDEO_SESSION_MEMORY_REQUIREMENTS_KHR; }
        if (pfnGetSessionMemReq_(device_, session_, &mem_req_count, mreqs.data()) != VK_SUCCESS) {
            return VideoHwStatus::DeviceError;
        }
        std::array<VkBindVideoSessionMemoryInfoKHR, 8> binds{};
        for (U32 i = 0U; i < mem_req_count; ++i) {
            U32 mt = 0U;
            if (!findMemoryType(mreqs[i].memoryRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, mt)) {
                return VideoHwStatus::DeviceError;
            }
            const VkMemoryAllocateInfo mai{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = nullptr,
                .allocationSize = mreqs[i].memoryRequirements.size, .memoryTypeIndex = mt};
            if (vkAllocateMemory(device_, &mai, nullptr, &session_memory_[i]) != VK_SUCCESS) {
                return VideoHwStatus::DeviceError;
            }
            ++session_memory_count_;
            binds[i] = {.sType = VK_STRUCTURE_TYPE_BIND_VIDEO_SESSION_MEMORY_INFO_KHR, .pNext = nullptr,
                .memoryBindIndex = mreqs[i].memoryBindIndex, .memory = session_memory_[i],
                .memoryOffset = 0U, .memorySize = mreqs[i].memoryRequirements.size};
        }
        if (pfnBindSessionMem_(device_, session_, mem_req_count, binds.data()) != VK_SUCCESS) {
            return VideoHwStatus::DeviceError;
        }
    }

    // --- session parameters: translate SPS/PPS to Std structs ---
    StdVideoH264SequenceParameterSet std_sps{};
    std_sps.profile_idc = static_cast<StdVideoH264ProfileIdc>(sps_.profile_idc);
    std_sps.level_idc = STD_VIDEO_H264_LEVEL_IDC_4_2; // >= our test level; not validated against pixels
    std_sps.chroma_format_idc = STD_VIDEO_H264_CHROMA_FORMAT_IDC_420;
    std_sps.seq_parameter_set_id = sps_.seq_parameter_set_id;
    std_sps.bit_depth_luma_minus8 = sps_.bit_depth_luma_minus8;
    std_sps.bit_depth_chroma_minus8 = sps_.bit_depth_chroma_minus8;
    std_sps.log2_max_frame_num_minus4 = sps_.log2_max_frame_num_minus4;
    std_sps.pic_order_cnt_type = static_cast<StdVideoH264PocType>(sps_.pic_order_cnt_type);
    std_sps.log2_max_pic_order_cnt_lsb_minus4 = sps_.log2_max_pic_order_cnt_lsb_minus4;
    std_sps.max_num_ref_frames = sps_.max_num_ref_frames;
    std_sps.pic_width_in_mbs_minus1 = sps_.pic_width_in_mbs_minus1;
    std_sps.pic_height_in_map_units_minus1 = sps_.pic_height_in_map_units_minus1;
    std_sps.frame_crop_left_offset = sps_.frame_crop_left_offset;
    std_sps.frame_crop_right_offset = sps_.frame_crop_right_offset;
    std_sps.frame_crop_top_offset = sps_.frame_crop_top_offset;
    std_sps.frame_crop_bottom_offset = sps_.frame_crop_bottom_offset;
    std_sps.flags.frame_mbs_only_flag = sps_.frame_mbs_only_flag;
    std_sps.flags.direct_8x8_inference_flag = sps_.direct_8x8_inference_flag;
    std_sps.flags.frame_cropping_flag = sps_.frame_cropping_flag;
    std_sps.pOffsetForRefFrame = nullptr;
    std_sps.pScalingLists = nullptr;
    std_sps.pSequenceParameterSetVui = nullptr;

    StdVideoH264PictureParameterSet std_pps{};
    std_pps.seq_parameter_set_id = pps_.seq_parameter_set_id;
    std_pps.pic_parameter_set_id = pps_.pic_parameter_set_id;
    std_pps.num_ref_idx_l0_default_active_minus1 = pps_.num_ref_idx_l0_default_active_minus1;
    std_pps.num_ref_idx_l1_default_active_minus1 = pps_.num_ref_idx_l1_default_active_minus1;
    std_pps.weighted_bipred_idc = static_cast<StdVideoH264WeightedBipredIdc>(pps_.weighted_bipred_idc);
    std_pps.pic_init_qp_minus26 = static_cast<int8_t>(pps_.pic_init_qp_minus26);
    std_pps.pic_init_qs_minus26 = static_cast<int8_t>(pps_.pic_init_qs_minus26);
    std_pps.chroma_qp_index_offset = static_cast<int8_t>(pps_.chroma_qp_index_offset);
    std_pps.second_chroma_qp_index_offset = static_cast<int8_t>(pps_.second_chroma_qp_index_offset);
    std_pps.flags.entropy_coding_mode_flag = pps_.entropy_coding_mode_flag;
    std_pps.flags.deblocking_filter_control_present_flag = pps_.deblocking_filter_control_present_flag;
    std_pps.flags.constrained_intra_pred_flag = pps_.constrained_intra_pred_flag;
    std_pps.flags.redundant_pic_cnt_present_flag = pps_.redundant_pic_cnt_present_flag;
    std_pps.flags.weighted_pred_flag = pps_.weighted_pred_flag;
    std_pps.flags.bottom_field_pic_order_in_frame_present_flag = pps_.bottom_field_pic_order_in_frame_present_flag;
    std_pps.flags.transform_8x8_mode_flag = pps_.transform_8x8_mode_flag;
    std_pps.pScalingLists = nullptr;

    VkVideoDecodeH264SessionParametersAddInfoKHR add{.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_SESSION_PARAMETERS_ADD_INFO_KHR,
        .pNext = nullptr, .stdSPSCount = 1U, .pStdSPSs = &std_sps, .stdPPSCount = 1U, .pStdPPSs = &std_pps};
    VkVideoDecodeH264SessionParametersCreateInfoKHR h264_params{.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_SESSION_PARAMETERS_CREATE_INFO_KHR,
        .pNext = nullptr, .maxStdSPSCount = 1U, .maxStdPPSCount = 1U, .pParametersAddInfo = &add};
    const VkVideoSessionParametersCreateInfoKHR spci{.sType = VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR,
        .pNext = &h264_params, .flags = 0U, .videoSessionParametersTemplate = VK_NULL_HANDLE, .videoSession = session_};
    if (pfnCreateSessionParams_(device_, &spci, nullptr, &session_params_) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }

    // --- DPB + output images ---
    const VkImageUsageFlags dpb_usage = VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR |
        (caps_.coincide ? (VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) : 0U);
    if (createVideoImage(dpb_usage, caps_.coincide, caps_.picture_format, dpb_) != VideoHwStatus::Ok) {
        return VideoHwStatus::DeviceError;
    }
    if (!caps_.coincide) {
        const VkImageUsageFlags out_usage = VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (createVideoImage(out_usage, true, caps_.picture_format, output_) != VideoHwStatus::Ok) {
            return VideoHwStatus::DeviceError;
        }
    }

    // --- bitstream buffer (host-visible) ---
    const VkDeviceSize align = caps_.bitstream_size_alignment == 0U ? 1U : caps_.bitstream_size_alignment;
    bitstream_capacity_ = ((static_cast<VkDeviceSize>(1U << 20) + align - 1U) / align) * align; // 1 MiB, aligned
    VkBufferCreateInfo bci{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &profile_list_, .flags = 0U,
        .size = bitstream_capacity_, .usage = VK_BUFFER_USAGE_VIDEO_DECODE_SRC_BIT_KHR,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .queueFamilyIndexCount = 0U, .pQueueFamilyIndices = nullptr};
    if (vkCreateBuffer(device_, &bci, nullptr, &bitstream_) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    VkMemoryRequirements breq{};
    vkGetBufferMemoryRequirements(device_, bitstream_, &breq);
    U32 bmt = 0U;
    if (!findMemoryType(breq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, bmt)) {
        return VideoHwStatus::DeviceError;
    }
    const VkMemoryAllocateInfo bmai{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = nullptr,
        .allocationSize = breq.size, .memoryTypeIndex = bmt};
    if (vkAllocateMemory(device_, &bmai, nullptr, &bitstream_memory_) != VK_SUCCESS ||
        vkBindBufferMemory(device_, bitstream_, bitstream_memory_, 0U) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    return VideoHwStatus::Ok;
}

inline VideoHwStatus VulkanVideoDecodeRuntime::decodeIdrFrame(
    const H264SliceHeader& slice_, std::span<const U8> slice_nal_annexb_) noexcept
{
    if (session_ == VK_NULL_HANDLE) {
        return VideoHwStatus::InvalidInput;
    }
    if (slice_nal_annexb_.empty() || slice_nal_annexb_.size() > bitstream_capacity_) {
        return VideoHwStatus::InvalidInput;
    }
    // upload the bitstream (padded to size alignment; padding bytes are zero)
    void* mapped = nullptr;
    if (vkMapMemory(device_, bitstream_memory_, 0U, bitstream_capacity_, 0U, &mapped) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    auto* dst = static_cast<U8*>(mapped);
    for (Usize i = 0U; i < static_cast<Usize>(bitstream_capacity_); ++i) { dst[i] = 0U; } // clear stale/garbage tail
    for (Usize i = 0U; i < slice_nal_annexb_.size(); ++i) { dst[i] = slice_nal_annexb_[i]; }
    vkUnmapMemory(device_, bitstream_memory_);

    return recordAndSubmitDecode(slice_nal_annexb_, slice_);
}

inline VideoHwStatus VulkanVideoDecodeRuntime::recordAndSubmitDecode(
    std::span<const U8> slice_nal_annexb_, const H264SliceHeader& slice_) noexcept
{
    const VkImage decode_target = caps_.coincide ? dpb_.image : output_.image;
    const VkImageView decode_target_view = caps_.coincide ? dpb_.view : output_.view;

    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, .pInheritanceInfo = nullptr};
    if (vkBeginCommandBuffer(video_cmd_, &begin) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }

    // Transition DPB (and distinct output) to their decode layouts.
    std::array<VkImageMemoryBarrier2, 2> pre{};
    U32 pre_count = 0U;
    pre[pre_count++] = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .pNext = nullptr,
        .srcStageMask = VK_PIPELINE_STAGE_2_NONE, .srcAccessMask = 0U,
        .dstStageMask = VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, .dstAccessMask = VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = dpb_.image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U}};
    if (!caps_.coincide) {
        pre[pre_count++] = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .pNext = nullptr,
            .srcStageMask = VK_PIPELINE_STAGE_2_NONE, .srcAccessMask = 0U,
            .dstStageMask = VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, .dstAccessMask = VK_ACCESS_2_VIDEO_DECODE_WRITE_BIT_KHR,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = output_.image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U}};
    }
    const VkDependencyInfo pre_dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .pNext = nullptr, .dependencyFlags = 0U,
        .memoryBarrierCount = 0U, .pMemoryBarriers = nullptr, .bufferMemoryBarrierCount = 0U, .pBufferMemoryBarriers = nullptr,
        .imageMemoryBarrierCount = pre_count, .pImageMemoryBarriers = pre.data()};
    vkCmdPipelineBarrier2(video_cmd_, &pre_dep);

    // DPB slot 0 picture resource.
    const VkVideoPictureResourceInfoKHR dpb_res{.sType = VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, .pNext = nullptr,
        .codedOffset = {0, 0}, .codedExtent = {coded_w_, coded_h_}, .baseArrayLayer = 0U, .imageViewBinding = dpb_.view};
    StdVideoDecodeH264ReferenceInfo std_ref{};
    std_ref.FrameNum = static_cast<uint16_t>(slice_.frame_num);
    std_ref.PicOrderCnt[0] = 0;
    std_ref.PicOrderCnt[1] = 0;
    const VkVideoDecodeH264DpbSlotInfoKHR dpb_slot_info{.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_DPB_SLOT_INFO_KHR,
        .pNext = nullptr, .pStdReferenceInfo = &std_ref};
    const VkVideoReferenceSlotInfoKHR begin_slot{.sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR,
        .pNext = &dpb_slot_info, .slotIndex = -1, .pPictureResource = &dpb_res};

    const VkVideoBeginCodingInfoKHR begin_coding{.sType = VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, .pNext = nullptr,
        .flags = 0U, .videoSession = session_, .videoSessionParameters = session_params_,
        .referenceSlotCount = 1U, .pReferenceSlots = &begin_slot};
    // On first use the session must be RESET. Do it in its OWN begin/end coding scope
    // before the decode scope -- drivers can reject a reset that shares the decode's.
    if (!first_decode_done_) {
        pfnCmdBegin_(video_cmd_, &begin_coding);
        const VkVideoCodingControlInfoKHR control{.sType = VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, .pNext = nullptr,
            .flags = VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR};
        pfnCmdControl_(video_cmd_, &control);
        const VkVideoEndCodingInfoKHR end_reset{.sType = VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR, .pNext = nullptr, .flags = 0U};
        pfnCmdEnd_(video_cmd_, &end_reset);
    }

    pfnCmdBegin_(video_cmd_, &begin_coding);

    // Picture info for the IDR.
    StdVideoDecodeH264PictureInfo std_pic{};
    std_pic.seq_parameter_set_id = sps_.seq_parameter_set_id;
    std_pic.pic_parameter_set_id = pps_.pic_parameter_set_id;
    std_pic.frame_num = static_cast<uint16_t>(slice_.frame_num);
    std_pic.idr_pic_id = slice_.idr_pic_id;
    std_pic.PicOrderCnt[0] = 0;
    std_pic.PicOrderCnt[1] = 0;
    std_pic.flags.field_pic_flag = 0U;
    std_pic.flags.is_intra = 1U;
    std_pic.flags.IdrPicFlag = 1U;
    std_pic.flags.bottom_field_flag = 0U;
    std_pic.flags.is_reference = 1U;
    std_pic.flags.complementary_field_pair = 0U;

    const U32 slice_offset = 0U;
    VkVideoDecodeH264PictureInfoKHR h264_pic{.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_PICTURE_INFO_KHR, .pNext = nullptr,
        .pStdPictureInfo = &std_pic, .sliceCount = 1U, .pSliceOffsets = &slice_offset};

    const VkVideoReferenceSlotInfoKHR setup_slot{.sType = VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR,
        .pNext = &dpb_slot_info, .slotIndex = 0, .pPictureResource = &dpb_res};

    const VkDeviceSize align = caps_.bitstream_size_alignment == 0U ? 1U : caps_.bitstream_size_alignment;
    const VkDeviceSize range = ((static_cast<VkDeviceSize>(slice_nal_annexb_.size()) + align - 1U) / align) * align;
    const VkVideoDecodeInfoKHR decode_info{.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, .pNext = &h264_pic, .flags = 0U,
        .srcBuffer = bitstream_, .srcBufferOffset = 0U, .srcBufferRange = range,
        .dstPictureResource = {.sType = VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, .pNext = nullptr,
            .codedOffset = {0, 0}, .codedExtent = {coded_w_, coded_h_}, .baseArrayLayer = 0U, .imageViewBinding = decode_target_view},
        .pSetupReferenceSlot = &setup_slot, .referenceSlotCount = 0U, .pReferenceSlots = nullptr};
    pfnCmdDecode_(video_cmd_, &decode_info);

    const VkVideoEndCodingInfoKHR end_coding{.sType = VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR, .pNext = nullptr, .flags = 0U};
    pfnCmdEnd_(video_cmd_, &end_coding);

    if (vkEndCommandBuffer(video_cmd_) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    const VkSubmitInfo submit{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = nullptr,
        .waitSemaphoreCount = 0U, .pWaitSemaphores = nullptr, .pWaitDstStageMask = nullptr,
        .commandBufferCount = 1U, .pCommandBuffers = &video_cmd_, .signalSemaphoreCount = 0U, .pSignalSemaphores = nullptr};
    if (vkQueueSubmit(video_queue_, 1U, &submit, fence_) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    if (vkWaitForFences(device_, 1U, &fence_, VK_TRUE, 5'000'000'000ULL) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    vkResetFences(device_, 1U, &fence_);
    first_decode_done_ = true;
    (void)decode_target;
    return VideoHwStatus::Ok;
}

inline VideoHwStatus VulkanVideoDecodeRuntime::readbackNv12(std::span<U8> out_) noexcept
{
    if (session_ == VK_NULL_HANDLE || !first_decode_done_) {
        return VideoHwStatus::InvalidInput;
    }
    const VkDeviceSize y_bytes = static_cast<VkDeviceSize>(coded_w_) * coded_h_;
    const VkDeviceSize uv_bytes = static_cast<VkDeviceSize>(coded_w_ / 2U) * (coded_h_ / 2U) * 2U;
    const VkDeviceSize total = y_bytes + uv_bytes;
    if (out_.size() < total) {
        return VideoHwStatus::InvalidInput;
    }
    const VkImage src = caps_.coincide ? dpb_.image : output_.image;

    // readback buffer (host-visible)
    VkBuffer rb = VK_NULL_HANDLE;
    VkDeviceMemory rbmem = VK_NULL_HANDLE;
    const VkBufferCreateInfo bci{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = nullptr, .flags = 0U,
        .size = total, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT, .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0U, .pQueueFamilyIndices = nullptr};
    if (vkCreateBuffer(device_, &bci, nullptr, &rb) != VK_SUCCESS) {
        return VideoHwStatus::DeviceError;
    }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, rb, &req);
    U32 mt = 0U;
    VideoHwStatus st = VideoHwStatus::DeviceError;
    if (findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, mt)) {
        const VkMemoryAllocateInfo mai{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = nullptr,
            .allocationSize = req.size, .memoryTypeIndex = mt};
        if (vkAllocateMemory(device_, &mai, nullptr, &rbmem) == VK_SUCCESS &&
            vkBindBufferMemory(device_, rb, rbmem, 0U) == VK_SUCCESS) {
            st = VideoHwStatus::Ok;
        }
    }
    if (st != VideoHwStatus::Ok) {
        if (rbmem != VK_NULL_HANDLE) { vkFreeMemory(device_, rbmem, nullptr); }
        vkDestroyBuffer(device_, rb, nullptr);
        return st;
    }

    const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .pNext = nullptr,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, .pInheritanceInfo = nullptr};
    vkBeginCommandBuffer(gfx_cmd_, &begin);

    const VkImageLayout decoded_layout = caps_.coincide ? VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR : VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR;
    const VkImageMemoryBarrier2 to_src{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .pNext = nullptr,
        .srcStageMask = VK_PIPELINE_STAGE_2_NONE, .srcAccessMask = 0U,
        .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
        .oldLayout = decoded_layout, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = src, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U}};
    const VkDependencyInfo dep{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .pNext = nullptr, .dependencyFlags = 0U,
        .memoryBarrierCount = 0U, .pMemoryBarriers = nullptr, .bufferMemoryBarrierCount = 0U, .pBufferMemoryBarriers = nullptr,
        .imageMemoryBarrierCount = 1U, .pImageMemoryBarriers = &to_src};
    vkCmdPipelineBarrier2(gfx_cmd_, &dep);

    const std::array<VkBufferImageCopy, 2> regions{{
        {.bufferOffset = 0U, .bufferRowLength = 0U, .bufferImageHeight = 0U,
         .imageSubresource = {VK_IMAGE_ASPECT_PLANE_0_BIT, 0U, 0U, 1U}, .imageOffset = {0, 0, 0}, .imageExtent = {coded_w_, coded_h_, 1U}},
        {.bufferOffset = y_bytes, .bufferRowLength = 0U, .bufferImageHeight = 0U,
         .imageSubresource = {VK_IMAGE_ASPECT_PLANE_1_BIT, 0U, 0U, 1U}, .imageOffset = {0, 0, 0}, .imageExtent = {coded_w_ / 2U, coded_h_ / 2U, 1U}}}};
    vkCmdCopyImageToBuffer(gfx_cmd_, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb, static_cast<U32>(regions.size()), regions.data());

    vkEndCommandBuffer(gfx_cmd_);
    const VkSubmitInfo submit{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = nullptr,
        .waitSemaphoreCount = 0U, .pWaitSemaphores = nullptr, .pWaitDstStageMask = nullptr,
        .commandBufferCount = 1U, .pCommandBuffers = &gfx_cmd_, .signalSemaphoreCount = 0U, .pSignalSemaphores = nullptr};
    st = VideoHwStatus::DeviceError;
    if (vkQueueSubmit(gfx_queue_, 1U, &submit, fence_) == VK_SUCCESS &&
        vkWaitForFences(device_, 1U, &fence_, VK_TRUE, 5'000'000'000ULL) == VK_SUCCESS) {
        vkResetFences(device_, 1U, &fence_);
        void* mapped = nullptr;
        if (vkMapMemory(device_, rbmem, 0U, total, 0U, &mapped) == VK_SUCCESS) {
            const auto* p = static_cast<const U8*>(mapped);
            for (VkDeviceSize i = 0U; i < total; ++i) { out_[i] = p[i]; }
            vkUnmapMemory(device_, rbmem);
            st = VideoHwStatus::Ok;
        }
    }
    vkFreeMemory(device_, rbmem, nullptr);
    vkDestroyBuffer(device_, rb, nullptr);
    return st;
}

inline void VulkanVideoDecodeRuntime::shutdown() noexcept
{
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        if (bitstream_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, bitstream_, nullptr); bitstream_ = VK_NULL_HANDLE; }
        if (bitstream_memory_ != VK_NULL_HANDLE) { vkFreeMemory(device_, bitstream_memory_, nullptr); bitstream_memory_ = VK_NULL_HANDLE; }
        destroyImage(output_);
        destroyImage(dpb_);
        if (session_params_ != VK_NULL_HANDLE && pfnDestroySessionParams_ != nullptr) { pfnDestroySessionParams_(device_, session_params_, nullptr); session_params_ = VK_NULL_HANDLE; }
        if (session_ != VK_NULL_HANDLE && pfnDestroySession_ != nullptr) { pfnDestroySession_(device_, session_, nullptr); session_ = VK_NULL_HANDLE; }
        for (U32 i = 0U; i < session_memory_count_; ++i) {
            if (session_memory_[i] != VK_NULL_HANDLE) { vkFreeMemory(device_, session_memory_[i], nullptr); session_memory_[i] = VK_NULL_HANDLE; }
        }
        session_memory_count_ = 0U;
        if (fence_ != VK_NULL_HANDLE) { vkDestroyFence(device_, fence_, nullptr); fence_ = VK_NULL_HANDLE; }
        if (video_pool_ != VK_NULL_HANDLE) { vkDestroyCommandPool(device_, video_pool_, nullptr); video_pool_ = VK_NULL_HANDLE; }
        if (gfx_pool_ != VK_NULL_HANDLE) { vkDestroyCommandPool(device_, gfx_pool_, nullptr); gfx_pool_ = VK_NULL_HANDLE; }
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) { vkDestroyInstance(instance_, nullptr); instance_ = VK_NULL_HANDLE; }
    session_ = VK_NULL_HANDLE;
    first_decode_done_ = false;
    coded_w_ = 0U;
    coded_h_ = 0U;
}

} // namespace Render2D::UI
