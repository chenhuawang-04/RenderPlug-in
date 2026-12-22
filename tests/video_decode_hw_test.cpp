// render2d.ui.video_decode_hw -- REAL H.264 hardware decode via Vulkan Video
// (Native/VulkanVideoDecodeRuntime.hpp), the drop-in behind the synthetic codec seam.
//
// This proves the whole real-decoder path end to end on the GPU, with NO ffmpeg and
// NO reference decoder to trust: the H264TestStream builder emits a REAL H.264 IDR
// access unit whose macroblocks are all I_PCM (raw samples, deblocking disabled), so
// the hardware-decoded picture must equal the bytes we wrote -- BYTE FOR BYTE. The
// test:
//   1. brings up a video-decode device (skips cleanly if none -- pass-without-a-GPU),
//   2. sizes the coded picture to the device's min coded extent (MB-aligned),
//   3. builds SPS/PPS/IDR-I_PCM planes with a known pattern,
//   4. parses them back with the same H264Parser the runtime feeds Vulkan Video,
//   5. configures + decodes + reads back NV12, and
//   6. asserts every Y and interleaved CbCr byte matches the source planes.
//
// A green run WITH a device means the Intel/AMD/NVIDIA video engine decoded our
// bitstream correctly through the exact StdVideoH264* translation the pipeline uses.

#include <Render2D/UI/Native/H264Bitstream.hpp>
#include <Render2D/UI/Native/Mp4DecodeRuntime.hpp>
#include <Render2D/UI/Native/VulkanVideoDecodeRuntime.hpp>
#include <Render2D/UI/UI.hpp>

#include "H264TestStream.hpp"
#include "support/TestHarness.hpp"

#include <array>
#include <span>

namespace {

using Render2D::U32;
using Render2D::U8;
using Render2D::Usize;
namespace UI = Render2D::UI;
namespace T = Render2D::UITest;

// The downstream the decoded frame feeds -- the SAME systems the synthetic decode path
// uses (render2d.ui.video_decode), instantiated on the real render domain so this test
// proves a genuine hardware frame drives them identically.
using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Decode = UI::Mp4DecodeRuntime<Provider, Dim>;
using Convert = UI::VideoColorConvertSystem<Provider, Dim>;

// Big scratch buffers kept off the stack (planes + bitstream for up to 128x128).
constexpr U32 kMaxDim = 128U;
std::array<U8, kMaxDim * kMaxDim> g_y{};
std::array<U8, (kMaxDim / 2U) * (kMaxDim / 2U)> g_u{};
std::array<U8, (kMaxDim / 2U) * (kMaxDim / 2U)> g_v{};
std::array<U8, 200000> g_slice_rbsp{};
std::array<U8, 210000> g_slice_nal{};
std::array<U8, 210016> g_slice_annexb{};
std::array<U8, kMaxDim * kMaxDim * 3U> g_readback{};

// Downstream scratch: I420 chroma deinterleaved from the NV12 readback, a one-frame ring
// arena, and two RGBA outputs (hardware-derived vs. converted straight from the source).
std::array<U8, (kMaxDim / 2U) * (kMaxDim / 2U)> g_u_de{};
std::array<U8, (kMaxDim / 2U) * (kMaxDim / 2U)> g_v_de{};
std::array<U8, kMaxDim * kMaxDim + 2U * (kMaxDim / 2U) * (kMaxDim / 2U)> g_ring_arena{};
std::array<U8, kMaxDim * kMaxDim * 4U> g_rgba{};
std::array<U8, kMaxDim * kMaxDim * 4U> g_rgba_ref{};

[[nodiscard]] U32 align16(U32 v_) noexcept { return (v_ + 15U) & ~15U; }

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    UI::VulkanVideoDecodeRuntime decoder;
    const UI::VideoHwStatus init = decoder.initialize(/*enable_validation=*/true);
    if (init == UI::VideoHwStatus::NoDevice) {
        std::cout << "render2d.ui.video_decode_hw: no Vulkan video-decode device; skipped\n";
        return ctx.result(); // pass-without-a-GPU contract
    }
    R2D_TEST_CHECK_EQ(ctx, init, UI::VideoHwStatus::Ok);

    UI::VideoHwDecodeCaps caps{};
    const UI::VideoHwStatus qc = decoder.queryH264Caps(100U, caps);
    if (qc == UI::VideoHwStatus::Unsupported) {
        std::cout << "render2d.ui.video_decode_hw: H.264 High decode unsupported here; skipped\n";
        return ctx.result();
    }
    R2D_TEST_CHECK_EQ(ctx, qc, UI::VideoHwStatus::Ok);

    // Coded size: at least 64x64 (several MBs -- tiny single-MB pictures are a weak
    // spot on some HW), MB-aligned, >= the device minimum, capped for buffers.
    U32 w = align16(caps.min_width < 64U ? 64U : caps.min_width);
    U32 h = align16(caps.min_height < 64U ? 64U : caps.min_height);
    if (w > kMaxDim || h > kMaxDim || w > caps.max_width || h > caps.max_height) {
        std::cout << "render2d.ui.video_decode_hw: device min coded extent too large for the test; skipped\n";
        return ctx.result();
    }
    const U32 cw = w / 2U;
    const U32 ch = h / 2U;

    // Known plane pattern (distinct per plane so a plane swap would be caught).
    for (U32 y = 0U; y < h; ++y) {
        for (U32 x = 0U; x < w; ++x) {
            g_y[static_cast<Usize>(y) * w + x] = static_cast<U8>((x * 3U + y * 5U + 17U) & 0xFFU);
        }
    }
    for (U32 y = 0U; y < ch; ++y) {
        for (U32 x = 0U; x < cw; ++x) {
            g_u[static_cast<Usize>(y) * cw + x] = static_cast<U8>((x * 2U + y * 9U + 40U) & 0xFFU);
            g_v[static_cast<Usize>(y) * cw + x] = static_cast<U8>((x * 5U + y * 3U + 200U) & 0xFFU);
        }
    }

    // Build + parse SPS.
    std::array<U8, 64> sps_rbsp{};
    T::BitWriter spw{std::span<U8>(sps_rbsp)};
    T::SpsParams sp;
    sp.profile_idc = 100U;
    sp.width_in_mbs = w / 16U;
    sp.height_in_map_units = h / 16U;
    T::buildSpsRbsp(spw, sp);
    std::array<U8, 80> sps_nal{};
    const Usize sps_nl = T::buildNal(3U, UI::kH264NalSps, spw.bytes(), std::span<U8>(sps_nal));
    UI::H264Sps sps{};
    R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parseSps(std::span<const U8>(sps_nal.data() + 1U, sps_nl - 1U), sps),
                      UI::H264Status::Ok);

    // Build + parse PPS.
    std::array<U8, 48> pps_rbsp{};
    T::BitWriter ppw{std::span<U8>(pps_rbsp)};
    T::buildPpsRbsp(ppw, T::PpsParams{});
    std::array<U8, 64> pps_nal{};
    const Usize pps_nl = T::buildNal(3U, UI::kH264NalPps, ppw.bytes(), std::span<U8>(pps_nal));
    UI::H264Pps pps{};
    R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parsePps(std::span<const U8>(pps_nal.data() + 1U, pps_nl - 1U), pps),
                      UI::H264Status::Ok);

    // Build IDR I_PCM slice, parse its header.
    T::BitWriter isw{std::span<U8>(g_slice_rbsp)};
    T::buildIdrPcmSliceRbsp(isw, w, h, std::span<const U8>(g_y), std::span<const U8>(g_u), std::span<const U8>(g_v));
    const Usize slice_nl = T::buildNal(3U, UI::kH264NalSliceIdr, isw.bytes(), std::span<U8>(g_slice_nal));
    UI::H264SliceHeader slice{};
    R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parseSliceHeader(UI::kH264NalSliceIdr, 3U,
                          std::span<const U8>(g_slice_nal.data() + 1U, slice_nl - 1U), sps, pps, slice),
                      UI::H264Status::Ok);
    const Usize annexb_len = T::prefixStartCode3(std::span<const U8>(g_slice_nal.data(), slice_nl), std::span<U8>(g_slice_annexb));

    // Configure + decode + readback.
    const UI::VideoHwStatus cfg = decoder.configureH264(sps, pps, w, h);
    if (cfg == UI::VideoHwStatus::Unsupported || cfg == UI::VideoHwStatus::DeviceError) {
        std::cout << "render2d.ui.video_decode_hw: driver rejected H.264 video session config (status "
                  << static_cast<U32>(cfg) << "); skipped\n";
        return ctx.result();
    }
    R2D_TEST_CHECK_EQ(ctx, cfg, UI::VideoHwStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx, decoder.decodeIdrFrame(slice, std::span<const U8>(g_slice_annexb.data(), annexb_len)),
                      UI::VideoHwStatus::Ok);

    const VkDeviceSize total = static_cast<VkDeviceSize>(w) * h + static_cast<VkDeviceSize>(cw) * ch * 2U;
    R2D_TEST_CHECK_EQ(ctx, decoder.readbackNv12(std::span<U8>(g_readback.data(), total)), UI::VideoHwStatus::Ok);

    // Pixel-exact verification: Y plane, then interleaved CbCr.
    U32 y_mismatch = 0U;
    for (U32 i = 0U; i < w * h; ++i) {
        if (g_readback[i] != g_y[i]) {
            ++y_mismatch;
        }
    }
    R2D_TEST_CHECK_EQ(ctx, y_mismatch, 0U);

    U32 uv_mismatch = 0U;
    const Usize y_bytes = static_cast<Usize>(w) * h;
    for (U32 i = 0U; i < cw * ch; ++i) {
        if (g_readback[y_bytes + static_cast<Usize>(i) * 2U] != g_u[i]) {
            ++uv_mismatch;
        }
        if (g_readback[y_bytes + static_cast<Usize>(i) * 2U + 1U] != g_v[i]) {
            ++uv_mismatch;
        }
    }
    R2D_TEST_CHECK_EQ(ctx, uv_mismatch, 0U);

    // The real GPU NV12 output now flows through the IDENTICAL downstream the synthetic
    // decode uses: deinterleave to I420, store() into the decoded-frame ring, resolve, and
    // convert to RGBA via VideoColorConvertSystem. Deinterleave FROM THE READBACK (not the
    // source planes), so a wrong NV12 layout or a broken split would diverge from the
    // source-plane conversion below -- this covers the deinterleave + ring + resolve chain.
    const Usize c_pixels = static_cast<Usize>(cw) * ch;
    for (U32 i = 0U; i < cw * ch; ++i) {
        g_u_de[i] = g_readback[y_bytes + static_cast<Usize>(i) * 2U];
        g_v_de[i] = g_readback[y_bytes + static_cast<Usize>(i) * 2U + 1U];
    }

    Decode ring;
    std::array<Decode::Frame, 1> ring_slots{};
    ring.initialize(std::span<U8>(g_ring_arena), std::span<Decode::Frame>(ring_slots));
    UI::VideoFrameRef ref{};
    R2D_TEST_CHECK_EQ(ctx, ring.store(0U, w, h,
                          std::span<const U8>(g_readback.data(), y_bytes),
                          std::span<const U8>(g_u_de.data(), c_pixels),
                          std::span<const U8>(g_v_de.data(), c_pixels), ref),
                      UI::VideoDecodeStatus::Ok);
    UI::VideoFrameView view{};
    R2D_TEST_CHECK_EQ(ctx, ring.resolve(ref, view), UI::VideoDecodeStatus::Ok);

    // convert the hardware-derived frame, then independently the KNOWN source planes; the
    // two RGBA images must be byte-identical (readback == source, so the whole chain is
    // pixel-faithful), and alpha is opaque.
    const Render2D::SystemResult cvt = Convert::convertYuv420(view.y, view.u, view.v,
        view.width, view.height, view.chroma_width, view.chroma_height,
        std::span<U8>(g_rgba.data(), y_bytes * 4U));
    R2D_TEST_CHECK_EQ(ctx, cvt.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, cvt.write_count, static_cast<U32>(y_bytes));
    R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(
                          std::span<const U8>(g_y.data(), y_bytes),
                          std::span<const U8>(g_u.data(), c_pixels),
                          std::span<const U8>(g_v.data(), c_pixels),
                          w, h, cw, ch, std::span<U8>(g_rgba_ref.data(), y_bytes * 4U)).code,
                      Render2D::SystemStatusCode::Ok);
    U32 rgba_mismatch = 0U;
    for (Usize i = 0U; i < y_bytes * 4U; ++i) {
        if (g_rgba[i] != g_rgba_ref[i]) {
            ++rgba_mismatch;
        }
    }
    R2D_TEST_CHECK_EQ(ctx, rgba_mismatch, 0U);
    R2D_TEST_CHECK_EQ(ctx, g_rgba[3], 255U); // opaque alpha, i.e. convert actually ran

    if (ctx.ok()) {
        std::cout << "render2d.ui.video_decode_hw: real H.264 I_PCM decoded on GPU at "
                  << w << "x" << h << "; NV12 readback matches source exactly and drives "
                     "store()->VideoColorConvertSystem->RGBA identically to the synthetic path ("
                  << ctx.checks() << " checks)\n";
    }
    return ctx.result();
}
