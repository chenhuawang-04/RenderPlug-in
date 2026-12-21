// render2d_ui_alpha_blend_showcase -- visual demo of the alpha-blending batch
// (decision UI_DESIGN.md #27): PaintOrderSystem stacking + multiply-down
// opacity + PaintSystem::runOrdered premultiplied emission, composited on the
// CPU with the SAME premultiplied source-over math the GPU pipeline uses.
//
// Scene (960x640, dark page):
//   cardA (blue,  z=0)  overlaps cardB (red, z=-1) -- z reorder: the later
//     red card paints BEHIND the blue one; the overlap is blue.
//   group (opacity 0.55, z=2) with two children (yellow z=0, green z=1):
//     both blend at the EFFECTIVE 0.55; the child overlap double-blends --
//     the documented multiply-down divergence from CSS group opacity.
//   ghost (purple, visibility:hidden): consumes layout, paints nothing.
//   caption (white 12% overlay): a translucent bar over the bottom.
//
// The example prints the computed paint order and effective opacities, then
// writes alpha_blend_showcase.png (path overridable via argv[1]).

#include <Render2D/UI/UI.hpp>

#include <png.h>

#include <array>
#include <cstdio>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Render2D::U8;
using Render2D::Usize;
namespace UI = Render2D::UI;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;
using CoreSprite = Render2D::Sprite<Provider, Dim>;

constexpr U32 kPageW = 960U;
constexpr U32 kPageH = 640U;

constexpr U32 kRowRoot  = 0U; // rows: 1=cardA 2=cardB 4=childY 5=childG 6=ghost 7=caption
constexpr U32 kRowGroup = 3U;
constexpr U32 kN        = 8U;

const char* const kNames[kN] = {
    "root", "cardA(z0)", "cardB(z-1)", "group(op .55, z2)",
    "childY", "childG(z1)", "ghost(hidden)", "caption(12% white)",
};

float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

UI::BoxSize<Provider, Dim> px(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = UI::kSizePx, .height_mode = UI::kSizePx};
}
UI::LayoutMode<Provider, Dim> absMode() noexcept
{
    return {.display = UI::kDisplayBlock, .position = UI::kPositionAbsolute,
            .box_sizing = UI::kBoxSizingContentBox,
            .overflow_x = UI::kOverflowVisible, .overflow_y = UI::kOverflowVisible};
}
UI::LayoutMode<Provider, Dim> staticMode() noexcept
{
    return {.display = UI::kDisplayBlock, .position = UI::kPositionStatic,
            .box_sizing = UI::kBoxSizingContentBox,
            .overflow_x = UI::kOverflowVisible, .overflow_y = UI::kOverflowVisible};
}
UI::Offset<Provider, Dim> at(float x_, float y_) noexcept
{
    return {.top = y_, .right = 0.F, .bottom = 0.F, .left = x_,
            .edge_flags = UI::kEdgeLeft | UI::kEdgeTop};
}
UI::Offset<Provider, Dim> noOffset() noexcept
{
    return {.top = 0.F, .right = 0.F, .bottom = 0.F, .left = 0.F, .edge_flags = 0U};
}
UI::Background<Provider, Dim> bg(U32 color_) noexcept
{
    return {.color_rgba8 = color_, .texture_id = 0U, .texture_generation = 0U,
            .repeat = 0U, .size_mode = 0U, .pos_x = 0.F, .pos_y = 0.F};
}
UI::Opacity<Provider, Dim> op(float v_) noexcept { return {.value = v_}; }
UI::Visibility<Provider, Dim> vis(U32 v_) noexcept { return {.visible = v_}; }
UI::ZIndex<Provider, Dim> zz(Render2D::I32 v_) noexcept { return {.value = v_}; }

// --- CPU compositor: the SAME premultiplied source-over as the GPU pipeline --
// out = src.rgb + dst.rgb * (1 - src.a); out.a = src.a + dst.a * (1 - src.a)
void blendRect(std::span<U8> image_, float x_, float y_, float w_, float h_, U32 premul_rgba8_) noexcept
{
    const U32 sr = (premul_rgba8_ >> 24U) & 0xFFU;
    const U32 sg = (premul_rgba8_ >> 16U) & 0xFFU;
    const U32 sb = (premul_rgba8_ >> 8U) & 0xFFU;
    const U32 sa = premul_rgba8_ & 0xFFU;
    const U32 inv = 255U - sa;
    const auto x0 = static_cast<U32>(x_);
    const auto y0 = static_cast<U32>(y_);
    const auto x1 = static_cast<U32>(x_ + w_);
    const auto y1 = static_cast<U32>(y_ + h_);
    for (U32 y = y0; y < y1 && y < kPageH; ++y) {
        for (U32 x = x0; x < x1 && x < kPageW; ++x) {
            U8* const p = image_.data() + (static_cast<Usize>(y) * kPageW + x) * 4UZ;
            p[0] = static_cast<U8>(sr + (static_cast<U32>(p[0]) * inv + 127U) / 255U);
            p[1] = static_cast<U8>(sg + (static_cast<U32>(p[1]) * inv + 127U) / 255U);
            p[2] = static_cast<U8>(sb + (static_cast<U32>(p[2]) * inv + 127U) / 255U);
            p[3] = static_cast<U8>(sa + (static_cast<U32>(p[3]) * inv + 127U) / 255U);
        }
    }
}

bool writePng(const char* path_, std::span<const U8> rgba_) noexcept
{
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = kPageW;
    image.height = kPageH;
    image.format = PNG_FORMAT_RGBA;
    return png_image_write_to_file(&image, path_, 0 /*background*/, rgba_.data(),
                                   0 /*row_stride = tight*/, nullptr /*colormap*/) != 0;
}

} // namespace

int main(int argc, char** argv)
{
    const char* const out_path = argc > 1 ? argv[1] : "alpha_blend_showcase.png";

    // -- Stage 1: layout (absolute placement inside the page) ------------------
    const std::array<U32, kN> parents{
        UI::LayoutSystem<Provider, Dim>::kNoRow,
        kRowRoot, kRowRoot, kRowRoot, kRowGroup, kRowGroup, kRowRoot, kRowRoot};
    const std::array<UI::BoxSize<Provider, Dim>, kN> boxes{
        px(static_cast<float>(kPageW), static_cast<float>(kPageH)),
        px(280.F, 200.F), px(280.F, 200.F), px(270.F, 260.F),
        px(190.F, 190.F), px(190.F, 190.F), px(180.F, 120.F), px(470.F, 80.F)};
    const std::array<UI::LayoutMode<Provider, Dim>, kN> modes{
        staticMode(), absMode(), absMode(), absMode(), absMode(), absMode(), absMode(), absMode()};
    const std::array<UI::Offset<Provider, Dim>, kN> offsets{
        noOffset(),
        at(90.F, 120.F),  // cardA
        at(250.F, 240.F), // cardB (overlaps A from below-right)
        at(560.F, 90.F),  // group
        at(0.F, 0.F),     // childY, group-local
        at(80.F, 70.F),   // childG, overlaps childY
        at(640.F, 420.F), // ghost
        at(90.F, 500.F)}; // caption
    const std::array<UI::Padding<Provider, Dim>, kN> pads{};
    const std::array<UI::Margin<Provider, Dim>, kN> margins{};
    std::array<CoreTransform, kN> xf{};
    std::array<CoreBounds, kN> bounds{};
    std::array<float, 6UZ * kN> scratch{};
    const auto layout = UI::LayoutSystem<Provider, Dim>::run(
        std::span<const U32>(parents), std::span<const UI::BoxSize<Provider, Dim>>(boxes),
        std::span<const UI::Padding<Provider, Dim>>(pads),
        std::span<const UI::Margin<Provider, Dim>>(margins),
        std::span<const UI::Border<Provider, Dim>>{},
        std::span<const UI::LayoutMode<Provider, Dim>>(modes),
        std::span<const UI::Offset<Provider, Dim>>(offsets),
        std::span<const float>{},
        std::span<const UI::IntrinsicSize>{},
        std::span<const float>{},
        {.world_x = 0.F, .world_y = 0.F, .width = static_cast<float>(kPageW),
         .height = static_cast<float>(kPageH)},
        std::span<CoreTransform>(xf), std::span<CoreBounds>(bounds),
        std::span<float>(scratch));
    if (layout.code != Render2D::SystemStatusCode::Ok) {
        std::printf("layout failed\n");
        return 1;
    }

    // -- Stage 2: paint order + effective opacity ------------------------------
    const std::array<UI::ZIndex<Provider, Dim>, kN> zs{
        zz(0), zz(0), zz(-1), zz(2), zz(0), zz(1), zz(0), zz(0)};
    const std::array<UI::Opacity<Provider, Dim>, kN> authored{
        op(1.F), op(1.F), op(1.F), op(0.55F), op(1.F), op(1.F), op(1.F), op(1.F)};
    std::array<U32, kN> order{};
    std::array<float, kN> effective{};
    std::array<U32, 3UZ * kN> order_scratch{};
    const auto order_result = UI::PaintOrderSystem<Provider, Dim>::run(
        std::span<const U32>(parents),
        std::span<const UI::ZIndex<Provider, Dim>>(zs),
        std::span<const UI::Opacity<Provider, Dim>>(authored),
        std::span<U32>(order), std::span<float>(effective),
        std::span<U32>(order_scratch));
    if (order_result.code != Render2D::SystemStatusCode::Ok) {
        std::printf("paint order failed\n");
        return 1;
    }

    std::printf("paint order (back -> front):\n");
    for (U32 i = 0U; i < kN; ++i) {
        std::printf("  [%u] %-18s row=%u  effective_opacity=%.3f\n",
                    i, kNames[order[i]], order[i], static_cast<double>(effective[order[i]]));
    }

    // -- Stage 3: sprites in painter's order, premultiplied --------------------
    const std::array<UI::Background<Provider, Dim>, kN> bgs{
        bg(0x23283AFFU), // page: dark slate
        bg(0x3B82F6FFU), // cardA: blue
        bg(0xEF4444FFU), // cardB: red
        bg(0xFFFFFF0AU), // group: faint white wash (4%)
        bg(0xFACC15FFU), // childY: yellow
        bg(0x22C55EFFU), // childG: green
        bg(0xA855F7FFU), // ghost: purple (hidden)
        bg(0xFFFFFF1FU)};// caption: white 12%
    const std::array<UI::Opacity<Provider, Dim>, kN> eff_ops{
        op(effective[0]), op(effective[1]), op(effective[2]), op(effective[3]),
        op(effective[4]), op(effective[5]), op(effective[6]), op(effective[7])};
    const std::array<UI::Visibility<Provider, Dim>, kN> vs{
        vis(1U), vis(1U), vis(1U), vis(1U), vis(1U), vis(1U), vis(0U), vis(1U)};
    std::array<CoreSprite, kN> sprites{};
    const auto paint = UI::PaintSystem<Provider, Dim>::runOrdered(
        std::span<const UI::Background<Provider, Dim>>(bgs),
        std::span<const UI::Opacity<Provider, Dim>>(eff_ops),
        std::span<const UI::Visibility<Provider, Dim>>(vs),
        std::span<const U32>(order),
        true, // premultiplied: the GPU pipeline's representation
        std::span<CoreSprite>(sprites));
    if (paint.code != Render2D::SystemStatusCode::Ok) {
        std::printf("paint failed\n");
        return 1;
    }

    // -- Stage 4: CPU composite (same math as the GPU blend state) -------------
    static std::array<U8, kPageW * kPageH * 4UZ> image{};
    for (U32 i = 0U; i < kN; ++i) {
        const U32 row = sprites[i].source_id;
        blendRect(std::span<U8>(image),
                  xf[row].position_x, xf[row].position_y,
                  boxW(bounds[row]), boxH(bounds[row]),
                  sprites[i].color_rgba8);
    }

    if (!writePng(out_path, std::span<const U8>(image))) {
        std::printf("png write failed: %s\n", out_path);
        return 1;
    }
    std::printf("wrote %s (%u x %u)\n", out_path, kPageW, kPageH);
    std::printf("look for: blue-over-red overlap (z reorder), translucent yellow/green\n");
    std::printf("at effective 0.55 (multiply-down), no purple ghost (visibility).\n");
    return 0;
}
