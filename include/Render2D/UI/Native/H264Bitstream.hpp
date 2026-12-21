#pragma once

// Render2D::UI -- H264Bitstream: parse an H.264 (AVC) elementary stream into the
// neutral POD parameter sets a hardware decoder needs, WITHOUT decoding a pixel.
//
// The bridge between Mp4Demux (which locates the compressed sample bytes) and the
// gated Vulkan Video decode runtime (which turns them into a frame on the GPU). A
// hardware decoder does the entropy/transform work, but it must first be TOLD the
// stream's parameters -- the SPS (dimensions, reference-frame count, POC model),
// the PPS (entropy mode, QP, deblocking), and each slice's header (frame_num,
// picture-order count, IDR id). Extracting those is light, exact, CPU-only bit
// parsing -- so it lives here in the Native layer with the same discipline as
// Mp4Demux: header-only, ZERO third-party dependency, ZERO allocation, and -- the
// key design choice -- it emits NEUTRAL POD structs (no Vulkan / vk_video type),
// so it compiles and unit-tests in the lean, Vulkan-free render2d_ui. The gated
// runtime translates these PODs into the StdVideoH264* structures Vulkan Video
// wants; this parser never names a backend, exactly like VideoSourceInfo /
// VideoDecodeRequest are POD seams across the Native<->system boundary.
//
// SCOPE: enough of ITU-T H.264 to drive a hardware decoder for the common case --
// SPS (all POC types; scaling lists skipped, not stored), PPS (through the
// optional High-profile tail), and slice HEADERS (not slice data -- the GPU does
// that). Progressive frames (frame_mbs_only or frame-coded); the field-picture
// fields are parsed so the reader stays aligned but interlace is reported, not
// resolved. Every read is bounds-checked against the payload; a stream that runs a
// reader past its end is reported Malformed, never an out-of-bounds access -- the
// same "no read leaves the span" contract Mp4Demux holds.
//
// NAL FORMAT: MP4 stores samples as length-prefixed NAL units (avcC's
// lengthSizeMinusOne+1 byte big-endian length, then the NAL); Annex-B elementary
// streams use 00 00 01 / 00 00 00 01 start codes. Both are iterated here. The
// 1-byte NAL header carries nal_ref_idc (2 bits) + nal_unit_type (5 bits); the
// bytes after it are the RBSP, which embeds emulation-prevention bytes (a 0x03
// inserted after any 00 00) that the bit reader transparently skips.

#include <Render2D/Core/Types.hpp>

#include <span>

namespace Render2D::UI {

// Outcome of a parse. Malformed = an internally-inconsistent / truncated stream (a
// reader ran past the payload); Unsupported = a syntactically valid stream this
// minimal parser does not model (e.g. multiple slice groups).
enum class H264Status : U32 {
    Ok = 0U,
    InvalidInput, // empty / null payload
    Unsupported,  // valid but outside this parser's modelled subset
    Malformed,    // truncated or inconsistent (a read ran past the payload)
};

// H.264 NAL unit types this parser distinguishes (Table 7-1, the ones that matter).
inline constexpr U8 kH264NalSliceNonIdr = 1U; // coded slice of a non-IDR picture
inline constexpr U8 kH264NalSliceIdr    = 5U; // coded slice of an IDR picture
inline constexpr U8 kH264NalSps         = 7U; // sequence parameter set
inline constexpr U8 kH264NalPps         = 8U; // picture parameter set

// slice_type % 5 categories (Table 7-6).
inline constexpr U8 kH264SliceP  = 0U;
inline constexpr U8 kH264SliceB  = 1U;
inline constexpr U8 kH264SliceI  = 2U;
inline constexpr U8 kH264SliceSp = 3U;
inline constexpr U8 kH264SliceSi = 4U;

namespace h264detail {

// An RBSP bit reader with transparent emulation-prevention removal. The H.264 RBSP
// escapes any 00 00 00/01/02/03 by inserting a 0x03 (so 00 00 03 xx decodes to
// 00 00 xx); this reader consumes bits MSB-first and drops those 0x03 bytes on the
// fly, so every syntax element sees the true RBSP. Reads past the end return 0 and
// latch overran(), so a truncated stream is caught by the caller, never UB.
class RbspBitReader {
public:
    RbspBitReader(const U8* data_, Usize size_) noexcept : data_(data_), size_(size_)
    {
        computeStopBit();
    }

    explicit RbspBitReader(std::span<const U8> rbsp_) noexcept
        : RbspBitReader(rbsp_.data(), rbsp_.size())
    {
    }

    // Read one bit (MSB-first). 0 past the end (latching overran()).
    [[nodiscard]] U32 readBit() noexcept
    {
        if (bits_left_ == 0U) {
            loadByte();
        }
        --bits_left_;
        ++rbsp_bit_pos_;
        return (cur_ >> bits_left_) & 1U;
    }

    // Read n (<=32) bits as an unsigned big-endian value.
    [[nodiscard]] U32 u(U32 n_) noexcept
    {
        U32 value = 0U;
        for (U32 i = 0U; i < n_; ++i) {
            value = (value << 1) | readBit();
        }
        return value;
    }

    // Read one flag bit.
    [[nodiscard]] bool flag() noexcept { return readBit() != 0U; }

    // ue(v): unsigned Exp-Golomb. leadingZeros zeros, a 1, then leadingZeros bits.
    [[nodiscard]] U32 ue() noexcept
    {
        U32 leading_zeros = 0U;
        while (readBit() == 0U && !overran_ && leading_zeros < 32U) {
            ++leading_zeros;
        }
        if (leading_zeros == 0U) {
            return 0U;
        }
        const U32 suffix = u(leading_zeros);
        return ((1U << leading_zeros) - 1U) + suffix;
    }

    // se(v): signed Exp-Golomb. k -> +ceil(k/2) for odd k, -k/2 for even k.
    [[nodiscard]] I32 se() noexcept
    {
        const U32 k = ue();
        const U32 magnitude = (k + 1U) >> 1;
        return (k & 1U) != 0U ? static_cast<I32>(magnitude) : -static_cast<I32>(magnitude);
    }

    // Is there RBSP data before the rbsp_stop_one_bit? (drives optional tails.)
    [[nodiscard]] bool moreRbspData() const noexcept
    {
        return has_stop_bit_ && rbsp_bit_pos_ < stop_bit_pos_;
    }

    // Did any read run past the payload? Then the stream was truncated/inconsistent.
    [[nodiscard]] bool overran() const noexcept { return overran_; }

private:
    // Pull the next RBSP byte into cur_, skipping an emulation-prevention 0x03.
    void loadByte() noexcept
    {
        if (raw_pos_ >= size_) {
            overran_ = true;
            cur_ = 0U;
            bits_left_ = 8U;
            return;
        }
        U8 b = data_[raw_pos_++];
        if (zero_run_ >= 2U && b == 0x03U) {
            zero_run_ = 0U; // emulation-prevention byte -> drop it, take the next
            if (raw_pos_ >= size_) {
                overran_ = true;
                cur_ = 0U;
                bits_left_ = 8U;
                return;
            }
            b = data_[raw_pos_++];
        }
        zero_run_ = (b == 0x00U) ? (zero_run_ + 1U) : 0U;
        cur_ = b;
        bits_left_ = 8U;
    }

    // Precompute the RBSP-space index of the rbsp_stop_one_bit (the last set bit).
    // The trailing region (stop bit + zero padding) never carries emulation bytes,
    // so the last non-zero RAW byte holds the stop bit; count RBSP bits up to it.
    void computeStopBit() noexcept
    {
        Usize rbsp_bits = 0U;
        Usize last_one = 0U;
        bool any = false;
        U32 zeros = 0U;
        Usize i = 0U;
        while (i < size_) {
            U8 b = data_[i++];
            if (zeros >= 2U && b == 0x03U) {
                zeros = 0U;
                continue; // emulation-prevention byte: not part of the RBSP
            }
            for (U32 bit = 0U; bit < 8U; ++bit) {
                ++rbsp_bits;
                if (((b >> (7U - bit)) & 1U) != 0U) {
                    last_one = rbsp_bits; // 1-based index of this set bit
                    any = true;
                }
            }
            zeros = (b == 0x00U) ? (zeros + 1U) : 0U;
        }
        has_stop_bit_ = any;
        stop_bit_pos_ = any ? (last_one - 1U) : 0U; // 0-based index of the stop bit
    }

    const U8* data_;
    Usize size_;
    Usize raw_pos_ = 0U;      // next raw byte to load
    Usize rbsp_bit_pos_ = 0U; // RBSP bits consumed so far (emulation bytes excluded)
    Usize stop_bit_pos_ = 0U; // RBSP index of the rbsp_stop_one_bit
    bool has_stop_bit_ = false;
    U32 cur_ = 0U;
    U32 bits_left_ = 0U;
    U32 zero_run_ = 0U;
    bool overran_ = false;
};

// Big-endian read of a 1..4 byte length prefix (avcC NAL lengths).
[[nodiscard]] inline U32 readSizePrefix(const U8* p_, U32 length_size_) noexcept
{
    U32 value = 0U;
    for (U32 i = 0U; i < length_size_; ++i) {
        value = (value << 8) | static_cast<U32>(p_[i]);
    }
    return value;
}

} // namespace h264detail

// Parsed SPS -- the sequence's fixed facts. Neutral POD: the gated runtime copies
// these into a StdVideoH264SequenceParameterSet. Scaling lists are skipped (flat
// default) -- flagged, not stored. coded_/cropped_ dimensions are derived.
struct H264Sps {
    U8  profile_idc;
    U8  level_idc;
    U8  constraint_set_flags;       // constraint_set0..5 packed in bits 7..2
    U8  seq_parameter_set_id;
    U8  chroma_format_idc;          // 0 mono, 1 = 4:2:0, 2 = 4:2:2, 3 = 4:4:4
    U8  separate_colour_plane_flag;
    U8  bit_depth_luma_minus8;
    U8  bit_depth_chroma_minus8;
    U8  qpprime_y_zero_transform_bypass_flag;
    U8  seq_scaling_matrix_present_flag;
    U8  log2_max_frame_num_minus4;
    U8  pic_order_cnt_type;
    U8  log2_max_pic_order_cnt_lsb_minus4;
    U8  delta_pic_order_always_zero_flag;
    I32 offset_for_non_ref_pic;         // POC type 1
    I32 offset_for_top_to_bottom_field; // POC type 1
    U8  num_ref_frames_in_pic_order_cnt_cycle;
    U8  max_num_ref_frames;
    U8  gaps_in_frame_num_value_allowed_flag;
    U32 pic_width_in_mbs_minus1;
    U32 pic_height_in_map_units_minus1;
    U8  frame_mbs_only_flag;
    U8  mb_adaptive_frame_field_flag;
    U8  direct_8x8_inference_flag;
    U8  frame_cropping_flag;
    U32 frame_crop_left_offset;
    U32 frame_crop_right_offset;
    U32 frame_crop_top_offset;
    U32 frame_crop_bottom_offset;
    U8  vui_parameters_present_flag;
    U8  valid;          // 1 once fully parsed
    U32 coded_width;    // (pic_width_in_mbs_minus1+1)*16
    U32 coded_height;   // FrameHeightInMbs*16
    U32 cropped_width;  // coded_width minus the crop window
    U32 cropped_height;
};

// Parsed PPS -- per-picture coding controls. Neutral POD -> StdVideoH264PictureParameterSet.
struct H264Pps {
    U8  pic_parameter_set_id;
    U8  seq_parameter_set_id;
    U8  entropy_coding_mode_flag;                    // 0 CAVLC, 1 CABAC
    U8  bottom_field_pic_order_in_frame_present_flag;
    U8  num_slice_groups_minus1;                     // >0 unsupported here
    U8  num_ref_idx_l0_default_active_minus1;
    U8  num_ref_idx_l1_default_active_minus1;
    U8  weighted_pred_flag;
    U8  weighted_bipred_idc;
    I32 pic_init_qp_minus26;
    I32 pic_init_qs_minus26;
    I32 chroma_qp_index_offset;
    U8  deblocking_filter_control_present_flag;
    U8  constrained_intra_pred_flag;
    U8  redundant_pic_cnt_present_flag;
    U8  transform_8x8_mode_flag;                     // High-profile tail
    I32 second_chroma_qp_index_offset;
    U8  pic_scaling_matrix_present_flag;
    U8  valid;
};

// Parsed slice header -- what the decoder needs to place a picture. Neutral POD ->
// StdVideoDecodeH264PictureInfo. Only the leading, always-present fields plus the
// IDR id and POC lsb are resolved (enough to drive a single-slice-per-frame decode);
// ref-list reordering / weighted-pred tables are the GPU's business, not parsed.
struct H264SliceHeader {
    U8  nal_unit_type;
    U8  nal_ref_idc;
    U8  idr_pic_flag;           // nal_unit_type == 5
    U32 first_mb_in_slice;
    U8  slice_type;             // raw 0..9
    U8  slice_type_mod5;        // slice_type % 5 (kH264Slice*)
    U8  pic_parameter_set_id;
    U32 frame_num;
    U8  field_pic_flag;
    U8  bottom_field_flag;
    U16 idr_pic_id;
    U32 pic_order_cnt_lsb;
    I32 delta_pic_order_cnt_bottom;
    U8  valid;
};

// The avcC decoder-configuration record (the SPS/PPS blob Mp4Demux locates), split
// into its parameter-set NAL payloads. Fixed caps keep it allocation-free; a record
// carrying more sets than the caps is reported Unsupported.
struct H264AvccConfig {
    static constexpr U32 kMaxSets = 8U;
    U8  configuration_version;
    U8  profile_idc;
    U8  level_idc;
    U32 length_size;                          // NAL length prefix bytes (1..4)
    U32 sps_count;
    U32 pps_count;
    std::span<const U8> sps[kMaxSets];        // each spans the SPS NAL (incl. header byte)
    std::span<const U8> pps[kMaxSets];
};

// Stateless H.264 parser -- every method re-reads from the caller's spans.
struct H264Parser {
    // Parse an SPS NAL PAYLOAD (the bytes AFTER the 1-byte NAL header). Fills out_
    // and derives coded/cropped dimensions. Unsupported for chroma models this build
    // does not size crop windows for; Malformed on truncation.
    [[nodiscard]] static H264Status parseSps(std::span<const U8> nal_payload_, H264Sps& out_) noexcept;

    // Parse a PPS NAL payload. Standalone (no SPS needed for the fields kept).
    [[nodiscard]] static H264Status parsePps(std::span<const U8> nal_payload_, H264Pps& out_) noexcept;

    // Parse a slice-header from its NAL payload, given the active SPS/PPS (needed for
    // frame_num width and the POC model). nal_ref_idc/nal_unit_type come from the NAL
    // header byte the caller already split off.
    [[nodiscard]] static H264Status parseSliceHeader(
        U8 nal_unit_type_,
        U8 nal_ref_idc_,
        std::span<const U8> nal_payload_,
        const H264Sps& sps_,
        const H264Pps& pps_,
        H264SliceHeader& out_) noexcept;

    // Split an avcC configuration record into its SPS/PPS NAL payload spans.
    [[nodiscard]] static H264Status parseAvccConfig(std::span<const U8> avcc_, H264AvccConfig& out_) noexcept;

    // Iterate length-prefixed (avcC/MP4) NAL units. cursor_ starts at 0; each call
    // yields one NAL's type/ref_idc and its payload (after the header byte) and
    // advances cursor_. Returns false at the end or on a malformed length.
    [[nodiscard]] static bool nextNalAvcc(
        std::span<const U8> data_,
        U32 length_size_,
        Usize& cursor_,
        U8& out_type_,
        U8& out_ref_idc_,
        std::span<const U8>& out_payload_) noexcept;

    // Iterate Annex-B (start-code delimited) NAL units.
    [[nodiscard]] static bool nextNalAnnexB(
        std::span<const U8> data_,
        Usize& cursor_,
        U8& out_type_,
        U8& out_ref_idc_,
        std::span<const U8>& out_payload_) noexcept;
};

inline H264Status H264Parser::parseSps(std::span<const U8> nal_payload_, H264Sps& out_) noexcept
{
    using h264detail::RbspBitReader;
    if (nal_payload_.data() == nullptr || nal_payload_.size() < 3U) {
        return H264Status::InvalidInput;
    }
    out_ = H264Sps{};
    RbspBitReader r(nal_payload_);

    out_.profile_idc = static_cast<U8>(r.u(8));
    out_.constraint_set_flags = static_cast<U8>(r.u(8)); // constraint_setN flags + 2 reserved
    out_.level_idc = static_cast<U8>(r.u(8));
    out_.seq_parameter_set_id = static_cast<U8>(r.ue());

    // High-and-above profiles carry the chroma / bit-depth / scaling-list block.
    out_.chroma_format_idc = 1U; // inferred 4:2:0 for the baseline family
    const U8 p = out_.profile_idc;
    const bool has_chroma_block =
        p == 100U || p == 110U || p == 122U || p == 244U || p == 44U ||
        p == 83U || p == 86U || p == 118U || p == 128U || p == 138U || p == 139U || p == 134U || p == 135U;
    if (has_chroma_block) {
        out_.chroma_format_idc = static_cast<U8>(r.ue());
        if (out_.chroma_format_idc == 3U) {
            out_.separate_colour_plane_flag = static_cast<U8>(r.readBit());
        }
        out_.bit_depth_luma_minus8 = static_cast<U8>(r.ue());
        out_.bit_depth_chroma_minus8 = static_cast<U8>(r.ue());
        out_.qpprime_y_zero_transform_bypass_flag = static_cast<U8>(r.readBit());
        out_.seq_scaling_matrix_present_flag = static_cast<U8>(r.readBit());
        if (out_.seq_scaling_matrix_present_flag != 0U) {
            // Skip the scaling lists (not stored; a flat default is used). 8 lists
            // for 4:2:0, 12 for 4:4:4. Each list is delta-coded and ends early.
            const U32 list_count = (out_.chroma_format_idc != 3U) ? 8U : 12U;
            for (U32 i = 0U; i < list_count; ++i) {
                if (r.readBit() != 0U) { // scaling_list_present_flag[i]
                    const U32 size = (i < 6U) ? 16U : 64U;
                    I32 last_scale = 8;
                    I32 next_scale = 8;
                    for (U32 j = 0U; j < size; ++j) {
                        if (next_scale != 0) {
                            const I32 delta = r.se();
                            next_scale = (last_scale + delta + 256) % 256;
                        }
                        last_scale = (next_scale == 0) ? last_scale : next_scale;
                    }
                }
            }
        }
    }

    out_.log2_max_frame_num_minus4 = static_cast<U8>(r.ue());
    out_.pic_order_cnt_type = static_cast<U8>(r.ue());
    if (out_.pic_order_cnt_type == 0U) {
        out_.log2_max_pic_order_cnt_lsb_minus4 = static_cast<U8>(r.ue());
    } else if (out_.pic_order_cnt_type == 1U) {
        out_.delta_pic_order_always_zero_flag = static_cast<U8>(r.readBit());
        out_.offset_for_non_ref_pic = r.se();
        out_.offset_for_top_to_bottom_field = r.se();
        out_.num_ref_frames_in_pic_order_cnt_cycle = static_cast<U8>(r.ue());
        for (U32 i = 0U; i < out_.num_ref_frames_in_pic_order_cnt_cycle; ++i) {
            (void)r.se(); // offset_for_ref_frame[i] -- skipped (runtime recomputes)
        }
    }

    out_.max_num_ref_frames = static_cast<U8>(r.ue());
    out_.gaps_in_frame_num_value_allowed_flag = static_cast<U8>(r.readBit());
    out_.pic_width_in_mbs_minus1 = r.ue();
    out_.pic_height_in_map_units_minus1 = r.ue();
    out_.frame_mbs_only_flag = static_cast<U8>(r.readBit());
    if (out_.frame_mbs_only_flag == 0U) {
        out_.mb_adaptive_frame_field_flag = static_cast<U8>(r.readBit());
    }
    out_.direct_8x8_inference_flag = static_cast<U8>(r.readBit());
    out_.frame_cropping_flag = static_cast<U8>(r.readBit());
    if (out_.frame_cropping_flag != 0U) {
        out_.frame_crop_left_offset = r.ue();
        out_.frame_crop_right_offset = r.ue();
        out_.frame_crop_top_offset = r.ue();
        out_.frame_crop_bottom_offset = r.ue();
    }
    out_.vui_parameters_present_flag = static_cast<U8>(r.readBit());
    // VUI is not needed to decode; stop here (we have all the required fields).

    if (r.overran()) {
        return H264Status::Malformed;
    }

    // Derived dimensions (7-13..7-19). FrameHeightInMbs = (2 - frame_mbs_only)*map_units.
    out_.coded_width = (out_.pic_width_in_mbs_minus1 + 1U) * 16U;
    const U32 frame_height_in_mbs =
        (2U - out_.frame_mbs_only_flag) * (out_.pic_height_in_map_units_minus1 + 1U);
    out_.coded_height = frame_height_in_mbs * 16U;

    // Crop units depend on the chroma sub-sampling (7-19..7-22).
    U32 crop_unit_x = 1U;
    U32 crop_unit_y = 2U - out_.frame_mbs_only_flag;
    if (out_.chroma_format_idc == 1U) { // 4:2:0
        crop_unit_x = 2U;
        crop_unit_y = 2U * (2U - out_.frame_mbs_only_flag);
    } else if (out_.chroma_format_idc == 2U) { // 4:2:2
        crop_unit_x = 2U;
        crop_unit_y = 1U * (2U - out_.frame_mbs_only_flag);
    }
    const U32 crop_x = crop_unit_x * (out_.frame_crop_left_offset + out_.frame_crop_right_offset);
    const U32 crop_y = crop_unit_y * (out_.frame_crop_top_offset + out_.frame_crop_bottom_offset);
    out_.cropped_width = (crop_x < out_.coded_width) ? (out_.coded_width - crop_x) : out_.coded_width;
    out_.cropped_height = (crop_y < out_.coded_height) ? (out_.coded_height - crop_y) : out_.coded_height;
    out_.valid = 1U;
    return H264Status::Ok;
}

inline H264Status H264Parser::parsePps(std::span<const U8> nal_payload_, H264Pps& out_) noexcept
{
    using h264detail::RbspBitReader;
    if (nal_payload_.data() == nullptr || nal_payload_.empty()) {
        return H264Status::InvalidInput;
    }
    out_ = H264Pps{};
    RbspBitReader r(nal_payload_);

    out_.pic_parameter_set_id = static_cast<U8>(r.ue());
    out_.seq_parameter_set_id = static_cast<U8>(r.ue());
    out_.entropy_coding_mode_flag = static_cast<U8>(r.readBit());
    out_.bottom_field_pic_order_in_frame_present_flag = static_cast<U8>(r.readBit());
    out_.num_slice_groups_minus1 = static_cast<U8>(r.ue());
    if (out_.num_slice_groups_minus1 != 0U) {
        return H264Status::Unsupported; // FMO / slice groups: not modelled
    }
    out_.num_ref_idx_l0_default_active_minus1 = static_cast<U8>(r.ue());
    out_.num_ref_idx_l1_default_active_minus1 = static_cast<U8>(r.ue());
    out_.weighted_pred_flag = static_cast<U8>(r.readBit());
    out_.weighted_bipred_idc = static_cast<U8>(r.u(2));
    out_.pic_init_qp_minus26 = r.se();
    out_.pic_init_qs_minus26 = r.se();
    out_.chroma_qp_index_offset = r.se();
    out_.deblocking_filter_control_present_flag = static_cast<U8>(r.readBit());
    out_.constrained_intra_pred_flag = static_cast<U8>(r.readBit());
    out_.redundant_pic_cnt_present_flag = static_cast<U8>(r.readBit());

    // Optional High-profile tail: present iff RBSP data remains before the stop bit.
    out_.second_chroma_qp_index_offset = out_.chroma_qp_index_offset; // inferred equal
    if (r.moreRbspData()) {
        out_.transform_8x8_mode_flag = static_cast<U8>(r.readBit());
        out_.pic_scaling_matrix_present_flag = static_cast<U8>(r.readBit());
        if (out_.pic_scaling_matrix_present_flag != 0U) {
            // Skip pic scaling lists (flat default used). Count per 8.2.4.
            const U32 list_count = 6U + ((out_.transform_8x8_mode_flag != 0U) ? 6U : 2U);
            for (U32 i = 0U; i < list_count; ++i) {
                if (r.readBit() != 0U) {
                    const U32 size = (i < 6U) ? 16U : 64U;
                    I32 last_scale = 8;
                    I32 next_scale = 8;
                    for (U32 j = 0U; j < size; ++j) {
                        if (next_scale != 0) {
                            const I32 delta = r.se();
                            next_scale = (last_scale + delta + 256) % 256;
                        }
                        last_scale = (next_scale == 0) ? last_scale : next_scale;
                    }
                }
            }
        }
        out_.second_chroma_qp_index_offset = r.se();
    }

    if (r.overran()) {
        return H264Status::Malformed;
    }
    out_.valid = 1U;
    return H264Status::Ok;
}

inline H264Status H264Parser::parseSliceHeader(
    U8 nal_unit_type_,
    U8 nal_ref_idc_,
    std::span<const U8> nal_payload_,
    const H264Sps& sps_,
    const H264Pps& pps_,
    H264SliceHeader& out_) noexcept
{
    using h264detail::RbspBitReader;
    if (nal_payload_.data() == nullptr || nal_payload_.empty()) {
        return H264Status::InvalidInput;
    }
    if (sps_.valid == 0U || pps_.valid == 0U) {
        return H264Status::InvalidInput;
    }
    out_ = H264SliceHeader{};
    out_.nal_unit_type = nal_unit_type_;
    out_.nal_ref_idc = nal_ref_idc_;
    out_.idr_pic_flag = (nal_unit_type_ == kH264NalSliceIdr) ? 1U : 0U;

    RbspBitReader r(nal_payload_);
    out_.first_mb_in_slice = r.ue();
    out_.slice_type = static_cast<U8>(r.ue());
    out_.slice_type_mod5 = static_cast<U8>(out_.slice_type % 5U);
    out_.pic_parameter_set_id = static_cast<U8>(r.ue());
    if (sps_.separate_colour_plane_flag != 0U) {
        (void)r.u(2); // colour_plane_id
    }
    const U32 frame_num_bits = static_cast<U32>(sps_.log2_max_frame_num_minus4) + 4U;
    out_.frame_num = r.u(frame_num_bits);

    if (sps_.frame_mbs_only_flag == 0U) {
        out_.field_pic_flag = static_cast<U8>(r.readBit());
        if (out_.field_pic_flag != 0U) {
            out_.bottom_field_flag = static_cast<U8>(r.readBit());
        }
    }
    if (out_.idr_pic_flag != 0U) {
        out_.idr_pic_id = static_cast<U16>(r.ue());
    }
    if (sps_.pic_order_cnt_type == 0U) {
        const U32 poc_bits = static_cast<U32>(sps_.log2_max_pic_order_cnt_lsb_minus4) + 4U;
        out_.pic_order_cnt_lsb = r.u(poc_bits);
        if (pps_.bottom_field_pic_order_in_frame_present_flag != 0U && out_.field_pic_flag == 0U) {
            out_.delta_pic_order_cnt_bottom = r.se();
        }
    }
    // Further fields (ref_pic_list_modification, dec_ref_pic_marking, ...) are not
    // needed to place the picture and are left to the GPU decoder.

    if (r.overran()) {
        return H264Status::Malformed;
    }
    out_.valid = 1U;
    return H264Status::Ok;
}

inline H264Status H264Parser::parseAvccConfig(std::span<const U8> avcc_, H264AvccConfig& out_) noexcept
{
    if (avcc_.data() == nullptr || avcc_.size() < 7U) {
        return H264Status::InvalidInput;
    }
    out_ = H264AvccConfig{};
    const U8* const p = avcc_.data();
    const Usize n = avcc_.size();
    out_.configuration_version = p[0];
    out_.profile_idc = p[1];
    out_.level_idc = p[3];
    out_.length_size = static_cast<U32>(p[4] & 0x03U) + 1U;

    Usize cursor = 5U;
    const U32 num_sps = static_cast<U32>(p[cursor++] & 0x1FU);
    if (num_sps > H264AvccConfig::kMaxSets) {
        return H264Status::Unsupported;
    }
    for (U32 i = 0U; i < num_sps; ++i) {
        if (cursor + 2U > n) {
            return H264Status::Malformed;
        }
        const U32 len = (static_cast<U32>(p[cursor]) << 8) | static_cast<U32>(p[cursor + 1U]);
        cursor += 2U;
        if (cursor + len > n) {
            return H264Status::Malformed;
        }
        out_.sps[i] = std::span<const U8>(p + cursor, len);
        cursor += len;
    }
    out_.sps_count = num_sps;

    if (cursor >= n) {
        return H264Status::Malformed;
    }
    const U32 num_pps = static_cast<U32>(p[cursor++]);
    if (num_pps > H264AvccConfig::kMaxSets) {
        return H264Status::Unsupported;
    }
    for (U32 i = 0U; i < num_pps; ++i) {
        if (cursor + 2U > n) {
            return H264Status::Malformed;
        }
        const U32 len = (static_cast<U32>(p[cursor]) << 8) | static_cast<U32>(p[cursor + 1U]);
        cursor += 2U;
        if (cursor + len > n) {
            return H264Status::Malformed;
        }
        out_.pps[i] = std::span<const U8>(p + cursor, len);
        cursor += len;
    }
    out_.pps_count = num_pps;
    return H264Status::Ok;
}

inline bool H264Parser::nextNalAvcc(
    std::span<const U8> data_,
    U32 length_size_,
    Usize& cursor_,
    U8& out_type_,
    U8& out_ref_idc_,
    std::span<const U8>& out_payload_) noexcept
{
    if (length_size_ < 1U || length_size_ > 4U) {
        return false;
    }
    const U8* const p = data_.data();
    const Usize n = data_.size();
    if (cursor_ + length_size_ > n) {
        return false;
    }
    const U32 nal_len = h264detail::readSizePrefix(p + cursor_, length_size_);
    cursor_ += length_size_;
    if (nal_len == 0U || cursor_ + nal_len > n) {
        return false;
    }
    const U8 header = p[cursor_];
    out_ref_idc_ = static_cast<U8>((header >> 5) & 0x03U);
    out_type_ = static_cast<U8>(header & 0x1FU);
    out_payload_ = std::span<const U8>(p + cursor_ + 1U, nal_len - 1U);
    cursor_ += nal_len;
    return true;
}

inline bool H264Parser::nextNalAnnexB(
    std::span<const U8> data_,
    Usize& cursor_,
    U8& out_type_,
    U8& out_ref_idc_,
    std::span<const U8>& out_payload_) noexcept
{
    const U8* const p = data_.data();
    const Usize n = data_.size();

    // Find the next start code (00 00 01, optionally 00 00 00 01) at/after cursor_.
    auto findStart = [&](Usize from_, Usize& code_end_) -> bool {
        for (Usize i = from_; i + 3U <= n; ++i) {
            if (p[i] == 0x00U && p[i + 1U] == 0x00U && p[i + 2U] == 0x01U) {
                code_end_ = i + 3U;
                return true;
            }
        }
        return false;
    };

    Usize nal_start = 0U;
    if (!findStart(cursor_, nal_start)) {
        return false;
    }
    // The next start code (if any) bounds this NAL.
    Usize next_start_code = 0U;
    Usize nal_end = n;
    if (findStart(nal_start, next_start_code)) {
        nal_end = next_start_code - 3U;
        // A 4-byte start code (00 00 00 01) leaves a trailing 00 before it.
        while (nal_end > nal_start && p[nal_end - 1U] == 0x00U) {
            --nal_end;
        }
    }
    if (nal_end <= nal_start) {
        return false;
    }
    const U8 header = p[nal_start];
    out_ref_idc_ = static_cast<U8>((header >> 5) & 0x03U);
    out_type_ = static_cast<U8>(header & 0x1FU);
    out_payload_ = std::span<const U8>(p + nal_start + 1U, nal_end - nal_start - 1U);
    cursor_ = nal_end;
    return true;
}

} // namespace Render2D::UI
