// render2d.ui.transition -- AnimationSystem advances scalar transitions in time.
//
// Verifies easing, midpoint interpolation, completion (clamp + Active flag clear),
// and that the produced value is ready for a trivial per-target apply step
// (e.g. into Sprite alpha or Transform.position).

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Anim = Render2D::UI::AnimationSystem<Provider, Dim>;
using Tr = Render2D::UI::Transition<Provider, Dim>;

constexpr U32 kN = 2U;

Tr makeTransition(float from_, float to_, float duration_, U32 easing_) noexcept
{
    return {.target = Render2D::UI::kAnimTargetOpacity, .from = from_, .to = to_, .duration = duration_,
            .elapsed = 0.F, .easing = easing_, .flags = Render2D::UI::kTransitionActive};
}
bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // t0: linear 0 -> 100 over 1.0s   t1: linear 0 -> 10 over 0.5s (completes at dt=0.5)
    std::array<Tr, kN> transitions{
        makeTransition(0.F, 100.F, 1.0F, Render2D::UI::kEaseLinear),
        makeTransition(0.F, 10.F, 0.5F, Render2D::UI::kEaseLinear)};
    std::array<float, kN> values{};

    // Advance 0.5s.
    auto r = Anim::advance(std::span<Tr>(transitions), 0.5F, std::span<float>(values));
    R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);

    // t0: halfway -> 50; still active
    R2D_TEST_CHECK(ctx, approx(values[0], 50.F));
    R2D_TEST_CHECK(ctx, (transitions[0].flags & Render2D::UI::kTransitionActive) != 0U);
    // t1: reached the end -> 10; Active flag cleared, elapsed clamped to duration
    R2D_TEST_CHECK(ctx, approx(values[1], 10.F));
    R2D_TEST_CHECK(ctx, (transitions[1].flags & Render2D::UI::kTransitionActive) == 0U);
    R2D_TEST_CHECK(ctx, approx(transitions[1].elapsed, 0.5F));

    // Advance another 0.5s: t0 completes at exactly its target.
    r = Anim::advance(std::span<Tr>(transitions), 0.5F, std::span<float>(values));
    R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK(ctx, approx(values[0], 100.F));
    R2D_TEST_CHECK(ctx, (transitions[0].flags & Render2D::UI::kTransitionActive) == 0U);

    // Ease-out at t=0.5 is above the linear midpoint (0.5*(2-0.5) = 0.75).
    std::array<Tr, 1> eased{makeTransition(0.F, 1.F, 1.0F, Render2D::UI::kEaseOut)};
    std::array<float, 1> ev{};
    r = Anim::advance(std::span<Tr>(eased), 0.5F, std::span<float>(ev));
    R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK(ctx, approx(ev[0], 0.75F));

    if (ctx.ok()) {
        std::cout << "render2d.ui.transition: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
