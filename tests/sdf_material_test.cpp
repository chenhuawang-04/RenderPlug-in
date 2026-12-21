// render2d.ui.sdf_material -- MaterialResolveSystem flattens CSS border-radius /
// box-shadow / gradient (+ Border, + Background fill, + the resolved box) into the
// GPU-ready SdfMaterial parameter block. This is the CPU half of the SDF material
// path (the gated UiSdfRenderRuntime consumes the block on the GPU).
//
// Proves, on hand-checked values:
//   * border-radius resolves px and % and applies the CSS corner-overlap clamp;
//   * border / shadow / gradient fold in with correct feature flags;
//   * "no feature" rows are inactive (matched = 0) -- they fall back to the Sprite;
//   * style:none / zero-alpha border / <2-stop gradient are correctly NOT features;
//   * fill color passes through, read/write counts report scanned vs active, and a
//     mis-sized span is rejected.

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
namespace UI = Render2D::UI;

using Bg = UI::Background<Provider, Dim>;
using Bd = UI::Border<Provider, Dim>;
using Rad = UI::BorderRadius<Provider, Dim>;
using Sh = UI::BoxShadow<Provider, Dim>;
using Grad = UI::Gradient<Provider, Dim>;
using LB = Render2D::LocalBounds<Provider, Dim>;
using Sdf = UI::SdfMaterial<Provider, Dim>;
using Sys = UI::MaterialResolveSystem<Provider, Dim>;

bool approx(float a_, float b_) noexcept { return (a_ - b_ < 1e-3F) && (b_ - a_ < 1e-3F); }

Bg bg(U32 c_) noexcept
{
    return {.color_rgba8 = c_, .texture_id = 0U, .texture_generation = 0U,
            .repeat = 0U, .size_mode = 0U, .pos_x = 0.F, .pos_y = 0.F};
}
Bd noBorder() noexcept
{
    return {.width_top = 0.F, .width_right = 0.F, .width_bottom = 0.F, .width_left = 0.F,
            .color_rgba8 = 0U, .style = UI::kBorderStyleNone, .dash_len = 0.F};
}
Bd border(float w_, U32 color_, U32 style_) noexcept
{
    return {.width_top = w_, .width_right = w_, .width_bottom = w_, .width_left = w_,
            .color_rgba8 = color_, .style = style_, .dash_len = 0.F};
}
Rad noRadius() noexcept { return {.tl = 0.F, .tr = 0.F, .br = 0.F, .bl = 0.F, .flags = 0U}; }
Rad radius(float a_, U32 flags_) noexcept { return {.tl = a_, .tr = a_, .br = a_, .bl = a_, .flags = flags_}; }
Sh noShadow() noexcept
{
    return {.offset_x = 0.F, .offset_y = 0.F, .blur = 0.F, .spread = 0.F, .color_rgba8 = 0U, .flags = 0U};
}
Sh shadow(float ox_, float oy_, float blur_, float spread_, U32 color_, U32 flags_) noexcept
{
    return {.offset_x = ox_, .offset_y = oy_, .blur = blur_, .spread = spread_, .color_rgba8 = color_, .flags = flags_};
}
Grad noGrad() noexcept
{
    return {.type = UI::kGradientNone, .angle = 0.F, .stop_color = {0U, 0U, 0U, 0U},
            .stop_pos = {0.F, 0.F, 0.F, 0.F}, .stop_count = 0U};
}
Grad linear2(U32 c0_, U32 c1_) noexcept
{
    return {.type = UI::kGradientLinear, .angle = 1.F, .stop_color = {c0_, c1_, 0U, 0U},
            .stop_pos = {0.F, 1.F, 0.F, 0.F}, .stop_count = 2U};
}
LB box(float w_, float h_) noexcept
{
    return {.source_id = 0U, .bounds = Render2D::makeAabb2(0.F, 0.F, w_, h_)};
}

Sdf one(const Bg& b_, const Bd& bd_, const Rad& r_, const Sh& s_, const Grad& g_, const LB& lb_,
        U32& matched_, Render2D::SystemStatusCode& code_) noexcept
{
    const std::array<Bg, 1> ab{b_};
    const std::array<Bd, 1> abd{bd_};
    const std::array<Rad, 1> ar{r_};
    const std::array<Sh, 1> as{s_};
    const std::array<Grad, 1> ag{g_};
    const std::array<LB, 1> alb{lb_};
    std::array<Sdf, 1> out{};
    std::array<U32, 1> m{};
    const auto res = Sys::resolve(
        std::span<const Bg>(ab), std::span<const Bd>(abd), std::span<const Rad>(ar),
        std::span<const Sh>(as), std::span<const Grad>(ag), std::span<const LB>(alb),
        std::span<Sdf>(out), std::span<U32>(m));
    code_ = res.code;
    matched_ = m[0];
    return out[0];
}

constexpr U32 kBlack = 0x000000FFU;
constexpr U32 kRed = 0xFF0000FFU;
constexpr U32 kBlue = 0x0000FFFFU;

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;
    Render2D::SystemStatusCode code{};
    U32 matched = 0U;

    // ===== A) plain box, no material -> inactive (falls back to Sprite) ========
    {
        const Sdf m = one(bg(0xFFFFFFFFU), noBorder(), noRadius(), noShadow(), noGrad(), box(100.F, 40.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, matched, 0U);
        R2D_TEST_CHECK_EQ(ctx, (m.flags & UI::kSdfMatActive), 0U);
        R2D_TEST_CHECK(ctx, approx(m.half_w, 50.F) && approx(m.half_h, 20.F)); // box still resolved
    }

    // ===== B) radius only, no clamp needed =====================================
    {
        const Sdf m = one(bg(kBlack), noBorder(), radius(10.F, 0U), noShadow(), noGrad(), box(100.F, 40.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, matched, 1U);
        R2D_TEST_CHECK(ctx, (m.flags & UI::kSdfMatActive) != 0U && (m.flags & UI::kSdfMatHasRadius) != 0U);
        R2D_TEST_CHECK_EQ(ctx, (m.flags & UI::kSdfMatHasBorder), 0U);
        R2D_TEST_CHECK(ctx, approx(m.radius_tl, 10.F) && approx(m.radius_br, 10.F));
    }

    // ===== C) oversized radii -> CSS corner-overlap clamp ======================
    {
        // 40px radii on a 50x50 box: each edge sums 80 > 50 -> f = 0.625 -> r = 25.
        const Sdf m = one(bg(kBlack), noBorder(), radius(40.F, 0U), noShadow(), noGrad(), box(50.F, 50.F), matched, code);
        R2D_TEST_CHECK(ctx, approx(m.radius_tl, 25.F) && approx(m.radius_bl, 25.F));
    }

    // ===== D) percent radius (of min(w,h)) =====================================
    {
        // 50% of min(100,40)=40 -> 20px; left/right edges sum 40 == h, no clamp.
        const Sdf m = one(bg(kBlack), noBorder(), radius(50.F, UI::kBorderRadiusPercent), noShadow(), noGrad(), box(100.F, 40.F), matched, code);
        R2D_TEST_CHECK(ctx, approx(m.radius_tl, 20.F) && approx(m.radius_tr, 20.F));
    }

    // ===== E) border only ======================================================
    {
        const Sdf m = one(bg(kBlack), border(4.F, kBlack, UI::kBorderStyleSolid), noRadius(), noShadow(), noGrad(), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, matched, 1U);
        R2D_TEST_CHECK(ctx, (m.flags & UI::kSdfMatHasBorder) != 0U && (m.flags & UI::kSdfMatHasRadius) == 0U);
        R2D_TEST_CHECK(ctx, approx(m.border_top, 4.F) && approx(m.border_left, 4.F));
        R2D_TEST_CHECK_EQ(ctx, m.border_color_rgba8, kBlack);
    }

    // ===== E2) dashed/dotted border: style + dash_len fold into the block ======
    {
        Bd dashed = border(4.F, kBlack, UI::kBorderStyleDashed);
        dashed.dash_len = 12.F;
        const Sdf m = one(bg(kBlack), dashed, noRadius(), noShadow(), noGrad(), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, matched, 1U);
        R2D_TEST_CHECK(ctx, (m.flags & UI::kSdfMatHasBorder) != 0U);
        R2D_TEST_CHECK_EQ(ctx, m.border_style, UI::kBorderStyleDashed);
        R2D_TEST_CHECK(ctx, approx(m.dash_len, 12.F));
        // dotted without an explicit length: style folds, dash_len stays 0 (default)
        const Sdf m2 = one(bg(kBlack), border(2.F, kBlack, UI::kBorderStyleDotted), noRadius(), noShadow(), noGrad(), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, m2.border_style, UI::kBorderStyleDotted);
        R2D_TEST_CHECK(ctx, approx(m2.dash_len, 0.F));
        // no border: style cleared to none
        const Sdf m3 = one(bg(kBlack), noBorder(), radius(5.F, 0U), noShadow(), noGrad(), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, m3.border_style, UI::kBorderStyleNone);
        // solid: style passes through as solid
        const Sdf m4 = one(bg(kBlack), border(4.F, kBlack, UI::kBorderStyleSolid), noRadius(), noShadow(), noGrad(), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, m4.border_style, UI::kBorderStyleSolid);
    }

    // ===== F) style:none -> not a border (inactive if nothing else) ============
    {
        const Sdf m = one(bg(kBlack), border(4.F, kBlack, UI::kBorderStyleNone), noRadius(), noShadow(), noGrad(), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, matched, 0U);
        R2D_TEST_CHECK_EQ(ctx, (m.flags & UI::kSdfMatHasBorder), 0U);
    }

    // ===== G) zero-alpha border -> not a border ================================
    {
        const Sdf m = one(bg(kBlack), border(4.F, 0x00000000U, UI::kBorderStyleSolid), noRadius(), noShadow(), noGrad(), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, (m.flags & UI::kSdfMatHasBorder), 0U);
    }

    // ===== H) drop shadow ======================================================
    {
        const Sdf m = one(bg(kBlack), noBorder(), noRadius(), shadow(2.F, 3.F, 5.F, 1.F, 0x80808080U, 0U), noGrad(), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, matched, 1U);
        R2D_TEST_CHECK(ctx, (m.flags & UI::kSdfMatHasShadow) != 0U && (m.flags & UI::kSdfMatShadowInset) == 0U);
        R2D_TEST_CHECK(ctx, approx(m.shadow_offset_x, 2.F) && approx(m.shadow_blur, 5.F) && approx(m.shadow_spread, 1.F));
        R2D_TEST_CHECK_EQ(ctx, m.shadow_color_rgba8, 0x80808080U);
    }

    // ===== I) inset shadow flag ================================================
    {
        const Sdf m = one(bg(kBlack), noBorder(), noRadius(), shadow(0.F, 0.F, 4.F, 0.F, 0x000000FFU, UI::kBoxShadowInset), noGrad(), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK(ctx, (m.flags & UI::kSdfMatShadowInset) != 0U);
    }

    // ===== J) linear gradient ==================================================
    {
        const Sdf m = one(bg(kBlack), noBorder(), noRadius(), noShadow(), linear2(kRed, kBlue), box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, matched, 1U);
        R2D_TEST_CHECK(ctx, (m.flags & UI::kSdfMatHasGradient) != 0U);
        R2D_TEST_CHECK_EQ(ctx, m.gradient_type, UI::kGradientLinear);
        R2D_TEST_CHECK_EQ(ctx, m.gradient_stop_count, 2U);
        R2D_TEST_CHECK(ctx, m.grad_color_0 == kRed && m.grad_color_1 == kBlue);
        R2D_TEST_CHECK(ctx, approx(m.grad_pos_1, 1.F));
    }

    // ===== K) gradient with <2 stops -> not a gradient =========================
    {
        Grad g = linear2(kRed, kBlue);
        g.stop_count = 1U;
        const Sdf m = one(bg(kBlack), noBorder(), noRadius(), noShadow(), g, box(80.F, 30.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, matched, 0U);
        R2D_TEST_CHECK_EQ(ctx, (m.flags & UI::kSdfMatHasGradient), 0U);
        R2D_TEST_CHECK_EQ(ctx, m.gradient_stop_count, 0U); // cleared when inactive
    }

    // ===== L) all features at once + fill passthrough ==========================
    {
        const Sdf m = one(bg(0x11223344U), border(2.F, kBlack, UI::kBorderStyleSolid), radius(8.F, 0U),
                          shadow(1.F, 1.F, 3.F, 0.F, 0x40404040U, 0U), linear2(kRed, kBlue), box(120.F, 60.F), matched, code);
        R2D_TEST_CHECK_EQ(ctx, matched, 1U);
        const U32 want = UI::kSdfMatActive | UI::kSdfMatHasBorder | UI::kSdfMatHasRadius |
                         UI::kSdfMatHasGradient | UI::kSdfMatHasShadow;
        R2D_TEST_CHECK_EQ(ctx, (m.flags & want), want);
        R2D_TEST_CHECK_EQ(ctx, m.fill_color_rgba8, 0x11223344U);
    }

    // ===== M) multi-row read/write counts ======================================
    {
        const std::array<Bg, 3> abg{bg(kBlack), bg(kBlack), bg(kBlack)};
        const std::array<Bd, 3> abd{noBorder(), noBorder(), border(3.F, kBlack, UI::kBorderStyleSolid)};
        const std::array<Rad, 3> ar{radius(6.F, 0U), noRadius(), noRadius()};
        const std::array<Sh, 3> as{noShadow(), noShadow(), noShadow()};
        const std::array<Grad, 3> ag{noGrad(), noGrad(), noGrad()};
        const std::array<LB, 3> alb{box(50.F, 50.F), box(50.F, 50.F), box(50.F, 50.F)};
        std::array<Sdf, 3> out{};
        std::array<U32, 3> mm{};
        const auto res = Sys::resolve(
            std::span<const Bg>(abg), std::span<const Bd>(abd), std::span<const Rad>(ar),
            std::span<const Sh>(as), std::span<const Grad>(ag), std::span<const LB>(alb),
            std::span<Sdf>(out), std::span<U32>(mm));
        R2D_TEST_CHECK_EQ(ctx, res.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, res.read_count, 3U);
        R2D_TEST_CHECK_EQ(ctx, res.write_count, 2U);
        R2D_TEST_CHECK(ctx, mm[0] == 1U && mm[1] == 0U && mm[2] == 1U);
    }

    // ===== N) mis-sized span rejected ==========================================
    {
        const std::array<Bg, 2> abg{bg(kBlack), bg(kBlack)};
        const std::array<Bd, 2> abd{noBorder(), noBorder()};
        const std::array<Rad, 2> ar{noRadius(), noRadius()};
        const std::array<Sh, 2> as{noShadow(), noShadow()};
        const std::array<Grad, 2> ag{noGrad(), noGrad()};
        const std::array<LB, 3> alb{box(10.F, 10.F), box(10.F, 10.F), box(10.F, 10.F)}; // wrong size
        std::array<Sdf, 2> out{};
        std::array<U32, 2> mm{};
        const auto res = Sys::resolve(
            std::span<const Bg>(abg), std::span<const Bd>(abd), std::span<const Rad>(ar),
            std::span<const Sh>(as), std::span<const Grad>(ag), std::span<const LB>(alb),
            std::span<Sdf>(out), std::span<U32>(mm));
        R2D_TEST_CHECK_EQ(ctx, res.code, Render2D::SystemStatusCode::InvalidInput);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.sdf_material: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
