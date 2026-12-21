#pragma once

// Render2D::UI -- VideoDemuxSystem: stamp demuxed source facts onto VideoMp4 rows.
//
// "Demux as a system" (UI_DESIGN.md §10, batch 3, stage 2) under the project's
// System=stage / Runtime=resource synthesis: the Native Mp4Demux (the resource) walks
// the container bytes off the umbrella; THIS system (the ECS stage) is pure POD and
// never sees a byte. It takes the codec-independent facts the demuxer produced --
// dimensions, frame count, duration, fps -- as a VideoSourceInfo per row and stamps
// them onto each loading VideoMp4 in place, flipping kVideoLoading -> kVideoReady (or
// kVideoFailed). It is the video analog of how a decoded image's facts land on
// ImagePng before ImageBindSystem; the byte parsing stays Native, the stamping stays
// lean and device-free, exactly like VideoClockSystem.
//
// The gate is load_state == kVideoLoading: a host opens a source (sets kVideoLoading),
// the demuxer parses it, and this system publishes the result. Rows in any other state
// (Unloaded / already Ready / Failed) are left untouched -- the dense parallel-column
// model the rest of the library uses.

#include "Render2D/UI/Component/Media.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

// VideoSourceInfo.status: did the demuxer parse this row's source? Ok -> stamp facts +
// kVideoReady; Failed -> kVideoFailed. (Plain POD so it crosses the Native->system seam
// without naming any container type -- the umbrella stays backend-free.)
inline constexpr U32 kVideoSourceOk     = 0U;
inline constexpr U32 kVideoSourceFailed = 1U;

// The codec-independent result of demuxing ONE source, parallel to a VideoMp4 row. The
// Native Mp4Demux fills this (dims from stsd, duration/fps from Mp4Demux::timing); the
// pure-POD VideoDemuxSystem consumes it. width/height/frame_count/duration_s/fps are
// only meaningful when status == kVideoSourceOk.
struct VideoSourceInfo {
    U32   status;       // kVideoSource{Ok,Failed}
    U32   width;        // coded pixel dimensions
    U32   height;
    U32   frame_count;  // total samples (0 = unknown / streaming)
    float duration_s;   // total length, seconds
    float fps;          // nominal frame rate (maps time <-> frame index)
};

template<class Provider, class Dim>
struct VideoDemuxSystem {
    // For each kVideoLoading VideoMp4, publish its parallel VideoSourceInfo: on
    // kVideoSourceOk stamp natural_width/height + frame_count + duration_s + fps and set
    // kVideoReady; otherwise set kVideoFailed. infos_ is parallel to videos_ (one per
    // row). read_count = videos seen; write_count = rows whose load_state transitioned.
    static SystemResult run(
        std::span<VideoMp4<Provider, Dim>> videos_,
        std::span<const VideoSourceInfo> infos_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = videos_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (infos_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            auto* const vids = videos_.data();
            const VideoSourceInfo* const infos = infos_.data();

            U32 transitioned = 0U;
            for (U32 row = 0U; row < count; ++row) {
                VideoMp4<Provider, Dim>& v = vids[row];
                if (v.load_state != kVideoLoading) {
                    continue;
                }
                const VideoSourceInfo& info = infos[row];
                if (info.status == kVideoSourceOk) {
                    v.natural_width = info.width;
                    v.natural_height = info.height;
                    v.frame_count = info.frame_count;
                    v.duration_s = info.duration_s;
                    v.fps = info.fps;
                    v.load_state = kVideoReady;
                } else {
                    v.load_state = kVideoFailed;
                }
                ++transitioned;
            }
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = transitioned};
        }
    }
};

} // namespace Render2D::UI
