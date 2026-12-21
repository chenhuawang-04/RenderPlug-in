// render2d.ui.ecs_integration -- the UI pipeline driven from a REAL generational ECS.
//
// render2d.ui.integration already proves the system SEAMS on one tree, but it
// runs on hand-built row arrays "on purpose" (its own comment): the lean batch-1
// build linked only fast_math, so pulling tests/support/MiniEcs -- which is
// McVector-backed and therefore needs MemoryCenter -- was off the table. The
// Vulkan escalation (UI_DESIGN.md decision #11) now brings the full core graph
// (MemoryCenter included) into the build, so this test closes the last gap: it
// drives the SAME pipeline output through the core's own generational ECS, the
// thing UI_DESIGN.md §1 says the UI library must consume rather than re-implement
// ("直接复用 ... 不在 UI 库里另造一套").
//
// What this proves that flat arrays CANNOT:
//   * the host BOUNDARY: UI inputs are the authored "document" rows; the
//     pipeline's CORE outputs (Transform / LocalBounds / Sprite / Text) are
//     SCATTERED into per-entity ECS storage and read back by entity HANDLE.
//   * the core's gatherRenderInputs sparse->dense pack feeds the core
//     Transform / Bounds systems unchanged (the HostFrameArena split: persistent
//     inputs live in the entity table, derived World* streams are frame scratch).
//   * GENERATIONAL lifecycle around the pipeline -- destroy a node and it drops
//     out of the gathered render set automatically; a stale handle reads back
//     null; the freed slot recycles with a bumped generation.
//
// The UI systems themselves are untouched span-only code; the ECS never reaches
// them. UI components are SupportedUiComponent, not the core's
// SupportedRenderComponent, so they cannot live in MiniEcs -- only the core
// render components the pipeline EMITS round-trip through it, which is exactly the
// renderable set a host engine's ECS owns.

#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Sprite.hpp>
#include <Render2D/Component/Text.hpp>
#include <Render2D/Component/Transform.hpp>
#include <Render2D/System/BoundsSystem.hpp>
#include <Render2D/System/TransformSystem.hpp>

#include <support/MiniEcs.hpp>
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
using TextStyle = Render2D::UI::TextStyle<Provider, Dim>;
using TextContent = Render2D::UI::TextContent<Provider, Dim>;
using BgRule = Render2D::UI::StyleRule<Provider, Dim, Background>;

using Style = Render2D::UI::StyleResolveSystem<Provider, Dim>;
using Layout = Render2D::UI::LayoutSystem<Provider, Dim>;
using Paint = Render2D::UI::PaintSystem<Provider, Dim>;
using TextSys = Render2D::UI::TextSystem<Provider, Dim>;

// --- core component / system aliases (the pipeline writes THESE) -----------
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreWorldTransform = Render2D::WorldTransform<Provider, Dim>;
using CoreLocalBounds = Render2D::LocalBounds<Provider, Dim>;
using CoreWorldBounds = Render2D::WorldBounds<Provider, Dim>;
using CoreVisibilityMask = Render2D::VisibilityMask<Provider, Dim>;
using CoreSprite = Render2D::Sprite<Provider, Dim>;
using CoreText = Render2D::Text<Provider, Dim>;
using CoreTransformSys = Render2D::TransformSystem<Provider, Dim>;
using CoreBoundsSys = Render2D::BoundsSystem<Provider, Dim>;

// --- the host ECS: only the core render components round-trip through it ----
using Ecs = Render2D::TestSupport::MiniEcs<Provider, Dim,
    CoreTransform, CoreLocalBounds, CoreVisibilityMask, CoreSprite, CoreText>;
using MiniEntity = Render2D::TestSupport::MiniEntity;
using RenderColumns = Render2D::TestSupport::RenderInputColumns<Provider, Dim>;

// --- the tree (nesting in parent_rows; depth-sorted ascending) -------------
//   row0 root   #1        depth0  dark card, padding 10
//   row1 button #2 .btn   depth1  child of root, padding 5, blue
//   row2 label  (text)    depth2  child of button, fixed 10 tall
//   row3 footer .bar      depth1  child of root, fixed 20 tall, opacity 0.5
enum Row : U32 { kRoot = 0U, kButton = 1U, kLabel = 2U, kFooter = 3U };
constexpr U32 kN = 4U;

constexpr U32 kIdRoot = 1U;
constexpr U32 kIdButton = 2U;
constexpr U32 kClassBar = 10U;
constexpr U32 kClassBtn = 20U;

constexpr U32 kColorRootDark = 0x202020FFU;
constexpr U32 kColorBtnBlue = 0x2060C0FFU;
constexpr U32 kColorBarGray = 0x808080FFU;
constexpr U32 kColorFooterFolded = 0x80808080U; // gray with opacity 0.5 folded into alpha

constexpr U32 kFontId = 7U;
constexpr U32 kLabelLayer = 5U;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }

// --- POD builders (mirrors integration_test's shapes) ----------------------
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
BgRule idRule(U32 id_, U32 order_, U32 color_) noexcept
{
    return {.selector_kind = Render2D::UI::kSelectorId, .selector_value = id_, .order = order_,
            .flags = 0U, .pseudo_mask = 0U, .value = bg(color_)};
}
BgRule classRule(U32 class_, U32 order_, U32 color_) noexcept
{
    return {.selector_kind = Render2D::UI::kSelectorClass, .selector_value = class_, .order = order_,
            .flags = 0U, .pseudo_mask = 0U, .value = bg(color_)};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // ===== A) the scene as flat, depth-sorted document rows ================
    const std::array<U32, kN> parents{Layout::kNoRow, kRoot, kButton, kRoot};
    const std::array<ElementId, kN> ids{eid(kIdRoot), eid(kIdButton), eid(0U), eid(0U)};
    const std::array<ClassList, kN> classes{ClassList{}, classOf(kClassBtn), ClassList{}, classOf(kClassBar)};
    const std::array<BoxSize, kN> boxes{autoBox(), autoBox(), fixedH(10.F), fixedH(20.F)};
    const std::array<Padding, kN> pads{padAll(10.F), padAll(5.F), padAll(0.F), padAll(0.F)};
    const std::array<Margin, kN> margins{marTop(0.F), marTop(0.F), marTop(0.F), marTop(4.F)};
    const std::array<LayoutMode, kN> modes{block(), block(), block(), block()};
    const std::array<Offset, kN> offsets{};

    // ===== B) run the UI pipeline -> core component rows ===================
    // 1) StyleResolve: #id / .class -> Background (all idle).
    const std::array<InputState, kN> states{idle(), idle(), idle(), idle()};
    const std::array<BgRule, 3> bg_rules{
        idRule(kIdRoot, 0U, kColorRootDark),       // #1
        classRule(kClassBtn, 1U, kColorBtnBlue),   // .btn
        classRule(kClassBar, 2U, kColorBarGray),   // .bar
    };
    const std::array<U32, kN> no_inline{0U, 0U, 0U, 0U};
    const std::array<Background, kN> inline_vals{bg(0U), bg(0U), bg(0U), bg(0U)};
    std::array<Background, kN> resolved_bg{}; // label is unmatched -> stays transparent
    std::array<U32, kN> matched{};
    const auto sr = Style::resolve<Background>(
        std::span<const BgRule>(bg_rules),
        std::span<const ElementId>(ids),
        std::span<const ClassList>(classes),
        std::span<const InputState>(states),
        std::span<const U32>(no_inline),
        std::span<const Background>(inline_vals),
        std::span<Background>(resolved_bg),
        std::span<U32>(matched));
    R2D_TEST_CHECK_EQ(ctx, sr.code, Render2D::SystemStatusCode::Ok);

    // 2) LayoutSystem: box model + hierarchy -> core Transform + LocalBounds.
    std::array<CoreTransform, kN> xf{};
    std::array<CoreLocalBounds, kN> local_bounds{};
    std::array<float, 6UZ * kN> scratch{};
    const Layout::Viewport viewport{.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 0.F};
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
    // root fills 200 wide; auto height = pad(20) + button(20) + footer-outer(4 + 20) = 64.
    R2D_TEST_CHECK(ctx, approx(xf[kButton].position_x, 10.F));   // root pad.left
    R2D_TEST_CHECK(ctx, approx(xf[kButton].position_y, 10.F));   // root pad.top, first child
    R2D_TEST_CHECK(ctx, approx(xf[kLabel].position_x, 15.F));    // + button pad.left
    R2D_TEST_CHECK(ctx, approx(xf[kFooter].position_y, 34.F));   // pad.top(10) + button(20) + margin(4)

    // 3) PaintSystem: resolved Background (+ opacity) -> core Sprite.
    const std::array<Opacity, kN> opacities{
        Opacity{.value = 1.F}, Opacity{.value = 1.F}, Opacity{.value = 1.F}, Opacity{.value = 0.5F}};
    const std::array<Visibility, kN> vis{
        Visibility{.visible = 1U}, Visibility{.visible = 1U}, Visibility{.visible = 1U}, Visibility{.visible = 1U}};
    std::array<CoreSprite, kN> sprites{};
    const auto pr = Paint::run(
        std::span<const Background>(resolved_bg),
        std::span<const Opacity>(opacities),
        std::span<const Visibility>(vis),
        std::span<CoreSprite>(sprites));
    R2D_TEST_CHECK_EQ(ctx, pr.code, Render2D::SystemStatusCode::Ok);

    // 4) TextSystem: the one text node (label) -> core Text.
    std::array<TextStyle, kN> text_styles{};
    text_styles[kLabel].font_id = kFontId;
    text_styles[kLabel].pixel_size = 12.F;
    text_styles[kLabel].color_rgba8 = kColorRootDark;
    std::array<TextContent, kN> text_content{};
    text_content[kLabel] = TextContent{.utf8_buffer_id = 1U, .utf8_offset = 0U, .utf8_size = 5U,
                                       .codepoint_count = 5U, .flags = 0U};
    const std::array<U32, kN> text_layers{0U, 0U, kLabelLayer, 0U};
    std::array<CoreText, kN> texts{};
    const auto txr = TextSys::run(
        std::span<const TextStyle>(text_styles),
        std::span<const TextContent>(text_content),
        std::span<const U32>(text_layers),
        std::span<CoreText>(texts));
    R2D_TEST_CHECK_EQ(ctx, txr.code, Render2D::SystemStatusCode::Ok);

    // ===== C) scatter the core outputs into a real generational ECS ========
    // One entity per node; the renderable input set on every node, plus Text on
    // the label. A host engine's ECS owns exactly this set; the UI document rows
    // above are NOT ECS-resident (UI components aren't SupportedRenderComponent).
    Ecs ecs;
    ecs.reserve(8U);
    std::array<MiniEntity, kN> ent{};
    for (U32 row = 0U; row < kN; ++row) {
        ent[row] = ecs.create();
        ecs.add<CoreTransform>(ent[row], xf[row]);
        ecs.add<CoreLocalBounds>(ent[row], local_bounds[row]);
        ecs.add<CoreVisibilityMask>(ent[row], CoreVisibilityMask{.mask = 0xFFFFFFFFU});
        ecs.add<CoreSprite>(ent[row], sprites[row]);
    }
    ecs.add<CoreText>(ent[kLabel], texts[kLabel]);
    R2D_TEST_CHECK_EQ(ctx, ecs.liveCount(), kN);

    // ===== D) gather sparse->dense, run the core Transform/Bounds systems ===
    // gatherRenderInputs packs every entity carrying all four input components,
    // in slot order, into the row-aligned columns the span systems require.
    RenderColumns cols;
    Render2D::TestSupport::gatherRenderInputs(ecs, cols);
    R2D_TEST_CHECK_EQ(ctx, cols.size(), static_cast<Render2D::Usize>(kN));
    R2D_TEST_CHECK_EQ(ctx, cols.entities[kButton], ent[kButton]); // slot order == creation order

    // Derived World* streams are frame scratch (HostFrameArena split), not ECS.
    std::array<CoreWorldTransform, kN> world_xf{};
    std::array<CoreWorldBounds, kN> world_bounds{};
    const auto tr = CoreTransformSys::run(cols.transformSpan(), std::span<CoreWorldTransform>(world_xf));
    R2D_TEST_CHECK_EQ(ctx, tr.code, Render2D::SystemStatusCode::Ok);
    const auto br = CoreBoundsSys::run(
        std::span<const CoreWorldTransform>(world_xf),
        cols.localBoundsSpan(),
        std::span<CoreWorldBounds>(world_bounds));
    R2D_TEST_CHECK_EQ(ctx, br.code, Render2D::SystemStatusCode::Ok);
    // button world AABB = [10,10] .. [190,30]; footer = [10,34] .. [190,54].
    R2D_TEST_CHECK(ctx, approx(Render2D::aabb2Min(world_bounds[kButton].bounds).x, 10.F));
    R2D_TEST_CHECK(ctx, approx(Render2D::aabb2Min(world_bounds[kButton].bounds).y, 10.F));
    R2D_TEST_CHECK(ctx, approx(Render2D::aabb2Max(world_bounds[kButton].bounds).x, 190.F));
    R2D_TEST_CHECK(ctx, approx(Render2D::aabb2Max(world_bounds[kButton].bounds).y, 30.F));
    R2D_TEST_CHECK(ctx, approx(Render2D::aabb2Min(world_bounds[kFooter].bounds).y, 34.F));

    // ===== E) read the pipeline output back by ENTITY HANDLE ===============
    // The CSS color the style/paint chain produced is now addressable per entity.
    const CoreSprite* root_sprite = ecs.get<CoreSprite>(ent[kRoot]);
    const CoreSprite* button_sprite = ecs.get<CoreSprite>(ent[kButton]);
    const CoreSprite* footer_sprite = ecs.get<CoreSprite>(ent[kFooter]);
    R2D_TEST_CHECK(ctx, root_sprite != nullptr);
    R2D_TEST_CHECK(ctx, button_sprite != nullptr);
    R2D_TEST_CHECK(ctx, footer_sprite != nullptr);
    R2D_TEST_CHECK_EQ(ctx, root_sprite->color_rgba8, kColorRootDark);
    R2D_TEST_CHECK_EQ(ctx, button_sprite->color_rgba8, kColorBtnBlue);     // .btn
    R2D_TEST_CHECK_EQ(ctx, footer_sprite->color_rgba8, kColorFooterFolded); // .bar * opacity 0.5

    const CoreTransform* button_xf = ecs.get<CoreTransform>(ent[kButton]);
    R2D_TEST_CHECK(ctx, button_xf != nullptr);
    R2D_TEST_CHECK(ctx, approx(button_xf->position_x, 10.F));
    R2D_TEST_CHECK(ctx, approx(button_xf->position_y, 10.F));

    // Text rode along on the label only.
    R2D_TEST_CHECK(ctx, ecs.has<CoreText>(ent[kLabel]));
    R2D_TEST_CHECK(ctx, !ecs.has<CoreText>(ent[kRoot]));
    const CoreText* label_text = ecs.get<CoreText>(ent[kLabel]);
    R2D_TEST_CHECK(ctx, label_text != nullptr);
    R2D_TEST_CHECK_EQ(ctx, label_text->font_id, kFontId);
    R2D_TEST_CHECK_EQ(ctx, label_text->utf8_size, 5U);
    R2D_TEST_CHECK_EQ(ctx, label_text->layer, kLabelLayer);

    // ===== F) generational lifecycle around the pipeline ===================
    // Destroy the footer: it must drop out of the render set on the next gather,
    // its handle must go stale, and a read through that handle must return null.
    const MiniEntity footer_handle = ent[kFooter];
    ecs.destroy(footer_handle);
    R2D_TEST_CHECK(ctx, !ecs.alive(footer_handle));
    R2D_TEST_CHECK_EQ(ctx, ecs.liveCount(), kN - 1U);
    R2D_TEST_CHECK(ctx, ecs.get<CoreSprite>(footer_handle) == nullptr); // stale -> null

    RenderColumns cols_after;
    Render2D::TestSupport::gatherRenderInputs(ecs, cols_after);
    R2D_TEST_CHECK_EQ(ctx, cols_after.size(), static_cast<Render2D::Usize>(kN - 1U)); // dead node gone

    // Recycling reuses the freed slot with a bumped generation, so the old handle
    // stays stale even though the slot is live again.
    const MiniEntity recycled = ecs.create();
    R2D_TEST_CHECK_EQ(ctx, recycled.index, footer_handle.index);
    R2D_TEST_CHECK_EQ(ctx, recycled.generation, footer_handle.generation + 1U);
    R2D_TEST_CHECK(ctx, ecs.alive(recycled));
    R2D_TEST_CHECK(ctx, !ecs.alive(footer_handle));

    // The recycled entity carries no components yet, so the render set is unchanged.
    RenderColumns cols_recycled;
    Render2D::TestSupport::gatherRenderInputs(ecs, cols_recycled);
    R2D_TEST_CHECK_EQ(ctx, cols_recycled.size(), static_cast<Render2D::Usize>(kN - 1U));

    if (ctx.ok()) {
        std::cout << "render2d.ui.ecs_integration: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
