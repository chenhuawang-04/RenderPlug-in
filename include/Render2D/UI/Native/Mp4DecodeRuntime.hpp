#pragma once

// Render2D::UI -- Mp4DecodeRuntime: compressed samples -> a ring of decoded YUV420 frames.
//
// The codec-DEPENDENT half of decoding (UI_DESIGN.md §10, batch 3, stage 2), structured
// exactly like the rest of the Native layer: CPU-ONLY, ZERO INTERNAL ALLOCATION (the
// caller supplies the pixel arena AND the frame-slot table), so it pulls neither McVector
// nor MemoryCenter and is never reached from the umbrella UI.hpp. It owns frame MANAGEMENT
// -- a generation-validated ring keyed by presentation-frame index, with oldest-first
// eviction -- which is the genuinely reusable, codec-independent machinery.
//
// THE CODEC SEAM. Real H.264/H.265 entropy decoding is a heavyweight dependency (Vulkan
// Video as the optimal hardware end-state, or a software decoder like openh264 as a
// fallback) and a deliberate, gated submodule decision -- the same call libpng/SDL got in
// the core. Until that backend lands, the pixel production is the deterministic
// synthesizeYuv420() below: it fills planar YUV420 from (frame_index, the first sample
// byte) so the WHOLE downstream pipeline -- color-convert -> upload -> bind -- runs and is
// verified end-to-end WITHOUT a multi-megabyte codec or a device, the project's standard
// for testability. A real decoder is a drop-in for that one function: the ring, the
// handles, and every system above stay byte-for-byte identical. This is the AudioRuntime
// move (own playback / frame management; defer the codec) applied to video.
//
// FORMAT: planar YUV420 (the natural H.264/H.265 output). Per frame at plane_offset:
// Y[width*height], then U and V each [chroma_width*chroma_height] where chroma_* =
// ceil(dim/2). Frames are uniform-dimensioned (a track's frames share width/height), so
// slot i owns the fixed arena region [i*stride, (i+1)*stride); eviction reuses it in place.

#include <Render2D/Core/Types.hpp>

#include <span>

namespace Render2D::UI {

// Outcome of an Mp4DecodeRuntime call.
enum class VideoDecodeStatus : U32 {
    Ok = 0U,
    InvalidInput,  // not initialized / zero dimensions / dims differ from the ring's stride
    OutOfArena,    // the pixel arena can't hold one frame for this slot
    OutOfSlots,    // zero frame slots bound (a ring needs at least one)
    StaleHandle,   // generation mismatch / slot evicted (and maybe reused)
    NotFound,      // handle id is zero or out of range
};

// A handle to one decoded frame in the ring. id is (slot index + 1); 0 = null. The
// generation is matched against the slot, so a handle to an evicted-then-reused slot is
// rejected as stale -- the same id+generation refs the core uses for GPU resources.
struct VideoFrameRef {
    U32 id;
    U32 generation;
};

[[nodiscard]] inline constexpr bool isNullVideoFrameRef(VideoFrameRef ref_) noexcept
{
    return ref_.id == 0U;
}

// A generation-checked view of one decoded frame's planes (read-only). The spans point
// into the caller's pixel arena; valid until the slot is evicted. Plain spans/scalars so
// the umbrella-side VideoColorConvertSystem consumes it without naming a Native type.
struct VideoFrameView {
    std::span<const U8> y;
    std::span<const U8> u;
    std::span<const U8> v;
    U32 width;
    U32 height;
    U32 chroma_width;
    U32 chroma_height;
    U32 frame_index;
};

template<class Provider, class Dim>
class Mp4DecodeRuntime {
public:
    // One decoded frame's bookkeeping. POD; the caller owns the backing array.
    struct Frame {
        U32 frame_index;  // which presentation frame these pixels are
        U32 width;
        U32 height;
        U32 plane_offset; // byte offset of the Y plane within the pixel arena
        U32 generation;   // bumped on eviction; matched on resolve
        U32 in_use;       // 1 while holding a decoded frame, 0 when free
        U64 seq;          // monotonic decode order; the smallest in_use seq is the oldest
    };

    Mp4DecodeRuntime() = default;

    // Bind caller storage: the pixel arena (decoded YUV bytes) and the frame-slot ring.
    // Slots start at generation 1 so any zero-init handle is stale against a fresh slot.
    void initialize(std::span<U8> pixel_arena_, std::span<Frame> frames_) noexcept
    {
        pixel_arena = pixel_arena_;
        frames = frames_;
        stride = 0U;
        frame_width = 0U;
        frame_height = 0U;
        next_seq = 1U;
        live_count = 0U;
        for (Frame& f : frames) {
            f = {.frame_index = 0U, .width = 0U, .height = 0U, .plane_offset = 0U,
                 .generation = 1U, .in_use = 0U, .seq = 0U};
        }
        initialized = true;
    }

    // Ensure presentation frame `frame_index_` is decoded and return a handle to it. A
    // RING HIT (the frame is already resident) returns the existing handle and re-decodes
    // nothing, only marking it most-recently-used; a miss allocates a free slot or evicts
    // the oldest, then synthesizes the frame. width_/height_ must match the ring's first
    // frame (uniform dimensions). sample_ is the compressed bytes -- consumed by the
    // (currently synthetic) decoder; an empty span is allowed (treated as seed 0).
    VideoDecodeStatus decode(
        U32 frame_index_,
        U32 width_,
        U32 height_,
        std::span<const U8> sample_,
        VideoFrameRef& out_ref_) noexcept
    {
        U32 cw = 0U;
        U32 ch = 0U;
        U64 offset = 0U;
        U64 frame_size = 0U;
        bool hit = false;
        const VideoDecodeStatus status = acquireSlot(frame_index_, width_, height_, cw, ch, offset, frame_size, out_ref_, hit);
        if (status != VideoDecodeStatus::Ok || hit) {
            return status;
        }
        synthesizeYuv420(frame_index_, width_, height_, cw, ch, sample_,
                         std::span<U8>(pixel_arena.data() + offset, static_cast<Usize>(frame_size)));
        return VideoDecodeStatus::Ok;
    }

    // Store an EXTERNALLY-decoded planar YUV420 (I420) frame into the ring -- the
    // backend-agnostic seam behind synthesizeYuv420. The real hardware decoder
    // (VulkanVideoDecodeRuntime) deinterleaves its NV12 output to I420 and calls this; the
    // synthetic decode() path fills the same ring the same way. Everything downstream
    // (VideoFrameView / VideoColorConvertSystem / the handles) is byte-for-byte identical
    // regardless of which backend produced the pixels -- that is the whole point of the
    // seam. y_/u_/v_ must be tightly packed (width*height and chroma_w*chroma_h, chroma_* =
    // ceil(dim/2)). A frame already resident is left untouched (ring hit).
    VideoDecodeStatus store(
        U32 frame_index_,
        U32 width_,
        U32 height_,
        std::span<const U8> y_,
        std::span<const U8> u_,
        std::span<const U8> v_,
        VideoFrameRef& out_ref_) noexcept
    {
        const U32 cwv = (width_ + 1U) / 2U;
        const U32 chv = (height_ + 1U) / 2U;
        const Usize y_count = static_cast<Usize>(width_) * height_;
        const Usize c_count = static_cast<Usize>(cwv) * chv;
        if (width_ != 0U && height_ != 0U &&
            (y_.size() < y_count || u_.size() < c_count || v_.size() < c_count)) {
            out_ref_ = {.id = 0U, .generation = 0U};
            return VideoDecodeStatus::InvalidInput;
        }
        U32 cw = 0U;
        U32 ch = 0U;
        U64 offset = 0U;
        U64 frame_size = 0U;
        bool hit = false;
        const VideoDecodeStatus status = acquireSlot(frame_index_, width_, height_, cw, ch, offset, frame_size, out_ref_, hit);
        if (status != VideoDecodeStatus::Ok || hit) {
            return status;
        }
        U8* const base = pixel_arena.data() + offset;
        for (Usize i = 0U; i < y_count; ++i) { base[i] = y_[i]; }
        for (Usize i = 0U; i < c_count; ++i) { base[y_count + i] = u_[i]; }
        for (Usize i = 0U; i < c_count; ++i) { base[y_count + c_count + i] = v_[i]; }
        return VideoDecodeStatus::Ok;
    }

    // Generation-checked view of a decoded frame's three planes.
    VideoDecodeStatus resolve(VideoFrameRef ref_, VideoFrameView& out_view_) const noexcept
    {
        const Frame* f = nullptr;
        const VideoDecodeStatus status = lookup(ref_, f);
        if (status != VideoDecodeStatus::Ok) {
            return status;
        }
        const U32 cw = (f->width + 1U) / 2U;
        const U32 ch = (f->height + 1U) / 2U;
        const Usize y_count = static_cast<Usize>(f->width) * f->height;
        const Usize c_count = static_cast<Usize>(cw) * ch;
        const U8* base = pixel_arena.data() + f->plane_offset;
        out_view_ = {.y = std::span<const U8>(base, y_count),
                     .u = std::span<const U8>(base + y_count, c_count),
                     .v = std::span<const U8>(base + y_count + c_count, c_count),
                     .width = f->width, .height = f->height,
                     .chroma_width = cw, .chroma_height = ch, .frame_index = f->frame_index};
        return VideoDecodeStatus::Ok;
    }

    // Is presentation frame `frame_index_` currently resident in the ring?
    [[nodiscard]] bool contains(U32 frame_index_) const noexcept
    {
        U32 unused = 0U;
        return findResident(frame_index_, unused);
    }

    // Drop every decoded frame; bump live slots' generations so outstanding handles go
    // stale. Storage stays bound; the ring's dimensions reset (a new clip may differ).
    void reset() noexcept
    {
        for (Frame& f : frames) {
            if (f.in_use != 0U) {
                ++f.generation;
            }
            f.in_use = 0U;
        }
        stride = 0U;
        frame_width = 0U;
        frame_height = 0U;
        next_seq = 1U;
        live_count = 0U;
    }

    [[nodiscard]] U32 liveCount() const noexcept { return live_count; }
    [[nodiscard]] U32 capacityFrames() const noexcept { return static_cast<U32>(frames.size()); }
    [[nodiscard]] bool isInitialized() const noexcept { return initialized; }

    // THE CODEC SEAM (see the file header). Deterministically fill planar YUV420 from the
    // frame index + the first sample byte, so each frame is distinct and reproducible. A
    // real H.264/H.265 (or Vulkan Video) decoder replaces exactly this body; nothing else
    // in the runtime or the pipeline changes. out_ is one frame: Y[w*h] U[cw*ch] V[cw*ch].
    static void synthesizeYuv420(
        U32 frame_index_, U32 width_, U32 height_, U32 cw_, U32 ch_,
        std::span<const U8> sample_, std::span<U8> out_) noexcept
    {
        const U8 seed = sample_.empty() ? 0U : sample_[0];
        U8* const y = out_.data();
        for (U32 py = 0U; py < height_; ++py) {
            for (U32 px = 0U; px < width_; ++px) {
                y[static_cast<Usize>(py) * width_ + px] =
                    static_cast<U8>(frame_index_ + seed + px * 2U + py * 3U);
            }
        }
        U8* const u = y + static_cast<Usize>(width_) * height_;
        U8* const v = u + static_cast<Usize>(cw_) * ch_;
        for (U32 cy = 0U; cy < ch_; ++cy) {
            for (U32 cx = 0U; cx < cw_; ++cx) {
                const Usize i = static_cast<Usize>(cy) * cw_ + cx;
                u[i] = static_cast<U8>(0x80U + frame_index_ + cx);
                v[i] = static_cast<U8>(0x80U + frame_index_ + cy);
            }
        }
    }

private:
    // MP4 visual sample dimensions are u16; capping decode() at this keeps frame sizes
    // and arena offsets from overflowing U64.
    static constexpr U32 kMaxDimension = 0xFFFFU;

    // Shared slot management for decode()/store(): validate inputs, then either report a
    // ring HIT (out_hit_ = true, out_ref_ names the resident slot, no pixels to write) or
    // allocate a free/evicted slot and stamp its metadata (out_hit_ = false; the caller
    // then writes the frame's planes at out_offset_, sized out_frame_size_). On any error
    // status the ring is left unmutated (OutOfArena rejects before touching a slot).
    VideoDecodeStatus acquireSlot(
        U32 frame_index_, U32 width_, U32 height_,
        U32& out_cw_, U32& out_ch_, U64& out_offset_, U64& out_frame_size_,
        VideoFrameRef& out_ref_, bool& out_hit_) noexcept
    {
        out_ref_ = {.id = 0U, .generation = 0U};
        out_hit_ = false;
        if (!initialized || width_ == 0U || height_ == 0U ||
            width_ > kMaxDimension || height_ > kMaxDimension) {
            return VideoDecodeStatus::InvalidInput;
        }
        if (frames.empty()) {
            return VideoDecodeStatus::OutOfSlots;
        }
        if (stride != 0U && (width_ != frame_width || height_ != frame_height)) {
            return VideoDecodeStatus::InvalidInput; // ring is uniform-dimensioned
        }

        out_cw_ = (width_ + 1U) / 2U;
        out_ch_ = (height_ + 1U) / 2U;
        out_frame_size_ = static_cast<U64>(width_) * height_ + 2ULL * out_cw_ * out_ch_;

        // Ring hit: already resident -> refresh recency, return the existing handle.
        U32 hit = 0U;
        if (findResident(frame_index_, hit)) {
            frames[hit].seq = next_seq++;
            out_offset_ = frames[hit].plane_offset;
            out_ref_ = {.id = hit + 1U, .generation = frames[hit].generation};
            out_hit_ = true;
            return VideoDecodeStatus::Ok;
        }

        U32 slot = 0U;
        if (!findFreeSlot(slot)) {
            slot = oldestSlot();
        }
        const U64 offset = static_cast<U64>(slot) * out_frame_size_;
        if (offset + out_frame_size_ > pixel_arena.size()) {
            return VideoDecodeStatus::OutOfArena;
        }

        Frame& f = frames[slot];
        if (f.in_use != 0U) { // evicting a resident frame: stale its outstanding handles
            ++f.generation;
        } else {
            ++live_count;
        }
        f.frame_index = frame_index_;
        f.width = width_;
        f.height = height_;
        f.plane_offset = static_cast<U32>(offset);
        f.in_use = 1U;
        f.seq = next_seq++;

        if (stride == 0U) {
            stride = static_cast<U32>(out_frame_size_);
            frame_width = width_;
            frame_height = height_;
        }

        out_offset_ = offset;
        out_ref_ = {.id = slot + 1U, .generation = f.generation};
        return VideoDecodeStatus::Ok;
    }

    bool findResident(U32 frame_index_, U32& out_slot_) const noexcept
    {
        for (Usize i = 0U; i < frames.size(); ++i) {
            if (frames[i].in_use != 0U && frames[i].frame_index == frame_index_) {
                out_slot_ = static_cast<U32>(i);
                return true;
            }
        }
        return false;
    }

    bool findFreeSlot(U32& out_slot_) const noexcept
    {
        for (Usize i = 0U; i < frames.size(); ++i) {
            if (frames[i].in_use == 0U) {
                out_slot_ = static_cast<U32>(i);
                return true;
            }
        }
        return false;
    }

    // The resident slot with the smallest seq (decoded longest ago). frames is non-empty
    // and fully in_use when this is called (no free slot), so a valid slot always wins.
    [[nodiscard]] U32 oldestSlot() const noexcept
    {
        U32 best = 0U;
        U64 best_seq = frames[0].seq;
        for (Usize i = 1U; i < frames.size(); ++i) {
            if (frames[i].seq < best_seq) {
                best_seq = frames[i].seq;
                best = static_cast<U32>(i);
            }
        }
        return best;
    }

    VideoDecodeStatus lookup(VideoFrameRef ref_, const Frame*& out_frame_) const noexcept
    {
        out_frame_ = nullptr;
        if (!initialized) {
            return VideoDecodeStatus::InvalidInput;
        }
        if (ref_.id == 0U || ref_.id > frames.size()) {
            return VideoDecodeStatus::NotFound;
        }
        const Frame& f = frames[ref_.id - 1U];
        if (f.in_use == 0U || f.generation != ref_.generation) {
            return VideoDecodeStatus::StaleHandle;
        }
        out_frame_ = &f;
        return VideoDecodeStatus::Ok;
    }

    std::span<U8> pixel_arena{};
    std::span<Frame> frames{};
    U32 stride = 0U;        // bytes per frame once known (uniform dimensions)
    U32 frame_width = 0U;
    U32 frame_height = 0U;
    U64 next_seq = 1U;
    U32 live_count = 0U;
    bool initialized = false;
};

} // namespace Render2D::UI
