// render2d.ui.combinator_selector -- descendant (`A B`) / child (`A > B`)
// combinator selectors in StyleResolveSystem.
//
// The combinator-aware resolve() overload takes the same parent ROW-INDEX span
// LayoutSystem uses (kNoRow for a root) and matches an ancestor clause by walking
// that chain. This test proves, on one small tree:
//   * descendant reaches any ancestor (grandchild included); child only the
//     direct parent -- so `.menu .item` and `.menu > .item` resolve DIFFERENTLY;
//   * a node not under the ancestor is correctly excluded;
//   * specificity SUMS across the compound (a combinator beats a bare `.item`),
//     and equal-specificity combinators fall back to source order;
//   * without the parent_rows_ overload the very same combinator rules stay
//     INERT (no hierarchy -> they cannot match);
//   * the inline tier still outranks a high-specificity compound (important >
//     inline > specificity > order).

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
using ElementId = Render2D::UI::ElementId<Provider, Dim>;
using ClassList = Render2D::UI::ClassList<Provider, Dim>;
using InputState = Render2D::UI::InputState<Provider, Dim>;

// The tree (depth-sorted ascending; a parent row index is always < its child's):
//   row0 menu  #1 .menu    root
//   row1 itemA .item       direct child of menu
//   row2 sub   .sub        direct child of menu (a nested container)
//   row3 itemB .item       child of sub  => GRANDCHILD of menu
//   row4 stray .item       a SEPARATE root (not under menu at all)
enum Row : U32 { kMenu = 0U, kItemA = 1U, kSub = 2U, kItemB = 3U, kStray = 4U };
constexpr U32 kN = 5U;

constexpr U32 kIdMenu = 1U;
constexpr U32 kClassMenu = 10U;
constexpr U32 kClassItem = 20U;
constexpr U32 kClassSub = 30U;

constexpr U32 kGray = 0x808080FFU;  // .item                  (plain, spec 0x100)
constexpr U32 kBlue = 0x0000FFFFU;  // .menu .item            (descendant, spec 0x200)
constexpr U32 kRed = 0xFF0000FFU;   // .menu > .item          (child, spec 0x200)
constexpr U32 kGreen = 0x00FF00FFU; // .sub  > .item          (child, spec 0x200)
constexpr U32 kInline = 0x123456FFU;

Bg bg(U32 color_) noexcept
{
    return {.color_rgba8 = color_, .texture_id = 0U, .texture_generation = 0U,
            .repeat = 0U, .size_mode = 0U, .pos_x = 0.F, .pos_y = 0.F};
}
ElementId id(U32 v_) noexcept { return {.id = v_}; }
ClassList classOf(U32 c_) noexcept
{
    ClassList list{};
    list.class_id[0] = c_;
    list.count = 1U;
    return list;
}
Rule plain(U32 kind_, U32 value_, U32 order_, U32 color_) noexcept
{
    // A plain simple selector: the combinator fields keep their defaults.
    return {.selector_kind = kind_, .selector_value = value_, .order = order_,
            .flags = 0U, .pseudo_mask = 0U, .value = bg(color_)};
}
Rule combo(U32 comb_, U32 anc_kind_, U32 anc_val_, U32 subj_kind_, U32 subj_val_,
           U32 order_, U32 color_) noexcept
{
    return {.selector_kind = subj_kind_, .selector_value = subj_val_, .combinator = comb_,
            .ancestor_kind = anc_kind_, .ancestor_value = anc_val_, .order = order_,
            .flags = 0U, .pseudo_mask = 0U, .value = bg(color_)};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    const std::array<ElementId, kN> ids{id(kIdMenu), id(0U), id(0U), id(0U), id(0U)};
    const std::array<ClassList, kN> cls{
        classOf(kClassMenu), classOf(kClassItem), classOf(kClassSub), classOf(kClassItem), classOf(kClassItem)};
    const std::array<U32, kN> parents{Style::kNoRow, kMenu, kMenu, kSub, Style::kNoRow};
    const std::array<InputState, kN> states{}; // all idle

    const std::array<Rule, 4> rules{
        plain(Render2D::UI::kSelectorClass, kClassItem, 0U, kGray),                       // .item
        combo(Render2D::UI::kCombinatorDescendant, Render2D::UI::kSelectorClass, kClassMenu,
              Render2D::UI::kSelectorClass, kClassItem, 1U, kBlue),                       // .menu .item
        combo(Render2D::UI::kCombinatorChild, Render2D::UI::kSelectorClass, kClassMenu,
              Render2D::UI::kSelectorClass, kClassItem, 2U, kRed),                        // .menu > .item
        combo(Render2D::UI::kCombinatorChild, Render2D::UI::kSelectorClass, kClassSub,
              Render2D::UI::kSelectorClass, kClassItem, 3U, kGreen),                      // .sub > .item
    };

    const std::array<U32, kN> no_inline{0U, 0U, 0U, 0U, 0U};
    const std::array<Bg, kN> no_inline_vals{bg(0U), bg(0U), bg(0U), bg(0U), bg(0U)};

    // ===== A) combinator-aware resolve (parent_rows_ supplied) =============
    {
        std::array<Bg, kN> out{};
        std::array<U32, kN> matched{};
        const auto r = Style::resolve<Bg>(
            std::span<const Rule>(rules), std::span<const ElementId>(ids),
            std::span<const ClassList>(cls), std::span<const InputState>(states),
            std::span<const U32>(no_inline), std::span<const Bg>(no_inline_vals),
            std::span<Bg>(out), std::span<U32>(matched), std::span<const U32>(parents));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);

        // menu / sub carry no `.item` subject, so nothing matched them.
        R2D_TEST_CHECK_EQ(ctx, matched[kMenu], 0U);
        R2D_TEST_CHECK_EQ(ctx, matched[kSub], 0U);

        // itemA: direct child of menu. `.menu .item` and `.menu > .item` both match
        // (spec 0x200), beating plain `.item` (0x100); the child rule wins the
        // equal-spec tie on later source order.
        R2D_TEST_CHECK_EQ(ctx, matched[kItemA], 1U);
        R2D_TEST_CHECK_EQ(ctx, out[kItemA].color_rgba8, kRed);

        // itemB: grandchild of menu via sub. `.menu .item` matches (descendant
        // reaches the grandparent); `.menu > .item` does NOT (direct parent is sub);
        // `.sub > .item` matches and wins the equal-spec tie on later order.
        R2D_TEST_CHECK_EQ(ctx, matched[kItemB], 1U);
        R2D_TEST_CHECK_EQ(ctx, out[kItemB].color_rgba8, kGreen);

        // stray: a `.item` with no menu/sub ancestor -> only plain `.item` matches.
        R2D_TEST_CHECK_EQ(ctx, matched[kStray], 1U);
        R2D_TEST_CHECK_EQ(ctx, out[kStray].color_rgba8, kGray);
    }

    // ===== B) the SAME rules without the hierarchy -> combinators inert ====
    {
        std::array<Bg, kN> out{};
        std::array<U32, kN> matched{};
        const auto r = Style::resolve<Bg>(
            std::span<const Rule>(rules), std::span<const ElementId>(ids),
            std::span<const ClassList>(cls), std::span<const InputState>(states),
            std::span<const U32>(no_inline), std::span<const Bg>(no_inline_vals),
            std::span<Bg>(out), std::span<U32>(matched)); // no parent_rows_
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);

        // Every `.item` falls back to the plain rule; the combinators never match.
        R2D_TEST_CHECK_EQ(ctx, out[kItemA].color_rgba8, kGray);
        R2D_TEST_CHECK_EQ(ctx, out[kItemB].color_rgba8, kGray);
        R2D_TEST_CHECK_EQ(ctx, out[kStray].color_rgba8, kGray);
    }

    // ===== C) the inline tier still outranks a high-spec compound ==========
    {
        std::array<U32, kN> inline_mask{0U, 0U, 0U, 0U, 0U};
        std::array<Bg, kN> inline_vals{bg(0U), bg(0U), bg(0U), bg(0U), bg(0U)};
        inline_mask[kItemA] = 1U;
        inline_vals[kItemA] = bg(kInline);

        std::array<Bg, kN> out{};
        std::array<U32, kN> matched{};
        const auto r = Style::resolve<Bg>(
            std::span<const Rule>(rules), std::span<const ElementId>(ids),
            std::span<const ClassList>(cls), std::span<const InputState>(states),
            std::span<const U32>(inline_mask), std::span<const Bg>(inline_vals),
            std::span<Bg>(out), std::span<U32>(matched), std::span<const U32>(parents));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);

        // itemA's inline value beats `.menu > .item` (spec 0x200); itemB unchanged.
        R2D_TEST_CHECK_EQ(ctx, out[kItemA].color_rgba8, kInline);
        R2D_TEST_CHECK_EQ(ctx, out[kItemB].color_rgba8, kGreen);
    }

    // ===== D) a mis-sized parent_rows_ is rejected =========================
    {
        const std::array<U32, kN - 1U> short_parents{Style::kNoRow, kMenu, kMenu, kSub};
        std::array<Bg, kN> out{};
        std::array<U32, kN> matched{};
        const auto r = Style::resolve<Bg>(
            std::span<const Rule>(rules), std::span<const ElementId>(ids),
            std::span<const ClassList>(cls), std::span<const InputState>(states),
            std::span<const U32>(no_inline), std::span<const Bg>(no_inline_vals),
            std::span<Bg>(out), std::span<U32>(matched), std::span<const U32>(short_parents));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::InvalidInput);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.combinator_selector: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
