// render2d.ui.video_clock -- the device-free A/V scheduler for VideoMp4.
//
// "Playing a video" is choosing which already-decoded frame belongs on screen now and
// keeping that choice locked to a master clock (UI_DESIGN.md §10, batch 3, stage 1).
// That is pure POD arithmetic, so VideoClockSystem proves out without a codec or a
// device:
//   * frameAtTime  -- playhead (s) -> frame index = floor(pos*fps), clamped/guarded;
//   * advance(dt)  -- FREE-RUNNING clock: playhead steps by dt, loops or stops at
//                     duration, current_frame follows; write_count = frames changed;
//   * sync(master) -- LOCKED clock: playhead chases a per-video master time (the audio
//                     playhead -- audio is the master clock), so video tracks audio. A
//                     big master jump => current_frame jumps >1 (implicit DROP); an
//                     unchanged master => current_frame holds (implicit REPEAT).
// Plus the InvalidInput (negative dt / mismatched master span) and not-ready-master
// (NaN/negative) paths, and that paused/stopped videos are never advanced.

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <limits>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::SystemResult;
using Render2D::SystemStatusCode;
using Render2D::U32;
namespace UI = Render2D::UI;

using V = UI::VideoMp4<Provider, Dim>;
using Clock = UI::VideoClockSystem<Provider, Dim>;

bool nearF(float a_, float b_) noexcept
{
    const float d = a_ - b_;
    return (d < 0.0F ? -d : d) < 1.0e-4F;
}

// A VideoMp4 in an explicit clock state (the fields the scheduler reads/writes). It is
// always kVideoReady -- the clock is pure time; whether a frame is decoded is the ring's
// concern downstream, exactly as ImageBindSystem (not PaintSystem) gates on kImageReady.
V mkVid(float pos_, float dur_, float fps_, U32 frame_count_, U32 cur_, U32 state_, U32 loop_) noexcept
{
    return V{.source_id = 1U, .source_generation = 1U, .texture_id = 0U, .texture_generation = 0U,
             .natural_width = 0U, .natural_height = 0U, .frame_count = frame_count_, .current_frame = cur_,
             .playback_pos_s = pos_, .duration_s = dur_, .fps = fps_, .play_state = state_,
             .loop_flag = loop_, .load_state = UI::kVideoReady, .flags = 0U};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- frameAtTime: playhead -> frame index = floor(pos*fps), clamped/guarded -----
    R2D_TEST_CHECK_EQ(ctx, Clock::frameAtTime(0.0F, 24.0F, 48U, 0U), 0U);
    R2D_TEST_CHECK_EQ(ctx, Clock::frameAtTime(0.04F, 24.0F, 48U, 0U), 0U);  // 0.96 -> 0
    R2D_TEST_CHECK_EQ(ctx, Clock::frameAtTime(0.5F, 24.0F, 48U, 0U), 12U);
    R2D_TEST_CHECK_EQ(ctx, Clock::frameAtTime(1.0F, 24.0F, 48U, 0U), 24U);
    R2D_TEST_CHECK_EQ(ctx, Clock::frameAtTime(2.0F, 24.0F, 48U, 0U), 47U);  // clamped to fc-1
    R2D_TEST_CHECK_EQ(ctx, Clock::frameAtTime(10.0F, 24.0F, 0U, 5U), 240U); // fc 0 = unbounded
    R2D_TEST_CHECK_EQ(ctx, Clock::frameAtTime(-1.0F, 24.0F, 48U, 7U), 0U);  // neg pos -> 0
    R2D_TEST_CHECK_EQ(ctx, Clock::frameAtTime(0.5F, 0.0F, 48U, 9U), 9U);    // fps<=0 -> hint
    R2D_TEST_CHECK_EQ(ctx, Clock::frameAtTime(0.5F, -5.0F, 48U, 9U), 9U);

    // --- advance: FREE-RUNNING clock steps the playhead and the frame ---------------
    {
        std::array<V, 1> vids{mkVid(0.0F, 2.0F, 24.0F, 48U, 0U, UI::kVideoPlaying, 0U)};
        SystemResult r = Clock::advance(std::span<V>(vids), 0.5F);
        R2D_TEST_CHECK_EQ(ctx, r.code, SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.read_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 1U);            // frame changed 0 -> 12
        R2D_TEST_CHECK(ctx, nearF(vids[0].playback_pos_s, 0.5F));
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 12U);

        // dt 0 -> playhead holds, frame unchanged -> REPEAT (write_count 0)
        r = Clock::advance(std::span<V>(vids), 0.0F);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 0U);
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 12U);

        r = Clock::advance(std::span<V>(vids), 1.0F);          // -> 1.5s, frame 36
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 36U);

        // past the end (no loop): park at duration, STOP, clamp frame to fc-1
        r = Clock::advance(std::span<V>(vids), 1.0F);          // 2.5 -> 2.0
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 1U);
        R2D_TEST_CHECK(ctx, nearF(vids[0].playback_pos_s, 2.0F));
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 47U);
        R2D_TEST_CHECK_EQ(ctx, vids[0].play_state, UI::kVideoStopped);

        // stopped -> no longer advanced
        r = Clock::advance(std::span<V>(vids), 0.5F);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 0U);
        R2D_TEST_CHECK(ctx, nearF(vids[0].playback_pos_s, 2.0F));
    }

    // --- advance: looping wraps at duration -----------------------------------------
    {
        std::array<V, 1> vids{mkVid(0.9F, 1.0F, 10.0F, 10U, 9U, UI::kVideoPlaying, 1U)};
        SystemResult r = Clock::advance(std::span<V>(vids), 0.25F);
        R2D_TEST_CHECK_EQ(ctx, r.code, SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, nearF(vids[0].playback_pos_s, 0.15F)); // fmod(1.15, 1.0)
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 1U);
        R2D_TEST_CHECK_EQ(ctx, vids[0].play_state, UI::kVideoPlaying);
    }

    // --- advance: negative dt rejected ----------------------------------------------
    {
        std::array<V, 1> vids{mkVid(0.0F, 2.0F, 24.0F, 48U, 0U, UI::kVideoPlaying, 0U)};
        R2D_TEST_CHECK_EQ(ctx, Clock::advance(std::span<V>(vids), -1.0F).code, SystemStatusCode::InvalidInput);
    }

    // --- advance: paused / stopped videos are not advanced --------------------------
    {
        std::array<V, 2> vids{mkVid(0.3F, 2.0F, 24.0F, 48U, 7U, UI::kVideoPaused, 0U),
                              mkVid(0.3F, 2.0F, 24.0F, 48U, 7U, UI::kVideoStopped, 0U)};
        SystemResult r = Clock::advance(std::span<V>(vids), 0.5F);
        R2D_TEST_CHECK_EQ(ctx, r.read_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 0U);
        R2D_TEST_CHECK(ctx, nearF(vids[0].playback_pos_s, 0.3F) && vids[0].current_frame == 7U);
        R2D_TEST_CHECK(ctx, nearF(vids[1].playback_pos_s, 0.3F) && vids[1].current_frame == 7U);
    }

    // --- sync: LOCKED clock chases the master time (audio is the master) ------------
    {
        std::array<V, 1> vids{mkVid(0.0F, 2.0F, 24.0F, 48U, 0U, UI::kVideoPlaying, 0U)};
        const std::array<float, 1> m_half{0.5F};
        SystemResult r = Clock::sync(std::span<V>(vids), std::span<const float>(m_half));
        R2D_TEST_CHECK_EQ(ctx, r.code, SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 1U);
        R2D_TEST_CHECK(ctx, nearF(vids[0].playback_pos_s, 0.5F)); // playhead == master
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 12U);

        // master unchanged -> frame holds -> REPEAT
        r = Clock::sync(std::span<V>(vids), std::span<const float>(m_half));
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 0U);
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 12U);

        // master leaps ahead -> frame jumps by >1 -> implicit DROP
        const std::array<float, 1> m_far{1.5F};
        r = Clock::sync(std::span<V>(vids), std::span<const float>(m_far));
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 36U); // 12 -> 36, 24 frames dropped
    }

    // --- sync: a not-ready master time (NaN / negative) holds the playhead ----------
    {
        std::array<V, 1> vids{mkVid(0.5F, 2.0F, 24.0F, 48U, 12U, UI::kVideoPlaying, 0U)};
        const std::array<float, 1> m_nan{std::numeric_limits<float>::quiet_NaN()};
        SystemResult r = Clock::sync(std::span<V>(vids), std::span<const float>(m_nan));
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 0U);
        R2D_TEST_CHECK(ctx, nearF(vids[0].playback_pos_s, 0.5F)); // unchanged
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 12U);
        const std::array<float, 1> m_neg{-1.0F};
        r = Clock::sync(std::span<V>(vids), std::span<const float>(m_neg));
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 0U);
        R2D_TEST_CHECK(ctx, nearF(vids[0].playback_pos_s, 0.5F));
    }

    // --- sync: looping + stop via the master exceeding duration ---------------------
    {
        std::array<V, 1> loop_v{mkVid(0.0F, 1.0F, 10.0F, 10U, 0U, UI::kVideoPlaying, 1U)};
        const std::array<float, 1> m_over{1.2F};
        SystemResult r = Clock::sync(std::span<V>(loop_v), std::span<const float>(m_over));
        R2D_TEST_CHECK_EQ(ctx, r.code, SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, nearF(loop_v[0].playback_pos_s, 0.2F)); // fmod(1.2, 1.0)
        R2D_TEST_CHECK_EQ(ctx, loop_v[0].current_frame, 2U);
        R2D_TEST_CHECK_EQ(ctx, loop_v[0].play_state, UI::kVideoPlaying);

        std::array<V, 1> stop_v{mkVid(0.0F, 2.0F, 24.0F, 48U, 0U, UI::kVideoPlaying, 0U)};
        const std::array<float, 1> m_past{3.0F};
        r = Clock::sync(std::span<V>(stop_v), std::span<const float>(m_past));
        R2D_TEST_CHECK(ctx, nearF(stop_v[0].playback_pos_s, 2.0F)); // parked at duration
        R2D_TEST_CHECK_EQ(ctx, stop_v[0].current_frame, 47U);
        R2D_TEST_CHECK_EQ(ctx, stop_v[0].play_state, UI::kVideoStopped);
    }

    // --- sync: mismatched master span rejected; paused video skipped ----------------
    {
        std::array<V, 2> vids{mkVid(0.0F, 2.0F, 24.0F, 48U, 0U, UI::kVideoPlaying, 0U),
                              mkVid(0.0F, 2.0F, 24.0F, 48U, 0U, UI::kVideoPaused, 0U)};
        const std::array<float, 1> one{0.5F};
        R2D_TEST_CHECK_EQ(ctx, Clock::sync(std::span<V>(vids), std::span<const float>(one)).code,
                          SystemStatusCode::InvalidInput);

        const std::array<float, 2> two{0.5F, 0.5F};
        SystemResult r = Clock::sync(std::span<V>(vids), std::span<const float>(two));
        R2D_TEST_CHECK_EQ(ctx, r.read_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 1U);          // only the playing one moved
        R2D_TEST_CHECK_EQ(ctx, vids[0].current_frame, 12U);
        R2D_TEST_CHECK_EQ(ctx, vids[1].current_frame, 0U);  // paused: untouched
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.video_clock: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
