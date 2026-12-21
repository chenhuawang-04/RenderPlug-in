// render2d.ui.event_bubbling -- proves the flattened inner->outer event model.
//
// A tree (root > panel > button > label, plus a sibling panel) is expressed as
// FLAT row arrays: the only thing encoding "nesting" is parent_rows[]. We then:
//   1) hit-test a pointer over the deepest node (label) and confirm the flat
//      front-most selection picks it, not an ancestor;
//   2) route a Click and confirm EventRouteSystem produces the DOM-ordered route
//      capture(root) -> at-target(label) -> bubble(button -> panel -> root),
//      i.e. the inner node's event reaches every outer listener;
//   3) drive that route with a stopPropagation at the panel and confirm the
//      outer-most (root) bubble listener is NOT executed -- stop lives in the
//      driver, the system stays pure.
//
// No ECS, no allocation: the row arrays are exactly what a host/adapter would
// hand the span-only systems.

#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Bounds.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Render2D::UI::DispatchedEvent;
using Render2D::UI::EventMask;
using Render2D::UI::EventPhase;
using Render2D::UI::EventRouteSystem;
using Render2D::UI::HitTestSystem;
using Render2D::UI::UiEvent;
using Render2D::UI::UiEventType;

using Route = EventRouteSystem<Provider, Dim>;
using HitTest = HitTestSystem<Provider, Dim>;
using CoreWorldBounds = Render2D::WorldBounds<Provider, Dim>;

// Row indices for readability.
enum Row : U32 { kRoot = 0U, kPanel = 1U, kButton = 2U, kLabel = 3U, kSibling = 4U };
constexpr U32 kNodeCount = 5U;

// Handler-table handles, one per node (so we can assert who would run).
constexpr U32 kHandlerRoot = 100U;
constexpr U32 kHandlerPanel = 101U;
constexpr U32 kHandlerButton = 102U;
constexpr U32 kHandlerLabel = 103U;

EventMask<Provider, Dim> listener(U32 bubble_, U32 capture_, U32 handler_) noexcept
{
    return {.bubble_mask = bubble_, .capture_mask = capture_, .handler_set = handler_, .flags = 0U};
}

// A world-space AABB, the shape the core BoundsSystem would have produced.
CoreWorldBounds worldRect(U32 row_, float x_, float y_, float w_, float h_) noexcept
{
    return {.source_id = row_, .bounds = Render2D::makeAabb2(x_, y_, x_ + w_, y_ + h_)};
}

Render2D::UI::Interactable<Provider, Dim> hittable() noexcept
{
    return {.pointer_events = Render2D::UI::kPointerEventsAuto, .hit_shape = Render2D::UI::kHitShapeRect, .flags = 0U};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;
    const U32 click = Render2D::UI::eventTypeBit(UiEventType::Click);

    // --- The flattened tree: nesting lives ONLY in parent_rows. -------------
    const std::array<U32, kNodeCount> parent_rows{Route::kNoRow, kRoot, kPanel, kButton, kRoot};

    // --- Part 1: hit testing picks the innermost node ----------------------
    // Core WorldBounds (what the core BoundsSystem emits from Transform+LocalBounds).
    const std::array<CoreWorldBounds, kNodeCount> world_bounds{
        worldRect(kRoot, 0.F, 0.F, 100.F, 100.F),    // root
        worldRect(kPanel, 10.F, 10.F, 80.F, 80.F),   // panel
        worldRect(kButton, 20.F, 20.F, 40.F, 40.F),  // button
        worldRect(kLabel, 25.F, 25.F, 20.F, 20.F),   // label (deepest under the pointer)
        worldRect(kSibling, 60.F, 10.F, 30.F, 30.F), // sibling panel (pointer is NOT here)
    };
    const std::array<Render2D::UI::Interactable<Provider, Dim>, kNodeCount> interactables{
        hittable(), hittable(), hittable(), hittable(), hittable()};
    // Paint order: deeper = painted later = in front.
    const std::array<U32, kNodeCount> order{0U, 1U, 2U, 3U, 1U};

    U32 target = Route::kNoRow;
    const auto hit = HitTest::hitTest(
        std::span<const CoreWorldBounds>(world_bounds),
        std::span<const Render2D::UI::Interactable<Provider, Dim>>(interactables),
        std::span<const U32>(order),
        std::span<const Render2D::UI::ClipRect>{}, // no clipping in this tree
        30.F, 30.F, target);
    R2D_TEST_CHECK_EQ(ctx, hit.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, target, static_cast<U32>(kLabel)); // innermost wins, not an ancestor

    // --- Part 2: routing bubbles inner -> outer ----------------------------
    // root listens in BOTH phases; panel/button/label listen while bubbling.
    const std::array<EventMask<Provider, Dim>, kNodeCount> masks{
        listener(click, click, kHandlerRoot),  // root: capture + bubble
        listener(click, 0U, kHandlerPanel),    // panel: bubble
        listener(click, 0U, kHandlerButton),   // button: bubble
        listener(click, 0U, kHandlerLabel),    // label: bubble (so AtTarget fires)
        listener(0U, 0U, 0U),                  // sibling: not listening
    };

    const UiEvent event{.type = click, .pointer_x = 30.F, .pointer_y = 30.F, .key_code = 0U, .modifiers = 0U, .flags = 0U};

    std::array<DispatchedEvent, 16> out{};
    const auto routed = Route::route(
        std::span<const U32>(parent_rows),
        std::span<const EventMask<Provider, Dim>>(masks),
        target, event, std::span<DispatchedEvent>(out));

    R2D_TEST_CHECK_EQ(ctx, routed.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, routed.read_count, 4U);  // depth: label,button,panel,root
    R2D_TEST_REQUIRE(ctx, routed.write_count == 5U);

    // Expected DOM order:
    //   [0] capture  @ root
    //   [1] at-target@ label
    //   [2] bubble   @ button   <-- inner
    //   [3] bubble   @ panel    <-- outer
    //   [4] bubble   @ root     <-- outermost
    R2D_TEST_CHECK_EQ(ctx, out[0].phase, static_cast<U32>(EventPhase::Capture));
    R2D_TEST_CHECK_EQ(ctx, out[0].listener_row, static_cast<U32>(kRoot));
    R2D_TEST_CHECK_EQ(ctx, out[0].handler_set, kHandlerRoot);

    R2D_TEST_CHECK_EQ(ctx, out[1].phase, static_cast<U32>(EventPhase::AtTarget));
    R2D_TEST_CHECK_EQ(ctx, out[1].listener_row, static_cast<U32>(kLabel));

    R2D_TEST_CHECK_EQ(ctx, out[2].phase, static_cast<U32>(EventPhase::Bubble));
    R2D_TEST_CHECK_EQ(ctx, out[2].listener_row, static_cast<U32>(kButton));
    R2D_TEST_CHECK_EQ(ctx, out[3].phase, static_cast<U32>(EventPhase::Bubble));
    R2D_TEST_CHECK_EQ(ctx, out[3].listener_row, static_cast<U32>(kPanel));
    R2D_TEST_CHECK_EQ(ctx, out[4].phase, static_cast<U32>(EventPhase::Bubble));
    R2D_TEST_CHECK_EQ(ctx, out[4].listener_row, static_cast<U32>(kRoot));

    // Every record carries the original target and the event type bit.
    for (U32 i = 0U; i < routed.write_count; ++i) {
        R2D_TEST_CHECK_EQ(ctx, out[i].target_row, static_cast<U32>(kLabel));
        R2D_TEST_CHECK_EQ(ctx, out[i].event_type, click);
    }

    // --- Part 3: a driver honoring stopPropagation at the panel ------------
    // The system produced the full route; the driver decides where to stop.
    // Simulate: panel's handler calls stopPropagation -> root's bubble is skipped.
    std::array<U32, 16> executed{};
    U32 executed_count = 0U;
    for (U32 i = 0U; i < routed.write_count; ++i) {
        executed[executed_count] = out[i].handler_set;
        ++executed_count;
        if (out[i].listener_row == static_cast<U32>(kPanel)) {
            break; // panel stops propagation
        }
    }
    R2D_TEST_CHECK_EQ(ctx, executed_count, 4U); // root(cap), label, button, panel
    R2D_TEST_CHECK_EQ(ctx, executed[0], kHandlerRoot);
    R2D_TEST_CHECK_EQ(ctx, executed[1], kHandlerLabel);
    R2D_TEST_CHECK_EQ(ctx, executed[2], kHandlerButton);
    R2D_TEST_CHECK_EQ(ctx, executed[3], kHandlerPanel);
    // root's BUBBLE listener never ran (it only ran in capture, at index 0).

    if (ctx.ok()) {
        std::cout << "render2d.ui.event_bubbling: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
