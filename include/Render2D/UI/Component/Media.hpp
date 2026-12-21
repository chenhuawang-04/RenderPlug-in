#pragma once

// Render2D::UI -- multimedia content components ("what this element carries").
//
// These hold only HANDLES; the actual bytes live in host/Native side tables
// (UI_DESIGN.md §8). TextContent's fields line up 1:1 with core Render2D::Text's
// utf8_buffer_id/offset/size so TextSystem can copy them straight across.
//
// Scope: TextContent + ImagePng + AudioClip + VideoMp4. ImagePng's CPU decode lands via
// PngDecodeRuntime (libpng); its decoded-pixels -> GPU texture upload lives behind
// the Vulkan-only UiImageUploadRuntime. TextContent's UTF-8 bytes live in the lean
// Native::TextBuffer side table; AudioClip's PCM lives in the lean Native::AudioRuntime
// (which also advances clip state + software-mixes). VideoMp4 (batch 3) is the union of
// ImagePng (a per-frame texture handle) and AudioClip (a playhead/clock): the device-free
// VideoClockSystem syncs its playhead to a master clock (the entity's AudioClip) and picks
// the frame index to present, while demux/decode (the codec) and the YUV->RGB GPU upload
// land behind gated Native runtimes -- the same decode/upload split ImagePng already uses.

#include "Render2D/UI/Component/UiComponentTraits.hpp"

#include <Render2D/Core/Types.hpp>

namespace Render2D::UI {

// ImagePng.load_state values: the lifecycle of a decoded image.
inline constexpr U32 kImageUnloaded = 0U; // nothing decoded yet
inline constexpr U32 kImageLoading  = 1U; // decode in flight
inline constexpr U32 kImageReady    = 2U; // texture_id/generation are valid
inline constexpr U32 kImageFailed   = 3U; // decode failed (bad/corrupt source)

// The text an element displays. The UTF-8 bytes live in a host/Native buffer
// (Native::TextBuffer, deferred); this component only references them by handle,
// mirroring how the core Text component carries the same buffer handle.
template<class Provider, class Dim>
struct TextContent {
    U32 utf8_buffer_id;   // -> host/Native UTF-8 buffer (0 = none)
    U32 utf8_offset;      // byte offset within that buffer
    U32 utf8_size;        // byte length
    U32 codepoint_count;  // cached, for layout/measurement
    U32 flags;
};

RENDER2D_UI_REGISTER_COMPONENT(TextContent);

// A PNG image an element carries. asset_id references the source PNG bytes in a
// host/Native side table; PngDecodeRuntime decodes those bytes to RGBA8. The
// decoded pixels are later uploaded to a GPU texture (deferred), at which point
// texture_id/texture_generation become valid and load_state flips to kImageReady.
// Downstream PaintSystem stamps texture_id/generation onto the element's core
// Sprite (and Background), so the existing id+generation invalidation refreshes
// the draw when a re-decode bumps the generation.
template<class Provider, class Dim>
struct ImagePng {
    U32 asset_id;            // -> host/Native PNG byte store (0 = none)
    U32 asset_generation;
    U32 texture_id;          // decoded texture handle (valid once kImageReady)
    U32 texture_generation;
    U32 natural_width;       // source pixel dimensions (filled at decode)
    U32 natural_height;
    U32 load_state;          // kImage* lifecycle
    U32 flags;
};

RENDER2D_UI_REGISTER_COMPONENT(ImagePng);

// AudioClip.play_state values: the playback lifecycle a host drives via AudioRuntime.
inline constexpr U32 kAudioStopped = 0U; // not playing; playback_pos_s parked
inline constexpr U32 kAudioPlaying = 1U; // advancing each frame, mixed into output
inline constexpr U32 kAudioPaused  = 2U; // holds playback_pos_s, not advanced/mixed

// A sound an element carries (e.g. <audio>). asset_id references decoded PCM in a
// host/Native side table (Native::AudioRuntime); the runtime advances playback_pos_s
// per frame (looping or stopping at duration_s) and software-mixes the playing clips
// into an output buffer. The element never holds the samples -- only the handle,
// exactly like ImagePng references its source bytes and TextContent its UTF-8.
template<class Provider, class Dim>
struct AudioClip {
    U32   asset_id;          // -> host/Native PCM store (0 = none)
    U32   asset_generation;
    float volume;            // 0..1 linear gain
    float playback_pos_s;    // current playhead, seconds (advanced by AudioRuntime)
    float duration_s;        // clip length, seconds (filled from the asset)
    U32   play_state;        // kAudio* lifecycle
    U32   loop_flag;         // 1 = wrap at duration, 0 = stop at duration
    U32   flags;
};

RENDER2D_UI_REGISTER_COMPONENT(AudioClip);

// VideoMp4.play_state: the playback lifecycle a host drives via VideoClockSystem
// (mirrors AudioClip's kAudio* -- a video's audio track is its master clock).
inline constexpr U32 kVideoStopped = 0U; // not playing; playhead parked
inline constexpr U32 kVideoPlaying = 1U; // playhead advancing; frames presented
inline constexpr U32 kVideoPaused  = 2U; // holds playback_pos_s, not advanced

// VideoMp4.load_state: the source/decode lifecycle (mirrors ImagePng's kImage*).
inline constexpr U32 kVideoUnloaded = 0U; // nothing opened/decoded yet
inline constexpr U32 kVideoLoading  = 1U; // demux/decode in flight
inline constexpr U32 kVideoReady    = 2U; // dims valid; frames decodable
inline constexpr U32 kVideoFailed   = 3U; // open/decode failed (bad/corrupt source)

// An MP4 video an element carries (<video>). It is the union of ImagePng and AudioClip:
// source_id references the source/container bytes in a host/Native side table (demux +
// decode fill a frame ring from them); texture_id/texture_generation are the CURRENT
// decoded frame's GPU texture, bumped every presented frame so the core Sprite re-samples
// (the same id+generation invalidation ImagePng relies on). The clock fields
// (playback_pos_s/duration_s/fps/current_frame/play_state/loop_flag) are driven by the
// device-free VideoClockSystem; the element never holds frames or samples -- only handles.
template<class Provider, class Dim>
struct VideoMp4 {
    U32   source_id;          // -> host/Native MP4 source bytes (0 = none)
    U32   source_generation;
    U32   texture_id;         // current decoded frame's texture (valid once a frame uploads)
    U32   texture_generation; // bumped per presented frame -> Sprite re-samples
    U32   natural_width;      // video pixel dimensions (filled at load)
    U32   natural_height;
    U32   frame_count;        // total frames (0 = unknown / streaming)
    U32   current_frame;      // frame index the clock selected to present
    float playback_pos_s;     // playhead, seconds (advanced/synced by VideoClockSystem)
    float duration_s;         // total length, seconds
    float fps;                // nominal frame rate (maps time <-> frame index)
    U32   play_state;         // kVideo{Stopped,Playing,Paused}
    U32   loop_flag;          // 1 = wrap at duration, 0 = stop at end
    U32   load_state;         // kVideo{Unloaded,Loading,Ready,Failed}
    U32   flags;
};

RENDER2D_UI_REGISTER_COMPONENT(VideoMp4);

} // namespace Render2D::UI
