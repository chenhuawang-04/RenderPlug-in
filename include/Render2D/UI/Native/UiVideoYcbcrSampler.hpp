#pragma once

// Render2D::UI -- UiVideoYcbcrSampler: hardware YCbCr -> RGB (the GPU color path).
//
// The modern, zero-CPU-convert alternative to VideoColorConvertSystem (UI_DESIGN.md §10 --
// the deferred "GPU YUV->RGB 着色器" / GPU color stage). It uploads an NV12 frame into a
// TWO-PLANE VkImage (VK_FORMAT_G8_B8R8_2PLANE_420_UNORM) and samples it through a
// VkSamplerYcbcrConversion: the YUV->RGB matrix, studio/full range expansion and chroma
// upsampling all run in FIXED-FUNCTION hardware inside a single texture() call, so a tiny
// compute shader just samples each pixel and writes packed RGBA8. This is exactly the
// format the Vulkan Video decoder outputs, so the end state is decode -> sample with zero
// CPU touch; here it is proven standalone against the CPU reference.
//
// It reuses the SAME VideoColorSpec as the CPU system (matrix BT.601/709, range
// limited/full, chroma nearest/bilinear), mapped onto the Vulkan ycbcr model/range/filter
// enums -- one color model, two backends.
//
// ISOLATION / DEVICE OWNERSHIP (UI_DESIGN.md §9). Like VulkanVideoDecodeRuntime, this is a
// gated Vulkan leaf behind render2d_ui_vulkan_support, never reached from the umbrella
// UI.hpp. VkSamplerYcbcrConversion must be ENABLED at device creation and the core
// VulkanSmokeContext does not enable it (nor can the core's sprite-oriented resource
// runtime make multi-planar images or immutable-sampler descriptors), so -- and ONLY here,
// in this gated leaf -- it brings up its own instance + device and manages the ycbcr
// image / sampler / descriptors / compute pipeline directly. initialize() returns NoDevice
// when no ycbcr-capable device exists, so the test skips cleanly (pass-without-a-GPU).

#include "Render2D/UI/Native/UiVideoYcbcrShaders.hpp"
#include "Render2D/UI/System/VideoColorConvertSystem.hpp" // VideoColorSpec (shared color model)

#include <Render2D/Core/Types.hpp>

#include <vulkan/vulkan.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

namespace Render2D::UI {

enum class VideoYcbcrStatus : U32 {
    Ok = 0U,
    NoDevice,     // no Vulkan / no ycbcr-conversion-capable device (skip, don't fail)
    Unsupported,  // device present but NV12 sampled ycbcr isn't supported
    InvalidInput, // bad arguments / not initialized / not configured
    DeviceError,  // a Vulkan call failed
};

class UiVideoYcbcrSampler {
public:
    UiVideoYcbcrSampler() = default;
    UiVideoYcbcrSampler(const UiVideoYcbcrSampler&) = delete;
    UiVideoYcbcrSampler& operator=(const UiVideoYcbcrSampler&) = delete;
    UiVideoYcbcrSampler(UiVideoYcbcrSampler&&) = delete;
    UiVideoYcbcrSampler& operator=(UiVideoYcbcrSampler&&) = delete;
    ~UiVideoYcbcrSampler() noexcept { shutdown(); }

    // Bring up a private instance + device with samplerYcbcrConversion enabled and a
    // compute/transfer queue. Returns NoDevice (not an error) when nothing suitable exists.
    VideoYcbcrStatus initialize(bool enable_validation_ = false) noexcept
    {
        if (device_ != VK_NULL_HANDLE) {
            return VideoYcbcrStatus::InvalidInput;
        }

        U32 loader_version = VK_API_VERSION_1_0;
        if (vkEnumerateInstanceVersion(&loader_version) != VK_SUCCESS || loader_version < VK_API_VERSION_1_1) {
            return VideoYcbcrStatus::NoDevice; // ycbcr conversion is core in 1.1
        }
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "Render2D UI YCbCr";
        app.pEngineName = "Render2D";
        app.apiVersion = VK_API_VERSION_1_1;

        const char* const validation_layer = "VK_LAYER_KHRONOS_validation";
        bool have_validation = false;
        U32 layer_count = 0U;
        if (enable_validation_ && vkEnumerateInstanceLayerProperties(&layer_count, nullptr) == VK_SUCCESS && layer_count != 0U) {
            std::array<VkLayerProperties, 64> layers{};
            U32 got = layer_count < 64U ? layer_count : 64U;
            if (vkEnumerateInstanceLayerProperties(&got, layers.data()) == VK_SUCCESS) {
                for (U32 i = 0U; i < got; ++i) {
                    if (std::string_view(layers[i].layerName) == validation_layer) {
                        have_validation = true;
                    }
                }
            }
        }
        VkInstanceCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &app;
        ici.enabledLayerCount = have_validation ? 1U : 0U;
        ici.ppEnabledLayerNames = have_validation ? &validation_layer : nullptr;
        if (vkCreateInstance(&ici, nullptr, &instance_) != VK_SUCCESS) {
            return VideoYcbcrStatus::NoDevice;
        }

        if (!pickDevice()) {
            shutdown();
            return VideoYcbcrStatus::NoDevice;
        }

        // Enable samplerYcbcrConversion on the device.
        VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr_feature{};
        ycbcr_feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES;
        ycbcr_feature.samplerYcbcrConversion = VK_TRUE;
        const float priority = 1.0F;
        VkDeviceQueueCreateInfo qci{};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = queue_family_;
        qci.queueCount = 1U;
        qci.pQueuePriorities = &priority;
        VkDeviceCreateInfo dci{};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.pNext = &ycbcr_feature;
        dci.queueCreateInfoCount = 1U;
        dci.pQueueCreateInfos = &qci;
        if (vkCreateDevice(phys_, &dci, nullptr, &device_) != VK_SUCCESS) {
            device_ = VK_NULL_HANDLE;
            shutdown();
            return VideoYcbcrStatus::NoDevice;
        }
        vkGetDeviceQueue(device_, queue_family_, 0U, &queue_);

        VkCommandPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pci.queueFamilyIndex = queue_family_;
        VkCommandBufferAllocateInfo cbai{};
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1U;
        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (vkCreateCommandPool(device_, &pci, nullptr, &pool_) != VK_SUCCESS) {
            shutdown();
            return VideoYcbcrStatus::DeviceError;
        }
        cbai.commandPool = pool_;
        if (vkAllocateCommandBuffers(device_, &cbai, &cmd_) != VK_SUCCESS ||
            vkCreateFence(device_, &fci, nullptr, &fence_) != VK_SUCCESS) {
            shutdown();
            return VideoYcbcrStatus::DeviceError;
        }
        return VideoYcbcrStatus::Ok;
    }

    // Create the ycbcr conversion + NV12 image + immutable sampler + descriptor set +
    // compute pipeline for a width_ x height_ frame converted per spec_. Re-callable to
    // resize / change color spec. Returns Unsupported if the device can't sample NV12.
    VideoYcbcrStatus configure(U32 width_, U32 height_, VideoColorSpec spec_) noexcept
    {
        if (device_ == VK_NULL_HANDLE) {
            return VideoYcbcrStatus::InvalidInput;
        }
        if (width_ == 0U || height_ == 0U || (width_ & 1U) != 0U || (height_ & 1U) != 0U) {
            return VideoYcbcrStatus::InvalidInput; // 4:2:0 needs even dimensions
        }
        teardownConfig();

        // NV12 sampled-ycbcr support + a chroma siting the format offers.
        VkFormatProperties fmt_props{};
        vkGetPhysicalDeviceFormatProperties(phys_, kNv12Format, &fmt_props);
        const VkFormatFeatureFlags feats = fmt_props.optimalTilingFeatures;
        if ((feats & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0U ||
            (feats & VK_FORMAT_FEATURE_TRANSFER_DST_BIT) == 0U) {
            return VideoYcbcrStatus::Unsupported;
        }
        const bool midpoint = (feats & VK_FORMAT_FEATURE_MIDPOINT_CHROMA_SAMPLES_BIT) != 0U;
        const bool cosited = (feats & VK_FORMAT_FEATURE_COSITED_CHROMA_SAMPLES_BIT) != 0U;
        if (!midpoint && !cosited) {
            return VideoYcbcrStatus::Unsupported;
        }
        const VkChromaLocation chroma_loc = midpoint ? VK_CHROMA_LOCATION_MIDPOINT : VK_CHROMA_LOCATION_COSITED_EVEN;
        // Linear chroma filtering needs a format feature; fall back to nearest if absent.
        const bool want_linear = spec_.chroma_filter == VideoChromaFilter::Bilinear &&
            (feats & VK_FORMAT_FEATURE_SAMPLED_IMAGE_YCBCR_CONVERSION_LINEAR_FILTER_BIT) != 0U;
        const VkFilter filter = want_linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;

        width_val_ = width_;
        height_val_ = height_;
        nv12_bytes_ = static_cast<VkDeviceSize>(width_) * height_ * 3U / 2U;
        rgba_bytes_ = static_cast<VkDeviceSize>(width_) * height_ * 4U;

        const VideoYcbcrStatus s_conv = createConversionAndSampler(spec_, chroma_loc, filter);
        const VideoYcbcrStatus s_img = s_conv == VideoYcbcrStatus::Ok ? createImage() : VideoYcbcrStatus::InvalidInput;
        const VideoYcbcrStatus s_buf = s_img == VideoYcbcrStatus::Ok ? createBuffers() : VideoYcbcrStatus::InvalidInput;
        const VideoYcbcrStatus s_desc = s_buf == VideoYcbcrStatus::Ok ? createDescriptors() : VideoYcbcrStatus::InvalidInput;
        const VideoYcbcrStatus s_pipe = s_desc == VideoYcbcrStatus::Ok ? createPipeline() : VideoYcbcrStatus::InvalidInput;
        if (s_conv != VideoYcbcrStatus::Ok || s_img != VideoYcbcrStatus::Ok || s_buf != VideoYcbcrStatus::Ok ||
            s_desc != VideoYcbcrStatus::Ok || s_pipe != VideoYcbcrStatus::Ok) {
            std::fprintf(stderr, "[ycbcr] configure failed: conv=%d img=%d buf=%d desc=%d pipe=%d\n",
                static_cast<int>(s_conv), static_cast<int>(s_img), static_cast<int>(s_buf),
                static_cast<int>(s_desc), static_cast<int>(s_pipe));
            teardownConfig();
            return VideoYcbcrStatus::DeviceError;
        }
        configured_ = true;
        return VideoYcbcrStatus::Ok;
    }

    // Upload an NV12 frame (Y[w*h] then interleaved CbCr[(w/2)*(h/2)*2]) and run the
    // hardware conversion, writing tightly-packed RGBA8 (w*h*4) into out_rgba_.
    VideoYcbcrStatus convert(std::span<const U8> nv12_, std::span<U8> out_rgba_) noexcept
    {
        if (!configured_ ||
            static_cast<VkDeviceSize>(nv12_.size()) < nv12_bytes_ ||
            static_cast<VkDeviceSize>(out_rgba_.size()) < rgba_bytes_) {
            return VideoYcbcrStatus::InvalidInput;
        }

        std::memcpy(staging_mapped_, nv12_.data(), static_cast<Usize>(nv12_bytes_));

        if (recordAndSubmit() != VideoYcbcrStatus::Ok) {
            return VideoYcbcrStatus::DeviceError;
        }

        std::memcpy(out_rgba_.data(), out_mapped_, static_cast<Usize>(rgba_bytes_));
        return VideoYcbcrStatus::Ok;
    }

    void shutdown() noexcept
    {
        teardownConfig();
        if (device_ != VK_NULL_HANDLE) {
            if (fence_ != VK_NULL_HANDLE) {
                vkDestroyFence(device_, fence_, nullptr);
                fence_ = VK_NULL_HANDLE;
            }
            if (pool_ != VK_NULL_HANDLE) {
                vkDestroyCommandPool(device_, pool_, nullptr);
                pool_ = VK_NULL_HANDLE;
            }
            vkDestroyDevice(device_, nullptr);
            device_ = VK_NULL_HANDLE;
        }
        if (instance_ != VK_NULL_HANDLE) {
            vkDestroyInstance(instance_, nullptr);
            instance_ = VK_NULL_HANDLE;
        }
        phys_ = VK_NULL_HANDLE;
        queue_ = VK_NULL_HANDLE;
        cmd_ = VK_NULL_HANDLE;
    }

    [[nodiscard]] bool isInitialized() const noexcept { return device_ != VK_NULL_HANDLE; }
    [[nodiscard]] bool isConfigured() const noexcept { return configured_; }

private:
    static constexpr VkFormat kNv12Format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
    static constexpr U64 kFenceTimeoutNs = 5'000'000'000ULL;

    bool findMemoryType(U32 type_bits_, VkMemoryPropertyFlags props_, U32& out_index_) const noexcept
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

    // Pick a physical device with a compute-capable queue family and the ycbcr feature.
    bool pickDevice() noexcept
    {
        U32 dev_count = 0U;
        if (vkEnumeratePhysicalDevices(instance_, &dev_count, nullptr) != VK_SUCCESS || dev_count == 0U) {
            return false;
        }
        std::array<VkPhysicalDevice, 16> devices{};
        dev_count = dev_count < 16U ? dev_count : 16U;
        vkEnumeratePhysicalDevices(instance_, &dev_count, devices.data());
        for (U32 d = 0U; d < dev_count; ++d) {
            VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr{};
            ycbcr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES;
            VkPhysicalDeviceFeatures2 f2{};
            f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            f2.pNext = &ycbcr;
            vkGetPhysicalDeviceFeatures2(devices[d], &f2);
            if (ycbcr.samplerYcbcrConversion != VK_TRUE) {
                continue;
            }
            U32 qf_count = 0U;
            vkGetPhysicalDeviceQueueFamilyProperties(devices[d], &qf_count, nullptr);
            if (qf_count == 0U) {
                continue;
            }
            std::array<VkQueueFamilyProperties, 16> qfs{};
            qf_count = qf_count < 16U ? qf_count : 16U;
            vkGetPhysicalDeviceQueueFamilyProperties(devices[d], &qf_count, qfs.data());
            for (U32 q = 0U; q < qf_count; ++q) {
                if ((qfs[q].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0U) {
                    phys_ = devices[d];
                    queue_family_ = q;
                    return true;
                }
            }
        }
        return false;
    }

    VideoYcbcrStatus createConversionAndSampler(VideoColorSpec spec_, VkChromaLocation chroma_loc_, VkFilter filter_) noexcept
    {
        VkSamplerYcbcrConversionCreateInfo cci{};
        cci.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO;
        cci.format = kNv12Format;
        cci.ycbcrModel = spec_.matrix == VideoColorMatrix::Bt709
            ? VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_709
            : VK_SAMPLER_YCBCR_MODEL_CONVERSION_YCBCR_601;
        cci.ycbcrRange = spec_.range == VideoColorRange::Full
            ? VK_SAMPLER_YCBCR_RANGE_ITU_FULL
            : VK_SAMPLER_YCBCR_RANGE_ITU_NARROW;
        cci.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                         VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
        cci.xChromaOffset = chroma_loc_;
        cci.yChromaOffset = chroma_loc_;
        cci.chromaFilter = filter_;
        cci.forceExplicitReconstruction = VK_FALSE;
        if (vkCreateSamplerYcbcrConversion(device_, &cci, nullptr, &conversion_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }

        VkSamplerYcbcrConversionInfo conv_info{};
        conv_info.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO;
        conv_info.conversion = conversion_;
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.pNext = &conv_info;
        sci.magFilter = filter_;
        sci.minFilter = filter_;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        if (vkCreateSampler(device_, &sci, nullptr, &sampler_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }
        return VideoYcbcrStatus::Ok;
    }

    VideoYcbcrStatus createImage() noexcept
    {
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = kNv12Format;
        ici.extent = {width_val_, height_val_, 1U};
        ici.mipLevels = 1U;
        ici.arrayLayers = 1U;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vkCreateImage(device_, &ici, nullptr, &image_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }

        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device_, image_, &req);
        U32 mt = 0U;
        if (!findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, mt)) {
            return VideoYcbcrStatus::DeviceError;
        }
        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = mt;
        if (vkAllocateMemory(device_, &mai, nullptr, &image_memory_) != VK_SUCCESS ||
            vkBindImageMemory(device_, image_, image_memory_, 0U) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }

        // The view carries the ycbcr conversion (required for a ycbcr-sampled image).
        VkSamplerYcbcrConversionInfo conv_info{};
        conv_info.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO;
        conv_info.conversion = conversion_;
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.pNext = &conv_info;
        vci.image = image_;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = kNv12Format;
        vci.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                         VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U};
        if (vkCreateImageView(device_, &vci, nullptr, &view_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }
        return VideoYcbcrStatus::Ok;
    }

    VideoYcbcrStatus createHostBuffer(VkDeviceSize size_, VkBufferUsageFlags usage_, VkBuffer& out_buf_, VkDeviceMemory& out_mem_, void*& out_mapped_) noexcept
    {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = size_;
        bci.usage = usage_;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device_, &bci, nullptr, &out_buf_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device_, out_buf_, &req);
        U32 mt = 0U;
        if (!findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, mt)) {
            return VideoYcbcrStatus::DeviceError;
        }
        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = mt;
        if (vkAllocateMemory(device_, &mai, nullptr, &out_mem_) != VK_SUCCESS ||
            vkBindBufferMemory(device_, out_buf_, out_mem_, 0U) != VK_SUCCESS ||
            vkMapMemory(device_, out_mem_, 0U, size_, 0U, &out_mapped_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }
        return VideoYcbcrStatus::Ok;
    }

    VideoYcbcrStatus createBuffers() noexcept
    {
        if (createHostBuffer(nv12_bytes_, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, staging_buf_, staging_mem_, staging_mapped_) != VideoYcbcrStatus::Ok ||
            createHostBuffer(rgba_bytes_, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, out_buf_, out_mem_, out_mapped_) != VideoYcbcrStatus::Ok) {
            return VideoYcbcrStatus::DeviceError;
        }
        return VideoYcbcrStatus::Ok;
    }

    VideoYcbcrStatus createDescriptors() noexcept
    {
        // binding 0: combined image sampler with the IMMUTABLE ycbcr sampler (required);
        // binding 1: the RGBA8 output storage buffer.
        const std::array<VkDescriptorSetLayoutBinding, 2> bindings{{
            {.binding = 0U, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1U,
             .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .pImmutableSamplers = &sampler_},
            {.binding = 1U, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1U,
             .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .pImmutableSamplers = nullptr},
        }};
        VkDescriptorSetLayoutCreateInfo lci{};
        lci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        lci.bindingCount = static_cast<U32>(bindings.size());
        lci.pBindings = bindings.data();
        const VkResult r_layout = vkCreateDescriptorSetLayout(device_, &lci, nullptr, &set_layout_);
        if (r_layout != VK_SUCCESS) {
            std::fprintf(stderr, "[ycbcr] vkCreateDescriptorSetLayout=%d\n", static_cast<int>(r_layout));
            return VideoYcbcrStatus::DeviceError;
        }

        const std::array<VkDescriptorPoolSize, 2> sizes{{
            {.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 1U},
            {.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1U},
        }};
        VkDescriptorPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pci.maxSets = 1U;
        pci.poolSizeCount = static_cast<U32>(sizes.size());
        pci.pPoolSizes = sizes.data();
        const VkResult r_pool = vkCreateDescriptorPool(device_, &pci, nullptr, &desc_pool_);
        if (r_pool != VK_SUCCESS) {
            std::fprintf(stderr, "[ycbcr] vkCreateDescriptorPool=%d\n", static_cast<int>(r_pool));
            return VideoYcbcrStatus::DeviceError;
        }
        VkDescriptorSetAllocateInfo dai{};
        dai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dai.descriptorPool = desc_pool_;
        dai.descriptorSetCount = 1U;
        dai.pSetLayouts = &set_layout_;
        const VkResult r_alloc = vkAllocateDescriptorSets(device_, &dai, &desc_set_);
        if (r_alloc != VK_SUCCESS) {
            std::fprintf(stderr, "[ycbcr] vkAllocateDescriptorSets=%d\n", static_cast<int>(r_alloc));
            return VideoYcbcrStatus::DeviceError;
        }

        VkDescriptorImageInfo image_info{};
        image_info.sampler = sampler_; // ignored (immutable) but set for clarity
        image_info.imageView = view_;
        image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkDescriptorBufferInfo buffer_info{};
        buffer_info.buffer = out_buf_;
        buffer_info.offset = 0U;
        buffer_info.range = rgba_bytes_;
        std::array<VkWriteDescriptorSet, 2> writes{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = desc_set_;
        writes[0].dstBinding = 0U;
        writes[0].descriptorCount = 1U;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &image_info;
        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = desc_set_;
        writes[1].dstBinding = 1U;
        writes[1].descriptorCount = 1U;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].pBufferInfo = &buffer_info;
        vkUpdateDescriptorSets(device_, static_cast<U32>(writes.size()), writes.data(), 0U, nullptr);
        return VideoYcbcrStatus::Ok;
    }

    VideoYcbcrStatus createPipeline() noexcept
    {
        VkShaderModuleCreateInfo smci{};
        smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci.codeSize = kUiVideoYcbcrCompSpv.size() * sizeof(U32);
        smci.pCode = kUiVideoYcbcrCompSpv.data();
        if (vkCreateShaderModule(device_, &smci, nullptr, &shader_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }

        VkPushConstantRange pcr{};
        pcr.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pcr.offset = 0U;
        pcr.size = 2U * sizeof(U32);
        VkPipelineLayoutCreateInfo plci{};
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.setLayoutCount = 1U;
        plci.pSetLayouts = &set_layout_;
        plci.pushConstantRangeCount = 1U;
        plci.pPushConstantRanges = &pcr;
        if (vkCreatePipelineLayout(device_, &plci, nullptr, &pipe_layout_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }

        VkComputePipelineCreateInfo cpci{};
        cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpci.stage.module = shader_;
        cpci.stage.pName = "main";
        cpci.layout = pipe_layout_;
        if (vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1U, &cpci, nullptr, &pipeline_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }
        return VideoYcbcrStatus::Ok;
    }

    VideoYcbcrStatus recordAndSubmit() noexcept
    {
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cmd_, &begin) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }

        // UNDEFINED -> TRANSFER_DST (all planes via COLOR aspect, non-disjoint image).
        imageBarrier(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                     0U, VK_ACCESS_TRANSFER_WRITE_BIT);

        // Copy the two planes: Y (full res) then interleaved CbCr (half res, 2 bytes/texel).
        std::array<VkBufferImageCopy, 2> regions{};
        regions[0].bufferOffset = 0U;
        regions[0].imageSubresource = {VK_IMAGE_ASPECT_PLANE_0_BIT, 0U, 0U, 1U};
        regions[0].imageExtent = {width_val_, height_val_, 1U};
        regions[1].bufferOffset = static_cast<VkDeviceSize>(width_val_) * height_val_;
        regions[1].imageSubresource = {VK_IMAGE_ASPECT_PLANE_1_BIT, 0U, 0U, 1U};
        regions[1].imageExtent = {width_val_ / 2U, height_val_ / 2U, 1U};
        vkCmdCopyBufferToImage(cmd_, staging_buf_, image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               static_cast<U32>(regions.size()), regions.data());

        // TRANSFER_DST -> SHADER_READ for sampling in the compute stage.
        imageBarrier(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                     VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);

        vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
        vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, pipe_layout_, 0U, 1U, &desc_set_, 0U, nullptr);
        const std::array<U32, 2> push{width_val_, height_val_};
        vkCmdPushConstants(cmd_, pipe_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0U, 2U * sizeof(U32), push.data());
        vkCmdDispatch(cmd_, (width_val_ + 7U) / 8U, (height_val_ + 7U) / 8U, 1U);

        // Compute write -> host read on the output buffer.
        VkBufferMemoryBarrier bmb{};
        bmb.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        bmb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        bmb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        bmb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bmb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bmb.buffer = out_buf_;
        bmb.offset = 0U;
        bmb.size = rgba_bytes_;
        vkCmdPipelineBarrier(cmd_, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0U, 0U, nullptr, 1U, &bmb, 0U, nullptr);

        if (vkEndCommandBuffer(cmd_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1U;
        submit.pCommandBuffers = &cmd_;
        if (vkQueueSubmit(queue_, 1U, &submit, fence_) != VK_SUCCESS ||
            vkWaitForFences(device_, 1U, &fence_, VK_TRUE, kFenceTimeoutNs) != VK_SUCCESS ||
            vkResetFences(device_, 1U, &fence_) != VK_SUCCESS) {
            return VideoYcbcrStatus::DeviceError;
        }
        return VideoYcbcrStatus::Ok;
    }

    void imageBarrier(VkImageLayout old_, VkImageLayout new_, VkPipelineStageFlags src_stage_, VkPipelineStageFlags dst_stage_, VkAccessFlags src_access_, VkAccessFlags dst_access_) noexcept
    {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcAccessMask = src_access_;
        b.dstAccessMask = dst_access_;
        b.oldLayout = old_;
        b.newLayout = new_;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image_;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U};
        vkCmdPipelineBarrier(cmd_, src_stage_, dst_stage_, 0U, 0U, nullptr, 0U, nullptr, 1U, &b);
    }

    void teardownConfig() noexcept
    {
        if (device_ == VK_NULL_HANDLE) {
            return;
        }
        vkDeviceWaitIdle(device_);
        if (pipeline_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, pipeline_, nullptr); pipeline_ = VK_NULL_HANDLE; }
        if (pipe_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, pipe_layout_, nullptr); pipe_layout_ = VK_NULL_HANDLE; }
        if (shader_ != VK_NULL_HANDLE) { vkDestroyShaderModule(device_, shader_, nullptr); shader_ = VK_NULL_HANDLE; }
        if (desc_pool_ != VK_NULL_HANDLE) { vkDestroyDescriptorPool(device_, desc_pool_, nullptr); desc_pool_ = VK_NULL_HANDLE; desc_set_ = VK_NULL_HANDLE; }
        if (set_layout_ != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr); set_layout_ = VK_NULL_HANDLE; }
        destroyHostBuffer(staging_buf_, staging_mem_, staging_mapped_);
        destroyHostBuffer(out_buf_, out_mem_, out_mapped_);
        if (view_ != VK_NULL_HANDLE) { vkDestroyImageView(device_, view_, nullptr); view_ = VK_NULL_HANDLE; }
        if (image_ != VK_NULL_HANDLE) { vkDestroyImage(device_, image_, nullptr); image_ = VK_NULL_HANDLE; }
        if (image_memory_ != VK_NULL_HANDLE) { vkFreeMemory(device_, image_memory_, nullptr); image_memory_ = VK_NULL_HANDLE; }
        if (sampler_ != VK_NULL_HANDLE) { vkDestroySampler(device_, sampler_, nullptr); sampler_ = VK_NULL_HANDLE; }
        if (conversion_ != VK_NULL_HANDLE) { vkDestroySamplerYcbcrConversion(device_, conversion_, nullptr); conversion_ = VK_NULL_HANDLE; }
        configured_ = false;
    }

    void destroyHostBuffer(VkBuffer& buf_, VkDeviceMemory& mem_, void*& mapped_) noexcept
    {
        if (mem_ != VK_NULL_HANDLE && mapped_ != nullptr) {
            vkUnmapMemory(device_, mem_);
            mapped_ = nullptr;
        }
        if (buf_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, buf_, nullptr); buf_ = VK_NULL_HANDLE; }
        if (mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, mem_, nullptr); mem_ = VK_NULL_HANDLE; }
    }

    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    U32 queue_family_ = 0U;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;

    VkSamplerYcbcrConversion conversion_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory image_memory_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    VkBuffer staging_buf_ = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem_ = VK_NULL_HANDLE;
    void* staging_mapped_ = nullptr;
    VkBuffer out_buf_ = VK_NULL_HANDLE;
    VkDeviceMemory out_mem_ = VK_NULL_HANDLE;
    void* out_mapped_ = nullptr;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet desc_set_ = VK_NULL_HANDLE;
    VkPipelineLayout pipe_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkShaderModule shader_ = VK_NULL_HANDLE;

    U32 width_val_ = 0U;
    U32 height_val_ = 0U;
    VkDeviceSize nv12_bytes_ = 0U;
    VkDeviceSize rgba_bytes_ = 0U;
    bool configured_ = false;
};

} // namespace Render2D::UI
