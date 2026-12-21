#pragma once

// Render2D::UI -- VideoClockSystem: the device-free A/V scheduler for VideoMp4.
//
// "Playing a video" is not "decoding frames" -- it is deciding WHICH already-decoded
// frame belongs on screen right now and keeping that decision locked to a master
// clock. That scheduling is pure arithmetic on POD, so it lives here as a stateless
// system (UI_DESIGN.md §10, batch 3, stage 1): no codec, no Vulkan, no allocation,
// fully deterministic and unit-testable WITHOUT a device -- exactly the split that
// let AudioRuntime own playback while the PCM decode stayed the host's job.
//
// Two clocks, mirroring real players:
//   advance(dt)        -- FREE-RUNNING: step each playing video's playhead by dt, then
//                         (loop | stop) at duration. Use when a video has no audio.
//   sync(master_times) -- LOCKED: set each playhead to its master clock (the entity's
//                         audio playhead -- audio is the master because audio glitches
//                         are more perceptible than a dropped frame), so video chases
//                         audio. This IS A/V sync.
// Both then map playhead -> current_frame = floor(pos * fps). A frame index that jumps
// forward by >1 is an implicit DROP (the decoder must catch up / seek); an unchanged
// index is an implicit REPEAT (hold the current frame). write_count reports how many
// videos changed frame -- i.e. how many need a fresh upload this tick (like
// ImageBindSystem's "sprites actually stamped"). current_frame feeds the downstream
// decode/upload stages; this system writes only back into the VideoMp4 rows in place.

#include "Render2D/UI/Component/Media.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <cmath>
#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct VideoClockSystem {
    // Map a playhead (seconds) to a frame index: frame N is shown over
    // [N/fps, (N+1)/fps), so the frame containing pos_s_ is floor(pos_s_ * fps_).
    // Clamped to [0, frame_count-1] when frame_count_ is known (0 = unbounded). A
    // non-positive/NaN fps_ has no time->frame mapping -> returns hint_frame_ unchanged.
    [[nodiscard]] static U32 frameAtTime(float pos_s_, float fps_, U32 frame_count_, U32 hint_frame_) noexcept
    {
        if (!(fps_ > 0.0F)) { // also rejects NaN
            return hint_frame_;
        }
        double pos = static_cast<double>(pos_s_);
        if (!(pos > 0.0)) {
            pos = 0.0;
        }
        double frame = std::floor(pos * static_cast<double>(fps_));
        if (frame < 0.0) {
            frame = 0.0;
        }
        auto index = static_cast<U32>(frame);
        if (frame_count_ != 0U && index >= frame_count_) {
            index = frame_count_ - 1U;
        }
        return index;
    }

    // FREE-RUNNING clock: advance every kVideoPlaying video's playhead by dt_s_, wrap
    // (loop_flag) or park+stop at duration, then recompute current_frame. dt_s_ must be
    // >= 0. read_count = videos seen; write_count = videos whose current_frame changed.
    static SystemResult advance(std::span<VideoMp4<Provider, Dim>> videos_, float dt_s_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = videos_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (!(dt_s_ >= 0.0F)) { // also rejects NaN
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            auto* const vids = videos_.data();

            U32 changed = 0U;
            for (U32 row = 0U; row < count; ++row) {
                VideoMp4<Provider, Dim>& v = vids[row];
                if (v.play_state != kVideoPlaying) {
                    continue;
                }
                float pos = v.playback_pos_s + dt_s_;
                if (v.duration_s > 0.0F && pos >= v.duration_s) {
                    if (v.loop_flag != 0U) {
                        pos = std::fmod(pos, v.duration_s);
                    } else {
                        pos = v.duration_s;
                        v.play_state = kVideoStopped;
                    }
                }
                v.playback_pos_s = pos;
                const U32 frame = frameAtTime(pos, v.fps, v.frame_count, v.current_frame);
                if (frame != v.current_frame) {
                    v.current_frame = frame;
                    ++changed;
                }
            }
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = changed};
        }
    }

    // LOCKED clock (A/V sync): set each kVideoPlaying video's playhead to its master
    // clock time (the audio playhead), clamp/loop/stop to duration, recompute
    // current_frame. master_times_s_ is parallel to videos_ (one master time per video).
    // A master time that is NaN/negative leaves that video untouched (master not ready).
    // read_count = videos seen; write_count = videos whose current_frame changed.
    static SystemResult sync(
        std::span<VideoMp4<Provider, Dim>> videos_,
        std::span<const float> master_times_s_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = videos_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (master_times_s_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            auto* const vids = videos_.data();
            const float* const master = master_times_s_.data();

            U32 changed = 0U;
            for (U32 row = 0U; row < count; ++row) {
                VideoMp4<Provider, Dim>& v = vids[row];
                if (v.play_state != kVideoPlaying) {
                    continue;
                }
                const float t = master[row];
                if (!(t >= 0.0F)) { // master clock not ready (NaN/negative) -> hold
                    continue;
                }
                float pos = t;
                if (v.duration_s > 0.0F && pos >= v.duration_s) {
                    if (v.loop_flag != 0U) {
                        pos = std::fmod(pos, v.duration_s);
                    } else {
                        pos = v.duration_s;
                        v.play_state = kVideoStopped;
                    }
                }
                v.playback_pos_s = pos;
                const U32 frame = frameAtTime(pos, v.fps, v.frame_count, v.current_frame);
                if (frame != v.current_frame) {
                    v.current_frame = frame;
                    ++changed;
                }
            }
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = changed};
        }
    }
};

} // namespace Render2D::UI
