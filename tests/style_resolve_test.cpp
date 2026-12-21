// render2d.ui.style_resolve -- selector (#id / .class) cascade materialization.
//
// Proves StyleResolveSystem matches numeric #id / .class / universal selectors,
// resolves the cascade by specificity (inline > #id > .class > * ; !important on
// top), and writes the winning value as a concrete component -- so downstream
// systems read only resolved values, never selectors.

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

constexpr U32 kN = 3U;

// numeric ids the "compiler" would have produced for #header, .card, .highlight
constexpr U32 kIdHeader = 1U;
constexpr U32 kClassCard = 10U;
constexpr U32 kClassHighlight = 11U;

Bg bg(U32 color_) noexcept
{
    return {.color_rgba8 = color_, .texture_id = 0U, .texture_generation = 0U,
            .repeat = 0U, .size_mode = 0U, .pos_x = 0.F, .pos_y = 0.F};
}
Render2D::UI::ElementId<Provider, Dim> id(U32 v_) noexcept { return {.id = v_}; }
Render2D::UI::ClassList<Provider, Dim> classes(std::initializer_list<U32> cs_) noexcept
{
    Render2D::UI::ClassList<Provider, Dim> list{};
    U32 i = 0U;
    for (U32 c : cs_) { list.class_id[i] = c; ++i; }
    list.count = i;
    return list;
}
Rule rule(U32 kind_, U32 value_, U32 order_, U32 color_, U32 flags_ = 0U) noexcept
{
    return {.selector_kind = kind_, .selector_value = value_, .order = order_, .flags = flags_,
            .pseudo_mask = 0U, .value = bg(color_)};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // row0: #header        row1: .card (+inline)        row2: .card .highlight
    const std::array<Render2D::UI::ElementId<Provider, Dim>, kN> ids{id(kIdHeader), id(0U), id(2U)};
    const std::array<Render2D::UI::ClassList<Provider, Dim>, kN> cls{
        classes({}), classes({kClassCard}), classes({kClassCard, kClassHighlight})};

    const std::array<Rule, 4> rules{
        rule(Render2D::UI::kSelectorUniversal, 0U, 0U, 0xAAAAAAFFU),               // *
        rule(Render2D::UI::kSelectorClass, kClassCard, 1U, 0xFF0000FFU),           // .card
        rule(Render2D::UI::kSelectorId, kIdHeader, 2U, 0x00FF00FFU),               // #header
        rule(Render2D::UI::kSelectorClass, kClassHighlight, 3U, 0x0000FFFFU,       // .highlight !important
             Render2D::UI::kStyleRuleImportant),
    };

    // row1 carries an inline background (top of the cascade).
    const std::array<U32, kN> inline_mask{0U, 1U, 0U};
    const std::array<Bg, kN> inline_values{bg(0U), bg(0x123456FFU), bg(0U)};

    // No pseudo-state in this test; all InputState zero.
    const std::array<Render2D::UI::InputState<Provider, Dim>, kN> states{};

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
    R2D_TEST_CHECK_EQ(ctx, r.write_count, kN); // universal matches everyone

    // row0: #header (spec 3) beats * (spec 1)
    R2D_TEST_CHECK_EQ(ctx, matched[0], 1U);
    R2D_TEST_CHECK_EQ(ctx, out[0].color_rgba8, 0x00FF00FFU);

    // row1: inline (spec 4) beats .card and *
    R2D_TEST_CHECK_EQ(ctx, out[1].color_rgba8, 0x123456FFU);

    // row2: .highlight !important beats .card / * (and there is no matching #id)
    R2D_TEST_CHECK_EQ(ctx, out[2].color_rgba8, 0x0000FFFFU);

    if (ctx.ok()) {
        std::cout << "render2d.ui.style_resolve: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
