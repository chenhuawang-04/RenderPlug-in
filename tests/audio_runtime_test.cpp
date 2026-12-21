// render2d.ui.audio_runtime -- the Native PCM side table + playback for AudioClip.
//
// Audio is the second variable-length resource behind a handle (UI_DESIGN.md §8):
// AudioClip carries only an (asset_id+generation) handle; the PCM lives in
// AudioRuntime. This proves the runtime on the lean, non-Vulkan path, all without a
// device:
//   * side table -- intern interleaved I16 PCM into a CALLER-PROVIDED arena + asset
//     table (zero internal allocation), resolve it back, fillClip a duration, and
//     reject a stale handle after release/reuse (the id+generation contract);
//   * advance() -- the clip-state machine: a playing clip's playhead advances, loops
//     at duration, or stops at the end;
//   * mix() -- a DETERMINISTIC software mixer: known PCM in, exact mixed samples out
//     (gain, summation, saturating clamp, playhead offset, looping, interleaved
//     stereo), plus the FormatMismatch / NotFound / InvalidInput paths.

#include <Render2D/UI/Native/AudioRuntime.hpp>
#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::I16;
using Render2D::U32;
namespace UI = Render2D::UI;

using Runtime = UI::AudioRuntime<Provider, Dim>;
using Status = UI::AudioRuntimeStatus;
using Handle = UI::AudioAssetHandle;
using AC = UI::AudioClip<Provider, Dim>;

bool nearF(float a_, float b_) noexcept
{
    const float d = a_ - b_;
    return (d < 0.0F ? -d : d) < 1.0e-4F;
}

// Build a clip bound to handle h_ in an explicit playback state (fillClip always
// resets to a stopped clip at pos 0, so this is how the tests set pos/loop/volume).
AC mkClip(Handle h_, float vol_, float pos_, float dur_, U32 state_, U32 loop_) noexcept
{
    return AC{.asset_id = h_.id, .asset_generation = h_.generation, .volume = vol_,
              .playback_pos_s = pos_, .duration_s = dur_, .play_state = state_,
              .loop_flag = loop_, .flags = 0U};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- not initialized: ops reject -------------------------------------------
    {
        Runtime fresh;
        const std::array<I16, 2> pcm{1, 2};
        Handle h{};
        R2D_TEST_CHECK_EQ(ctx, fresh.isInitialized(), false);
        R2D_TEST_CHECK_EQ(ctx, fresh.intern(std::span<const I16>(pcm), 4U, 1U, h), Status::InvalidInput);
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, fresh.mix(std::span<const AC>(), 4U, 1U, std::span<I16>(out), 4U), Status::InvalidInput);
    }

    std::array<I16, 64> arena{};
    std::array<Runtime::Asset, 4> slots{};
    Runtime rt;
    rt.initialize(std::span<I16>(arena), std::span<Runtime::Asset>(slots));
    R2D_TEST_CHECK(ctx, rt.isInitialized());

    // Asset A: mono, 4 frames @ 4 Hz -> duration 1.0s.
    const std::array<I16, 4> pcm_a{1000, 2000, 3000, 4000};
    Handle a{};
    R2D_TEST_CHECK_EQ(ctx, rt.intern(std::span<const I16>(pcm_a), 4U, 1U, a), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, a.id, 1U);
    R2D_TEST_CHECK_EQ(ctx, rt.usedSamples(), 4U);
    R2D_TEST_CHECK_EQ(ctx, rt.liveCount(), 1U);

    // Asset B: mono, 4 frames @ 4 Hz.
    const std::array<I16, 4> pcm_b{100, 200, 300, 400};
    Handle b{};
    R2D_TEST_CHECK_EQ(ctx, rt.intern(std::span<const I16>(pcm_b), 4U, 1U, b), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, b.id, 2U);

    // --- resolve gives the samples + format back -------------------------------
    {
        std::span<const I16> view{};
        Runtime::Asset got{};
        R2D_TEST_CHECK_EQ(ctx, rt.resolve(a, view, got), Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, view.size(), 4U);
        R2D_TEST_CHECK(ctx, view[0] == 1000 && view[3] == 4000);
        R2D_TEST_CHECK_EQ(ctx, got.sample_rate, 4U);
        R2D_TEST_CHECK_EQ(ctx, got.channel_count, 1U);
    }

    // --- fillClip: asset handle + duration, reset to a stopped clip ------------
    AC clip_a{};
    R2D_TEST_CHECK_EQ(ctx, rt.fillClip(a, clip_a), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, clip_a.asset_id, a.id);
    R2D_TEST_CHECK_EQ(ctx, clip_a.asset_generation, a.generation);
    R2D_TEST_CHECK(ctx, nearF(clip_a.duration_s, 1.0F));
    R2D_TEST_CHECK(ctx, nearF(clip_a.volume, 1.0F));
    R2D_TEST_CHECK_EQ(ctx, clip_a.play_state, UI::kAudioStopped);

    // --- advance: playhead steps, then STOPS at the end (no loop) --------------
    {
        AC c = mkClip(a, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U);
        std::array<AC, 1> clips{c};
        R2D_TEST_CHECK_EQ(ctx, Runtime::advance(std::span<AC>(clips), 0.25F), Status::Ok);
        R2D_TEST_CHECK(ctx, nearF(clips[0].playback_pos_s, 0.25F));
        R2D_TEST_CHECK_EQ(ctx, clips[0].play_state, UI::kAudioPlaying);
        // 0.25 -> 0.50 -> 0.75 -> 1.00: the last step hits duration -> stop.
        (void)Runtime::advance(std::span<AC>(clips), 0.25F);
        (void)Runtime::advance(std::span<AC>(clips), 0.25F);
        R2D_TEST_CHECK(ctx, nearF(clips[0].playback_pos_s, 0.75F));
        (void)Runtime::advance(std::span<AC>(clips), 0.25F);
        R2D_TEST_CHECK(ctx, nearF(clips[0].playback_pos_s, 1.0F));
        R2D_TEST_CHECK_EQ(ctx, clips[0].play_state, UI::kAudioStopped);
        // A stopped clip is no longer advanced.
        (void)Runtime::advance(std::span<AC>(clips), 0.25F);
        R2D_TEST_CHECK(ctx, nearF(clips[0].playback_pos_s, 1.0F));
    }

    // --- advance: looping wraps at the duration --------------------------------
    {
        AC c = mkClip(a, 1.0F, 0.9F, 1.0F, UI::kAudioPlaying, 1U);
        std::array<AC, 1> clips{c};
        R2D_TEST_CHECK_EQ(ctx, Runtime::advance(std::span<AC>(clips), 0.25F), Status::Ok);
        R2D_TEST_CHECK(ctx, nearF(clips[0].playback_pos_s, 0.15F)); // fmod(1.15, 1.0)
        R2D_TEST_CHECK_EQ(ctx, clips[0].play_state, UI::kAudioPlaying);
    }

    // --- advance: negative dt rejected -----------------------------------------
    {
        std::array<AC, 1> clips{mkClip(a, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U)};
        R2D_TEST_CHECK_EQ(ctx, Runtime::advance(std::span<AC>(clips), -1.0F), Status::InvalidInput);
    }

    // --- mix: one mono clip at full gain reproduces the asset ------------------
    {
        const std::array<AC, 1> clips{mkClip(a, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U)};
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 1U, std::span<I16>(out), 4U), Status::Ok);
        R2D_TEST_CHECK(ctx, out[0] == 1000 && out[1] == 2000 && out[2] == 3000 && out[3] == 4000);
    }

    // --- mix: gain scales every sample -----------------------------------------
    {
        const std::array<AC, 1> clips{mkClip(a, 0.5F, 0.0F, 1.0F, UI::kAudioPlaying, 0U)};
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 1U, std::span<I16>(out), 4U), Status::Ok);
        R2D_TEST_CHECK(ctx, out[0] == 500 && out[1] == 1000 && out[2] == 1500 && out[3] == 2000);
    }

    // --- mix: two clips sum sample-for-sample ----------------------------------
    {
        const std::array<AC, 2> clips{mkClip(a, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U),
                                      mkClip(b, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U)};
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 1U, std::span<I16>(out), 4U), Status::Ok);
        R2D_TEST_CHECK(ctx, out[0] == 1100 && out[1] == 2200 && out[2] == 3300 && out[3] == 4400);
    }

    // --- mix: a paused / stopped clip contributes nothing ----------------------
    {
        const std::array<AC, 2> clips{mkClip(a, 1.0F, 0.0F, 1.0F, UI::kAudioPaused, 0U),
                                      mkClip(b, 1.0F, 0.0F, 1.0F, UI::kAudioStopped, 0U)};
        std::array<I16, 4> out{1, 2, 3, 4};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 1U, std::span<I16>(out), 4U), Status::Ok);
        R2D_TEST_CHECK(ctx, out[0] == 0 && out[1] == 0 && out[2] == 0 && out[3] == 0); // zeroed, no contribution
    }

    // --- mix: playhead offset (0.25s @ 4Hz = frame 1); end is silence, or wraps -
    {
        const std::array<AC, 1> no_loop{mkClip(a, 1.0F, 0.25F, 1.0F, UI::kAudioPlaying, 0U)};
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(no_loop), 4U, 1U, std::span<I16>(out), 4U), Status::Ok);
        R2D_TEST_CHECK(ctx, out[0] == 2000 && out[1] == 3000 && out[2] == 4000 && out[3] == 0);

        const std::array<AC, 1> loop{mkClip(a, 1.0F, 0.25F, 1.0F, UI::kAudioPlaying, 1U)};
        std::array<I16, 4> out2{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(loop), 4U, 1U, std::span<I16>(out2), 4U), Status::Ok);
        R2D_TEST_CHECK(ctx, out2[0] == 2000 && out2[1] == 3000 && out2[2] == 4000 && out2[3] == 1000); // wrapped
    }

    // --- mix: summation saturates (clamps) instead of wrapping -----------------
    const std::array<I16, 4> pcm_loud{30000, 30000, 30000, 30000};
    Handle loud{};
    R2D_TEST_CHECK_EQ(ctx, rt.intern(std::span<const I16>(pcm_loud), 4U, 1U, loud), Status::Ok);
    {
        const std::array<AC, 2> clips{mkClip(loud, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U),
                                      mkClip(loud, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U)};
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 1U, std::span<I16>(out), 4U), Status::Ok);
        R2D_TEST_CHECK(ctx, out[0] == 32767 && out[3] == 32767); // 60000 clamped to I16 max
    }

    // --- mix: interleaved stereo is preserved frame-for-frame ------------------
    const std::array<I16, 4> pcm_stereo{1000, -1000, 2000, -2000}; // 2 frames LRLR
    Handle stereo{};
    R2D_TEST_CHECK_EQ(ctx, rt.intern(std::span<const I16>(pcm_stereo), 4U, 2U, stereo), Status::Ok);
    {
        AC fill_s{};
        R2D_TEST_CHECK_EQ(ctx, rt.fillClip(stereo, fill_s), Status::Ok);
        R2D_TEST_CHECK(ctx, nearF(fill_s.duration_s, 0.5F)); // 2 frames / 4 Hz

        const std::array<AC, 1> clips{mkClip(stereo, 1.0F, 0.0F, 0.5F, UI::kAudioPlaying, 0U)};
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 2U, std::span<I16>(out), 2U), Status::Ok);
        R2D_TEST_CHECK(ctx, out[0] == 1000 && out[1] == -1000 && out[2] == 2000 && out[3] == -2000);
    }

    // --- mix: a clip whose asset format != the requested format is skipped -----
    {
        const std::array<AC, 1> clips{mkClip(a, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U)}; // asset A is mono
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 2U, std::span<I16>(out), 2U), Status::FormatMismatch);
        R2D_TEST_CHECK(ctx, out[0] == 0 && out[1] == 0); // skipped -> silence
        // sample-rate mismatch is also reported.
        std::array<I16, 4> out2{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 8U, 1U, std::span<I16>(out2), 4U), Status::FormatMismatch);
    }

    // --- mix: bad arguments rejected -------------------------------------------
    {
        const std::array<AC, 1> clips{mkClip(a, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U)};
        std::array<I16, 2> small{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 1U, std::span<I16>(small), 4U), Status::InvalidInput);
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 0U, std::span<I16>(out), 4U), Status::InvalidInput);
    }

    // --- release: handle goes stale; mix reports NotFound but mixes the rest ----
    {
        AC clip_b{};
        R2D_TEST_CHECK_EQ(ctx, rt.fillClip(b, clip_b), Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, rt.release(b), Status::Ok);
        std::span<const I16> view{};
        Runtime::Asset got{};
        R2D_TEST_CHECK_EQ(ctx, rt.resolve(b, view, got), Status::StaleHandle);
        R2D_TEST_CHECK_EQ(ctx, rt.release(b), Status::StaleHandle); // double release

        // clip A (valid) + clip B (now stale), both playing.
        const std::array<AC, 2> clips{mkClip(a, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U),
                                      mkClip(b, 1.0F, 0.0F, 1.0F, UI::kAudioPlaying, 0U)};
        std::array<I16, 4> out{};
        R2D_TEST_CHECK_EQ(ctx, rt.mix(std::span<const AC>(clips), 4U, 1U, std::span<I16>(out), 4U), Status::NotFound);
        R2D_TEST_CHECK(ctx, out[0] == 1000 && out[3] == 4000); // A still mixed
    }

    // --- intern error paths (a fresh, tightly-sized runtime) -------------------
    {
        std::array<I16, 8> errs_arena{};
        std::array<Runtime::Asset, 2> errs_slots{};
        Runtime errs;
        errs.initialize(std::span<I16>(errs_arena), std::span<Runtime::Asset>(errs_slots));
        Handle h{};
        const std::array<I16, 3> three{1, 2, 3};
        R2D_TEST_CHECK_EQ(ctx, errs.intern(std::span<const I16>(three), 4U, 2U, h), Status::InvalidInput); // 3 not a whole stereo frame
        const std::array<I16, 2> two{1, 2};
        R2D_TEST_CHECK_EQ(ctx, errs.intern(std::span<const I16>(two), 0U, 1U, h), Status::InvalidInput); // zero sample rate
        R2D_TEST_CHECK_EQ(ctx, errs.intern(std::span<const I16>(two), 4U, 0U, h), Status::InvalidInput); // zero channels
        // fill both slots, then the table is full (arena still has room).
        R2D_TEST_CHECK_EQ(ctx, errs.intern(std::span<const I16>(two), 4U, 1U, h), Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, errs.intern(std::span<const I16>(two), 4U, 1U, h), Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, errs.intern(std::span<const I16>(two), 4U, 1U, h), Status::OutOfSlots);
    }
    {
        std::array<I16, 4> small_arena{};
        std::array<Runtime::Asset, 2> small_slots{};
        Runtime small;
        small.initialize(std::span<I16>(small_arena), std::span<Runtime::Asset>(small_slots));
        Handle h{};
        const std::array<I16, 8> eight{1, 2, 3, 4, 5, 6, 7, 8};
        R2D_TEST_CHECK_EQ(ctx, small.intern(std::span<const I16>(eight), 4U, 1U, h), Status::OutOfArena);
    }

    // --- reset: assets dropped; outstanding handles stale ----------------------
    rt.reset();
    R2D_TEST_CHECK_EQ(ctx, rt.usedSamples(), 0U);
    R2D_TEST_CHECK_EQ(ctx, rt.liveCount(), 0U);
    {
        std::span<const I16> view{};
        Runtime::Asset got{};
        R2D_TEST_CHECK_EQ(ctx, rt.resolve(a, view, got), Status::StaleHandle);
        Handle again{};
        R2D_TEST_CHECK_EQ(ctx, rt.intern(std::span<const I16>(pcm_a), 4U, 1U, again), Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, rt.usedSamples(), 4U);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.audio_runtime: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
