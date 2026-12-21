// render2d.ui.h264_bitstream -- the H.264 parameter-set / slice-header parser
// (Native/H264Bitstream.hpp), the bridge from Mp4Demux's compressed samples to the
// StdVideoH264* structures a Vulkan Video decoder needs. Codec-header parsing is
// pure, exact bit work, so -- like mp4_demux -- it proves out with no device and no
// codec: the H264TestStream bit WRITER emits SPS/PPS/slice syntax with KNOWN values,
// and every parse asserts those exact values back (a true round-trip). Also covers
// the emulation-prevention reader, avcC config split, and NAL iteration (Annex-B +
// length-prefixed).

#include <Render2D/UI/Native/H264Bitstream.hpp>

#include "H264TestStream.hpp"
#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Render2D::U8;
using Render2D::U32;
using Render2D::Usize;
namespace UI = Render2D::UI;
namespace T = Render2D::UITest;

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- RbspBitReader: emulation-prevention removal + Exp-Golomb ---------------------
    {
        // {00 00 03 55} is the escaped form of RBSP {00 00 55}; the reader drops 0x03.
        const std::array<U8, 4> escaped{{0x00U, 0x00U, 0x03U, 0x55U}};
        UI::h264detail::RbspBitReader r{std::span<const U8>(escaped)};
        R2D_TEST_CHECK_EQ(ctx, r.u(8), 0x00U);
        R2D_TEST_CHECK_EQ(ctx, r.u(8), 0x00U);
        R2D_TEST_CHECK_EQ(ctx, r.u(8), 0x55U);
        R2D_TEST_CHECK(ctx, !r.overran());

        // ue/se on a hand-laid pattern: "1" -> 0, "010" -> 1, "011" -> 2.
        const std::array<U8, 1> golomb{{0b1'010'011'0U}}; // ue0, ue1, ue2, then a pad bit
        UI::h264detail::RbspBitReader g{std::span<const U8>(golomb)};
        R2D_TEST_CHECK_EQ(ctx, g.ue(), 0U);
        R2D_TEST_CHECK_EQ(ctx, g.ue(), 1U);
        R2D_TEST_CHECK_EQ(ctx, g.ue(), 2U);
    }

    // --- SPS (baseline) round-trip, with cropping: 1920x1088 coded -> 1920x1080 ------
    {
        std::array<U8, 64> rbsp{};
        T::BitWriter w{std::span<U8>(rbsp)};
        T::SpsParams sp;
        sp.profile_idc = 66U;
        sp.width_in_mbs = 120U;         // 1920
        sp.height_in_map_units = 68U;   // 1088 coded
        sp.frame_cropping_flag = 1U;
        sp.crop_bottom = 4U;            // 4:2:0 frame -> crop_unit_y = 2 -> removes 8 rows
        T::buildSpsRbsp(w, sp);

        std::array<U8, 80> nal{};
        const Usize nal_len = T::buildNal(3U, UI::kH264NalSps, w.bytes(), std::span<U8>(nal));

        UI::H264Sps sps{};
        // parse the PAYLOAD (skip the 1-byte NAL header)
        const UI::H264Status st = UI::H264Parser::parseSps(
            std::span<const U8>(nal.data() + 1U, nal_len - 1U), sps);
        R2D_TEST_CHECK_EQ(ctx, st, UI::H264Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, sps.profile_idc, 66U);
        R2D_TEST_CHECK_EQ(ctx, sps.level_idc, 30U);
        R2D_TEST_CHECK_EQ(ctx, sps.chroma_format_idc, 1U);
        R2D_TEST_CHECK_EQ(ctx, sps.pic_width_in_mbs_minus1, 119U);
        R2D_TEST_CHECK_EQ(ctx, sps.pic_height_in_map_units_minus1, 67U);
        R2D_TEST_CHECK_EQ(ctx, sps.frame_mbs_only_flag, 1U);
        R2D_TEST_CHECK_EQ(ctx, sps.coded_width, 1920U);
        R2D_TEST_CHECK_EQ(ctx, sps.coded_height, 1088U);
        R2D_TEST_CHECK_EQ(ctx, sps.cropped_width, 1920U);
        R2D_TEST_CHECK_EQ(ctx, sps.cropped_height, 1080U);
    }

    // --- SPS (High profile): exercises the chroma_format / scaling-list block ---------
    {
        std::array<U8, 64> rbsp{};
        T::BitWriter w{std::span<U8>(rbsp)};
        T::SpsParams sp;
        sp.profile_idc = 100U;
        sp.width_in_mbs = 1U;
        sp.height_in_map_units = 1U;
        T::buildSpsRbsp(w, sp);

        std::array<U8, 80> nal{};
        const Usize nal_len = T::buildNal(3U, UI::kH264NalSps, w.bytes(), std::span<U8>(nal));
        UI::H264Sps sps{};
        R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parseSps(std::span<const U8>(nal.data() + 1U, nal_len - 1U), sps),
                          UI::H264Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, sps.profile_idc, 100U);
        R2D_TEST_CHECK_EQ(ctx, sps.chroma_format_idc, 1U);
        R2D_TEST_CHECK_EQ(ctx, sps.coded_width, 16U);
        R2D_TEST_CHECK_EQ(ctx, sps.coded_height, 16U);
    }

    // --- PPS: baseline (no High tail) and High tail (transform_8x8 + 2nd chroma) ------
    UI::H264Sps sps16{};
    {
        std::array<U8, 32> srbsp{};
        T::BitWriter sw{std::span<U8>(srbsp)};
        T::SpsParams sp; // 16x16 default
        T::buildSpsRbsp(sw, sp);
        std::array<U8, 48> snal{};
        const Usize snl = T::buildNal(3U, UI::kH264NalSps, sw.bytes(), std::span<U8>(snal));
        R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parseSps(std::span<const U8>(snal.data() + 1U, snl - 1U), sps16),
                          UI::H264Status::Ok);
    }

    UI::H264Pps pps{};
    {
        std::array<U8, 32> rbsp{};
        T::BitWriter w{std::span<U8>(rbsp)};
        T::PpsParams pp;
        pp.chroma_qp_index_offset = 3;
        T::buildPpsRbsp(w, pp);
        std::array<U8, 48> nal{};
        const Usize nl = T::buildNal(3U, UI::kH264NalPps, w.bytes(), std::span<U8>(nal));
        R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parsePps(std::span<const U8>(nal.data() + 1U, nl - 1U), pps),
                          UI::H264Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, pps.entropy_coding_mode_flag, 0U);
        R2D_TEST_CHECK_EQ(ctx, pps.deblocking_filter_control_present_flag, 1U);
        R2D_TEST_CHECK_EQ(ctx, pps.chroma_qp_index_offset, 3);
        // no tail -> second_chroma inferred equal to chroma_qp_index_offset
        R2D_TEST_CHECK_EQ(ctx, pps.second_chroma_qp_index_offset, 3);
        R2D_TEST_CHECK_EQ(ctx, pps.transform_8x8_mode_flag, 0U);
    }
    {
        std::array<U8, 32> rbsp{};
        T::BitWriter w{std::span<U8>(rbsp)};
        T::PpsParams pp;
        pp.high_tail = true;
        pp.transform_8x8_mode_flag = 1U;
        pp.second_chroma_qp_index_offset = -2;
        T::buildPpsRbsp(w, pp);
        std::array<U8, 48> nal{};
        const Usize nl = T::buildNal(3U, UI::kH264NalPps, w.bytes(), std::span<U8>(nal));
        UI::H264Pps hp{};
        R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parsePps(std::span<const U8>(nal.data() + 1U, nl - 1U), hp),
                          UI::H264Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, hp.transform_8x8_mode_flag, 1U);
        R2D_TEST_CHECK_EQ(ctx, hp.second_chroma_qp_index_offset, -2);
    }

    // --- Slice header of a real IDR/I_PCM access unit --------------------------------
    {
        std::array<U8, 256> y{};
        std::array<U8, 64> u{};
        std::array<U8, 64> v{};
        for (U32 i = 0U; i < 256U; ++i) {
            y[i] = static_cast<U8>(i); // includes 00 00 .. -> exercises EPB in packaging
        }
        std::array<U8, 2048> rbsp{};
        T::BitWriter w{std::span<U8>(rbsp)};
        T::buildIdrPcmSliceRbsp(w, 16U, 16U, std::span<const U8>(y), std::span<const U8>(u), std::span<const U8>(v));
        std::array<U8, 2560> nal{};
        const Usize nl = T::buildNal(3U, UI::kH264NalSliceIdr, w.bytes(), std::span<U8>(nal));

        UI::H264SliceHeader sh{};
        const UI::H264Status st = UI::H264Parser::parseSliceHeader(
            UI::kH264NalSliceIdr, 3U, std::span<const U8>(nal.data() + 1U, nl - 1U), sps16, pps, sh);
        R2D_TEST_CHECK_EQ(ctx, st, UI::H264Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, sh.idr_pic_flag, 1U);
        R2D_TEST_CHECK_EQ(ctx, sh.slice_type_mod5, UI::kH264SliceI);
        R2D_TEST_CHECK_EQ(ctx, sh.first_mb_in_slice, 0U);
        R2D_TEST_CHECK_EQ(ctx, sh.frame_num, 0U);
        R2D_TEST_CHECK_EQ(ctx, sh.idr_pic_id, 0U);
        R2D_TEST_CHECK_EQ(ctx, sh.pic_order_cnt_lsb, 0U);
    }

    // --- avcC config split: one SPS + one PPS, re-parse the split payloads ------------
    {
        std::array<U8, 32> srbsp{};
        T::BitWriter sw{std::span<U8>(srbsp)};
        T::SpsParams sp;
        sp.width_in_mbs = 5U;   // 80
        sp.height_in_map_units = 3U; // 48
        T::buildSpsRbsp(sw, sp);
        std::array<U8, 48> snal{};
        const Usize snl = T::buildNal(3U, UI::kH264NalSps, sw.bytes(), std::span<U8>(snal));

        std::array<U8, 32> prbsp{};
        T::BitWriter pw{std::span<U8>(prbsp)};
        T::buildPpsRbsp(pw, T::PpsParams{});
        std::array<U8, 48> pnal{};
        const Usize pnl = T::buildNal(3U, UI::kH264NalPps, pw.bytes(), std::span<U8>(pnal));

        std::array<U8, 128> avcc{};
        const Usize al = T::buildAvccConfig(std::span<const U8>(snal.data(), snl),
                                            std::span<const U8>(pnal.data(), pnl), std::span<U8>(avcc));

        UI::H264AvccConfig cfg{};
        R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parseAvccConfig(std::span<const U8>(avcc.data(), al), cfg),
                          UI::H264Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, cfg.configuration_version, 1U);
        R2D_TEST_CHECK_EQ(ctx, cfg.length_size, 4U);
        R2D_TEST_CHECK_EQ(ctx, cfg.sps_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, cfg.pps_count, 1U);

        UI::H264Sps sps{};
        R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parseSps(cfg.sps[0].subspan(1U), sps), UI::H264Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, sps.coded_width, 80U);
        R2D_TEST_CHECK_EQ(ctx, sps.coded_height, 48U);
        UI::H264Pps p2{};
        R2D_TEST_CHECK_EQ(ctx, UI::H264Parser::parsePps(cfg.pps[0].subspan(1U), p2), UI::H264Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, p2.valid, 1U);
    }

    // --- NAL iteration: Annex-B (SPS,PPS,IDR) then length-prefixed (IDR) --------------
    {
        std::array<U8, 32> srbsp{};
        T::BitWriter sw{std::span<U8>(srbsp)};
        T::buildSpsRbsp(sw, T::SpsParams{});
        std::array<U8, 48> snal{};
        const Usize snl = T::buildNal(3U, UI::kH264NalSps, sw.bytes(), std::span<U8>(snal));

        std::array<U8, 32> prbsp{};
        T::BitWriter pw{std::span<U8>(prbsp)};
        T::buildPpsRbsp(pw, T::PpsParams{});
        std::array<U8, 48> pnal{};
        const Usize pnl = T::buildNal(3U, UI::kH264NalPps, pw.bytes(), std::span<U8>(pnal));

        // an IDR NAL (tiny slice header only is fine for iteration counting)
        std::array<U8, 256> y{};
        std::array<U8, 64> u{};
        std::array<U8, 64> v{};
        std::array<U8, 2048> irbsp{};
        T::BitWriter iw{std::span<U8>(irbsp)};
        T::buildIdrPcmSliceRbsp(iw, 16U, 16U, std::span<const U8>(y), std::span<const U8>(u), std::span<const U8>(v));
        std::array<U8, 2560> inal{};
        const Usize inl = T::buildNal(3U, UI::kH264NalSliceIdr, iw.bytes(), std::span<U8>(inal));

        // Annex-B access unit: start-code each NAL, concatenate.
        std::array<U8, 4096> au{};
        Usize o = 0U;
        o += T::prefixStartCode(std::span<const U8>(snal.data(), snl), std::span<U8>(au).subspan(o));
        o += T::prefixStartCode(std::span<const U8>(pnal.data(), pnl), std::span<U8>(au).subspan(o));
        o += T::prefixStartCode(std::span<const U8>(inal.data(), inl), std::span<U8>(au).subspan(o));

        Usize cursor = 0U;
        U8 type = 0U;
        U8 ref = 0U;
        std::span<const U8> payload;
        int count = 0;
        U8 types[4] = {0U, 0U, 0U, 0U};
        while (UI::H264Parser::nextNalAnnexB(std::span<const U8>(au.data(), o), cursor, type, ref, payload)) {
            if (count < 4) {
                types[count] = type;
            }
            ++count;
        }
        R2D_TEST_CHECK_EQ(ctx, count, 3);
        R2D_TEST_CHECK_EQ(ctx, types[0], UI::kH264NalSps);
        R2D_TEST_CHECK_EQ(ctx, types[1], UI::kH264NalPps);
        R2D_TEST_CHECK_EQ(ctx, types[2], UI::kH264NalSliceIdr);

        // length-prefixed (avcC/MP4) sample: one IDR NAL with a 4-byte length.
        std::array<U8, 2600> sample{};
        const Usize sl = T::prefixLength(std::span<const U8>(inal.data(), inl), std::span<U8>(sample));
        Usize c2 = 0U;
        int count2 = 0;
        U8 t2 = 0U;
        while (UI::H264Parser::nextNalAvcc(std::span<const U8>(sample.data(), sl), 4U, c2, t2, ref, payload)) {
            ++count2;
        }
        R2D_TEST_CHECK_EQ(ctx, count2, 1);
        R2D_TEST_CHECK_EQ(ctx, t2, UI::kH264NalSliceIdr);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.h264_bitstream: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
