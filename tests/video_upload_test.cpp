// render2d.ui.video_upload -- the GPU half of the video pipeline (UI_DESIGN.md §10,
// batch 3, stage 3), proving the design's reuse claim: a decoded+converted video frame
// rides the EXISTING UiImageUploadRuntime (no new Vulkan, no new shader) onto a sampled
// VkImage, exactly like a decoded PNG. Two layers, mirroring render2d.ui.image_upload:
//
//   CPU (always runs): synthesize a YUV420 frame (Mp4DecodeRuntime), color-convert it to
//   RGBA8 (VideoColorConvertSystem), and stamp/bind via VideoBindSystem -- the device-free
//   spine, identical to what render2d.ui.video_decode covers, repeated here so the test is
//   meaningful without a GPU.
//
//   GPU (skipped without a device): upload that RGBA8 to a shader-sampled VkImage via
//   UiImageUploadRuntime::uploadRgba8, read it back, and assert the round-tripped pixels
//   equal the converted ones -- i.e. the YUV->RGB bytes reached the GPU. Then
//   fillReadyVideo -> VideoMp4 and VideoBindSystem -> Sprite, proving
//   decode -> convert -> upload -> VideoMp4 -> Sprite end to end on a real device.

#include <Render2D/UI/Native/Mp4DecodeRuntime.hpp>
#include <Render2D/UI/Native/UiImageUploadRuntime.hpp>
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
using Decode = UI::Mp4DecodeRuntime<Provider, Dim>;
using Convert = UI::VideoColorConvertSystem<Provider, Dim>;
using BindSystem = UI::VideoBindSystem<Provider, Dim>;
using ImageRef = Render2D::ImageRef<Provider, Dim>;
using UiImageUploadRuntime = UI::UiImageUploadRuntime<Provider, Dim>;
using UI::UiImageUploadConfig;
using UI::UiImageUploadStatus;

constexpr U32 kW = 4U;
constexpr U32 kH = 4U;
constexpr U32 kRgbaBytes = kW * kH * 4U;

// Synthesize frame 7 of a kW x kH video and color-convert it -> RGBA8 into out_rgba_.
void decodeAndConvert(Render2D::TestSupport::TestContext& ctx_, std::span<U8> out_rgba_)
{
    static std::array<U8, 1024> arena{};
    static std::array<Decode::Frame, 2> slots{};
    Decode ring;
    ring.initialize(std::span<U8>(arena), std::span<Decode::Frame>(slots));

    const std::array<U8, 1> sample{{9U}};
    UI::VideoFrameRef ref{};
    R2D_TEST_CHECK_EQ(ctx_, ring.decode(7U, kW, kH, std::span<const U8>(sample), ref), UI::VideoDecodeStatus::Ok);
    UI::VideoFrameView view{};
    R2D_TEST_CHECK_EQ(ctx_, ring.resolve(ref, view), UI::VideoDecodeStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx_, Convert::convertYuv420(view.y, view.u, view.v, view.width, view.height,
                          view.chroma_width, view.chroma_height, out_rgba_).code,
                      Render2D::SystemStatusCode::Ok);
}

// GPU: upload the converted frame, read it back, fillReadyVideo, bind. Requires a device.
void runGpuUpload(Render2D::TestSupport::TestContext& ctx_, const Render2DTest::VulkanSmokeContext& smoke_)
{
    std::array<U8, kRgbaBytes> converted{};
    decodeAndConvert(ctx_, std::span<U8>(converted));

    UiImageUploadRuntime uploader;
    const UiImageUploadConfig config{
        .physical_device = smoke_.physical_device,
        .device = smoke_.device,
        .queue = smoke_.queue,
        .queue_family_index = smoke_.queue_family_index,
        .image_capacity = 0U,
    };
    const bool init_ok = uploader.initialize(config) == UiImageUploadStatus::Ok;
    R2D_TEST_CHECK(ctx_, init_ok);
    if (!init_ok) {
        return;
    }

    ImageRef texture{};
    R2D_TEST_CHECK_EQ(ctx_, uploader.uploadRgba8(std::span<const U8>(converted), kW, kH, texture),
                      UiImageUploadStatus::Ok);

    // the uploaded frame reads back byte-for-byte (UNORM round-trip)
    std::array<U8, kRgbaBytes> roundtrip{};
    R2D_TEST_CHECK_EQ(ctx_, uploader.readbackRgba8(texture, std::span<U8>(roundtrip)), UiImageUploadStatus::Ok);
    bool pixels_match = true;
    for (U32 i = 0U; i < kRgbaBytes; ++i) {
        if (roundtrip[i] != converted[i]) {
            pixels_match = false;
        }
    }
    R2D_TEST_CHECK(ctx_, pixels_match);

    // fillReadyVideo records the frame texture onto a VideoMp4; VideoBindSystem -> Sprite
    V video{};
    video.load_state = UI::kVideoReady;
    UiImageUploadRuntime::fillReadyVideo(video, texture);
    R2D_TEST_CHECK_EQ(ctx_, video.texture_id, texture.image_id);
    R2D_TEST_CHECK_EQ(ctx_, video.texture_generation, texture.generation);

    const std::array<V, 1> videos{video};
    std::array<Sprite, 1> sprites{};
    const Render2D::SystemResult bind = BindSystem::run(std::span<const V>(videos), std::span<Sprite>(sprites));
    R2D_TEST_CHECK_EQ(ctx_, bind.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, bind.write_count, 1U);
    R2D_TEST_CHECK_EQ(ctx_, sprites[0].texture_id, texture.image_id);
    R2D_TEST_CHECK_EQ(ctx_, sprites[0].texture_generation, texture.generation);

    std::cout << "render2d.ui.video_upload: synth frame YUV->RGBA8 uploaded + sampled on GPU; readback matches\n";
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // CPU-always: the decode -> convert spine runs without a device.
    std::array<U8, kRgbaBytes> converted{};
    decodeAndConvert(ctx, std::span<U8>(converted));

    Render2DTest::VulkanSmokeContext smoke{};
    if (Render2DTest::createVulkanSmokeContext(smoke)) {
        runGpuUpload(ctx, smoke);
        Render2DTest::destroyVulkanSmokeContext(smoke);
    } else {
        std::cout << "render2d.ui.video_upload: no Vulkan device; GPU upload skipped (CPU convert validated)\n";
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.video_upload: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
