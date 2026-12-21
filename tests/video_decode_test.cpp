// render2d.ui.video_decode -- the decode/convert/bind half of the video pipeline,
// device-free (UI_DESIGN.md §10, batch 3, stages 2-3). Four pure/CPU pieces, each
// verifiable without a codec or a GPU:
//
//   Mp4DecodeRuntime        -- the decoded-frame RING: generation-validated handles,
//                              ring-hit de-dup, oldest-first eviction, and the
//                              deterministic synthetic YUV420 the (future) real codec
//                              drops in for. Synth values are recomputed here exactly.
//   VideoDecodeSystem       -- the pure-POD planner: one request per ready, non-stopped
//                              row, carrying the clock's current_frame.
//   VideoColorConvertSystem -- YUV420 -> RGBA8 (BT.601), checked against hand-computed
//                              black/white and pure-red pixels.
//   VideoBindSystem         -- stamps a ready row's frame texture onto the core Sprite.
//
// Then a device-free end-to-end: clock -> plan -> decode -> convert -> (simulated upload)
// -> bind, proving the stages compose into one frame on a Sprite without a device.

#include <Render2D/UI/Native/Mp4DecodeRuntime.hpp>
#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Sprite.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U8;
using Render2D::U32;
using Render2D::SystemStatusCode;
namespace UI = Render2D::UI;

using V = UI::VideoMp4<Provider, Dim>;
using Sprite = Render2D::Sprite<Provider, Dim>;
using Decode = UI::Mp4DecodeRuntime<Provider, Dim>;
using DecodeSystem = UI::VideoDecodeSystem<Provider, Dim>;
using Convert = UI::VideoColorConvertSystem<Provider, Dim>;
using BindSystem = UI::VideoBindSystem<Provider, Dim>;
using Clock = UI::VideoClockSystem<Provider, Dim>;

V mkReady(U32 frame_count, U32 cur, float pos, float dur, float fps, U32 state) noexcept
{
    V v{};
    v.source_id = 1U;
    v.frame_count = frame_count;
    v.current_frame = cur;
    v.playback_pos_s = pos;
    v.duration_s = dur;
    v.fps = fps;
    v.play_state = state;
    v.load_state = UI::kVideoReady;
    return v;
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- Mp4DecodeRuntime: ring handles, synthetic pixels, hit/evict --------------------
    {
        std::array<U8, 64> arena{};
        std::array<Decode::Frame, 2> slots{};
        Decode ring;
        ring.initialize(std::span<U8>(arena), std::span<Decode::Frame>(slots));
        R2D_TEST_CHECK(ctx, ring.isInitialized());
        R2D_TEST_CHECK_EQ(ctx, ring.capacityFrames(), 2U);

        // decode frame 0 of a 4x2 video, sample seed byte 5
        const std::array<U8, 1> sample{{5U}};
        UI::VideoFrameRef ref0{};
        R2D_TEST_CHECK_EQ(ctx, ring.decode(0U, 4U, 2U, std::span<const U8>(sample), ref0), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK(ctx, !UI::isNullVideoFrameRef(ref0));
        R2D_TEST_CHECK_EQ(ctx, ring.liveCount(), 1U);
        R2D_TEST_CHECK(ctx, ring.contains(0U));
        R2D_TEST_CHECK(ctx, !ring.contains(1U));

        // resolve + verify synthesized YUV420 against the documented formula
        UI::VideoFrameView view{};
        R2D_TEST_CHECK_EQ(ctx, ring.resolve(ref0, view), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK_EQ(ctx, view.width, 4U);
        R2D_TEST_CHECK_EQ(ctx, view.height, 2U);
        R2D_TEST_CHECK_EQ(ctx, view.chroma_width, 2U);
        R2D_TEST_CHECK_EQ(ctx, view.chroma_height, 1U);
        // Y[py*w+px] = frame_index + seed + px*2 + py*3 ; frame 0, seed 5
        R2D_TEST_CHECK_EQ(ctx, view.y[0], 5U);
        R2D_TEST_CHECK_EQ(ctx, view.y[3], 11U);
        R2D_TEST_CHECK_EQ(ctx, view.y[4], 8U);   // py=1,px=0 -> 5+3
        R2D_TEST_CHECK_EQ(ctx, view.y[7], 14U);  // py=1,px=3 -> 5+6+3
        R2D_TEST_CHECK_EQ(ctx, view.u[0], 0x80U);
        R2D_TEST_CHECK_EQ(ctx, view.u[1], 0x81U);
        R2D_TEST_CHECK_EQ(ctx, view.v[0], 0x80U);

        // ring HIT: same frame re-decodes nothing, same generation, no new live slot
        UI::VideoFrameRef ref0b{};
        R2D_TEST_CHECK_EQ(ctx, ring.decode(0U, 4U, 2U, std::span<const U8>(sample), ref0b), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK_EQ(ctx, ref0b.id, ref0.id);
        R2D_TEST_CHECK_EQ(ctx, ref0b.generation, ref0.generation);
        R2D_TEST_CHECK_EQ(ctx, ring.liveCount(), 1U);

        // fill the ring, then force eviction of the oldest (frame 0)
        UI::VideoFrameRef ref1{};
        R2D_TEST_CHECK_EQ(ctx, ring.decode(1U, 4U, 2U, std::span<const U8>(sample), ref1), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK_EQ(ctx, ring.liveCount(), 2U);
        UI::VideoFrameRef ref2{};
        R2D_TEST_CHECK_EQ(ctx, ring.decode(2U, 4U, 2U, std::span<const U8>(sample), ref2), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK(ctx, !ring.contains(0U)); // evicted
        R2D_TEST_CHECK(ctx, ring.contains(1U));
        R2D_TEST_CHECK(ctx, ring.contains(2U));

        // the evicted frame's old handle is now stale
        UI::VideoFrameView stale{};
        R2D_TEST_CHECK_EQ(ctx, ring.resolve(ref0, stale), UI::VideoDecodeStatus::StaleHandle);
        // a null / out-of-range handle is NotFound
        R2D_TEST_CHECK_EQ(ctx, ring.resolve(UI::VideoFrameRef{.id = 0U, .generation = 0U}, stale),
                          UI::VideoDecodeStatus::NotFound);
        // mismatched dimensions are rejected (the ring is uniform)
        UI::VideoFrameRef bad{};
        R2D_TEST_CHECK_EQ(ctx, ring.decode(3U, 8U, 8U, std::span<const U8>(sample), bad),
                          UI::VideoDecodeStatus::InvalidInput);
    }

    // --- Mp4DecodeRuntime: guard paths (oversized dims, no slots, arena too small) ------
    {
        const std::array<U8, 1> s{{0U}};
        UI::VideoFrameRef ref{};

        // dims > u16 are rejected before any allocation (overflow guard), fresh ring
        std::array<U8, 16> arena_a{};
        std::array<Decode::Frame, 1> slot_a{};
        Decode ring_a;
        ring_a.initialize(std::span<U8>(arena_a), std::span<Decode::Frame>(slot_a));
        R2D_TEST_CHECK_EQ(ctx, ring_a.decode(0U, 70000U, 4U, std::span<const U8>(s), ref),
                          UI::VideoDecodeStatus::InvalidInput);
        R2D_TEST_CHECK_EQ(ctx, ring_a.decode(0U, 4U, 70000U, std::span<const U8>(s), ref),
                          UI::VideoDecodeStatus::InvalidInput);

        // zero frame slots -> OutOfSlots
        std::array<Decode::Frame, 0> no_slots{};
        Decode ring_b;
        ring_b.initialize(std::span<U8>(arena_a), std::span<Decode::Frame>(no_slots));
        R2D_TEST_CHECK_EQ(ctx, ring_b.decode(0U, 4U, 2U, std::span<const U8>(s), ref),
                          UI::VideoDecodeStatus::OutOfSlots);

        // arena too small for one 4x2 frame (needs 12 bytes, given 4) -> OutOfArena
        std::array<U8, 4> small_arena{};
        std::array<Decode::Frame, 1> slot_c{};
        Decode ring_c;
        ring_c.initialize(std::span<U8>(small_arena), std::span<Decode::Frame>(slot_c));
        R2D_TEST_CHECK_EQ(ctx, ring_c.decode(0U, 4U, 2U, std::span<const U8>(s), ref),
                          UI::VideoDecodeStatus::OutOfArena);
        // ...and the failed first decode left the ring usable: a fitting frame now decodes
        std::array<U8, 16> ok_arena{};
        ring_c.initialize(std::span<U8>(ok_arena), std::span<Decode::Frame>(slot_c));
        R2D_TEST_CHECK_EQ(ctx, ring_c.decode(0U, 4U, 2U, std::span<const U8>(s), ref),
                          UI::VideoDecodeStatus::Ok);
    }

    // --- Mp4DecodeRuntime::store(): the backend-agnostic seam for external I420 ----------
    // The real hardware decoder (VulkanVideoDecodeRuntime) deinterleaves its NV12 output to
    // I420 and calls store(); the frame must land in the SAME ring, resolve identically, and
    // coexist with synthetic decode() frames. (The real GPU round-trip is proven separately
    // in render2d.ui.video_decode_hw; here we verify the ring seam itself, device-free.)
    {
        std::array<U8, 64> arena{};
        std::array<Decode::Frame, 2> slots{};
        Decode ring;
        ring.initialize(std::span<U8>(arena), std::span<Decode::Frame>(slots));

        // a known 4x2 I420 frame, distinct per plane so a plane swap/misorder is caught
        const std::array<U8, 8> y{{10U, 11U, 12U, 13U, 14U, 15U, 16U, 17U}};
        const std::array<U8, 2> u{{200U, 201U}};
        const std::array<U8, 2> v{{50U, 51U}};

        UI::VideoFrameRef ref{};
        R2D_TEST_CHECK_EQ(ctx, ring.store(0U, 4U, 2U, std::span<const U8>(y), std::span<const U8>(u),
                              std::span<const U8>(v), ref), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK(ctx, !UI::isNullVideoFrameRef(ref));
        R2D_TEST_CHECK_EQ(ctx, ring.liveCount(), 1U);

        // resolve returns the stored planes verbatim (byte-for-byte, in order)
        UI::VideoFrameView view{};
        R2D_TEST_CHECK_EQ(ctx, ring.resolve(ref, view), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK_EQ(ctx, view.width, 4U);
        R2D_TEST_CHECK_EQ(ctx, view.height, 2U);
        R2D_TEST_CHECK_EQ(ctx, view.chroma_width, 2U);
        R2D_TEST_CHECK_EQ(ctx, view.chroma_height, 1U);
        for (U32 i = 0U; i < 8U; ++i) { R2D_TEST_CHECK_EQ(ctx, view.y[i], y[i]); }
        for (U32 i = 0U; i < 2U; ++i) { R2D_TEST_CHECK_EQ(ctx, view.u[i], u[i]); }
        for (U32 i = 0U; i < 2U; ++i) { R2D_TEST_CHECK_EQ(ctx, view.v[i], v[i]); }

        // ring HIT: storing the same frame again returns the existing handle, no rewrite
        UI::VideoFrameRef ref_b{};
        R2D_TEST_CHECK_EQ(ctx, ring.store(0U, 4U, 2U, std::span<const U8>(y), std::span<const U8>(u),
                              std::span<const U8>(v), ref_b), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK_EQ(ctx, ref_b.id, ref.id);
        R2D_TEST_CHECK_EQ(ctx, ref_b.generation, ref.generation);
        R2D_TEST_CHECK_EQ(ctx, ring.liveCount(), 1U);

        // store() and decode() share ONE ring: a synthetic frame fills the second slot and
        // leaves the stored frame untouched
        const std::array<U8, 1> sample{{5U}};
        UI::VideoFrameRef ref_syn{};
        R2D_TEST_CHECK_EQ(ctx, ring.decode(1U, 4U, 2U, std::span<const U8>(sample), ref_syn),
                          UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK_EQ(ctx, ring.liveCount(), 2U);
        R2D_TEST_CHECK(ctx, ring.contains(0U));
        R2D_TEST_CHECK(ctx, ring.contains(1U));
        UI::VideoFrameView v0{};
        R2D_TEST_CHECK_EQ(ctx, ring.resolve(ref, v0), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK_EQ(ctx, v0.y[0], 10U);
        R2D_TEST_CHECK_EQ(ctx, v0.u[0], 200U);
        R2D_TEST_CHECK_EQ(ctx, v0.v[0], 50U);

        // a third store evicts the oldest (frame 0) and stales its outstanding handle
        UI::VideoFrameRef ref2{};
        R2D_TEST_CHECK_EQ(ctx, ring.store(2U, 4U, 2U, std::span<const U8>(y), std::span<const U8>(u),
                              std::span<const U8>(v), ref2), UI::VideoDecodeStatus::Ok);
        R2D_TEST_CHECK(ctx, !ring.contains(0U));
        UI::VideoFrameView stale{};
        R2D_TEST_CHECK_EQ(ctx, ring.resolve(ref, stale), UI::VideoDecodeStatus::StaleHandle);

        // plane spans smaller than the frame requires -> InvalidInput, each plane guarded,
        // and a rejected store leaves the ring empty/usable
        std::array<U8, 64> arena2{};
        std::array<Decode::Frame, 1> slot2{};
        Decode ring2;
        ring2.initialize(std::span<U8>(arena2), std::span<Decode::Frame>(slot2));
        const std::array<U8, 7> y_short{};
        const std::array<U8, 1> c_short{};
        UI::VideoFrameRef bad{};
        R2D_TEST_CHECK_EQ(ctx, ring2.store(0U, 4U, 2U, std::span<const U8>(y_short), std::span<const U8>(u),
                              std::span<const U8>(v), bad), UI::VideoDecodeStatus::InvalidInput);
        R2D_TEST_CHECK_EQ(ctx, ring2.store(0U, 4U, 2U, std::span<const U8>(y), std::span<const U8>(c_short),
                              std::span<const U8>(v), bad), UI::VideoDecodeStatus::InvalidInput);
        R2D_TEST_CHECK_EQ(ctx, ring2.store(0U, 4U, 2U, std::span<const U8>(y), std::span<const U8>(u),
                              std::span<const U8>(c_short), bad), UI::VideoDecodeStatus::InvalidInput);
        R2D_TEST_CHECK_EQ(ctx, ring2.liveCount(), 0U);
        R2D_TEST_CHECK_EQ(ctx, ring2.store(0U, 4U, 2U, std::span<const U8>(y), std::span<const U8>(u),
                              std::span<const U8>(v), bad), UI::VideoDecodeStatus::Ok);
    }

    // --- VideoColorConvertSystem: YUV420 -> RGBA8 (BT.601) -----------------------------
    {
        // 2x2, single chroma sample: Y black/white alternating, neutral chroma
        const std::array<U8, 4> y_bw{{16U, 235U, 16U, 235U}};
        const std::array<U8, 1> u_neutral{{128U}};
        const std::array<U8, 1> v_neutral{{128U}};
        std::array<U8, 16> rgba{};
        const Render2D::SystemResult r = Convert::convertYuv420(
            std::span<const U8>(y_bw), std::span<const U8>(u_neutral), std::span<const U8>(v_neutral),
            2U, 2U, 1U, 1U, std::span<U8>(rgba));
        R2D_TEST_CHECK_EQ(ctx, r.code, SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 4U);
        // pixel 0 black, pixel 1 white, alpha opaque
        R2D_TEST_CHECK_EQ(ctx, rgba[0], 0U);
        R2D_TEST_CHECK_EQ(ctx, rgba[1], 0U);
        R2D_TEST_CHECK_EQ(ctx, rgba[2], 0U);
        R2D_TEST_CHECK_EQ(ctx, rgba[3], 255U);
        R2D_TEST_CHECK_EQ(ctx, rgba[4], 255U);
        R2D_TEST_CHECK_EQ(ctx, rgba[5], 255U);
        R2D_TEST_CHECK_EQ(ctx, rgba[6], 255U);
        R2D_TEST_CHECK_EQ(ctx, rgba[7], 255U);

        // pure red: Y 81, U 90, V 240 -> (255,0,0)
        const std::array<U8, 4> y_red{{81U, 81U, 81U, 81U}};
        const std::array<U8, 1> u_red{{90U}};
        const std::array<U8, 1> v_red{{240U}};
        std::array<U8, 16> rgba_red{};
        const Render2D::SystemResult rr = Convert::convertYuv420(
            std::span<const U8>(y_red), std::span<const U8>(u_red), std::span<const U8>(v_red),
            2U, 2U, 1U, 1U, std::span<U8>(rgba_red));
        R2D_TEST_CHECK_EQ(ctx, rr.code, SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, rgba_red[0], 255U);
        R2D_TEST_CHECK_EQ(ctx, rgba_red[1], 0U);
        R2D_TEST_CHECK_EQ(ctx, rgba_red[2], 0U);

        // too-small output -> InsufficientCapacity; zero dims -> InvalidInput
        std::array<U8, 4> tiny{};
        R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(std::span<const U8>(y_bw), std::span<const U8>(u_neutral),
                              std::span<const U8>(v_neutral), 2U, 2U, 1U, 1U, std::span<U8>(tiny)).code,
                          SystemStatusCode::InsufficientCapacity);
        R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(std::span<const U8>(y_bw), std::span<const U8>(u_neutral),
                              std::span<const U8>(v_neutral), 0U, 2U, 1U, 1U, std::span<U8>(rgba)).code,
                          SystemStatusCode::InvalidInput);
    }

    // --- VideoColorConvertSystem: color spec (BT.709 / full-range / bilinear chroma) ----
    // The default spec (BT.601 limited nearest) is covered above; here we drive the matrix,
    // range, and chroma-filter knobs against hand-computed fixed-point results.
    {
        std::array<U8, 16> rgba{};

        // neutral chroma isolates LUMA scaling. limited scales by 255/219: 1.164*(125-16)
        // = 126.9 -> 127; full passes Y through -> 125.
        const std::array<U8, 4> y125{{125U, 125U, 125U, 125U}};
        const std::array<U8, 1> u_neutral{{128U}};
        const std::array<U8, 1> v_neutral{{128U}};
        R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(std::span<const U8>(y125), std::span<const U8>(u_neutral),
                              std::span<const U8>(v_neutral), 2U, 2U, 1U, 1U, std::span<U8>(rgba),
                              UI::VideoColorSpec{.range = UI::VideoColorRange::Limited}).code,
                          SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, rgba[0], 127U);
        R2D_TEST_CHECK_EQ(ctx, rgba[1], 127U);
        R2D_TEST_CHECK_EQ(ctx, rgba[2], 127U);
        R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(std::span<const U8>(y125), std::span<const U8>(u_neutral),
                              std::span<const U8>(v_neutral), 2U, 2U, 1U, 1U, std::span<U8>(rgba),
                              UI::VideoColorSpec{.range = UI::VideoColorRange::Full}).code,
                          SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, rgba[0], 125U);
        R2D_TEST_CHECK_EQ(ctx, rgba[2], 125U);

        // matrix discriminator: Y=128, U=128, V=170 (a Cr offset) resolves differently
        // under BT.601 vs BT.709 in R and G.
        const std::array<U8, 4> y128{{128U, 128U, 128U, 128U}};
        const std::array<U8, 1> u128{{128U}};
        const std::array<U8, 1> v170{{170U}};
        R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(std::span<const U8>(y128), std::span<const U8>(u128),
                              std::span<const U8>(v170), 2U, 2U, 1U, 1U, std::span<U8>(rgba),
                              UI::VideoColorSpec{.matrix = UI::VideoColorMatrix::Bt601}).code,
                          SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, rgba[0], 197U);
        R2D_TEST_CHECK_EQ(ctx, rgba[1], 96U);
        R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(std::span<const U8>(y128), std::span<const U8>(u128),
                              std::span<const U8>(v170), 2U, 2U, 1U, 1U, std::span<U8>(rgba),
                              UI::VideoColorSpec{.matrix = UI::VideoColorMatrix::Bt709}).code,
                          SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, rgba[0], 206U);
        R2D_TEST_CHECK_EQ(ctx, rgba[1], 108U);

        // chroma filter discriminator: a 4x2 frame with U ramping [120,140] across its two
        // chroma columns. At pixel (1,0), nearest picks column 0 (U=120 -> d=-8 -> B=114);
        // bilinear averages the two columns (U~=130 -> d=2 -> B=134).
        const std::array<U8, 8> y128x8{{128U, 128U, 128U, 128U, 128U, 128U, 128U, 128U}};
        const std::array<U8, 2> u_ramp{{120U, 140U}};
        const std::array<U8, 2> v_flat{{128U, 128U}};
        std::array<U8, 4U * 2U * 4U> rgba42{};
        R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(std::span<const U8>(y128x8), std::span<const U8>(u_ramp),
                              std::span<const U8>(v_flat), 4U, 2U, 2U, 1U, std::span<U8>(rgba42),
                              UI::VideoColorSpec{.chroma_filter = UI::VideoChromaFilter::Nearest}).code,
                          SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, rgba42[(1U * 4U) + 2U], 114U); // pixel (1,0) B
        R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(std::span<const U8>(y128x8), std::span<const U8>(u_ramp),
                              std::span<const U8>(v_flat), 4U, 2U, 2U, 1U, std::span<U8>(rgba42),
                              UI::VideoColorSpec{.chroma_filter = UI::VideoChromaFilter::Bilinear}).code,
                          SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, rgba42[(1U * 4U) + 2U], 134U); // pixel (1,0) B
    }

    // --- VideoDecodeSystem: plan emits one request per ready, non-stopped row ----------
    {
        std::array<V, 5> vids{};
        vids[0] = mkReady(48U, 12U, 0.5F, 2.0F, 24.0F, UI::kVideoPlaying);
        vids[1] = mkReady(48U, 5U, 0.2F, 2.0F, 24.0F, UI::kVideoPaused);
        vids[2] = mkReady(48U, 47U, 2.0F, 2.0F, 24.0F, UI::kVideoStopped); // skipped
        vids[3] = V{};
        vids[3].load_state = UI::kVideoLoading;                            // skipped
        vids[4] = V{};
        vids[4].load_state = UI::kVideoUnloaded;                           // skipped

        std::array<UI::VideoDecodeRequest, 8> reqs{};
        U32 count = 0U;
        const Render2D::SystemResult r = DecodeSystem::plan(
            std::span<const V>(vids), std::span<UI::VideoDecodeRequest>(reqs), count);
        R2D_TEST_CHECK_EQ(ctx, r.code, SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.read_count, 5U);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, count, 2U);
        R2D_TEST_CHECK_EQ(ctx, reqs[0].row, 0U);
        R2D_TEST_CHECK_EQ(ctx, reqs[0].frame_index, 12U);
        R2D_TEST_CHECK_EQ(ctx, reqs[1].row, 1U);
        R2D_TEST_CHECK_EQ(ctx, reqs[1].frame_index, 5U);

        // a too-small request buffer reports the needed count and writes nothing
        std::array<UI::VideoDecodeRequest, 1> one{};
        U32 needed = 0U;
        const Render2D::SystemResult r2 = DecodeSystem::plan(
            std::span<const V>(vids), std::span<UI::VideoDecodeRequest>(one), needed);
        R2D_TEST_CHECK_EQ(ctx, r2.code, SystemStatusCode::InsufficientCapacity);
        R2D_TEST_CHECK_EQ(ctx, needed, 2U);
        R2D_TEST_CHECK_EQ(ctx, r2.write_count, 0U);
    }

    // --- VideoBindSystem: stamp ready rows' texture onto the Sprite --------------------
    {
        std::array<V, 3> vids{};
        vids[0] = V{}; // unloaded -> untouched
        vids[1] = mkReady(48U, 12U, 0.5F, 2.0F, 24.0F, UI::kVideoPlaying);
        vids[1].texture_id = 42U;
        vids[1].texture_generation = 7U;
        vids[2] = V{};
        vids[2].load_state = UI::kVideoFailed; // untouched

        std::array<Sprite, 3> sprites{};
        const Render2D::SystemResult r = BindSystem::run(std::span<const V>(vids), std::span<Sprite>(sprites));
        R2D_TEST_CHECK_EQ(ctx, r.code, SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, sprites[0].texture_id, 0U);
        R2D_TEST_CHECK_EQ(ctx, sprites[1].texture_id, 42U);
        R2D_TEST_CHECK_EQ(ctx, sprites[1].texture_generation, 7U);
        R2D_TEST_CHECK_EQ(ctx, sprites[2].texture_id, 0U);

        std::array<Sprite, 2> short_sprites{};
        R2D_TEST_CHECK_EQ(ctx, BindSystem::run(std::span<const V>(vids), std::span<Sprite>(short_sprites)).code,
                          SystemStatusCode::InvalidInput);
    }

    // --- end-to-end (device-free): clock -> plan -> decode -> convert -> bind -----------
    {
        std::array<U8, 256> arena{};
        std::array<Decode::Frame, 4> slots{};
        Decode ring;
        ring.initialize(std::span<U8>(arena), std::span<Decode::Frame>(slots));

        std::array<V, 1> vids{mkReady(48U, 0U, 0.0F, 2.0F, 24.0F, UI::kVideoPlaying)};

        // clock advances the playhead -> picks current_frame (0.5s * 24fps = 12)
        R2D_TEST_CHECK_EQ(ctx, Clock::advance(std::span<V>(vids), 0.5F).code, SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 12U);

        // plan -> one request for frame 12
        std::array<UI::VideoDecodeRequest, 4> reqs{};
        U32 count = 0U;
        R2D_TEST_CHECK_EQ(ctx, DecodeSystem::plan(std::span<const V>(vids), std::span<UI::VideoDecodeRequest>(reqs), count).code,
                          SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, count, 1U);
        R2D_TEST_CHECK_EQ(ctx, reqs[0].frame_index, 12U);

        // decode that frame (4x4), convert to RGBA8
        const std::array<U8, 1> sample{{3U}};
        UI::VideoFrameRef ref{};
        R2D_TEST_CHECK_EQ(ctx, ring.decode(reqs[0].frame_index, 4U, 4U, std::span<const U8>(sample), ref),
                          UI::VideoDecodeStatus::Ok);
        UI::VideoFrameView view{};
        R2D_TEST_CHECK_EQ(ctx, ring.resolve(ref, view), UI::VideoDecodeStatus::Ok);
        std::array<U8, 4U * 4U * 4U> rgba{};
        R2D_TEST_CHECK_EQ(ctx, Convert::convertYuv420(view.y, view.u, view.v, view.width, view.height,
                              view.chroma_width, view.chroma_height, std::span<U8>(rgba)).code,
                          SystemStatusCode::Ok);

        // simulate the gated GPU upload result (UiImageUploadRuntime::fillReadyVideo does
        // exactly this stamp from an ImageRef; verified for real in render2d.ui.video_upload)
        vids[0].texture_id = 77U;
        vids[0].texture_generation = 1U;

        std::array<Sprite, 1> sprites{};
        R2D_TEST_CHECK_EQ(ctx, BindSystem::run(std::span<const V>(vids), std::span<Sprite>(sprites)).code,
                          SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, sprites[0].texture_id, 77U);
        R2D_TEST_CHECK_EQ(ctx, sprites[0].texture_generation, 1U);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.video_decode: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
