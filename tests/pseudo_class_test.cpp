// render2d.ui.pseudo_class -- :hover pseudo-class restyling via StyleResolve.
//
// Two buttons share class .btn. A `.btn` rule sets the normal color; a
// `.btn:hover` rule (pseudo_mask = Hovered) sets the hover color and, being more
// specific, wins on the hovered row only. This closes the loop: events write
// InputState, the next resolve restyles.

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Bg = Render2D::UI::Background<Provider, Dim>;
using Rule = Render2D::UI::StyleRule<Provider, Dim, Bg>;
using Style = Render2D::UI::StyleResolveSystem<Provider, Dim>;

constexpr U32 kN = 2U;
constexpr U32 kClassBtn = 10U;

Bg bg(U32 color_) noexcept
{
    return {.color_rgba8 = color_, .texture_id = 0U, .texture_generation = 0U,
            .repeat = 0U, .size_mode = 0U, .pos_x = 0.F, .pos_y = 0.F};
}
Render2D::UI::ClassList<Provider, Dim> oneClass(U32 c_) noexcept
{
    Render2D::UI::ClassList<Provider, Dim> list{};
    list.class_id[0] = c_;
    list.count = 1U;
    return list;
}
Render2D::UI::InputState<Provider, Dim> state(U32 flags_) noexcept { return {.state_flags = flags_, .hover_path_flags = 0U}; }
Rule rule(U32 value_, U32 order_, U32 pseudo_, U32 color_) noexcept
{
    return {.selector_kind = Render2D::UI::kSelectorClass, .selector_value = value_, .order = order_,
            .flags = 0U, .pseudo_mask = pseudo_, .value = bg(color_)};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    const std::array<Render2D::UI::ElementId<Provider, Dim>, kN> ids{
        Render2D::UI::ElementId<Provider, Dim>{.id = 0U}, Render2D::UI::ElementId<Provider, Dim>{.id = 0U}};
    const std::array<Render2D::UI::ClassList<Provider, Dim>, kN> cls{oneClass(kClassBtn), oneClass(kClassBtn)};

    // row0 idle, row1 hovered
    const std::array<Render2D::UI::InputState<Provider, Dim>, kN> states{
        state(0U), state(Render2D::UI::kInputStateHovered)};

    const std::array<Rule, 2> rules{
        rule(kClassBtn, 0U, 0U, 0xCCCCCCFFU),                               // .btn          (normal)
        rule(kClassBtn, 1U, Render2D::UI::kInputStateHovered, 0xFF0000FFU), // .btn:hover    (hover)
    };

    const std::array<U32, kN> inline_mask{0U, 0U};
    const std::array<Bg, kN> inline_values{bg(0U), bg(0U)};
    std::array<Bg, kN> out{};
    std::array<U32, kN> matched{};

    const auto r = Style::resolve<Bg>(
        std::span<const Rule>(rules),
        std::span<const Render2D::UI::ElementId<Provider, Dim>>(ids),
        std::span<const Render2D::UI::ClassList<Provider, Dim>>(cls),
        std::span<const Render2D::UI::InputState<Provider, Dim>>(states),
        std::span<const U32>(inline_mask),
        std::span<const Bg>(inline_values),
        std::span<Bg>(out),
        std::span<U32>(matched));

    R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);

    // idle row: only `.btn` matches -> normal color
    R2D_TEST_CHECK_EQ(ctx, out[0].color_rgba8, 0xCCCCCCFFU);
    // hovered row: `.btn:hover` is more specific and matches -> hover color
    R2D_TEST_CHECK_EQ(ctx, out[1].color_rgba8, 0xFF0000FFU);

    if (ctx.ok()) {
        std::cout << "render2d.ui.pseudo_class: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
