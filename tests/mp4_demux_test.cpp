// render2d.ui.mp4_demux -- the ISO-BMFF container parser for VideoMp4 (batch 3, stage 2).
//
// Demux is codec-INDEPENDENT: it locates each frame's bytes and timing without decoding
// a pixel, so it proves out on a hand-assembled MP4 with no codec and no device. The
// fixture below builds one moov/trak/.../stbl video track with KNOWN tables, so every
// flattened Mp4SampleEntry (offset/size/sync/dts/pts) has an exact expected value:
//
//   timescale 1000, duration 4000        -> duration_s 4.0
//   stts: 4 samples x delta 1000         -> dts 0,1000,2000,3000 ; fps 4/4.0 = 1.0
//   ctts: +500 for all                   -> pts = dts + 500
//   stss: sample 1 only                  -> sample 0 sync, rest not
//   stsc: 2 samples/chunk ; stco 1000,2000 ; stsz 10,20,30,40
//     chunk1@1000 -> s0@1000(10) s1@1010(20) ; chunk2@2000 -> s2@2000(30) s3@2030(40)
//
// Plus readInfo facts, the timing() helper, the InsufficientCapacity (small buffer) and
// NotMp4 (garbage) paths, and that VideoDemuxSystem stamps the facts onto a VideoMp4 row.

#include <Render2D/UI/Native/Mp4Demux.hpp>
#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Render2D::U8;
using Render2D::U16;
using Render2D::U32;
using Render2D::U64;
using Render2D::SystemStatusCode;
namespace UI = Render2D::UI;

// A tiny big-endian MP4 box builder over a fixed buffer (no dynamic array). begin()/end()
// back-patch each box's 32-bit size once its children are written.
struct Mp4Builder {
    std::array<U8, 4096> buf{};
    U32 len = 0U;
    std::array<U32, 16> stack{};
    U32 depth = 0U;

    void u8(U32 v) noexcept { buf[len++] = static_cast<U8>(v & 0xFFU); }
    void u16(U32 v) noexcept { u8(v >> 8); u8(v); }
    void u32(U32 v) noexcept { u8(v >> 24); u8(v >> 16); u8(v >> 8); u8(v); }
    void cc(const char* s) noexcept { u8(static_cast<U32>(static_cast<U8>(s[0]))); u8(static_cast<U32>(static_cast<U8>(s[1]))); u8(static_cast<U32>(static_cast<U8>(s[2]))); u8(static_cast<U32>(static_cast<U8>(s[3]))); }
    void zeros(U32 n) noexcept { for (U32 i = 0U; i < n; ++i) { u8(0U); } }

    void begin(const char* type) noexcept { stack[depth++] = len; u32(0U); cc(type); }
    void end() noexcept
    {
        const U32 start = stack[--depth];
        const U32 size = len - start;
        buf[start] = static_cast<U8>(size >> 24);
        buf[start + 1U] = static_cast<U8>(size >> 16);
        buf[start + 2U] = static_cast<U8>(size >> 8);
        buf[start + 3U] = static_cast<U8>(size);
    }
    [[nodiscard]] std::span<const U8> bytes() const noexcept { return std::span<const U8>(buf.data(), len); }
};

// Build the fixture described in the file header. out_config_offset captures where the
// avcC payload lands so the test can assert config_offset/size exactly. ctts_mode picks
// the composition-offset box: 0 = present (+500 for all), 1 = present but EMPTY
// (entry_count 0 -- the 8-byte-payload edge that must not be read past), 2 = absent.
std::span<const U8> buildFixtureMp4(Mp4Builder& b, U32& out_config_offset, int ctts_mode) noexcept
{
    b.begin("ftyp"); b.cc("isom"); b.u32(0x200U); b.cc("isom"); b.cc("avc1"); b.end();
    b.begin("moov");
      b.begin("trak");
        b.begin("mdia");
          b.begin("mdhd"); b.u32(0U); b.u32(0U); b.u32(0U); b.u32(1000U); b.u32(4000U); b.u16(0x55C4U); b.u16(0U); b.end();
          b.begin("hdlr"); b.u32(0U); b.u32(0U); b.cc("vide"); b.zeros(12U); b.u8(0U); b.end();
          b.begin("minf");
            b.begin("stbl");
              b.begin("stsd"); b.u32(0U); b.u32(1U);
                b.begin("avc1");
                  b.zeros(6U); b.u16(1U);                 // SampleEntry: reserved + data_ref_index
                  b.u16(0U); b.u16(0U); b.zeros(12U);     // pre_defined/reserved/pre_defined[3]
                  b.u16(64U); b.u16(48U);                 // width / height
                  b.u32(0x00480000U); b.u32(0x00480000U); b.u32(0U);
                  b.u16(1U); b.zeros(32U); b.u16(0x18U); b.u16(0xFFFFU);
                  b.begin("avcC"); out_config_offset = b.len; b.u8(1U); b.u8(2U); b.u8(3U); b.u8(4U); b.u8(5U); b.end();
                b.end();                                  // avc1
              b.end();                                    // stsd
              b.begin("stts"); b.u32(0U); b.u32(1U); b.u32(4U); b.u32(1000U); b.end();
              b.begin("stss"); b.u32(0U); b.u32(1U); b.u32(1U); b.end();
              if (ctts_mode == 0) {
                  b.begin("ctts"); b.u32(0U); b.u32(1U); b.u32(4U); b.u32(500U); b.end();
              } else if (ctts_mode == 1) {
                  b.begin("ctts"); b.u32(0U); b.u32(0U); b.end();   // EMPTY ctts (8-byte payload)
              }                                            // ctts_mode == 2: no ctts box
              b.begin("stsc"); b.u32(0U); b.u32(1U); b.u32(1U); b.u32(2U); b.u32(1U); b.end();
              b.begin("stsz"); b.u32(0U); b.u32(0U); b.u32(4U); b.u32(10U); b.u32(20U); b.u32(30U); b.u32(40U); b.end();
              b.begin("stco"); b.u32(0U); b.u32(2U); b.u32(1000U); b.u32(2000U); b.end();
            b.end();                                      // stbl
          b.end();                                        // minf
        b.end();                                          // mdia
      b.end();                                            // trak
    b.end();                                              // moov
    return b.bytes();
}

bool nearF(float a_, float b_) noexcept
{
    const float d = a_ - b_;
    return (d < 0.0F ? -d : d) < 1.0e-4F;
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    Mp4Builder builder;
    U32 config_offset = 0U;
    const std::span<const U8> mp4 = buildFixtureMp4(builder, config_offset, 0);

    // --- readInfo: the first video track's facts ------------------------------------
    UI::Mp4VideoInfo info{};
    R2D_TEST_CHECK_EQ(ctx, UI::Mp4Demux::readInfo(mp4, info), UI::Mp4Status::Ok);
    R2D_TEST_CHECK(ctx, info.codec == UI::Mp4VideoCodec::H264);
    R2D_TEST_CHECK_EQ(ctx, info.width, 64U);
    R2D_TEST_CHECK_EQ(ctx, info.height, 48U);
    R2D_TEST_CHECK_EQ(ctx, info.timescale, 1000U);
    R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(info.duration), 4000U);
    R2D_TEST_CHECK_EQ(ctx, info.sample_count, 4U);
    R2D_TEST_CHECK_EQ(ctx, info.config_offset, config_offset);
    R2D_TEST_CHECK_EQ(ctx, info.config_size, 5U);

    // --- timing(): codec-independent seconds ----------------------------------------
    float duration_s = 0.0F;
    float fps = 0.0F;
    UI::Mp4Demux::timing(info, duration_s, fps);
    R2D_TEST_CHECK(ctx, nearF(duration_s, 4.0F));
    R2D_TEST_CHECK(ctx, nearF(fps, 1.0F));

    // --- extractSamples: the flattened sample table ---------------------------------
    {
        std::array<UI::Mp4SampleEntry, 8> samples{};
        U32 count = 0U;
        UI::Mp4VideoInfo info2{};
        const UI::Mp4Status st = UI::Mp4Demux::extractSamples(mp4, std::span<UI::Mp4SampleEntry>(samples), count, info2);
        R2D_TEST_CHECK_EQ(ctx, st, UI::Mp4Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, count, 4U);

        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[0].offset), 1000U);
        R2D_TEST_CHECK_EQ(ctx, samples[0].size, 10U);
        R2D_TEST_CHECK_EQ(ctx, samples[0].is_sync, 1U);
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[0].dts), 0U);
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[0].pts), 500U);

        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[1].offset), 1010U);
        R2D_TEST_CHECK_EQ(ctx, samples[1].size, 20U);
        R2D_TEST_CHECK_EQ(ctx, samples[1].is_sync, 0U);
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[1].dts), 1000U);
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[1].pts), 1500U);

        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[2].offset), 2000U);
        R2D_TEST_CHECK_EQ(ctx, samples[2].size, 30U);
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[2].dts), 2000U);
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[2].pts), 2500U);

        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[3].offset), 2030U);
        R2D_TEST_CHECK_EQ(ctx, samples[3].size, 40U);
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[3].dts), 3000U);
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[3].pts), 3500U);
    }

    // --- extractSamples: a too-small buffer reports InsufficientCapacity + the count -
    {
        std::array<UI::Mp4SampleEntry, 2> small{};
        U32 count = 0U;
        UI::Mp4VideoInfo info2{};
        const UI::Mp4Status st = UI::Mp4Demux::extractSamples(mp4, std::span<UI::Mp4SampleEntry>(small), count, info2);
        R2D_TEST_CHECK_EQ(ctx, st, UI::Mp4Status::InsufficientCapacity);
        R2D_TEST_CHECK_EQ(ctx, count, 4U);
    }

    // --- ctts edge cases: EMPTY ctts (regression: must not read past its 8-byte payload)
    // and ABSENT ctts both mean no composition offset, so pts == dts for every sample. ---
    for (int ctts_mode = 1; ctts_mode <= 2; ++ctts_mode) {
        Mp4Builder b2;
        U32 cfg2 = 0U;
        const std::span<const U8> mp4b = buildFixtureMp4(b2, cfg2, ctts_mode);
        std::array<UI::Mp4SampleEntry, 8> samples{};
        U32 count = 0U;
        UI::Mp4VideoInfo info2{};
        const UI::Mp4Status st = UI::Mp4Demux::extractSamples(mp4b, std::span<UI::Mp4SampleEntry>(samples), count, info2);
        R2D_TEST_CHECK_EQ(ctx, st, UI::Mp4Status::Ok);
        R2D_TEST_CHECK_EQ(ctx, count, 4U);
        for (U32 i = 0U; i < 4U; ++i) {
            R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[i].pts), static_cast<U32>(samples[i].dts));
        }
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[0].dts), 0U);
        R2D_TEST_CHECK_EQ(ctx, static_cast<U32>(samples[3].dts), 3000U);
    }

    // --- garbage / empty inputs ------------------------------------------------------
    {
        const std::array<U8, 16> junk{{'n', 'o', 't', 'a', 'n', 'm', 'p', '4', 0, 0, 0, 0, 0, 0, 0, 0}};
        UI::Mp4VideoInfo info2{};
        R2D_TEST_CHECK_EQ(ctx, UI::Mp4Demux::readInfo(std::span<const U8>(junk), info2), UI::Mp4Status::NotMp4);
        R2D_TEST_CHECK_EQ(ctx, UI::Mp4Demux::readInfo(std::span<const U8>(), info2), UI::Mp4Status::InvalidInput);
    }

    // --- VideoDemuxSystem: stamp the facts onto a loading VideoMp4 row ---------------
    {
        using Provider = Render2D::VulkanNativeProvider;
        using Dim = Render2D::Dim2;
        using V = UI::VideoMp4<Provider, Dim>;
        using Demux = UI::VideoDemuxSystem<Provider, Dim>;

        UI::Mp4VideoInfo info2{};
        (void)UI::Mp4Demux::readInfo(mp4, info2);
        float dur = 0.0F;
        float rate = 0.0F;
        UI::Mp4Demux::timing(info2, dur, rate);

        std::array<V, 2> vids{};
        vids[0] = V{};
        vids[0].source_id = 1U;
        vids[0].load_state = UI::kVideoLoading;          // awaiting demux -> will transition
        vids[1] = V{};
        vids[1].load_state = UI::kVideoUnloaded;          // not loading -> untouched

        const std::array<UI::VideoSourceInfo, 2> infos{{
            {.status = UI::kVideoSourceOk, .width = info2.width, .height = info2.height,
             .frame_count = info2.sample_count, .duration_s = dur, .fps = rate},
            {.status = UI::kVideoSourceOk, .width = 0U, .height = 0U, .frame_count = 0U,
             .duration_s = 0.0F, .fps = 0.0F},
        }};

        const Render2D::SystemResult r = Demux::run(std::span<V>(vids), std::span<const UI::VideoSourceInfo>(infos));
        R2D_TEST_CHECK_EQ(ctx, r.code, SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.read_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 1U);        // only the loading row transitioned
        R2D_TEST_CHECK_EQ(ctx, vids[0].load_state, UI::kVideoReady);
        R2D_TEST_CHECK_EQ(ctx, vids[0].natural_width, 64U);
        R2D_TEST_CHECK_EQ(ctx, vids[0].natural_height, 48U);
        R2D_TEST_CHECK_EQ(ctx, vids[0].frame_count, 4U);
        R2D_TEST_CHECK(ctx, nearF(vids[0].duration_s, 4.0F));
        R2D_TEST_CHECK(ctx, nearF(vids[0].fps, 1.0F));
        R2D_TEST_CHECK_EQ(ctx, vids[1].load_state, UI::kVideoUnloaded);

        // a failed source flips the row to kVideoFailed
        vids[0].load_state = UI::kVideoLoading;
        const std::array<UI::VideoSourceInfo, 2> failed{{
            {.status = UI::kVideoSourceFailed, .width = 0U, .height = 0U, .frame_count = 0U, .duration_s = 0.0F, .fps = 0.0F},
            {.status = UI::kVideoSourceOk, .width = 0U, .height = 0U, .frame_count = 0U, .duration_s = 0.0F, .fps = 0.0F},
        }};
        const Render2D::SystemResult r2 = Demux::run(std::span<V>(vids), std::span<const UI::VideoSourceInfo>(failed));
        R2D_TEST_CHECK_EQ(ctx, r2.write_count, 1U);
        R2D_TEST_CHECK_EQ(ctx, vids[0].load_state, UI::kVideoFailed);

        // mismatched info span -> InvalidInput
        const std::array<UI::VideoSourceInfo, 1> one{{{.status = UI::kVideoSourceOk, .width = 0U, .height = 0U, .frame_count = 0U, .duration_s = 0.0F, .fps = 0.0F}}};
        R2D_TEST_CHECK_EQ(ctx, Demux::run(std::span<V>(vids), std::span<const UI::VideoSourceInfo>(one)).code,
                          SystemStatusCode::InvalidInput);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.mp4_demux: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
