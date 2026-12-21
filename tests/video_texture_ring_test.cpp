// render2d.ui.video_texture_ring -- the REUSABLE decoded-frame texture ring (UI_DESIGN.md
// §10, batch 3: the "每帧新建 VkImage(纹理环复用)" deferred item). It replaces
// UiImageUploadRuntime's per-frame VkImage create/destroy with a small ring of textures
// cycled round-robin, so a video at 24/30/60 fps stops churning device allocations. Two
// layers, mirroring render2d.ui.video_upload:
//
//   CPU (always runs): input guards -- uploadFrame before initialize, and initialize with
//   null device handles both reject cleanly, no device needed.
//
//   GPU (skipped without a device): pre-create a 3-texture ring, upload SIX distinct frames
//   through it, read each back to prove the reused image holds THIS frame's pixels, and
//   assert exactly `capacity` distinct textures back the whole sequence (the id cycles
//   every 3 frames, consecutive frames differ) -- i.e. NO per-frame allocation, which is
//   the entire point. Then fillReadyVideo -> VideoBindSystem -> Sprite, proving the ring's
//   ImageRef is a drop-in for the one-shot uploader's into the same downstream.

#include <Render2D/UI/Native/UiImageUploadRuntime.hpp>
#include <Render2D/UI/Native/UiVideoTextureRing.hpp>
#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Sprite.hpp>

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
namespace UI = Render2D::UI;

using V = UI::VideoMp4<Provider, Dim>;
using Sprite = Render2D::Sprite<Provider, Dim>;
using Ring = UI::UiVideoTextureRing<Provider, Dim>;
using ImageRef = Render2D::ImageRef<Provider, Dim>;
using BindSystem = UI::VideoBindSystem<Provider, Dim>;
using Uploader = UI::UiImageUploadRuntime<Provider, Dim>;
using UI::UiVideoTextureRingConfig;
using UI::UiVideoTextureRingStatus;

constexpr U32 kW = 4U;
constexpr U32 kH = 4U;
constexpr U32 kRgbaBytes = kW * kH * 4U;

// A byte value unique to frame f, so a readback identifies which frame's pixels a reused
// slot currently holds (frame 0 vs frame 3 must differ even though they share a texture).
[[nodiscard]] U8 frameByte(U32 frame_) noexcept { return static_cast<U8>(0x11U + frame_ * 0x1DU); }

// GPU: cycle six distinct frames through a three-texture ring and prove reuse + fidelity.
void runGpu(Render2D::TestSupport::TestContext& ctx_, const Render2DTest::VulkanSmokeContext& smoke_)
{
    Ring ring;
    const UiVideoTextureRingConfig config{
        .physical_device = smoke_.physical_device,
        .device = smoke_.device,
        .queue = smoke_.queue,
        .queue_family_index = smoke_.queue_family_index,
        .ring_capacity = 3U,
        .width = kW,
        .height = kH,
    };
    const bool init_ok = ring.initialize(config) == UiVideoTextureRingStatus::Ok;
    R2D_TEST_CHECK(ctx_, init_ok);
    if (!init_ok) {
        return;
    }
    R2D_TEST_CHECK_EQ(ctx_, ring.capacity(), 3U);

    constexpr U32 kFrames = 6U;
    std::array<U32, kFrames> ids{};
    ImageRef last_texture{};
    for (U32 f = 0U; f < kFrames; ++f) {
        std::array<U8, kRgbaBytes> frame{};
        for (U8& b : frame) {
            b = frameByte(f);
        }
        ImageRef texture{};
        R2D_TEST_CHECK_EQ(ctx_, ring.uploadFrame(std::span<const U8>(frame), texture), UiVideoTextureRingStatus::Ok);

        // the reused image now holds frame f's pixels (not the frame that used this slot last)
        std::array<U8, kRgbaBytes> roundtrip{};
        R2D_TEST_CHECK_EQ(ctx_, ring.readbackRgba8(texture, std::span<U8>(roundtrip)), UiVideoTextureRingStatus::Ok);
        bool match = true;
        for (U32 i = 0U; i < kRgbaBytes; ++i) {
            if (roundtrip[i] != frameByte(f)) {
                match = false;
            }
        }
        R2D_TEST_CHECK(ctx_, match);
        ids[f] = texture.image_id;
        last_texture = texture;
    }

    // Reuse proof: exactly `capacity` distinct textures back all six frames; each slot
    // recurs every `capacity` frames; consecutive frames use different slots (so the
    // downstream id+generation invalidation re-samples every frame).
    U32 distinct = 0U;
    for (U32 i = 0U; i < kFrames; ++i) {
        bool seen = false;
        for (U32 j = 0U; j < i; ++j) {
            if (ids[j] == ids[i]) {
                seen = true;
            }
        }
        if (!seen) {
            ++distinct;
        }
    }
    R2D_TEST_CHECK_EQ(ctx_, distinct, 3U);
    for (U32 i = 3U; i < kFrames; ++i) {
        R2D_TEST_CHECK_EQ(ctx_, ids[i], ids[i - 3U]);
    }
    for (U32 i = 1U; i < kFrames; ++i) {
        R2D_TEST_CHECK(ctx_, ids[i] != ids[i - 1U]);
    }

    // The ring's ImageRef drops into the SAME downstream as the one-shot uploader.
    V video{};
    video.load_state = UI::kVideoReady;
    Uploader::fillReadyVideo(video, last_texture);
    R2D_TEST_CHECK_EQ(ctx_, video.texture_id, last_texture.image_id);
    R2D_TEST_CHECK_EQ(ctx_, video.texture_generation, last_texture.generation);
    const std::array<V, 1> videos{video};
    std::array<Sprite, 1> sprites{};
    const Render2D::SystemResult bind = BindSystem::run(std::span<const V>(videos), std::span<Sprite>(sprites));
    R2D_TEST_CHECK_EQ(ctx_, bind.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, sprites[0].texture_id, last_texture.image_id);
    R2D_TEST_CHECK_EQ(ctx_, sprites[0].texture_generation, last_texture.generation);

    // capacity clamping: 0 -> default 3, 1 -> min 2 (>=2 keeps consecutive frames distinct).
    Ring ring_default;
    UiVideoTextureRingConfig c_default = config;
    c_default.ring_capacity = 0U;
    if (ring_default.initialize(c_default) == UiVideoTextureRingStatus::Ok) {
        R2D_TEST_CHECK_EQ(ctx_, ring_default.capacity(), 3U);
    }
    Ring ring_min;
    UiVideoTextureRingConfig c_min = config;
    c_min.ring_capacity = 1U;
    if (ring_min.initialize(c_min) == UiVideoTextureRingStatus::Ok) {
        R2D_TEST_CHECK_EQ(ctx_, ring_min.capacity(), 2U);
    }

    std::cout << "render2d.ui.video_texture_ring: 6 frames cycled through a 3-texture ring on GPU; "
                 "readback matches, textures reuse (3 distinct ids)\n";
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // CPU-always: input guards run without a device.
    Ring ring;
    std::array<U8, kRgbaBytes> frame{};
    ImageRef unused{};
    R2D_TEST_CHECK_EQ(ctx, ring.uploadFrame(std::span<const U8>(frame), unused),
                      UiVideoTextureRingStatus::InvalidInput); // not initialized yet
    const UiVideoTextureRingConfig bad_config{
        .physical_device = VK_NULL_HANDLE,
        .device = VK_NULL_HANDLE,
        .queue = VK_NULL_HANDLE,
        .queue_family_index = 0U,
        .ring_capacity = 3U,
        .width = kW,
        .height = kH,
    };
    R2D_TEST_CHECK_EQ(ctx, ring.initialize(bad_config), UiVideoTextureRingStatus::InvalidInput);
    R2D_TEST_CHECK(ctx, !ring.isInitialized());

    Render2DTest::VulkanSmokeContext smoke{};
    if (Render2DTest::createVulkanSmokeContext(smoke)) {
        runGpu(ctx, smoke);
        Render2DTest::destroyVulkanSmokeContext(smoke);
    } else {
        std::cout << "render2d.ui.video_texture_ring: no Vulkan device; ring GPU test skipped (input guards validated)\n";
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.video_texture_ring: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
