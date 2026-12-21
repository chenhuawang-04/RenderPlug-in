#pragma once

// Render2D::UI -- VideoColorConvertSystem: planar YUV420 -> tightly-packed RGBA8.
//
// "Color conversion as a system" (UI_DESIGN.md §10, batch 3, stage 3). A decoder emits
// YUV (Mp4DecodeRuntime's ring); a sampler wants RGBA. That conversion is pure arithmetic
// on POD bytes, so -- like VideoClockSystem -- it lives here as a stateless, device-free,
// deterministic system: no Vulkan, no allocation, unit-testable against hand-computed RGB.
// It consumes PLAIN plane spans (not the Native VideoFrameView), so the umbrella never
// names a backend type; the host resolves a frame from the ring and passes its planes in.
//
// Doing the convert on the CPU here -- rather than as a GPU shader during upload -- is the
// deliberate, reuse-maximizing choice: the RGBA8 it produces feeds the EXISTING
// UiImageUploadRuntime (RGBA8 -> sampled VkImage) / UiVideoTextureRing and
// ImageBindSystem/VideoBindSystem verbatim, so video needs ZERO new Vulkan or SPIR-V. A
// GPU YCbCr-conversion sampler (sample NV12 directly, convert in hardware) is the modern
// zero-copy alternative and lives behind the gated video path; this CPU system remains the
// portable, no-device reference the whole pipeline is verified against.
//
// COLOR. The conversion is parameterized by a VideoColorSpec: the matrix (ITU-R BT.601 /
// BT.709), the quantization range (limited/studio 16-235 or full 0-255), and the chroma
// upsampling filter (nearest or bilinear). Fixed-point integer coefficients (<<8), alpha
// 255 (opaque). The default spec is BT.601 / limited / nearest -- the classic SD path, so
// callers that pass no spec get the original behavior byte-for-byte. Bilinear chroma is
// left/top-sited (the H.264 horizontal default): a luma pixel maps to chroma coordinate
// px/2, so it box-averages the 1/2/4 neighboring chroma samples by parity, edge-clamped --
// exact at integer luma positions; per-standard sub-pel siting is a future refinement.

#include "Render2D/UI/Component/Media.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

// The YCbCr -> RGB matrix. BT.601 is the SD default; BT.709 the HD default. (Values chosen
// so a default-constructed VideoColorSpec is the original BT.601 path.)
enum class VideoColorMatrix : U32 { Bt601 = 0U, Bt709 = 1U };

// Sample quantization range: Limited/studio (luma 16-235, chroma 16-240) or Full (0-255,
// e.g. JPEG / "full swing").
enum class VideoColorRange : U32 { Limited = 0U, Full = 1U };

// Chroma upsampling: Nearest (pick the co-located chroma sample) or Bilinear (box-average
// neighbors, softer on chroma edges).
enum class VideoChromaFilter : U32 { Nearest = 0U, Bilinear = 1U };

// How to interpret and convert a frame's YUV. Default = BT.601 / limited / nearest.
struct VideoColorSpec {
    VideoColorMatrix matrix = VideoColorMatrix::Bt601;
    VideoColorRange range = VideoColorRange::Limited;
    VideoChromaFilter chroma_filter = VideoChromaFilter::Nearest;
};

template<class Provider, class Dim>
struct VideoColorConvertSystem {
    // Convert one planar YUV420 frame to top-to-bottom RGBA8 (4 bytes/pixel, alpha 255).
    // y_ is width_*height_; u_/v_ are chroma_width_*chroma_height_ with chroma_* =
    // ceil(dim/2). out_rgba8_ must hold >= width_*height_*4 bytes (else
    // InsufficientCapacity). spec_ selects matrix/range/chroma filter (default BT.601
    // limited nearest). read_count / write_count = pixels converted.
    static SystemResult convertYuv420(
        std::span<const U8> y_,
        std::span<const U8> u_,
        std::span<const U8> v_,
        U32 width_,
        U32 height_,
        U32 chroma_width_,
        U32 chroma_height_,
        std::span<U8> out_rgba8_,
        VideoColorSpec spec_ = {}) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize pixels = static_cast<Usize>(width_) * static_cast<Usize>(height_);
            if (width_ == 0U || height_ == 0U || !isSystemResultCountRepresentable(pixels)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const U32 expect_cw = (width_ + 1U) / 2U;
            const U32 expect_ch = (height_ + 1U) / 2U;
            const Usize chroma = static_cast<Usize>(chroma_width_) * static_cast<Usize>(chroma_height_);
            if (chroma_width_ < expect_cw || chroma_height_ < expect_ch ||
                y_.size() < pixels || u_.size() < chroma || v_.size() < chroma) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_rgba8_.size() < pixels * 4U) {
                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = 0U};
            }

            const U8* const yp = y_.data();
            const U8* const up = u_.data();
            const U8* const vp = v_.data();
            U8* const out = out_rgba8_.data();
            const Coeffs k = coeffsFor(spec_.matrix, spec_.range);
            const bool bilinear = spec_.chroma_filter == VideoChromaFilter::Bilinear;

            for (U32 py = 0U; py < height_; ++py) {
                for (U32 px = 0U; px < width_; ++px) {
                    U8 us = 0U;
                    U8 vs = 0U;
                    sampleChroma(up, vp, chroma_width_, chroma_height_, px, py, bilinear, us, vs);
                    const I32 c = k.luma * (static_cast<I32>(yp[static_cast<Usize>(py) * width_ + px]) - k.y_offset);
                    const I32 d = static_cast<I32>(us) - 128;
                    const I32 e = static_cast<I32>(vs) - 128;
                    const Usize o = (static_cast<Usize>(py) * width_ + px) * 4U;
                    out[o + 0U] = clamp8((c + k.r_v * e + 128) >> 8);
                    out[o + 1U] = clamp8((c - k.g_u * d - k.g_v * e + 128) >> 8);
                    out[o + 2U] = clamp8((c + k.b_u * d + 128) >> 8);
                    out[o + 3U] = 255U;
                }
            }
            const auto n = static_cast<U32>(pixels);
            return {.code = SystemStatusCode::Ok, .read_count = n, .write_count = n};
        }
    }

private:
    // Fixed-point (<<8) YCbCr->RGB coefficients: luma gain, luma black offset, and the
    // Cr->R, Cb->G, Cr->G, Cb->B weights. R = luma*(Y-off) + r_v*(V-128); G = ... - g_u*(U-128)
    // - g_v*(V-128); B = ... + b_u*(U-128); all + 128 then >> 8.
    struct Coeffs {
        I32 luma;
        I32 y_offset;
        I32 r_v;
        I32 g_u;
        I32 g_v;
        I32 b_u;
    };

    // The four standard coefficient sets. Limited scales luma by 255/219 (=298/256) and
    // offsets black by 16; full passes luma through (256/256) with no offset.
    [[nodiscard]] static constexpr Coeffs coeffsFor(VideoColorMatrix matrix_, VideoColorRange range_) noexcept
    {
        const bool full = range_ == VideoColorRange::Full;
        const I32 luma = full ? 256 : 298;
        const I32 y_offset = full ? 0 : 16;
        if (matrix_ == VideoColorMatrix::Bt709) {
            return full ? Coeffs{.luma = luma, .y_offset = y_offset, .r_v = 403, .g_u = 48, .g_v = 120, .b_u = 475}
                        : Coeffs{.luma = luma, .y_offset = y_offset, .r_v = 459, .g_u = 55, .g_v = 136, .b_u = 541};
        }
        return full ? Coeffs{.luma = luma, .y_offset = y_offset, .r_v = 359, .g_u = 88, .g_v = 183, .b_u = 454}
                    : Coeffs{.luma = luma, .y_offset = y_offset, .r_v = 409, .g_u = 100, .g_v = 208, .b_u = 516};
    }

    // Sample the U/V planes for luma pixel (px_, py_). Nearest picks the co-located sample
    // (px/2, py/2); bilinear box-averages the up-to-4 neighbors -- with left/top siting a
    // luma pixel sits at chroma coord px/2, so odd coordinates land halfway between two
    // chroma samples and even ones exactly on one. cx1/cy1 fold to cx0/cy0 for even
    // coordinates and clamp at the right/bottom edge, so the 4-tap form covers every case.
    static void sampleChroma(
        const U8* u_, const U8* v_, U32 cw_, U32 ch_, U32 px_, U32 py_, bool bilinear_,
        U8& out_u_, U8& out_v_) noexcept
    {
        const U32 cx0 = px_ / 2U;
        const U32 cy0 = py_ / 2U;
        if (!bilinear_) {
            const Usize i = static_cast<Usize>(cy0) * cw_ + cx0;
            out_u_ = u_[i];
            out_v_ = v_[i];
            return;
        }
        const U32 cx1 = ((px_ & 1U) != 0U && cx0 + 1U < cw_) ? cx0 + 1U : cx0;
        const U32 cy1 = ((py_ & 1U) != 0U && cy0 + 1U < ch_) ? cy0 + 1U : cy0;
        const Usize i00 = static_cast<Usize>(cy0) * cw_ + cx0;
        const Usize i01 = static_cast<Usize>(cy0) * cw_ + cx1;
        const Usize i10 = static_cast<Usize>(cy1) * cw_ + cx0;
        const Usize i11 = static_cast<Usize>(cy1) * cw_ + cx1;
        out_u_ = static_cast<U8>((static_cast<U32>(u_[i00]) + u_[i01] + u_[i10] + u_[i11] + 2U) / 4U);
        out_v_ = static_cast<U8>((static_cast<U32>(v_[i00]) + v_[i01] + v_[i10] + v_[i11] + 2U) / 4U);
    }

    // Saturate a signed intermediate to an 8-bit channel.
    [[nodiscard]] static U8 clamp8(I32 v_) noexcept
    {
        if (v_ < 0) {
            return 0U;
        }
        if (v_ > 255) {
            return 255U;
        }
        return static_cast<U8>(v_);
    }
};

} // namespace Render2D::UI
