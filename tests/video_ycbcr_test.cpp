// render2d.ui.video_ycbcr -- HARDWARE YCbCr -> RGB (the GPU color path). Proves the modern
// zero-CPU-convert alternative to VideoColorConvertSystem: an NV12 frame sampled through a
// VkSamplerYcbcrConversion, the YUV->RGB done in fixed-function hardware, cross-checked
// against the CPU reference. Two layers, mirroring the other gated video tests:
//
//   CPU (always runs): input guards -- convert before configure, and configure before
//   initialize both reject cleanly, no device needed.
//
//   GPU (skipped without an ycbcr-capable device): configure for BT.601 limited, upload a
//   flat NV12 color, convert on the GPU, and assert every output pixel matches the CPU
//   VideoColorConvertSystem reference (same VideoColorSpec) within a small tolerance
//   (hardware float vs CPU fixed-point). Then reconfigure for BT.709 and assert (a) it
//   still tracks the CPU BT.709 reference and (b) the two matrices produce visibly
//   different RGB -- i.e. the color-model knob really drives the hardware conversion.

#include <Render2D/UI/Native/UiVideoYcbcrSampler.hpp>
#include <Render2D/UI/System/VideoColorConvertSystem.hpp>

#include "support/TestHarness.hpp"

#include <array>
#include <span>

namespace {

using Render2D::U8;
using Render2D::U32;
using Render2D::I32;
namespace UI = Render2D::UI;

using Convert = UI::VideoColorConvertSystem<Render2D::VulkanNativeProvider, Render2D::Dim2>;

constexpr U32 kW = 8U;
constexpr U32 kH = 8U;
constexpr U32 kChroma = (kW / 2U) * (kH / 2U);
constexpr U32 kRgba = kW * kH * 4U;

// A flat blue-ish frame: constant Y/Cb/Cr, so chroma siting and filtering are irrelevant
// (every chroma sample is identical) and only the matrix/range math is under test.
constexpr U8 kY = 110U;
constexpr U8 kCb = 140U;
constexpr U8 kCr = 90U;

[[nodiscard]] I32 absDiff(U8 a_, U8 b_) noexcept
{
    return a_ > b_ ? static_cast<I32>(a_) - static_cast<I32>(b_) : static_cast<I32>(b_) - static_cast<I32>(a_);
}

// Fill an NV12 buffer (Y plane then interleaved Cb,Cr) with the flat test color.
void fillNv12(std::span<U8> nv12_) noexcept
{
    for (U32 i = 0U; i < kW * kH; ++i) {
        nv12_[i] = kY;
    }
    for (U32 i = 0U; i < kChroma; ++i) {
        nv12_[kW * kH + i * 2U] = kCb;
        nv12_[kW * kH + i * 2U + 1U] = kCr;
    }
}

// The CPU reference RGBA for the flat color under a given spec.
void cpuReference(std::span<U8> out_rgba_, UI::VideoColorSpec spec_) noexcept
{
    std::array<U8, kW * kH> yp{};
    std::array<U8, kChroma> up{};
    std::array<U8, kChroma> vp{};
    for (U8& b : yp) { b = kY; }
    for (U8& b : up) { b = kCb; }
    for (U8& b : vp) { b = kCr; }
    (void)Convert::convertYuv420(std::span<const U8>(yp), std::span<const U8>(up), std::span<const U8>(vp),
                                 kW, kH, kW / 2U, kH / 2U, out_rgba_, spec_);
}

// Convert on the GPU under spec_ and check it matches the CPU reference within tol_; return
// pixel 0's RGB for cross-matrix comparison.
void checkAgainstCpu(
    Render2D::TestSupport::TestContext& ctx_, UI::UiVideoYcbcrSampler& sampler_,
    std::span<const U8> nv12_, UI::VideoColorSpec spec_, I32 tol_, std::array<U8, 3>& out_pixel0_)
{
    R2D_TEST_CHECK_EQ(ctx_, sampler_.configure(kW, kH, spec_), UI::VideoYcbcrStatus::Ok);
    std::array<U8, kRgba> gpu{};
    R2D_TEST_CHECK_EQ(ctx_, sampler_.convert(nv12_, std::span<U8>(gpu)), UI::VideoYcbcrStatus::Ok);

    std::array<U8, kRgba> cpu{};
    cpuReference(std::span<U8>(cpu), spec_);

    // every pixel matches the CPU reference within tolerance; alpha is exactly opaque; the
    // flat input yields a uniform output.
    U32 rgb_out = 0U;
    U32 alpha_bad = 0U;
    U32 nonuniform = 0U;
    for (U32 p = 0U; p < kW * kH; ++p) {
        for (U32 c = 0U; c < 3U; ++c) {
            if (absDiff(gpu[p * 4U + c], cpu[p * 4U + c]) > tol_) {
                ++rgb_out;
            }
            if (gpu[p * 4U + c] != gpu[c]) {
                ++nonuniform;
            }
        }
        if (gpu[p * 4U + 3U] != 255U) {
            ++alpha_bad;
        }
    }
    R2D_TEST_CHECK_EQ(ctx_, rgb_out, 0U);
    R2D_TEST_CHECK_EQ(ctx_, alpha_bad, 0U);
    R2D_TEST_CHECK_EQ(ctx_, nonuniform, 0U);
    out_pixel0_ = {gpu[0], gpu[1], gpu[2]};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // CPU-always: input guards run without a device.
    UI::UiVideoYcbcrSampler sampler;
    std::array<U8, kW * kH * 3U / 2U> nv12{};
    std::array<U8, kRgba> out{};
    R2D_TEST_CHECK_EQ(ctx, sampler.convert(std::span<const U8>(nv12), std::span<U8>(out)),
                      UI::VideoYcbcrStatus::InvalidInput); // not configured
    R2D_TEST_CHECK_EQ(ctx, sampler.configure(kW, kH, UI::VideoColorSpec{}),
                      UI::VideoYcbcrStatus::InvalidInput); // not initialized
    R2D_TEST_CHECK(ctx, !sampler.isInitialized());

    const UI::VideoYcbcrStatus init = sampler.initialize(/*enable_validation=*/true);
    if (init == UI::VideoYcbcrStatus::NoDevice) {
        std::cout << "render2d.ui.video_ycbcr: no ycbcr-capable Vulkan device; GPU test skipped (guards validated)\n";
        return ctx.result();
    }
    R2D_TEST_CHECK_EQ(ctx, init, UI::VideoYcbcrStatus::Ok);

    // odd dimensions rejected (4:2:0 needs even extents)
    R2D_TEST_CHECK_EQ(ctx, sampler.configure(7U, 8U, UI::VideoColorSpec{}), UI::VideoYcbcrStatus::InvalidInput);

    fillNv12(std::span<U8>(nv12));

    // NV12 sampled ycbcr may be unsupported on some devices -> skip the GPU asserts cleanly.
    if (sampler.configure(kW, kH, UI::VideoColorSpec{.matrix = UI::VideoColorMatrix::Bt601,
                                                     .range = UI::VideoColorRange::Limited}) == UI::VideoYcbcrStatus::Unsupported) {
        std::cout << "render2d.ui.video_ycbcr: device lacks NV12 sampled-ycbcr support; skipped\n";
        return ctx.result();
    }

    constexpr I32 kTol = 4; // hardware float vs CPU fixed-point rounding
    std::array<U8, 3> px601{};
    std::array<U8, 3> px709{};
    checkAgainstCpu(ctx, sampler, std::span<const U8>(nv12),
                    UI::VideoColorSpec{.matrix = UI::VideoColorMatrix::Bt601, .range = UI::VideoColorRange::Limited},
                    kTol, px601);
    checkAgainstCpu(ctx, sampler, std::span<const U8>(nv12),
                    UI::VideoColorSpec{.matrix = UI::VideoColorMatrix::Bt709, .range = UI::VideoColorRange::Limited},
                    kTol, px709);

    // the two matrices genuinely differ on the GPU (R and G shift well beyond tolerance).
    R2D_TEST_CHECK(ctx, absDiff(px601[0], px709[0]) >= 5);
    R2D_TEST_CHECK(ctx, absDiff(px601[1], px709[1]) >= 5);

    if (ctx.ok()) {
        std::cout << "render2d.ui.video_ycbcr: NV12 hardware YCbCr->RGB matches CPU reference (BT.601 & BT.709) at "
                  << kW << "x" << kH << "; " << ctx.checks() << " checks\n";
    }
    return ctx.result();
}
