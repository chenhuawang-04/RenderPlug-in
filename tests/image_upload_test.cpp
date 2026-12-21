// render2d.ui.image_upload -- the GPU half of the image pipeline (UI_DESIGN.md §9.1).
//
// Two layers, mirroring asset_scene_render in the core:
//
//   CPU (always runs): ImageBindSystem stamps a kImageReady ImagePng's
//   texture_id/generation onto the matching core Sprite, and leaves unloaded /
//   failed rows untouched. This is the lean "downstream Sprite invalidation" seam
//   and needs no device.
//
//   GPU (skipped without a device): decode the embedded 2x2 RGBA PNG, upload it to
//   a shader-sampled VkImage via UiImageUploadRuntime, read the texture back, and
//   assert the round-tripped pixels equal the decoded ones -- i.e. the bytes
//   libpng produced reached the GPU. Then fillReady -> ImagePng and bind onto a
//   Sprite, proving decode -> upload -> ImagePng -> Sprite end to end.

#include <Render2D/UI/Component/Media.hpp>
#include <Render2D/UI/Native/PngDecodeRuntime.hpp>
#include <Render2D/UI/Native/UiImageUploadRuntime.hpp>
#include <Render2D/UI/System/ImageBindSystem.hpp>

#include <Render2D/Component/Sprite.hpp>

#include "png_test_data.hpp"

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
using Render2D::Usize;

using Sprite = Render2D::Sprite<Provider, Dim>;
using ImagePng = Render2D::UI::ImagePng<Provider, Dim>;
using ImageBindSystem = Render2D::UI::ImageBindSystem<Provider, Dim>;
using ImageRef = Render2D::ImageRef<Provider, Dim>;
using UiImageUploadRuntime = Render2D::UI::UiImageUploadRuntime<Provider, Dim>;
using Render2D::UI::kImageFailed;
using Render2D::UI::kImageReady;
using Render2D::UI::kImageUnloaded;
using Render2D::UI::PngDecodeRuntime;
using Render2D::UI::PngImageInfo;
using Render2D::UI::PngStatus;
using Render2D::UI::UiImageUploadConfig;
using Render2D::UI::UiImageUploadStatus;

std::span<const U8> pngBytes() noexcept
{
    return std::span<const U8>(Render2D::UI::TestData::kPng2x2Rgba, Render2D::UI::TestData::kPng2x2RgbaSize);
}

// CPU-always: ImageBindSystem stamps only the kImageReady rows onto their Sprites.
void runBindSystem(Render2D::TestSupport::TestContext& ctx_)
{
    std::array<ImagePng, 3U> images{};
    images[0] = {.asset_id = 0U, .asset_generation = 0U, .texture_id = 0U, .texture_generation = 0U,
                 .natural_width = 0U, .natural_height = 0U, .load_state = kImageUnloaded, .flags = 0U};
    images[1] = {.asset_id = 9U, .asset_generation = 1U, .texture_id = 42U, .texture_generation = 7U,
                 .natural_width = 16U, .natural_height = 16U, .load_state = kImageReady, .flags = 0U};
    images[2] = {.asset_id = 5U, .asset_generation = 1U, .texture_id = 99U, .texture_generation = 3U,
                 .natural_width = 0U, .natural_height = 0U, .load_state = kImageFailed, .flags = 0U};

    std::array<Sprite, 3U> sprites{}; // all zeroed -> texture_id 0

    const auto result = ImageBindSystem::run(std::span<const ImagePng>(images), std::span<Sprite>(sprites));
    R2D_TEST_CHECK_EQ(ctx_, result.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, result.read_count, 3U);
    R2D_TEST_CHECK_EQ(ctx_, result.write_count, 1U); // only the ready row

    R2D_TEST_CHECK_EQ(ctx_, sprites[0].texture_id, 0U);            // unloaded: untouched
    R2D_TEST_CHECK_EQ(ctx_, sprites[1].texture_id, 42U);           // ready: stamped
    R2D_TEST_CHECK_EQ(ctx_, sprites[1].texture_generation, 7U);
    R2D_TEST_CHECK_EQ(ctx_, sprites[2].texture_id, 0U);            // failed: untouched

    // Size mismatch is rejected.
    std::array<Sprite, 2U> short_sprites{};
    const auto bad = ImageBindSystem::run(std::span<const ImagePng>(images), std::span<Sprite>(short_sprites));
    R2D_TEST_CHECK_EQ(ctx_, bad.code, Render2D::SystemStatusCode::InvalidInput);
}

// GPU: decode -> upload -> readback -> fillReady -> bind. Requires a live device.
void runGpuUpload(Render2D::TestSupport::TestContext& ctx_, const Render2DTest::VulkanSmokeContext& smoke_)
{
    std::array<U8, 16U> decoded{};
    PngImageInfo info{};
    R2D_TEST_CHECK_EQ(ctx_, PngDecodeRuntime::decodeRgba8(pngBytes(), std::span<U8>(decoded), info), PngStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx_, info.width, 2U);
    R2D_TEST_CHECK_EQ(ctx_, info.height, 2U);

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
        return; // nothing downstream can run without the device-bound runtime
    }

    ImageRef texture{};
    R2D_TEST_CHECK_EQ(ctx_, uploader.uploadRgba8(std::span<const U8>(decoded), info.width, info.height, texture),
                      UiImageUploadStatus::Ok);

    // The uploaded texture reads back byte-for-byte (UNORM round-trip).
    std::array<U8, 16U> roundtrip{};
    R2D_TEST_CHECK_EQ(ctx_, uploader.readbackRgba8(texture, std::span<U8>(roundtrip)), UiImageUploadStatus::Ok);
    bool pixels_match = true;
    for (U32 i = 0U; i < 16U; ++i) {
        if (roundtrip[i] != decoded[i]) {
            pixels_match = false;
        }
    }
    R2D_TEST_CHECK(ctx_, pixels_match);

    // fillReady records the upload onto an ImagePng.
    ImagePng image{};
    UiImageUploadRuntime::fillReady(image, texture, info.width, info.height);
    R2D_TEST_CHECK_EQ(ctx_, image.load_state, kImageReady);
    R2D_TEST_CHECK_EQ(ctx_, image.texture_id, texture.image_id);
    R2D_TEST_CHECK_EQ(ctx_, image.texture_generation, texture.generation);
    R2D_TEST_CHECK_EQ(ctx_, image.natural_width, 2U);
    R2D_TEST_CHECK_EQ(ctx_, image.natural_height, 2U);

    // ImageBindSystem carries it onto the element's Sprite.
    const std::array<ImagePng, 1U> images{image};
    std::array<Sprite, 1U> sprites{};
    const auto bind = ImageBindSystem::run(std::span<const ImagePng>(images), std::span<Sprite>(sprites));
    R2D_TEST_CHECK_EQ(ctx_, bind.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx_, bind.write_count, 1U);
    R2D_TEST_CHECK_EQ(ctx_, sprites[0].texture_id, texture.image_id);
    R2D_TEST_CHECK_EQ(ctx_, sprites[0].texture_generation, texture.generation);

    std::cout << "render2d.ui.image_upload: decoded 2x2 PNG uploaded + sampled on GPU; readback matches\n";
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    runBindSystem(ctx);

    Render2DTest::VulkanSmokeContext smoke{};
    if (Render2DTest::createVulkanSmokeContext(smoke)) {
        runGpuUpload(ctx, smoke);
        Render2DTest::destroyVulkanSmokeContext(smoke);
    } else {
        std::cout << "render2d.ui.image_upload: no Vulkan device; GPU upload skipped (CPU bind validated)\n";
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.image_upload: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
