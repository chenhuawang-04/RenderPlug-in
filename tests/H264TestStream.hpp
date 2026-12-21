#pragma once

// Test scaffolding for the H.264 path (render2d.ui.h264_bitstream + the Vulkan Video
// decode test). Two jobs:
//
//   1. A bit WRITER (the inverse of Native/H264Bitstream.hpp's reader) so the parser
//      test can round-trip: write SPS/PPS/slice syntax elements with KNOWN values,
//      package them as NAL units, and assert the parser reads exactly those back.
//
//   2. An encoder-free REAL H.264 bitstream: a keyframe (IDR) built entirely from
//      I_PCM macroblocks. I_PCM stores luma/chroma samples RAW (no prediction, no
//      transform, no entropy-coded residual), and the slice sets
//      disable_deblocking_filter_idc=1, so the decoded picture equals the bytes we
//      wrote -- BYTE FOR BYTE. That lets the Vulkan Video decode test verify real
//      hardware decode with pixel-exactness and NO external encoder (there is no
//      ffmpeg here). The NAL packager inserts emulation-prevention bytes, so the raw
//      sample bytes (which contain 00 00 runs) survive the container.
//
// Header-only, no Vulkan, no allocation beyond caller-provided arrays -- it only uses
// the core U8/U32 types, so both the lean parser test and the gated decode test share it.

#include <Render2D/Core/Types.hpp>

#include <span>

namespace Render2D::UITest {

using Render2D::I32;
using Render2D::U16;
using Render2D::U32;
using Render2D::U8;
using Render2D::Usize;

// A big-endian bit writer over caller storage (which MUST start zero-filled: putBit
// only sets 1-bits). Mirrors the reader's ue/se Exp-Golomb coding.
struct BitWriter {
    std::span<U8> buf;
    Usize bit_len = 0U;

    explicit BitWriter(std::span<U8> buf_) noexcept : buf(buf_) {}

    void putBit(U32 bit_) noexcept
    {
        if ((bit_ & 1U) != 0U) {
            buf[bit_len >> 3] |= static_cast<U8>(0x80U >> (bit_len & 7U));
        }
        ++bit_len;
    }

    void putBits(U32 value_, U32 n_) noexcept
    {
        for (U32 i = 0U; i < n_; ++i) {
            putBit((value_ >> (n_ - 1U - i)) & 1U);
        }
    }

    // ue(v): x = value+1, write (bitlen(x)-1) zeros then x in bitlen(x) bits.
    void ue(U32 value_) noexcept
    {
        const U32 x = value_ + 1U;
        U32 nbits = 0U;
        while ((x >> nbits) != 0U) {
            ++nbits;
        }
        for (U32 i = 0U; i + 1U < nbits; ++i) {
            putBit(0U);
        }
        for (U32 i = 0U; i < nbits; ++i) {
            putBit((x >> (nbits - 1U - i)) & 1U);
        }
    }

    // se(v): map to codeNum then ue. v>0 -> 2v-1, v<=0 -> -2v.
    void se(I32 value_) noexcept
    {
        const U32 code = (value_ > 0) ? static_cast<U32>(2 * value_ - 1) : static_cast<U32>(-2 * value_);
        ue(code);
    }

    void byteAlignZero() noexcept
    {
        while ((bit_len & 7U) != 0U) {
            putBit(0U);
        }
    }

    // rbsp_trailing_bits: a stop 1-bit then zero padding to the byte.
    void rbspTrailingBits() noexcept
    {
        putBit(1U);
        byteAlignZero();
    }

    // Append a whole byte (caller ensures byte alignment first).
    void putByte(U32 value_) noexcept { putBits(value_ & 0xFFU, 8U); }

    [[nodiscard]] Usize byteLen() const noexcept { return (bit_len + 7U) >> 3; }
    [[nodiscard]] std::span<const U8> bytes() const noexcept { return std::span<const U8>(buf.data(), byteLen()); }
};

// Knobs for the SPS the tests build. Defaults describe a 16x16, 4:2:0, POC-type-0
// clip -- the minimum a hardware decoder needs.
struct SpsParams {
    U8  profile_idc = 66U;        // 66 Baseline; set 100 to exercise the High chroma block
    U8  level_idc = 30U;
    U8  seq_parameter_set_id = 0U;
    U8  chroma_format_idc = 1U;   // only emitted for High+; 1 = 4:2:0
    U8  log2_max_frame_num_minus4 = 0U;
    U8  log2_max_pic_order_cnt_lsb_minus4 = 0U;
    U8  max_num_ref_frames = 1U;
    U32 width_in_mbs = 1U;        // frame width  = 16 * width_in_mbs
    U32 height_in_map_units = 1U; // frame height = 16 * height_in_map_units (frame_mbs_only)
    U8  frame_cropping_flag = 0U;
    U32 crop_left = 0U;
    U32 crop_right = 0U;
    U32 crop_top = 0U;
    U32 crop_bottom = 0U;
};

struct PpsParams {
    U8  pic_parameter_set_id = 0U;
    U8  seq_parameter_set_id = 0U;
    U8  entropy_coding_mode_flag = 0U;                     // 0 = CAVLC (required by the I_PCM builder)
    U8  deblocking_filter_control_present_flag = 1U;       // 1 so the slice can disable deblocking
    I32 chroma_qp_index_offset = 0;
    bool high_tail = false;                                // emit transform_8x8 + second_chroma tail
    U8  transform_8x8_mode_flag = 0U;
    I32 second_chroma_qp_index_offset = 0;
};

// --- SPS / PPS RBSP builders ---------------------------------------------------------

inline void buildSpsRbsp(BitWriter& w_, const SpsParams& p_) noexcept
{
    w_.putBits(p_.profile_idc, 8U);
    w_.putBits(0U, 8U); // constraint_set flags + reserved zero bits
    w_.putBits(p_.level_idc, 8U);
    w_.ue(p_.seq_parameter_set_id);
    if (p_.profile_idc == 100U || p_.profile_idc == 110U || p_.profile_idc == 122U ||
        p_.profile_idc == 244U || p_.profile_idc == 44U || p_.profile_idc == 83U ||
        p_.profile_idc == 86U || p_.profile_idc == 118U || p_.profile_idc == 128U) {
        w_.ue(p_.chroma_format_idc); // (separate_colour_plane only for 4:4:4 -- not built)
        w_.ue(0U);                   // bit_depth_luma_minus8
        w_.ue(0U);                   // bit_depth_chroma_minus8
        w_.putBit(0U);               // qpprime_y_zero_transform_bypass_flag
        w_.putBit(0U);               // seq_scaling_matrix_present_flag
    }
    w_.ue(p_.log2_max_frame_num_minus4);
    w_.ue(0U);                                  // pic_order_cnt_type = 0
    w_.ue(p_.log2_max_pic_order_cnt_lsb_minus4);
    w_.ue(p_.max_num_ref_frames);
    w_.putBit(0U);                              // gaps_in_frame_num_value_allowed_flag
    w_.ue(p_.width_in_mbs - 1U);                // pic_width_in_mbs_minus1
    w_.ue(p_.height_in_map_units - 1U);         // pic_height_in_map_units_minus1
    w_.putBit(1U);                              // frame_mbs_only_flag
    w_.putBit(1U);                              // direct_8x8_inference_flag
    w_.putBit(p_.frame_cropping_flag);
    if (p_.frame_cropping_flag != 0U) {
        w_.ue(p_.crop_left);
        w_.ue(p_.crop_right);
        w_.ue(p_.crop_top);
        w_.ue(p_.crop_bottom);
    }
    w_.putBit(0U);                              // vui_parameters_present_flag
    w_.rbspTrailingBits();
}

inline void buildPpsRbsp(BitWriter& w_, const PpsParams& p_) noexcept
{
    w_.ue(p_.pic_parameter_set_id);
    w_.ue(p_.seq_parameter_set_id);
    w_.putBit(p_.entropy_coding_mode_flag);
    w_.putBit(0U); // bottom_field_pic_order_in_frame_present_flag
    w_.ue(0U);     // num_slice_groups_minus1
    w_.ue(0U);     // num_ref_idx_l0_default_active_minus1
    w_.ue(0U);     // num_ref_idx_l1_default_active_minus1
    w_.putBit(0U); // weighted_pred_flag
    w_.putBits(0U, 2U); // weighted_bipred_idc
    w_.se(0);      // pic_init_qp_minus26
    w_.se(0);      // pic_init_qs_minus26
    w_.se(p_.chroma_qp_index_offset);
    w_.putBit(p_.deblocking_filter_control_present_flag);
    w_.putBit(0U); // constrained_intra_pred_flag
    w_.putBit(0U); // redundant_pic_cnt_present_flag
    if (p_.high_tail) {
        w_.putBit(p_.transform_8x8_mode_flag);
        w_.putBit(0U); // pic_scaling_matrix_present_flag
        w_.se(p_.second_chroma_qp_index_offset);
    }
    w_.rbspTrailingBits();
}

// Write ONE I_PCM macroblock's samples: mb_type=25 (ue), byte-align, then 256 luma +
// 64 Cb + 64 Cr raw bytes pulled from the full-frame planes at macroblock (mbx_,mby_).
inline void writeIPcmMacroblock(
    BitWriter& w_,
    U32 mbx_, U32 mby_,
    std::span<const U8> y_, std::span<const U8> u_, std::span<const U8> v_,
    U32 width_) noexcept
{
    const U32 cw = width_ / 2U;
    w_.ue(25U);          // mb_type = I_PCM
    w_.byteAlignZero();  // pcm_alignment_zero_bit(s)
    for (U32 yy = 0U; yy < 16U; ++yy) {
        for (U32 xx = 0U; xx < 16U; ++xx) {
            w_.putByte(y_[static_cast<Usize>(mby_ * 16U + yy) * width_ + (mbx_ * 16U + xx)]);
        }
    }
    for (U32 cy = 0U; cy < 8U; ++cy) {
        for (U32 cx = 0U; cx < 8U; ++cx) {
            w_.putByte(u_[static_cast<Usize>(mby_ * 8U + cy) * cw + (mbx_ * 8U + cx)]);
        }
    }
    for (U32 cy = 0U; cy < 8U; ++cy) {
        for (U32 cx = 0U; cx < 8U; ++cx) {
            w_.putByte(v_[static_cast<Usize>(mby_ * 8U + cy) * cw + (mbx_ * 8U + cx)]);
        }
    }
}

// Build an IDR slice RBSP whose every macroblock is I_PCM, covering a width_ x height_
// (multiples of 16) frame with 4:2:0 planes. Deblocking is disabled so the decoded
// output equals the raw plane bytes exactly.
inline void buildIdrPcmSliceRbsp(
    BitWriter& w_,
    U32 width_, U32 height_,
    std::span<const U8> y_, std::span<const U8> u_, std::span<const U8> v_) noexcept
{
    // slice_header
    w_.ue(0U);      // first_mb_in_slice
    w_.ue(2U);      // slice_type = I
    w_.ue(0U);      // pic_parameter_set_id
    w_.putBits(0U, 4U); // frame_num (log2_max_frame_num = 4 bits)
    w_.ue(0U);      // idr_pic_id
    w_.putBits(0U, 4U); // pic_order_cnt_lsb (log2_max_poc_lsb = 4 bits)
    w_.putBit(0U);  // dec_ref_pic_marking: no_output_of_prior_pics_flag
    w_.putBit(0U);  // dec_ref_pic_marking: long_term_reference_flag
    w_.se(0);       // slice_qp_delta
    w_.ue(1U);      // disable_deblocking_filter_idc = 1 (deblocking OFF -> raw PCM out)

    // slice_data: one I_PCM macroblock per position, raster order.
    const U32 mbw = width_ / 16U;
    const U32 mbh = height_ / 16U;
    for (U32 mby = 0U; mby < mbh; ++mby) {
        for (U32 mbx = 0U; mbx < mbw; ++mbx) {
            writeIPcmMacroblock(w_, mbx, mby, y_, u_, v_, width_);
        }
    }
    w_.rbspTrailingBits();
}

// --- NAL packaging (emulation-prevention insertion) ----------------------------------

// Escape an RBSP into a NAL payload: insert 0x03 after every 00 00 that is followed by
// a byte <= 0x03. Returns the escaped length written into out_.
inline Usize escapeRbsp(std::span<const U8> rbsp_, std::span<U8> out_) noexcept
{
    Usize o = 0U;
    U32 zeros = 0U;
    for (const U8 b : rbsp_) {
        if (zeros >= 2U && b <= 0x03U) {
            out_[o++] = 0x03U;
            zeros = 0U;
        }
        out_[o++] = b;
        zeros = (b == 0x00U) ? (zeros + 1U) : 0U;
    }
    return o;
}

// Compose a NAL unit into out_: [nal header byte][escaped rbsp]. Returns bytes written.
inline Usize buildNal(U8 nal_ref_idc_, U8 nal_unit_type_, std::span<const U8> rbsp_, std::span<U8> out_) noexcept
{
    out_[0] = static_cast<U8>(((nal_ref_idc_ & 0x03U) << 5) | (nal_unit_type_ & 0x1FU));
    const Usize escaped = escapeRbsp(rbsp_, out_.subspan(1U));
    return 1U + escaped;
}

// Prepend a 4-byte big-endian length to a NAL (the avcC/MP4 sample framing).
inline Usize prefixLength(std::span<const U8> nal_, std::span<U8> out_) noexcept
{
    const U32 n = static_cast<U32>(nal_.size());
    out_[0] = static_cast<U8>((n >> 24) & 0xFFU);
    out_[1] = static_cast<U8>((n >> 16) & 0xFFU);
    out_[2] = static_cast<U8>((n >> 8) & 0xFFU);
    out_[3] = static_cast<U8>(n & 0xFFU);
    for (Usize i = 0U; i < nal_.size(); ++i) {
        out_[4U + i] = nal_[i];
    }
    return 4U + nal_.size();
}

// Prepend a 4-byte Annex-B start code (00 00 00 01) to a NAL.
inline Usize prefixStartCode(std::span<const U8> nal_, std::span<U8> out_) noexcept
{
    out_[0] = 0x00U;
    out_[1] = 0x00U;
    out_[2] = 0x00U;
    out_[3] = 0x01U;
    for (Usize i = 0U; i < nal_.size(); ++i) {
        out_[4U + i] = nal_[i];
    }
    return 4U + nal_.size();
}

// Prepend a 3-byte Annex-B start code (00 00 01) to a NAL -- what most hardware
// video-decode bitstream parsers expect for the slice offset to point at.
inline Usize prefixStartCode3(std::span<const U8> nal_, std::span<U8> out_) noexcept
{
    out_[0] = 0x00U;
    out_[1] = 0x00U;
    out_[2] = 0x01U;
    for (Usize i = 0U; i < nal_.size(); ++i) {
        out_[3U + i] = nal_[i];
    }
    return 3U + nal_.size();
}

// Build an avcC decoder-configuration record from one SPS and one PPS NAL (each passed
// as the full NAL unit incl. its header byte). Returns bytes written into out_.
inline Usize buildAvccConfig(std::span<const U8> sps_nal_, std::span<const U8> pps_nal_, std::span<U8> out_) noexcept
{
    Usize o = 0U;
    out_[o++] = 1U;                       // configurationVersion
    out_[o++] = sps_nal_[1];              // AVCProfileIndication (SPS profile_idc)
    out_[o++] = sps_nal_[2];              // profile_compatibility
    out_[o++] = sps_nal_[3];              // AVCLevelIndication
    out_[o++] = 0xFFU;                    // 6 reserved 1s + lengthSizeMinusOne = 3
    out_[o++] = 0xE1U;                    // 3 reserved 1s + numOfSequenceParameterSets = 1
    out_[o++] = static_cast<U8>((sps_nal_.size() >> 8) & 0xFFU);
    out_[o++] = static_cast<U8>(sps_nal_.size() & 0xFFU);
    for (const U8 b : sps_nal_) {
        out_[o++] = b;
    }
    out_[o++] = 1U;                       // numOfPictureParameterSets
    out_[o++] = static_cast<U8>((pps_nal_.size() >> 8) & 0xFFU);
    out_[o++] = static_cast<U8>(pps_nal_.size() & 0xFFU);
    for (const U8 b : pps_nal_) {
        out_[o++] = b;
    }
    return o;
}

} // namespace Render2D::UITest
