// render2d.ui.text_system -- TextSystem composes CSS text inputs into core Text.
//
// A UI system whose OUTPUT is the core Render2D::Text component (handle-based):
// font/size/color from TextStyle, the UTF-8 buffer handle from TextContent. The
// core glyph pipeline consumes this unchanged.

#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Text.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Text = Render2D::UI::TextSystem<Provider, Dim>;
using CoreText = Render2D::Text<Provider, Dim>;

constexpr U32 kN = 2U;

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    Render2D::UI::TextStyle<Provider, Dim> style0{};
    style0.font_id = 3U;
    style0.pixel_size = 16.F;
    style0.color_rgba8 = 0x112233FFU;
    Render2D::UI::TextStyle<Provider, Dim> style1{};
    style1.font_id = 9U;
    style1.pixel_size = 24.F;
    style1.color_rgba8 = 0xAABBCCFFU;

    const std::array<Render2D::UI::TextStyle<Provider, Dim>, kN> styles{style0, style1};
    const std::array<Render2D::UI::TextContent<Provider, Dim>, kN> contents{
        Render2D::UI::TextContent<Provider, Dim>{.utf8_buffer_id = 1U, .utf8_offset = 0U, .utf8_size = 5U,
                                                 .codepoint_count = 5U, .flags = 0U},
        Render2D::UI::TextContent<Provider, Dim>{.utf8_buffer_id = 1U, .utf8_offset = 5U, .utf8_size = 7U,
                                                 .codepoint_count = 7U, .flags = 0U},
    };
    const std::array<U32, kN> layers{2U, 5U};

    std::array<CoreText, kN> out{};

    const auto r = Text::run(
        std::span<const Render2D::UI::TextStyle<Provider, Dim>>(styles),
        std::span<const Render2D::UI::TextContent<Provider, Dim>>(contents),
        std::span<const U32>(layers),
        std::span<CoreText>(out));

    R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, r.write_count, kN);

    // row0: style + content forwarded into core Text
    R2D_TEST_CHECK_EQ(ctx, out[0].font_id, 3U);
    R2D_TEST_CHECK_EQ(ctx, out[0].color_rgba8, 0x112233FFU);
    R2D_TEST_CHECK(ctx, out[0].pixel_size == 16.F);
    R2D_TEST_CHECK_EQ(ctx, out[0].utf8_buffer_id, 1U);
    R2D_TEST_CHECK_EQ(ctx, out[0].utf8_offset, 0U);
    R2D_TEST_CHECK_EQ(ctx, out[0].utf8_size, 5U);
    R2D_TEST_CHECK_EQ(ctx, out[0].layer, 2U);

    // row1: distinct font/size/color and a non-zero offset into the same buffer
    R2D_TEST_CHECK_EQ(ctx, out[1].font_id, 9U);
    R2D_TEST_CHECK_EQ(ctx, out[1].utf8_offset, 5U);
    R2D_TEST_CHECK_EQ(ctx, out[1].utf8_size, 7U);
    R2D_TEST_CHECK_EQ(ctx, out[1].layer, 5U);

    if (ctx.ok()) {
        std::cout << "render2d.ui.text_system: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
