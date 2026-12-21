// render2d.ui.png_decode -- PngDecodeRuntime turns PNG bytes into RGBA8 (libpng).
//
// Proves the real third-party dependency works end to end on the lean, non-Vulkan
// path: a tiny embedded 2x2 RGBA PNG decodes to the EXACT expected pixels, into a
// caller-provided buffer (the runtime allocates nothing). Also exercises the
// too-small-buffer, not-a-PNG, and empty-input error paths. Turning these decoded
// pixels into a sampled GPU texture is the deferred Vulkan step (UI_DESIGN.md §9.1).

#include <Render2D/UI/Native/PngDecodeRuntime.hpp>

#include "png_test_data.hpp"

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Render2D::U8;
using Render2D::U32;
using Render2D::UI::PngDecodeRuntime;
using Render2D::UI::PngImageInfo;
using Render2D::UI::PngStatus;

std::span<const U8> pngBytes() noexcept
{
    return std::span<const U8>(Render2D::UI::TestData::kPng2x2Rgba, Render2D::UI::TestData::kPng2x2RgbaSize);
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- readInfo: dimensions + alpha, without a full decode ---------------
    PngImageInfo info{};
    R2D_TEST_CHECK_EQ(ctx, PngDecodeRuntime::readInfo(pngBytes(), info), PngStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx, info.width, 2U);
    R2D_TEST_CHECK_EQ(ctx, info.height, 2U);
    R2D_TEST_CHECK_EQ(ctx, info.has_alpha, 1U); // source is RGBA

    // --- decodeRgba8: exact pixels, top-to-bottom, tightly packed ----------
    std::array<U8, 16> pixels{};
    PngImageInfo dinfo{};
    R2D_TEST_CHECK_EQ(ctx, PngDecodeRuntime::decodeRgba8(pngBytes(), std::span<U8>(pixels), dinfo), PngStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx, dinfo.width, 2U);
    R2D_TEST_CHECK_EQ(ctx, dinfo.height, 2U);

    // Byte order is R,G,B,A (PaintSystem reads color as 0xRRGGBBAA).
    const std::array<U8, 16> expected{
        0xFFU, 0x00U, 0x00U, 0xFFU,  // (0,0) red, opaque
        0x00U, 0xFFU, 0x00U, 0xFFU,  // (1,0) green, opaque
        0x00U, 0x00U, 0xFFU, 0xFFU,  // (0,1) blue, opaque
        0xFFU, 0xFFU, 0xFFU, 0x80U}; // (1,1) white, alpha 128 (alpha preserved)
    for (U32 i = 0U; i < 16U; ++i) {
        R2D_TEST_CHECK_EQ(ctx, pixels[i], expected[i]);
    }

    // --- premultiplied decode: RGB scaled by A (decision #27) --------------
    std::array<U8, 16> premul{};
    PngImageInfo pinfo{};
    R2D_TEST_CHECK_EQ(ctx, PngDecodeRuntime::decodeRgba8(pngBytes(), std::span<U8>(premul), pinfo, true),
                      PngStatus::Ok);
    const std::array<U8, 16> expected_premul{
        0xFFU, 0x00U, 0x00U, 0xFFU,  // opaque pixels unchanged
        0x00U, 0xFFU, 0x00U, 0xFFU,
        0x00U, 0x00U, 0xFFU, 0xFFU,
        0x80U, 0x80U, 0x80U, 0x80U}; // white @ a128 -> 255*128/255 = 128 per channel
    for (U32 i = 0U; i < 16U; ++i) {
        R2D_TEST_CHECK_EQ(ctx, premul[i], expected_premul[i]);
    }

    // --- too-small buffer: rejected, but dimensions are still reported -----
    std::array<U8, 4> tiny{};
    PngImageInfo tinfo{};
    R2D_TEST_CHECK_EQ(ctx, PngDecodeRuntime::decodeRgba8(pngBytes(), std::span<U8>(tiny), tinfo),
                      PngStatus::InsufficientCapacity);
    R2D_TEST_CHECK_EQ(ctx, tinfo.width, 2U);  // caller can size up and retry
    R2D_TEST_CHECK_EQ(ctx, tinfo.height, 2U);

    // --- not a PNG -> NotPng ----------------------------------------------
    const std::array<U8, 8> garbage{1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    PngImageInfo ginfo{};
    R2D_TEST_CHECK_EQ(ctx, PngDecodeRuntime::readInfo(std::span<const U8>(garbage.data(), garbage.size()), ginfo),
                      PngStatus::NotPng);

    // --- empty input -> InvalidInput --------------------------------------
    PngImageInfo einfo{};
    R2D_TEST_CHECK_EQ(ctx, PngDecodeRuntime::readInfo(std::span<const U8>(), einfo), PngStatus::InvalidInput);

    if (ctx.ok()) {
        std::cout << "render2d.ui.png_decode: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
