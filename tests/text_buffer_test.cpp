// render2d.ui.text_buffer -- the Native UTF-8 side table behind TextContent.
//
// Variable-length text can't sit in a Strict-POD component, so TextContent carries
// only a slice and the bytes live in TextBuffer (UI_DESIGN.md §8). This proves the
// side table on the lean, non-Vulkan path: intern UTF-8 into a CALLER-PROVIDED arena
// + slot table (the runtime allocates nothing), resolve the bytes back, stamp the
// slice onto a TextContent (the 1:1 shape core Text consumes), and -- the point of
// the id+generation handle -- reject a stale handle after a slot is released and
// reused. Also exercises the OutOfArena / OutOfSlots / NotFound / not-initialized
// error paths and the UTF-8 codepoint count (ASCII + multibyte).

#include <Render2D/UI/Native/TextBuffer.hpp>
#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U8;
using Render2D::U32;
using Render2D::Usize;
namespace UI = Render2D::UI;

using Buffer = UI::TextBuffer<Provider, Dim>;
using Status = UI::TextBufferStatus;
using Content = UI::TextContent<Provider, Dim>;

// A const char* literal as a byte span (no narrowing; uint8_t aliases char).
std::span<const U8> bytes(const char* s_, Usize n_) noexcept
{
    return std::span<const U8>(reinterpret_cast<const U8*>(s_), n_);
}

// "你好" in UTF-8: U+4F60 (E4 BD A0) + U+597D (E5 A5 BD) -- 6 bytes, 2 codepoints.
// Hardcoded so the test is independent of the source file's encoding.
constexpr std::array<U8, 6> kNiHao{0xE4U, 0xBDU, 0xA0U, 0xE5U, 0xA5U, 0xBDU};

bool spanEq(std::span<const U8> a_, std::span<const U8> b_) noexcept
{
    if (a_.size() != b_.size()) {
        return false;
    }
    for (Usize i = 0U; i < a_.size(); ++i) {
        if (a_[i] != b_[i]) {
            return false;
        }
    }
    return true;
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- not initialized: every op rejects -------------------------------------
    {
        Buffer fresh;
        UI::TextHandle h{};
        R2D_TEST_CHECK_EQ(ctx, fresh.isInitialized(), false);
        R2D_TEST_CHECK_EQ(ctx, fresh.intern(bytes("x", 1U), h), Status::InvalidInput);
    }

    std::array<U8, 64> arena{};
    std::array<Buffer::Slot, 4> slots{};
    Buffer buffer;
    buffer.initialize(7U, std::span<U8>(arena), std::span<Buffer::Slot>(slots));
    R2D_TEST_CHECK(ctx, buffer.isInitialized());
    R2D_TEST_CHECK_EQ(ctx, buffer.bufferId(), 7U);
    R2D_TEST_CHECK_EQ(ctx, buffer.usedBytes(), 0U);
    R2D_TEST_CHECK_EQ(ctx, buffer.liveCount(), 0U);

    // --- intern "Hello" (5 ASCII bytes, 5 codepoints) --------------------------
    UI::TextHandle hello{};
    R2D_TEST_CHECK_EQ(ctx, buffer.intern(bytes("Hello", 5U), hello), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, hello.id, 1U);
    R2D_TEST_CHECK_EQ(ctx, buffer.usedBytes(), 5U);
    R2D_TEST_CHECK_EQ(ctx, buffer.liveCount(), 1U);

    // --- intern "你好" (6 bytes, 2 codepoints) at offset 5 ----------------------
    UI::TextHandle nihao{};
    R2D_TEST_CHECK_EQ(ctx, buffer.intern(std::span<const U8>(kNiHao), nihao), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, nihao.id, 2U);
    R2D_TEST_CHECK_EQ(ctx, buffer.usedBytes(), 11U);

    // --- intern empty: valid, zero-length slice, no bytes consumed -------------
    UI::TextHandle empty{};
    R2D_TEST_CHECK_EQ(ctx, buffer.intern(std::span<const U8>(), empty), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, empty.id, 3U);
    R2D_TEST_CHECK_EQ(ctx, buffer.usedBytes(), 11U);
    R2D_TEST_CHECK_EQ(ctx, buffer.liveCount(), 3U);

    // --- resolve gives the exact bytes back ------------------------------------
    std::span<const U8> view{};
    R2D_TEST_CHECK_EQ(ctx, buffer.resolve(hello, view), Status::Ok);
    R2D_TEST_CHECK(ctx, spanEq(view, bytes("Hello", 5U)));
    R2D_TEST_CHECK_EQ(ctx, buffer.resolve(nihao, view), Status::Ok);
    R2D_TEST_CHECK(ctx, spanEq(view, std::span<const U8>(kNiHao)));
    R2D_TEST_CHECK_EQ(ctx, buffer.resolve(empty, view), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, view.size(), 0U);

    // --- fillContent: the 1:1 slice core Text consumes -------------------------
    Content c_hello{.utf8_buffer_id = 0U, .utf8_offset = 0U, .utf8_size = 0U,
                    .codepoint_count = 0U, .flags = 0xABCDU};
    R2D_TEST_CHECK_EQ(ctx, buffer.fillContent(hello, c_hello), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, c_hello.utf8_buffer_id, 7U);
    R2D_TEST_CHECK_EQ(ctx, c_hello.utf8_offset, 0U);
    R2D_TEST_CHECK_EQ(ctx, c_hello.utf8_size, 5U);
    R2D_TEST_CHECK_EQ(ctx, c_hello.codepoint_count, 5U);
    R2D_TEST_CHECK_EQ(ctx, c_hello.flags, 0xABCDU); // flags preserved

    Content c_ni{};
    R2D_TEST_CHECK_EQ(ctx, buffer.fillContent(nihao, c_ni), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, c_ni.utf8_offset, 5U);
    R2D_TEST_CHECK_EQ(ctx, c_ni.utf8_size, 6U);
    R2D_TEST_CHECK_EQ(ctx, c_ni.codepoint_count, 2U); // 2 CJK codepoints in 6 bytes

    // --- release "Hello" -> handle goes stale ----------------------------------
    R2D_TEST_CHECK_EQ(ctx, buffer.release(hello), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, buffer.liveCount(), 2U);
    R2D_TEST_CHECK_EQ(ctx, buffer.resolve(hello, view), Status::StaleHandle);
    R2D_TEST_CHECK_EQ(ctx, buffer.fillContent(hello, c_hello), Status::StaleHandle);
    R2D_TEST_CHECK_EQ(ctx, buffer.release(hello), Status::StaleHandle); // double release

    // --- intern reuses slot 0 at a BUMPED generation; old handle stays stale ---
    UI::TextHandle reused{};
    R2D_TEST_CHECK_EQ(ctx, buffer.intern(bytes("X", 1U), reused), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, reused.id, 1U);                 // same slot index
    R2D_TEST_CHECK(ctx, reused.generation != hello.generation); // but newer generation
    R2D_TEST_CHECK_EQ(ctx, buffer.resolve(hello, view), Status::StaleHandle); // old still stale
    R2D_TEST_CHECK_EQ(ctx, buffer.resolve(reused, view), Status::Ok);
    R2D_TEST_CHECK(ctx, spanEq(view, bytes("X", 1U)));
    R2D_TEST_CHECK_EQ(ctx, buffer.usedBytes(), 12U); // 11 + 1: freed bytes not reclaimed

    // --- NotFound: zero / out-of-range handle id -------------------------------
    R2D_TEST_CHECK_EQ(ctx, buffer.resolve({.id = 0U, .generation = 0U}, view), Status::NotFound);
    R2D_TEST_CHECK_EQ(ctx, buffer.resolve({.id = 99U, .generation = 1U}, view), Status::NotFound);

    // --- OutOfSlots: fill the last free slot, then the table is full -----------
    R2D_TEST_CHECK_EQ(ctx, buffer.liveCount(), 3U); // X(reused), 你好, empty; slot 3 free
    UI::TextHandle last{};
    R2D_TEST_CHECK_EQ(ctx, buffer.intern(bytes("y", 1U), last), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, last.id, 4U);
    R2D_TEST_CHECK_EQ(ctx, buffer.liveCount(), 4U); // all four slots live
    UI::TextHandle overflow{};
    R2D_TEST_CHECK_EQ(ctx, buffer.intern(bytes("z", 1U), overflow), Status::OutOfSlots);

    // --- OutOfArena: a tiny arena rejects an over-long string ------------------
    {
        std::array<U8, 4> tiny_arena{};
        std::array<Buffer::Slot, 2> tiny_slots{};
        Buffer tiny;
        tiny.initialize(1U, std::span<U8>(tiny_arena), std::span<Buffer::Slot>(tiny_slots));
        UI::TextHandle th{};
        R2D_TEST_CHECK_EQ(ctx, tiny.intern(bytes("toolong", 7U), th), Status::OutOfArena);
        R2D_TEST_CHECK_EQ(ctx, tiny.intern(bytes("abcd", 4U), th), Status::Ok); // exactly fits
        R2D_TEST_CHECK_EQ(ctx, tiny.usedBytes(), 4U);
    }

    // --- countCodepoints: ASCII (1 byte each) + multibyte (1 codepoint each) ----
    R2D_TEST_CHECK_EQ(ctx, Buffer::countCodepoints(bytes("abc", 3U)), 3U);
    R2D_TEST_CHECK_EQ(ctx, Buffer::countCodepoints(std::span<const U8>(kNiHao)), 2U);
    R2D_TEST_CHECK_EQ(ctx, Buffer::countCodepoints(std::span<const U8>()), 0U);

    // --- reset: arena + slots cleared; outstanding handles go stale ------------
    buffer.reset();
    R2D_TEST_CHECK_EQ(ctx, buffer.usedBytes(), 0U);
    R2D_TEST_CHECK_EQ(ctx, buffer.liveCount(), 0U);
    R2D_TEST_CHECK_EQ(ctx, buffer.resolve(reused, view), Status::StaleHandle);
    UI::TextHandle after_reset{};
    R2D_TEST_CHECK_EQ(ctx, buffer.intern(bytes("fresh", 5U), after_reset), Status::Ok);
    R2D_TEST_CHECK_EQ(ctx, buffer.usedBytes(), 5U);

    if (ctx.ok()) {
        std::cout << "render2d.ui.text_buffer: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
