#pragma once

// Render2D::UI -- VideoDecodeSystem: produce the per-frame decode worklist.
//
// "Decode as a system" (UI_DESIGN.md §10, batch 3, stage 2) under the System=stage /
// Runtime=resource synthesis: the Native Mp4DecodeRuntime (the resource) turns compressed
// samples into pixels off the umbrella; THIS system (the ECS stage) is pure POD and never
// touches the codec or the ring. After VideoClockSystem has chosen each row's
// current_frame, this stage emits one VideoDecodeRequest per row that needs a frame on
// screen -- the worklist the host then feeds to Mp4DecodeRuntime::decode(). It is the
// video analog of the core's command-build systems: a pure span->span pass that turns
// component state into a downstream command stream, re-emitted each tick (the runtime's
// ring de-duplicates an already-resident frame, so re-emission is cheap).
//
// GATE: load_state == kVideoReady (the source is demuxed, so frames are decodable) AND
// play_state != kVideoStopped (a stopped video's last frame is already resident -- no new
// decode needed). Rows that are still loading/failed, or stopped, are skipped.

#include "Render2D/UI/Component/Media.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

// One decode request: present-frame `frame_index` is wanted for row `row` of the videos
// span. POD seam (no codec/ring type) so it crosses Native<->system without pulling a
// backend into the umbrella, exactly like VideoSourceInfo for demux.
struct VideoDecodeRequest {
    U32 row;          // index into the videos span this request is for
    U32 frame_index;  // the current_frame the clock selected -> decode this frame
};

template<class Provider, class Dim>
struct VideoDecodeSystem {
    // Emit a VideoDecodeRequest for each kVideoReady, non-stopped row into out_requests_.
    // out_count_ is set to the number of rows that NEED a request in every non-error case,
    // including InsufficientCapacity (out_requests_.size() < needed) so the caller can
    // resize and retry -- the same contract as Mp4Demux::extractSamples. read_count =
    // videos seen; write_count = requests actually written (== out_count_ on Ok, 0 on
    // InsufficientCapacity).
    static SystemResult plan(
        std::span<const VideoMp4<Provider, Dim>> videos_,
        std::span<VideoDecodeRequest> out_requests_,
        U32& out_count_) noexcept
    {
        out_count_ = 0U;
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = videos_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_requests_.data() == nullptr && !out_requests_.empty()) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const auto* const vids = videos_.data();

            U32 needed = 0U;
            for (U32 row = 0U; row < count; ++row) {
                if (vids[row].load_state == kVideoReady && vids[row].play_state != kVideoStopped) {
                    ++needed;
                }
            }
            out_count_ = needed;
            if (out_requests_.size() < needed) {
                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = count, .write_count = 0U};
            }

            U32 w = 0U;
            for (U32 row = 0U; row < count; ++row) {
                const VideoMp4<Provider, Dim>& v = vids[row];
                if (v.load_state == kVideoReady && v.play_state != kVideoStopped) {
                    out_requests_[w] = {.row = row, .frame_index = v.current_frame};
                    ++w;
                }
            }
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = w};
        }
    }
};

} // namespace Render2D::UI
