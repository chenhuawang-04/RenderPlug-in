// render2d.ui.integration -- the whole UI pipeline end to end on one real tree.
//
// Every other UI test drives ONE system with hand-built spans. This one builds a
// single realistic 3-level tree as flat, depth-sorted row columns and runs the
// COMPLETE pipeline in order, proving the SEAMS between systems -- the thing the
// per-system unit tests can't show:
//
//   1) StyleResolve(#id/.class)  -> materialize Background        (button = blue)
//   2) LayoutSystem              -> core Transform + LocalBounds  (UI output IS core)
//   3) core TransformSystem      -> core WorldTransform
//   4) core BoundsSystem         -> core WorldBounds              (core consumes UI output)
//   5) HitTest(pointer)          -> target = the deepest node (label)
//   6) EventRoute(PointerDown)   -> capture(root)..bubble(button->root)  (inner->outer)
//   7) raise :hover on hit path  -> InputState.Hovered on label/button/root
//   8) StyleResolve AGAIN        -> .btn:hover now wins           (button = light blue)
//   9) PaintSystem               -> core Sprite (button restyled, header opacity-folded)
//  10) TextSystem                -> core Text  (title/label glyph handles)
//
// The row-aligned arrays below ARE the dense columns a host ECS -- or the core's
// gatherRenderInputs -- hands the span-only systems. We keep them as plain arrays
// on purpose: the UI lib's build links only fast_math, and pulling in
// tests/support/MiniEcs would drag MemoryCenter + Vector_New into batches 1-2,
// which deliberately avoid them. The sparse-ECS -> dense-column gather itself is
// already covered by the core's own render2d.mini_ecs_pipeline.

#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Sprite.hpp>
#include <Render2D/Component/Text.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/System/BoundsSystem.hpp>
#include <Render2D/System/TransformSystem.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;

// --- UI component / system aliases -----------------------------------------
using BoxSize = Render2D::UI::BoxSize<Provider, Dim>;
using Padding = Render2D::UI::Padding<Provider, Dim>;
using Margin = Render2D::UI::Margin<Provider, Dim>;
using LayoutMode = Render2D::UI::LayoutMode<Provider, Dim>;
using Offset = Render2D::UI::Offset<Provider, Dim>;
using Background = Render2D::UI::Background<Provider, Dim>;
using Opacity = Render2D::UI::Opacity<Provider, Dim>;
using Visibility = Render2D::UI::Visibility<Provider, Dim>;
using ElementId = Render2D::UI::ElementId<Provider, Dim>;
using ClassList = Render2D::UI::ClassList<Provider, Dim>;
using InputState = Render2D::UI::InputState<Provider, Dim>;
using Interactable = Render2D::UI::Interactable<Provider, Dim>;
using EventMask = Render2D::UI::EventMask<Provider, Dim>;
using TextStyle = Render2D::UI::TextStyle<Provider, Dim>;
using TextContent = Render2D::UI::TextContent<Provider, Dim>;
using BgRule = Render2D::UI::StyleRule<Provider, Dim, Background>;

using Style = Render2D::UI::StyleResolveSystem<Provider, Dim>;
using Layout = Render2D::UI::LayoutSystem<Provider, Dim>;
using HitTest = Render2D::UI::HitTestSystem<Provider, Dim>;
using Route = Render2D::UI::EventRouteSystem<Provider, Dim>;
using Paint = Render2D::UI::PaintSystem<Provider, Dim>;
using TextSys = Render2D::UI::TextSystem<Provider, Dim>;

using Render2D::UI::DispatchedEvent;
using Render2D::UI::EventPhase;
using Render2D::UI::UiEvent;
using Render2D::UI::UiEventType;

// --- core component / system aliases (UI systems write THESE directly) -----
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreWorldTransform = Render2D::WorldTransform<Provider, Dim>;
using CoreLocalBounds = Render2D::LocalBounds<Provider, Dim>;
using CoreWorldBounds = Render2D::WorldBounds<Provider, Dim>;
using CoreSprite = Render2D::Sprite<Provider, Dim>;
using CoreText = Render2D::Text<Provider, Dim>;
using CoreTransformSys = Render2D::TransformSystem<Provider, Dim>;
using CoreBoundsSys = Render2D::BoundsSystem<Provider, Dim>;

// --- the tree (nesting lives ONLY in parent_rows; depth-sorted ascending) --
//   row0 root   #1            depth0   dark card container
//   row1 header .bar          depth1   gray bar, opacity 0.5
//   row2 button #2 .btn       depth1   blue, carries a .btn:hover rule
//   row3 title  (text)        depth2   child of header
//   row4 label  (text)        depth2   child of button
enum Row : U32 { kRoot = 0U, kHeader = 1U, kButton = 2U, kTitle = 3U, kLabel = 4U };
constexpr U32 kN = 5U;

constexpr U32 kIdRoot = 1U;
constexpr U32 kIdButton = 2U;
constexpr U32 kClassBar = 10U;
constexpr U32 kClassBtn = 20U;

constexpr U32 kColorRootDark = 0x202020FFU;
constexpr U32 kColorBarGray = 0x808080FFU;
constexpr U32 kColorBtnBlue = 0x2060C0FFU;
constexpr U32 kColorBtnHover = 0x80B0FFFFU;

constexpr U32 kHandlerRoot = 200U;
constexpr U32 kHandlerButton = 202U;
constexpr U32 kHandlerLabel = 204U;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }
float boxW(const CoreLocalBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreLocalBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

BoxSize autoBox() noexcept
{
    return {.width = 0.F, .height = 0.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizeAuto, .height_mode = Render2D::UI::kSizeAuto};
}
BoxSize fixedH(float h_) noexcept
{
    BoxSize b = autoBox();
    b.height = h_;
    b.height_mode = Render2D::UI::kSizePx;
    return b;
}
Padding padAll(float v_) noexcept { return {.top = v_, .right = v_, .bottom = v_, .left = v_}; }
Margin marTop(float t_) noexcept { return {.top = t_, .right = 0.F, .bottom = 0.F, .left = 0.F}; }
LayoutMode block() noexcept
{
    return {.display = Render2D::UI::kDisplayBlock, .position = Render2D::UI::kPositionStatic,
            .box_sizing = Render2D::UI::kBoxSizingContentBox, .overflow_x = Render2D::UI::kOverflowVisible,
            .overflow_y = Render2D::UI::kOverflowVisible};
}
Background bg(U32 color_) noexcept
{
    return {.color_rgba8 = color_, .texture_id = 0U, .texture_generation = 0U,
            .repeat = 0U, .size_mode = 0U, .pos_x = 0.F, .pos_y = 0.F};
}
ElementId eid(U32 id_) noexcept { return {.id = id_}; }
ClassList classOf(U32 c_) noexcept
{
    ClassList list{};
    list.class_id[0] = c_;
    list.count = 1U;
    return list;
}
InputState idle() noexcept { return {.state_flags = 0U, .hover_path_flags = 0U}; }
Interactable hittable() noexcept
{
    return {.pointer_events = Render2D::UI::kPointerEventsAuto, .hit_shape = Render2D::UI::kHitShapeRect, .flags = 0U};
}
EventMask listener(U32 bubble_, U32 capture_, U32 handler_) noexcept
{
    return {.bubble_mask = bubble_, .capture_mask = capture_, .handler_set = handler_, .flags = 0U};
}
EventMask deaf() noexcept { return {.bubble_mask = 0U, .capture_mask = 0U, .handler_set = 0U, .flags = 0U}; }
BgRule idRule(U32 id_, U32 order_, U32 color_) noexcept
{
    return {.selector_kind = Render2D::UI::kSelectorId, .selector_value = id_, .order = order_,
            .flags = 0U, .pseudo_mask = 0U, .value = bg(color_)};
}
BgRule classRule(U32 class_, U32 order_, U32 pseudo_, U32 color_) noexcept
{
    return {.selector_kind = Render2D::UI::kSelectorClass, .selector_value = class_, .order = order_,
            .flags = 0U, .pseudo_mask = pseudo_, .value = bg(color_)};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // ===== The scene as flat, depth-sorted row columns =====================
    const std::array<U32, kN> parents{Layout::kNoRow, kRoot, kRoot, kHeader, kButton};

    // identity / tag columns
    const std::array<ElementId, kN> ids{eid(kIdRoot), eid(0U), eid(kIdButton), eid(0U), eid(0U)};
    const std::array<ClassList, kN> classes{ClassList{}, classOf(kClassBar), classOf(kClassBtn), ClassList{}, ClassList{}};

    // box-model columns
    const std::array<BoxSize, kN> boxes{autoBox(), autoBox(), autoBox(), fixedH(20.F), fixedH(16.F)};
    const std::array<Padding, kN> pads{padAll(10.F), padAll(0.F), padAll(5.F), padAll(0.F), padAll(0.F)};
    const std::array<Margin, kN> margins{marTop(0.F), marTop(0.F), marTop(8.F), marTop(0.F), marTop(0.F)};
    const std::array<LayoutMode, kN> modes{block(), block(), block(), block(), block()};
    const std::array<Offset, kN> offsets{};

    // ===== 1) StyleResolve: #id / .class -> Background (all idle) ===========
    std::array<InputState, kN> states{idle(), idle(), idle(), idle(), idle()};
    const std::array<BgRule, 4> bg_rules{
        idRule(kIdRoot, 0U, kColorRootDark),                                       // #1
        classRule(kClassBar, 1U, 0U, kColorBarGray),                               // .bar
        classRule(kClassBtn, 2U, 0U, kColorBtnBlue),                               // .btn
        classRule(kClassBtn, 3U, Render2D::UI::kInputStateHovered, kColorBtnHover),// .btn:hover
    };
    const std::array<U32, kN> no_inline{0U, 0U, 0U, 0U, 0U};
    const std::array<Background, kN> inline_vals{bg(0U), bg(0U), bg(0U), bg(0U), bg(0U)};
    std::array<Background, kN> resolved_bg{}; // unmatched rows (title/label) stay transparent
    std::array<U32, kN> matched{};

    auto styleOnce = [&]() {
        return Style::resolve<Background>(
            std::span<const BgRule>(bg_rules),
            std::span<const ElementId>(ids),
            std::span<const ClassList>(classes),
            std::span<const InputState>(states),
            std::span<const U32>(no_inline),
            std::span<const Background>(inline_vals),
            std::span<Background>(resolved_bg),
            std::span<U32>(matched));
    };

    const auto sr1 = styleOnce();
    R2D_TEST_CHECK_EQ(ctx, sr1.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, resolved_bg[kRoot].color_rgba8, kColorRootDark);
    R2D_TEST_CHECK_EQ(ctx, resolved_bg[kHeader].color_rgba8, kColorBarGray);
    R2D_TEST_CHECK_EQ(ctx, resolved_bg[kButton].color_rgba8, kColorBtnBlue); // idle: .btn wins, not :hover
    R2D_TEST_CHECK_EQ(ctx, matched[kTitle], 0U);                            // no selector matched the text node

    // ===== 2) LayoutSystem: box model + hierarchy -> core Transform+Bounds =
    std::array<CoreTransform, kN> xf{};
    std::array<CoreLocalBounds, kN> local_bounds{};
    std::array<float, 6UZ * kN> scratch{};
    const Layout::Viewport viewport{.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 0.F};

    const auto lr = Layout::run(
        std::span<const U32>(parents),
        std::span<const BoxSize>(boxes),
        std::span<const Padding>(pads),
        std::span<const Margin>(margins),
        std::span<const Render2D::UI::Border<Provider, Dim>>{},
        std::span<const LayoutMode>(modes),
        std::span<const Offset>(offsets),
        std::span<const float>{},
        std::span<const Render2D::UI::IntrinsicSize>{},
        std::span<const float>{},
        viewport,
        std::span<CoreTransform>(xf),
        std::span<CoreLocalBounds>(local_bounds),
        std::span<float>(scratch));
    R2D_TEST_CHECK_EQ(ctx, lr.code, Render2D::SystemStatusCode::Ok);

    // root fills 300 wide; auto height = pad(20) + header(20) + button-outer(margin 8 + 26) = 74
    R2D_TEST_CHECK(ctx, approx(xf[kRoot].position_x, 0.F));
    R2D_TEST_CHECK(ctx, approx(xf[kRoot].position_y, 0.F));
    R2D_TEST_CHECK(ctx, approx(boxW(local_bounds[kRoot]), 300.F));
    R2D_TEST_CHECK(ctx, approx(boxH(local_bounds[kRoot]), 74.F));
    // button: world (10, 38) -- x = root pad.left(10); y = pad.top(10) + header(20) + margin.top(8)
    R2D_TEST_CHECK(ctx, approx(xf[kButton].position_x, 10.F));
    R2D_TEST_CHECK(ctx, approx(xf[kButton].position_y, 38.F));
    R2D_TEST_CHECK(ctx, approx(boxH(local_bounds[kButton]), 26.F)); // pad(10) + label(16)
    // label: inside the button's content box, world (15, 43)
    R2D_TEST_CHECK(ctx, approx(xf[kLabel].position_x, 15.F));
    R2D_TEST_CHECK(ctx, approx(xf[kLabel].position_y, 43.F));

    // ===== 3) core TransformSystem + BoundsSystem (UI output flows through) =
    std::array<CoreWorldTransform, kN> world_xf{};
    std::array<CoreWorldBounds, kN> world_bounds{};
    const auto tr = CoreTransformSys::run(
        std::span<const CoreTransform>(xf), std::span<CoreWorldTransform>(world_xf));
    R2D_TEST_CHECK_EQ(ctx, tr.code, Render2D::SystemStatusCode::Ok);
    const auto br = CoreBoundsSys::run(
        std::span<const CoreWorldTransform>(world_xf),
        std::span<const CoreLocalBounds>(local_bounds),
        std::span<CoreWorldBounds>(world_bounds));
    R2D_TEST_CHECK_EQ(ctx, br.code, Render2D::SystemStatusCode::Ok);

    // button world AABB = [10,38] .. [290,64]
    R2D_TEST_CHECK(ctx, approx(Render2D::aabb2Min(world_bounds[kButton].bounds).x, 10.F));
    R2D_TEST_CHECK(ctx, approx(Render2D::aabb2Min(world_bounds[kButton].bounds).y, 38.F));
    R2D_TEST_CHECK(ctx, approx(Render2D::aabb2Max(world_bounds[kButton].bounds).x, 290.F));
    R2D_TEST_CHECK(ctx, approx(Render2D::aabb2Max(world_bounds[kButton].bounds).y, 64.F));

    // ===== 4) HitTest: pointer inside the label (the deepest node) =========
    const std::array<Interactable, kN> interactables{hittable(), hittable(), hittable(), hittable(), hittable()};
    const std::array<U32, kN> order{0U, 1U, 2U, 3U, 4U}; // deeper = painted later = in front
    U32 target = Route::kNoRow;
    const auto hit = HitTest::hitTest(
        std::span<const CoreWorldBounds>(world_bounds),
        std::span<const Interactable>(interactables),
        std::span<const U32>(order),
        std::span<const Render2D::UI::ClipRect>{}, // no clipping in this tree
        150.F, 50.F, target);
    R2D_TEST_CHECK_EQ(ctx, hit.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, target, static_cast<U32>(kLabel)); // innermost wins over button/root

    // ===== 5) EventRoute: PointerDown bubbles label -> button -> root ======
    const U32 pdown = Render2D::UI::eventTypeBit(UiEventType::PointerDown);
    const std::array<EventMask, kN> masks{
        listener(pdown, pdown, kHandlerRoot), // root: capture + bubble
        deaf(),                               // header (not on the target's path)
        listener(pdown, 0U, kHandlerButton),  // button: bubble
        deaf(),                               // title
        listener(pdown, 0U, kHandlerLabel),   // label: bubble (so AtTarget fires)
    };
    const UiEvent event{.type = pdown, .pointer_x = 150.F, .pointer_y = 50.F, .key_code = 0U, .modifiers = 0U, .flags = 0U};
    std::array<DispatchedEvent, 16> route_out{};
    const auto rr = Route::route(
        std::span<const U32>(parents),
        std::span<const EventMask>(masks),
        target, event, std::span<DispatchedEvent>(route_out));
    R2D_TEST_CHECK_EQ(ctx, rr.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, rr.read_count, 3U); // path depth: label, button, root
    R2D_TEST_REQUIRE(ctx, rr.write_count == 4U);
    // capture(root) -> at-target(label) -> bubble(button) -> bubble(root)
    R2D_TEST_CHECK_EQ(ctx, route_out[0].phase, static_cast<U32>(EventPhase::Capture));
    R2D_TEST_CHECK_EQ(ctx, route_out[0].listener_row, static_cast<U32>(kRoot));
    R2D_TEST_CHECK_EQ(ctx, route_out[1].phase, static_cast<U32>(EventPhase::AtTarget));
    R2D_TEST_CHECK_EQ(ctx, route_out[1].listener_row, static_cast<U32>(kLabel));
    R2D_TEST_CHECK_EQ(ctx, route_out[2].phase, static_cast<U32>(EventPhase::Bubble));
    R2D_TEST_CHECK_EQ(ctx, route_out[2].listener_row, static_cast<U32>(kButton)); // inner triggers outer
    R2D_TEST_CHECK_EQ(ctx, route_out[3].phase, static_cast<U32>(EventPhase::Bubble));
    R2D_TEST_CHECK_EQ(ctx, route_out[3].listener_row, static_cast<U32>(kRoot));   // outermost

    // ===== 6) Raise :hover along the hit path (target + ancestors) =========
    // The pointer is over the label, so it AND its ancestors are :hover
    // (UI_DESIGN.md §4.6 ancestor-hover). Walk the same parent chain the router
    // walked and set the Hovered bit -- this is the event->state write that the
    // next resolve reads.
    for (U32 cursor = target; cursor != Route::kNoRow; cursor = parents[cursor]) {
        states[cursor].state_flags |= Render2D::UI::kInputStateHovered;
    }

    // ===== 7) StyleResolve AGAIN: the interaction loop closes ==============
    const auto sr2 = styleOnce();
    R2D_TEST_CHECK_EQ(ctx, sr2.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, resolved_bg[kButton].color_rgba8, kColorBtnHover); // .btn:hover now wins
    R2D_TEST_CHECK_EQ(ctx, resolved_bg[kRoot].color_rgba8, kColorRootDark);   // #1 has no :hover rule
    R2D_TEST_CHECK_EQ(ctx, resolved_bg[kHeader].color_rgba8, kColorBarGray);  // header not on the path

    // ===== 8) PaintSystem: resolved Background -> core Sprite ==============
    const std::array<Opacity, kN> opacities{
        Opacity{.value = 1.F}, Opacity{.value = 0.5F}, Opacity{.value = 1.F},
        Opacity{.value = 1.F}, Opacity{.value = 1.F}};
    const std::array<Visibility, kN> vis{
        Visibility{.visible = 1U}, Visibility{.visible = 1U}, Visibility{.visible = 1U},
        Visibility{.visible = 1U}, Visibility{.visible = 1U}};
    std::array<CoreSprite, kN> sprites{};
    const auto pr = Paint::run(
        std::span<const Background>(resolved_bg),
        std::span<const Opacity>(opacities),
        std::span<const Visibility>(vis),
        std::span<CoreSprite>(sprites));
    R2D_TEST_CHECK_EQ(ctx, pr.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, pr.write_count, kN);
    R2D_TEST_CHECK_EQ(ctx, sprites[kButton].color_rgba8, kColorBtnHover); // CSS rule -> final pixel color
    R2D_TEST_CHECK_EQ(ctx, sprites[kHeader].color_rgba8, 0x80808080U);    // gray with opacity 0.5 folded into alpha
    R2D_TEST_CHECK_EQ(ctx, sprites[kRoot].color_rgba8, kColorRootDark);

    // ===== 9) TextSystem: text rows -> core Text ===========================
    std::array<TextStyle, kN> text_styles{};
    text_styles[kTitle].font_id = 7U;
    text_styles[kTitle].pixel_size = 14.F;
    text_styles[kTitle].color_rgba8 = 0xFFFFFFFFU;
    text_styles[kLabel].font_id = 7U;
    text_styles[kLabel].pixel_size = 12.F;
    text_styles[kLabel].color_rgba8 = kColorRootDark;
    std::array<TextContent, kN> text_content{};
    text_content[kTitle] = TextContent{.utf8_buffer_id = 1U, .utf8_offset = 0U, .utf8_size = 5U, .codepoint_count = 5U, .flags = 0U};
    text_content[kLabel] = TextContent{.utf8_buffer_id = 1U, .utf8_offset = 5U, .utf8_size = 8U, .codepoint_count = 8U, .flags = 0U};
    const std::array<U32, kN> text_layers{0U, 0U, 0U, 3U, 5U};
    std::array<CoreText, kN> texts{};
    const auto txr = TextSys::run(
        std::span<const TextStyle>(text_styles),
        std::span<const TextContent>(text_content),
        std::span<const U32>(text_layers),
        std::span<CoreText>(texts));
    R2D_TEST_CHECK_EQ(ctx, txr.code, Render2D::SystemStatusCode::Ok);
    R2D_TEST_CHECK_EQ(ctx, texts[kTitle].font_id, 7U);
    R2D_TEST_CHECK_EQ(ctx, texts[kTitle].utf8_size, 5U);
    R2D_TEST_CHECK_EQ(ctx, texts[kTitle].layer, 3U);
    R2D_TEST_CHECK_EQ(ctx, texts[kLabel].utf8_offset, 5U);
    R2D_TEST_CHECK_EQ(ctx, texts[kLabel].utf8_size, 8U);
    R2D_TEST_CHECK_EQ(ctx, texts[kLabel].layer, 5U);

    if (ctx.ok()) {
        std::cout << "render2d.ui.integration: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
