#pragma once

// Render2D::UI -- Mp4Demux: an ISO-BMFF (MP4) container -> a flat video sample table.
//
// The codec-INDEPENDENT half of decoding (UI_DESIGN.md §10, batch 3, stage 2): a
// container only says WHERE each compressed frame lives and WHEN it plays; turning
// those bytes into pixels is the decoder's job (Mp4DecodeRuntime). Demux is pure
// parsing, so -- like TextBuffer / AudioRuntime / PngDecodeRuntime -- it is CPU-ONLY
// with ZERO INTERNAL ALLOCATION and ZERO third-party dependency: ISO-BMFF is simple
// enough to walk by hand, the caller supplies the output sample array, and the
// runtime pulls neither McVector nor MemoryCenter. Like every Native runtime it is
// never reached from the public umbrella UI.hpp.
//
// MODEL (two phases, mirroring PngDecodeRuntime's readInfo/decode):
//   readInfo(mp4)        -- walk moov/trak/mdia/.../stbl of the FIRST video track ->
//                           codec + dimensions + timescale/duration + sample_count +
//                           the avcC/hvcC config byte-range (the decoder's SPS/PPS).
//                           No per-sample work.
//   extractSamples(mp4)  -- FLATTEN the sample table (stsc x stsz x stco x stts x ctts
//                           x stss) into one Mp4SampleEntry per frame: file offset,
//                           size, sync(keyframe) flag, decode-ts and presentation-ts
//                           (timescale ticks). out_count reports the sample count even
//                           when the caller buffer is too small (InsufficientCapacity),
//                           so the caller can resize and retry -- like PngDecodeRuntime
//                           reporting dimensions on InsufficientCapacity.
//
// Everything is bounds-checked against the source span: a box whose declared size
// runs past the buffer is treated as unwalkable (a required box then reads as absent ->
// NotMp4); an internally-inconsistent table (a count that exceeds its own bytes) is
// MalformedBox. No read ever leaves the input span.

#include <Render2D/Core/Types.hpp>

#include <span>

namespace Render2D::UI {

// Outcome of a demux call.
enum class Mp4Status : U32 {
    Ok = 0U,
    InvalidInput,         // empty / null source span / null out spans where size != 0
    NotMp4,               // no moov, no video track, or a required box is missing/unwalkable
    MalformedBox,         // an internally-inconsistent table (a count exceeds its own bytes)
    InsufficientCapacity, // out_samples_ smaller than sample_count (out_count_ still set)
};

// Which video codec the first track carries, from its stsd sample-entry fourcc. Demux
// itself is codec-agnostic (it only locates bytes); this is reported for the decoder.
enum class Mp4VideoCodec : U32 {
    Unknown = 0U,
    H264,   // 'avc1' / 'avc3'
    H265,   // 'hvc1' / 'hev1'
};

// Facts about the first video track, gathered by readInfo from the moov boxes. The
// config_* range points at the avcC/hvcC decoder-configuration record (SPS/PPS) within
// the SOURCE buffer -- the parameter sets a hardware/software decoder needs to start.
struct Mp4VideoInfo {
    Mp4VideoCodec codec;
    U32 width;          // coded width  (stsd VisualSampleEntry)
    U32 height;         // coded height
    U32 timescale;      // mdhd ticks per second (maps ticks <-> seconds)
    U64 duration;       // mdhd track duration, in timescale ticks (0 = unknown)
    U32 sample_count;   // number of samples (frames) in the track
    U32 config_offset;  // byte offset of the avcC/hvcC payload within the source (0 = none)
    U32 config_size;    // byte length of that payload
};

// One sample (frame) located in the source. offset/size address the compressed bytes;
// dts/pts are in timescale ticks (pts = dts + the ctts composition offset, >= 0).
struct Mp4SampleEntry {
    U64 offset;   // byte offset of the sample's compressed data in the source
    U32 size;     // sample size in bytes
    U32 is_sync;  // 1 if a sync sample (keyframe / IDR), else 0
    U64 dts;      // decode timestamp, in timescale ticks
    U64 pts;      // presentation timestamp, in timescale ticks
};

namespace mp4detail {

// Big-endian fixed-width reads. The caller guarantees [p, p+N) is in range.
[[nodiscard]] inline U16 rdU16(const U8* p_) noexcept
{
    return static_cast<U16>((static_cast<U16>(p_[0]) << 8) | static_cast<U16>(p_[1]));
}
[[nodiscard]] inline U32 rdU32(const U8* p_) noexcept
{
    return (static_cast<U32>(p_[0]) << 24) | (static_cast<U32>(p_[1]) << 16) |
           (static_cast<U32>(p_[2]) << 8) | static_cast<U32>(p_[3]);
}
[[nodiscard]] inline U64 rdU64(const U8* p_) noexcept
{
    return (static_cast<U64>(rdU32(p_)) << 32) | static_cast<U64>(rdU32(p_ + 4));
}

// A four-character box type packed big-endian, matching what rdU32 yields off the wire.
[[nodiscard]] inline constexpr U32 fourcc(char a_, char b_, char c_, char d_) noexcept
{
    return (static_cast<U32>(static_cast<U8>(a_)) << 24) | (static_cast<U32>(static_cast<U8>(b_)) << 16) |
           (static_cast<U32>(static_cast<U8>(c_)) << 8) | static_cast<U32>(static_cast<U8>(d_));
}

// A half-open byte range inside the source. All walking is expressed over these.
struct Range {
    const U8* begin;
    const U8* end;
    [[nodiscard]] Usize size() const noexcept { return static_cast<Usize>(end - begin); }
};

// One parsed box: its type and its PAYLOAD range (header already stripped). `ok` is
// false once iteration runs out or a header is malformed/truncated.
struct Box {
    U32 type;
    Range payload;
    bool ok;
};

// Walk child boxes within a range. Each nextBox() parses the [size][type] header at
// `cur`, returns the box payload, and advances past it. size==1 -> 64-bit largesize;
// size==0 -> box runs to the end of the enclosing range. A header that doesn't fit, or
// a size smaller than its own header, ends iteration with ok=false (caller treats a
// premature stop before finding a required box as NotMp4/MalformedBox).
struct BoxWalker {
    const U8* cur;
    const U8* end;

    [[nodiscard]] Box nextBox() noexcept
    {
        if (cur == nullptr || end - cur < 8) {
            return {.type = 0U, .payload = {nullptr, nullptr}, .ok = false};
        }
        U64 size = rdU32(cur);
        const U32 type = rdU32(cur + 4);
        const U8* body = cur + 8;
        if (size == 1U) { // 64-bit largesize follows the 8-byte header
            if (end - cur < 16) {
                return {.type = 0U, .payload = {nullptr, nullptr}, .ok = false};
            }
            size = rdU64(cur + 8);
            body = cur + 16;
        } else if (size == 0U) { // extends to the end of the enclosing range
            size = static_cast<U64>(end - cur);
        }
        const U64 header = static_cast<U64>(body - cur);
        if (size < header || size > static_cast<U64>(end - cur)) {
            return {.type = 0U, .payload = {nullptr, nullptr}, .ok = false};
        }
        const U8* box_end = cur + size;
        cur = box_end;
        return {.type = type, .payload = {body, box_end}, .ok = true};
    }
};

// Find the first child box of `type` within `range`; false if absent/truncated.
[[nodiscard]] inline bool findBox(Range range_, U32 type_, Range& out_payload_) noexcept
{
    BoxWalker w{.cur = range_.begin, .end = range_.end};
    for (Box b = w.nextBox(); b.ok; b = w.nextBox()) {
        if (b.type == type_) {
            out_payload_ = b.payload;
            return true;
        }
    }
    return false;
}

} // namespace mp4detail

// Stateless MP4 demuxer. Header-only and dependency-free; every method re-walks the
// container (cheap: a handful of box headers) so the type carries no state.
struct Mp4Demux {
    // Parse the first video track's facts. No per-sample work. NotMp4 if there is no
    // moov / no video track / no sample table; MalformedBox on inconsistent boxes.
    [[nodiscard]] static Mp4Status readInfo(std::span<const U8> mp4_, Mp4VideoInfo& out_info_) noexcept;

    // Flatten the first video track's sample table into out_samples_ (one entry per
    // frame). out_count_ is set to the sample count in every non-error case, including
    // InsufficientCapacity (out_samples_.size() < sample_count) so the caller can resize.
    // out_info_ reports the same facts as readInfo.
    [[nodiscard]] static Mp4Status extractSamples(
        std::span<const U8> mp4_,
        std::span<Mp4SampleEntry> out_samples_,
        U32& out_count_,
        Mp4VideoInfo& out_info_) noexcept;

    // Codec-independent timing in SECONDS, for stamping the playback component: total
    // duration (duration / timescale) and a nominal frame rate (sample_count / duration).
    // Both 0 when undeterminable (zero timescale / duration). Float-only so this stays
    // umbrella-safe -- the host fills a VideoSourceInfo for VideoDemuxSystem from these.
    static void timing(const Mp4VideoInfo& info_, float& out_duration_s_, float& out_fps_) noexcept
    {
        out_duration_s_ = 0.0F;
        out_fps_ = 0.0F;
        if (info_.timescale != 0U && info_.duration != 0U) {
            out_duration_s_ = static_cast<float>(static_cast<double>(info_.duration) /
                                                 static_cast<double>(info_.timescale));
            if (out_duration_s_ > 0.0F && info_.sample_count != 0U) {
                out_fps_ = static_cast<float>(info_.sample_count) / out_duration_s_;
            }
        }
    }

private:
    using Range = mp4detail::Range;

    // The located stbl tables + mdhd/stsd facts of the first video track. Spans point
    // into the source. Absent optional tables (ctts/stss) have empty spans.
    struct Layout {
        Mp4VideoCodec codec;
        U32 width;
        U32 height;
        U32 timescale;
        U64 duration;
        U32 config_offset;
        U32 config_size;
        Range stts;  // time-to-sample (required)
        Range stsc;  // sample-to-chunk (required)
        Range stsz;  // sample sizes (required)
        Range stco;  // 32-bit chunk offsets (this OR co64)
        Range co64;  // 64-bit chunk offsets
        Range ctts;  // composition offsets (optional)
        Range stss;  // sync samples (optional)
        bool co64_present;
    };

    // Walk moov -> first video trak -> mdia -> minf -> stbl, filling Layout. Returns
    // NotMp4 when a required box/track is missing.
    [[nodiscard]] static Mp4Status locate(std::span<const U8> mp4_, Layout& out_) noexcept;

    // Pull codec/width/height/config out of an stsd box payload.
    [[nodiscard]] static Mp4Status parseStsd(Range stsd_, const U8* src_base_, Layout& out_) noexcept;
};

inline Mp4Status Mp4Demux::parseStsd(Range stsd_, const U8* src_base_, Layout& out_) noexcept
{
    using namespace mp4detail;
    // FullBox(4) + entry_count(4), then the first SampleEntry box.
    if (stsd_.size() < 8U) {
        return Mp4Status::MalformedBox;
    }
    if (rdU32(stsd_.begin + 4) == 0U) {
        return Mp4Status::NotMp4; // a video track with zero sample descriptions
    }
    BoxWalker w{.cur = stsd_.begin + 8, .end = stsd_.end};
    const Box entry = w.nextBox();
    if (!entry.ok) {
        return Mp4Status::MalformedBox;
    }
    // VisualSampleEntry fixed part: SampleEntry(8) + pre/res(4) + pre_defined[3](12) +
    // width(2) + height(2) + ... (70 bytes total after the 8-byte SampleEntry header).
    if (entry.payload.size() < 78U) {
        return Mp4Status::MalformedBox;
    }
    const U8* e = entry.payload.begin;
    if (entry.type == fourcc('a', 'v', 'c', '1') || entry.type == fourcc('a', 'v', 'c', '3')) {
        out_.codec = Mp4VideoCodec::H264;
    } else if (entry.type == fourcc('h', 'v', 'c', '1') || entry.type == fourcc('h', 'e', 'v', '1')) {
        out_.codec = Mp4VideoCodec::H265;
    } else {
        out_.codec = Mp4VideoCodec::Unknown;
    }
    out_.width = rdU16(e + 24);
    out_.height = rdU16(e + 26);

    // The decoder-config box (avcC/hvcC) sits among the entry's child boxes, after the
    // 78-byte fixed part. Optional -- absent means the host supplies config out of band.
    out_.config_offset = 0U;
    out_.config_size = 0U;
    const U32 cfg_type = (out_.codec == Mp4VideoCodec::H265) ? fourcc('h', 'v', 'c', 'C')
                                                             : fourcc('a', 'v', 'c', 'C');
    Range cfg{};
    if (findBox({entry.payload.begin + 78, entry.payload.end}, cfg_type, cfg)) {
        out_.config_offset = static_cast<U32>(cfg.begin - src_base_);
        out_.config_size = static_cast<U32>(cfg.size());
    }
    return Mp4Status::Ok;
}

inline Mp4Status Mp4Demux::locate(std::span<const U8> mp4_, Layout& out_) noexcept
{
    using namespace mp4detail;
    if (mp4_.data() == nullptr || mp4_.empty()) {
        return Mp4Status::InvalidInput;
    }
    const U8* const base = mp4_.data();
    const Range file{base, base + mp4_.size()};

    Range moov{};
    if (!findBox(file, fourcc('m', 'o', 'o', 'v'), moov)) {
        return Mp4Status::NotMp4;
    }

    // Walk each trak; the first whose mdia/hdlr handler is 'vide' is our video track.
    BoxWalker traks{.cur = moov.begin, .end = moov.end};
    for (Box trak = traks.nextBox(); trak.ok; trak = traks.nextBox()) {
        if (trak.type != fourcc('t', 'r', 'a', 'k')) {
            continue;
        }
        Range mdia{};
        if (!findBox(trak.payload, fourcc('m', 'd', 'i', 'a'), mdia)) {
            continue;
        }
        Range hdlr{};
        if (!findBox(mdia, fourcc('h', 'd', 'l', 'r'), hdlr) || hdlr.size() < 12U) {
            continue;
        }
        if (rdU32(hdlr.begin + 8) != fourcc('v', 'i', 'd', 'e')) {
            continue; // sound / hint / timed-text track -- skip
        }

        // mdhd: timescale + duration (layout depends on the FullBox version).
        Range mdhd{};
        if (!findBox(mdia, fourcc('m', 'd', 'h', 'd'), mdhd) || mdhd.size() < 24U) {
            return Mp4Status::MalformedBox;
        }
        const U8 mdhd_ver = mdhd.begin[0];
        if (mdhd_ver == 1U) {
            if (mdhd.size() < 32U) {
                return Mp4Status::MalformedBox;
            }
            out_.timescale = rdU32(mdhd.begin + 20);
            out_.duration = rdU64(mdhd.begin + 24);
        } else {
            out_.timescale = rdU32(mdhd.begin + 12);
            out_.duration = rdU32(mdhd.begin + 16);
        }

        Range minf{};
        Range stbl{};
        if (!findBox(mdia, fourcc('m', 'i', 'n', 'f'), minf) ||
            !findBox(minf, fourcc('s', 't', 'b', 'l'), stbl)) {
            return Mp4Status::NotMp4;
        }
        Range stsd{};
        if (!findBox(stbl, fourcc('s', 't', 's', 'd'), stsd)) {
            return Mp4Status::NotMp4;
        }
        const Mp4Status sd = parseStsd(stsd, base, out_);
        if (sd != Mp4Status::Ok) {
            return sd;
        }

        // The required sample tables. stco OR co64 supplies chunk offsets.
        if (!findBox(stbl, fourcc('s', 't', 't', 's'), out_.stts) ||
            !findBox(stbl, fourcc('s', 't', 's', 'c'), out_.stsc) ||
            !findBox(stbl, fourcc('s', 't', 's', 'z'), out_.stsz)) {
            return Mp4Status::NotMp4;
        }
        out_.co64_present = findBox(stbl, fourcc('c', 'o', '6', '4'), out_.co64);
        if (!out_.co64_present && !findBox(stbl, fourcc('s', 't', 'c', 'o'), out_.stco)) {
            return Mp4Status::NotMp4;
        }
        // ctts / stss are optional.
        (void)findBox(stbl, fourcc('c', 't', 't', 's'), out_.ctts);
        (void)findBox(stbl, fourcc('s', 't', 's', 's'), out_.stss);
        return Mp4Status::Ok;
    }
    return Mp4Status::NotMp4; // no video track
}

inline Mp4Status Mp4Demux::readInfo(std::span<const U8> mp4_, Mp4VideoInfo& out_info_) noexcept
{
    out_info_ = {.codec = Mp4VideoCodec::Unknown, .width = 0U, .height = 0U, .timescale = 0U,
                 .duration = 0U, .sample_count = 0U, .config_offset = 0U, .config_size = 0U};
    Layout layout{};
    const Mp4Status status = locate(mp4_, layout);
    if (status != Mp4Status::Ok) {
        return status;
    }
    // sample_count is the stsz sample_count field (FullBox(4) + sample_size(4) + count(4)).
    if (layout.stsz.size() < 12U) {
        return Mp4Status::MalformedBox;
    }
    out_info_ = {.codec = layout.codec, .width = layout.width, .height = layout.height,
                 .timescale = layout.timescale, .duration = layout.duration,
                 .sample_count = mp4detail::rdU32(layout.stsz.begin + 8),
                 .config_offset = layout.config_offset, .config_size = layout.config_size};
    return Mp4Status::Ok;
}

inline Mp4Status Mp4Demux::extractSamples(
    std::span<const U8> mp4_,
    std::span<Mp4SampleEntry> out_samples_,
    U32& out_count_,
    Mp4VideoInfo& out_info_) noexcept
{
    using namespace mp4detail;
    out_count_ = 0U;
    const Mp4Status info_status = readInfo(mp4_, out_info_);
    if (info_status != Mp4Status::Ok) {
        return info_status;
    }
    if (out_samples_.data() == nullptr && !out_samples_.empty()) {
        return Mp4Status::InvalidInput;
    }
    Layout layout{};
    const Mp4Status loc = locate(mp4_, layout); // re-walk; cheap, keeps the API stateless
    if (loc != Mp4Status::Ok) {
        return loc;
    }
    const U32 sample_count = out_info_.sample_count;
    out_count_ = sample_count;
    if (sample_count == 0U) {
        return Mp4Status::Ok;
    }
    if (out_samples_.size() < sample_count) {
        return Mp4Status::InsufficientCapacity;
    }

    // --- table cursors. Each "entries" view is [count(4)] then count fixed records. ---
    // stsz: FullBox(4) sample_size(4) sample_count(4) [ size(4) x N if sample_size==0 ].
    const U32 uniform_size = rdU32(layout.stsz.begin + 4);
    const U8* stsz_sizes = layout.stsz.begin + 12;
    if (uniform_size == 0U &&
        layout.stsz.size() < static_cast<Usize>(12U) + static_cast<Usize>(sample_count) * 4U) {
        return Mp4Status::MalformedBox;
    }

    // stsc: FullBox(4) entry_count(4) [ first_chunk(4) samples_per_chunk(4) desc_idx(4) ].
    if (layout.stsc.size() < 8U) {
        return Mp4Status::MalformedBox;
    }
    const U32 stsc_count = rdU32(layout.stsc.begin + 4);
    const U8* stsc = layout.stsc.begin + 8;
    if (stsc_count == 0U ||
        layout.stsc.size() < static_cast<Usize>(8U) + static_cast<Usize>(stsc_count) * 12U) {
        return Mp4Status::MalformedBox;
    }

    // chunk offsets: stco (u32) or co64 (u64).
    const Range& chunks = layout.co64_present ? layout.co64 : layout.stco;
    if (chunks.size() < 8U) {
        return Mp4Status::MalformedBox;
    }
    const U32 chunk_count = rdU32(chunks.begin + 4);
    const U8* chunk_tab = chunks.begin + 8;
    const Usize chunk_stride = layout.co64_present ? 8U : 4U;
    if (chunk_count == 0U ||
        chunks.size() < static_cast<Usize>(8U) + static_cast<Usize>(chunk_count) * chunk_stride) {
        return Mp4Status::MalformedBox;
    }

    // stts: FullBox(4) entry_count(4) [ sample_count(4) sample_delta(4) ].
    if (layout.stts.size() < 8U) {
        return Mp4Status::MalformedBox;
    }
    const U32 stts_count = rdU32(layout.stts.begin + 4);
    const U8* stts = layout.stts.begin + 8;
    if (layout.stts.size() < static_cast<Usize>(8U) + static_cast<Usize>(stts_count) * 8U) {
        return Mp4Status::MalformedBox;
    }

    // ctts (optional): FullBox(4) entry_count(4) [ sample_count(4) sample_offset(4) ].
    const bool ctts_present = layout.ctts.begin != nullptr && layout.ctts.size() >= 8U;
    const U8 ctts_ver = ctts_present ? layout.ctts.begin[0] : 0U;
    const U32 ctts_count = ctts_present ? rdU32(layout.ctts.begin + 4) : 0U;
    const U8* ctts = ctts_present ? layout.ctts.begin + 8 : nullptr;
    // An empty ctts (present but entry_count == 0) carries no offset records, so its
    // payload is only 8 bytes. Treat it as absent: otherwise the per-sample loop would
    // read entry 0 (rdU32(ctts + 4)) past the payload -- an out-of-bounds read.
    const bool has_ctts = ctts_present && ctts_count != 0U;
    if (has_ctts && layout.ctts.size() < static_cast<Usize>(8U) + static_cast<Usize>(ctts_count) * 8U) {
        return Mp4Status::MalformedBox;
    }

    // stss (optional): FullBox(4) entry_count(4) [ sample_number(4) ]. Absent => all sync.
    const bool has_stss = layout.stss.begin != nullptr && layout.stss.size() >= 8U;
    const U32 stss_count = has_stss ? rdU32(layout.stss.begin + 4) : 0U;
    const U8* stss = has_stss ? layout.stss.begin + 8 : nullptr;
    if (has_stss && layout.stss.size() < static_cast<Usize>(8U) + static_cast<Usize>(stss_count) * 4U) {
        return Mp4Status::MalformedBox;
    }

    // --- single forward pass over samples, in chunk order (== sample number order) ---
    U32 stts_i = 0U;                                   // current stts entry
    U32 stts_remain = (stts_count != 0U) ? rdU32(stts) : 0U;
    U64 dts = 0U;                                      // accumulated decode timestamp
    U32 ctts_i = 0U;                                   // current ctts entry
    U32 ctts_remain = has_ctts && ctts_count != 0U ? rdU32(ctts) : 0U;
    U32 stss_i = 0U;                                   // next sync sample (1-based) cursor

    U32 stsc_i = 0U;                                   // current stsc entry
    U32 sample = 0U;                                   // 0-based sample index produced
    for (U32 chunk = 1U; chunk <= chunk_count && sample < sample_count; ++chunk) {
        // Advance the stsc cursor so entry stsc_i is the run covering this chunk.
        while (stsc_i + 1U < stsc_count && rdU32(stsc + (stsc_i + 1U) * 12U) <= chunk) {
            ++stsc_i;
        }
        const U32 spc = rdU32(stsc + stsc_i * 12U + 4U); // samples per chunk for this run
        U64 offset = (chunk_stride == 8U) ? rdU64(chunk_tab + static_cast<Usize>(chunk - 1U) * 8U)
                                          : rdU32(chunk_tab + static_cast<Usize>(chunk - 1U) * 4U);
        for (U32 s = 0U; s < spc && sample < sample_count; ++s) {
            const U32 size = (uniform_size != 0U) ? uniform_size : rdU32(stsz_sizes + static_cast<Usize>(sample) * 4U);

            // decode timestamp from stts run-length deltas
            while (stts_remain == 0U && stts_i + 1U < stts_count) {
                ++stts_i;
                stts_remain = rdU32(stts + static_cast<Usize>(stts_i) * 8U);
            }
            const U32 delta = (stts_count != 0U) ? rdU32(stts + static_cast<Usize>(stts_i) * 8U + 4U) : 0U;

            // presentation offset from ctts (v1 offsets are signed); pts = dts + offset
            I64 coffset = 0;
            if (has_ctts) {
                while (ctts_remain == 0U && ctts_i + 1U < ctts_count) {
                    ++ctts_i;
                    ctts_remain = rdU32(ctts + static_cast<Usize>(ctts_i) * 8U);
                }
                const U32 raw = rdU32(ctts + static_cast<Usize>(ctts_i) * 8U + 4U);
                coffset = (ctts_ver == 1U) ? static_cast<I64>(static_cast<I32>(raw)) : static_cast<I64>(raw);
                if (ctts_remain != 0U) {
                    --ctts_remain;
                }
            }
            const I64 pts_signed = static_cast<I64>(dts) + coffset;
            const U64 pts = (pts_signed > 0) ? static_cast<U64>(pts_signed) : 0U;

            // sync flag: present in stss (1-based) => keyframe; no stss => every sample
            U32 is_sync = has_stss ? 0U : 1U;
            if (has_stss) {
                while (stss_i < stss_count && rdU32(stss + static_cast<Usize>(stss_i) * 4U) < sample + 1U) {
                    ++stss_i;
                }
                if (stss_i < stss_count && rdU32(stss + static_cast<Usize>(stss_i) * 4U) == sample + 1U) {
                    is_sync = 1U;
                }
            }

            out_samples_[sample] = {.offset = offset, .size = size, .is_sync = is_sync, .dts = dts, .pts = pts};

            offset += size;
            dts += delta;
            if (stts_remain != 0U) {
                --stts_remain;
            }
            ++sample;
        }
    }

    // A well-formed table lays out exactly sample_count samples across its chunks.
    if (sample != sample_count) {
        return Mp4Status::MalformedBox;
    }
    return Mp4Status::Ok;
}

} // namespace Render2D::UI
