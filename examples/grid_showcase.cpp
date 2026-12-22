// render2d_ui_grid_showcase -- a visible end-to-end example of the UI layout
// stack: block flow (page) -> flex (body split) -> CSS Grid (cards), all three
// systems computing CORE Transform + LocalBounds over flat row arrays, exactly
// the shape a host ECS feeds them.
//
// The page (960x640):
//   +------------------------------------------------------+
//   | header (block, 64px)                                 |
//   +----------+-------------------------------------------+
//   | sidebar  | main: 3-column card grid (this is the     |
//   | 220px    |  part the example is about)               |
//   | (flex)   |  columns [1fr, 1.5fr, 1fr], rows 150/150, |
//   |          |  gap 16; 7 cards -> one wide hero, one    |
//   |          |  centered small card, and two cards that  |
//   |          |  overflow into an implicit Auto row       |
//   +----------+-------------------------------------------+
//
// The example paints the computed boxes itself (CPU rasterizer + libpng) so it
// runs anywhere with no Vulkan device; it demonstrates the LAYOUT output, not
// the GPU render path (that is what the render2d.ui.*_render tests prove).
// Output: grid_showcase.png (path overridable via argv[1]).

#include <Render2D/UI/UI.hpp>
#include <Render2D/UI/Native/GridTemplateStore.hpp>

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

constexpr U32 kPageW = 960U;
constexpr U32 kPageH = 640U;

float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

// --- tiny CPU painter (example scaffolding, not library code) ----------------

struct Color {
    U8 r, g, b, a;
};

void putPixel(std::span<U8> image_, U32 x_, U32 y_, Color c_) noexcept
{
    if (x_ >= kPageW || y_ >= kPageH) {
        return;
    }
    U8* const p = image_.data() + (static_cast<Usize>(y_) * kPageW + x_) * 4U;
    p[0] = c_.r;
    p[1] = c_.g;
    p[2] = c_.b;
    p[3] = c_.a;
}

// Filled rounded rect with a solid border ring (hard edges, no AA).
void fillCard(std::span<U8> image_, float x_, float y_, float w_, float h_,
              float radius_, Color fill_, Color border_) noexcept
{
    const auto x0 = static_cast<U32>(x_);
    const auto y0 = static_cast<U32>(y_);
    const auto x1 = static_cast<U32>(x_ + w_);
    const auto y1 = static_cast<U32>(y_ + h_);
    const float r = radius_;
    for (U32 y = y0; y < y1; ++y) {
        for (U32 x = x0; x < x1; ++x) {
            // Distance outside the rounded-corner core rectangle, in
            // rect-relative float coordinates.
            const float fx = static_cast<float>(x) - x_;
            const float fy = static_cast<float>(y) - y_;
            const float cx = fx < r ? r - fx : (fx >= w_ - r ? fx - (w_ - r) : 0.F);
            const float cy = fy < r ? r - fy : (fy >= h_ - r ? fy - (h_ - r) : 0.F);
            const float dist = cx * cx + cy * cy;
            if (dist > r * r) {
                continue; // outside the rounded corner
            }
            const bool ring = dist > (r - 2.F) * (r - 2.F) || x < x0 + 2U || x >= x1 - 2U || y < y0 + 2U || y >= y1 - 2U;
            putPixel(image_, x, y, ring ? border_ : fill_);
        }
    }
}

void fillRect(std::span<U8> image_, float x_, float y_, float w_, float h_, Color c_) noexcept
{
    const auto x0 = static_cast<U32>(x_);
    const auto y0 = static_cast<U32>(y_);
    const auto x1 = static_cast<U32>(x_ + w_);
    const auto y1 = static_cast<U32>(y_ + h_);
    for (U32 y = y0; y < y1; ++y) {
        for (U32 x = x0; x < x1; ++x) {
            putPixel(image_, x, y, c_);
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

// --- layout inputs ------------------------------------------------------------

UI::BoxSize<Provider, Dim> fixedBox(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = UI::kSizePx, .height_mode = UI::kSizePx};
}
UI::BoxSize<Provider, Dim> fillWidth(float h_) noexcept
{
    return {.width = 0.F, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = UI::kSizeAuto, .height_mode = UI::kSizePx};
}

} // namespace

int main(int argc, char** argv)
{
    const char* const out_path = argc > 1 ? argv[1] : "grid_showcase.png";

    // -- Stage 1: block flow (page = header over body) ------------------------
    // Flattened tree, depth-sorted (UI_DESIGN.md §4.4): one ROOT page container
    // (roots do NOT stack -- each root is an independent tree at the viewport
    // origin), with header + body stacked inside it by block flow.
    constexpr U32 kRowPage = 0U;
    constexpr U32 kRowHeader = 1U;
    constexpr U32 kRowBody = 2U;
    const std::array<U32, 3> page_parents{UI::LayoutSystem<Provider, Dim>::kNoRow, kRowPage, kRowPage};
    const std::array<UI::BoxSize<Provider, Dim>, 3> page_boxes{
        fillWidth(kPageH), fillWidth(64.F), fillWidth(kPageH - 64.F)};
    constexpr UI::Padding<Provider, Dim> kNoPadding{.top = 0.F, .right = 0.F, .bottom = 0.F, .left = 0.F};
    constexpr UI::Margin<Provider, Dim> kNoMargin{.top = 0.F, .right = 0.F, .bottom = 0.F, .left = 0.F};
    constexpr UI::LayoutMode<Provider, Dim> kBlockMode{
        .display = UI::kDisplayBlock, .position = UI::kPositionStatic,
        .box_sizing = UI::kBoxSizingContentBox,
        .overflow_x = UI::kOverflowVisible, .overflow_y = UI::kOverflowVisible};
    const std::array<UI::Padding<Provider, Dim>, 3> page_pads{kNoPadding, kNoPadding, kNoPadding};
    const std::array<UI::Margin<Provider, Dim>, 3> page_margins{kNoMargin, kNoMargin, kNoMargin};
    const std::array<UI::LayoutMode<Provider, Dim>, 3> page_modes{kBlockMode, kBlockMode, kBlockMode};
    const std::array<UI::Offset<Provider, Dim>, 3> page_offsets{};
    std::array<CoreTransform, 3> page_xf{};
    std::array<CoreBounds, 3> page_bounds{};
    std::array<float, 6UZ * 3UZ> page_scratch{};
    const auto page_result = UI::LayoutSystem<Provider, Dim>::run(
        std::span<const U32>(page_parents), std::span<const UI::BoxSize<Provider, Dim>>(page_boxes),
        std::span<const UI::Padding<Provider, Dim>>(page_pads),
        std::span<const UI::Margin<Provider, Dim>>(page_margins),
        std::span<const UI::Border<Provider, Dim>>{},
        std::span<const UI::LayoutMode<Provider, Dim>>(page_modes),
        std::span<const UI::Offset<Provider, Dim>>(page_offsets),
        std::span<const float>{},
        std::span<const UI::IntrinsicSize>{},
        std::span<const float>{},
        {.world_x = 0.F, .world_y = 0.F, .width = static_cast<float>(kPageW), .height = static_cast<float>(kPageH)},
        std::span<CoreTransform>(page_xf), std::span<CoreBounds>(page_bounds),
        std::span<float>(page_scratch));
    if (page_result.code != Render2D::SystemStatusCode::Ok) {
        std::printf("block layout failed\n");
        return 1;
    }

    // -- Stage 2: flex (body = sidebar | main) ----------------------------------
    const std::array<UI::BoxSize<Provider, Dim>, 2> body_boxes{fixedBox(220.F, 0.F), fixedBox(0.F, 0.F)};
    const std::array<UI::FlexItem<Provider, Dim>, 2> body_items{
        UI::FlexItem<Provider, Dim>{.grow = 0.F, .shrink = 0.F, .basis = -1.F,
                                    .align_self = UI::kAlignAuto, .order = 0U},
        UI::FlexItem<Provider, Dim>{.grow = 1.F, .shrink = 0.F, .basis = -1.F,
                                    .align_self = UI::kAlignAuto, .order = 0U}};
    const std::array<UI::Padding<Provider, Dim>, 2> body_pads{kNoPadding, kNoPadding};
    const std::array<UI::Margin<Provider, Dim>, 2> body_margins{kNoMargin, kNoMargin};
    std::array<CoreTransform, 2> body_xf{};
    std::array<CoreBounds, 2> body_bounds{};
    std::array<float, 5UZ * 2UZ> body_scratch{};
    const auto flex_result = UI::FlexLayoutSystem<Provider, Dim>::run(
        {.direction = UI::kFlexRow, .justify = UI::kJustifyStart, .align_items = UI::kAlignStretch,
         .wrap = 0U, .gap_main = 0.F, .gap_cross = 0.F, .align_content = UI::kAlignContentStretch},
        {.world_x = page_xf[kRowBody].position_x, .world_y = page_xf[kRowBody].position_y,
         .width = boxW(page_bounds[kRowBody]), .height = boxH(page_bounds[kRowBody])},
        std::span<const UI::BoxSize<Provider, Dim>>(body_boxes),
        std::span<const UI::FlexItem<Provider, Dim>>(body_items),
        std::span<const UI::Padding<Provider, Dim>>(body_pads),
        std::span<const UI::Margin<Provider, Dim>>(body_margins),
        std::span<const UI::Border<Provider, Dim>>{},
        std::span<const UI::LayoutMode<Provider, Dim>>{},
        std::span<const float>{},
        std::span<CoreTransform>(body_xf), std::span<CoreBounds>(body_bounds),
        std::span<float>(body_scratch));
    if (flex_result.code != Render2D::SystemStatusCode::Ok) {
        std::printf("flex layout failed\n");
        return 1;
    }

    // -- Stage 3: CSS Grid (cards inside main) ----------------------------------
    // The template lives in the Native side table (UI_DESIGN.md §8); the system
    // sees only the resolved view.
    UI::GridTemplateStore store;
    std::array<UI::GridTrack, 8> track_arena{};
    std::array<UI::GridTemplateStore::Slot, 2> template_slots{};
    store.initialize(std::span<UI::GridTrack>(track_arena), std::span<UI::GridTemplateStore::Slot>(template_slots));

    const std::array<UI::GridTrack, 3> columns{
        UI::GridTrack{.mode = UI::kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 0.F},
        UI::GridTrack{.mode = UI::kGridTrackFr, .size = 1.5F, .size_min = 0.F, .size_max = 0.F},
        UI::GridTrack{.mode = UI::kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 0.F}};
    const std::array<UI::GridTrack, 2> rows{
        UI::GridTrack{.mode = UI::kGridTrackPx, .size = 150.F, .size_min = 0.F, .size_max = 0.F},
        UI::GridTrack{.mode = UI::kGridTrackPx, .size = 150.F, .size_min = 0.F, .size_max = 0.F}};
    UI::GridTemplateHandle template_handle{};
    if (store.intern(std::span<const UI::GridTrack>(columns), std::span<const UI::GridTrack>(rows),
                     16.F, 16.F, template_handle) != UI::GridTemplateStatus::Ok) {
        std::printf("template intern failed\n");
        return 1;
    }
    UI::GridTemplateView view{};
    if (store.resolve(template_handle, view) != UI::GridTemplateStatus::Ok) {
        std::printf("template resolve failed\n");
        return 1;
    }

    // 7 cards: a wide hero (2 columns), one small centered card, and the flow
    // overflowing the two explicit rows into an implicit Auto row.
    constexpr U32 kCards = 7U;
    const auto hero = UI::GridItem<Provider, Dim>{.column_start = 0U, .column_span = 2U, .row_start = 0U, .row_span = 1U,
                                                  .justify_self = UI::kAlignStretch, .align_self = UI::kAlignStretch};
    const auto top_right = UI::GridItem<Provider, Dim>{.column_start = 2U, .column_span = 1U, .row_start = 0U, .row_span = 1U,
                                                       .justify_self = UI::kAlignStretch, .align_self = UI::kAlignStretch};
    const auto flow_stretch = UI::GridItem<Provider, Dim>{.column_start = UI::kGridAuto, .column_span = 1U,
                                                          .row_start = UI::kGridAuto, .row_span = 1U,
                                                          .justify_self = UI::kAlignStretch, .align_self = UI::kAlignStretch};
    const auto flow_centered = UI::GridItem<Provider, Dim>{.column_start = UI::kGridAuto, .column_span = 1U,
                                                           .row_start = UI::kGridAuto, .row_span = 1U,
                                                           .justify_self = UI::kAlignCenter, .align_self = UI::kAlignCenter};
    const auto flow_wide = UI::GridItem<Provider, Dim>{.column_start = UI::kGridAuto, .column_span = 2U,
                                                       .row_start = UI::kGridAuto, .row_span = 1U,
                                                       .justify_self = UI::kAlignStretch, .align_self = UI::kAlignStretch};
    const std::array<UI::GridItem<Provider, Dim>, kCards> cards{
        hero, top_right, flow_stretch, flow_centered, flow_stretch, flow_stretch, flow_wide};
    // Content sizes drive Auto sizing (implicit row) and non-stretch alignment.
    const std::array<UI::BoxSize<Provider, Dim>, kCards> card_boxes{
        fixedBox(0.F, 0.F), fixedBox(0.F, 0.F), fixedBox(0.F, 120.F), fixedBox(120.F, 90.F),
        fixedBox(0.F, 120.F), fixedBox(0.F, 120.F), fixedBox(0.F, 120.F)};

    const float pad = 24.F;
    const UI::GridLayoutSystem<Provider, Dim>::ContentRect grid_rect{
        .world_x = body_xf[1].position_x + pad, .world_y = body_xf[1].position_y + pad,
        .width = boxW(body_bounds[1]) - 2.F * pad, .height = boxH(body_bounds[1]) - 2.F * pad};

    std::array<U32, kCards> placement{};
    std::array<float, 3> column_sizes{};
    std::array<float, 2U + kCards> row_sizes{};
    std::array<U32, 3U * static_cast<Usize>(2U + kCards)> occupancy{};
    std::array<CoreTransform, kCards> card_xf{};
    std::array<CoreBounds, kCards> card_bounds{};
    const auto grid_result = UI::GridLayoutSystem<Provider, Dim>::run(
        {.template_id = template_handle.id, .template_generation = template_handle.generation,
         .justify_items = UI::kAlignStretch, .align_items = UI::kAlignStretch,
         .auto_flow = UI::kGridAutoFlowRow, .flags = 0U},
        grid_rect, view,
        std::span<const UI::BoxSize<Provider, Dim>>(card_boxes),
        std::span<const UI::GridItem<Provider, Dim>>(cards),
        {}, {}, {}, {},
        std::span<U32>(placement), std::span<float>(column_sizes),
        std::span<float>(row_sizes), std::span<U32>(occupancy),
        std::span<CoreTransform>(card_xf), std::span<CoreBounds>(card_bounds));
    if (grid_result.code != Render2D::SystemStatusCode::Ok) {
        std::printf("grid layout failed (code %d)\n", static_cast<int>(grid_result.code));
        return 1;
    }

    // -- Paint (CPU rasterizer; the layout output is what is on show) -----------
    static std::array<U8, static_cast<Usize>(kPageW) * kPageH * 4U> image{}; // static: 2.4 MB, off the stack
    fillRect(image, 0.F, 0.F, kPageW, kPageH, {.r = 20U, .g = 23U, .b = 28U, .a = 255U}); // page background
    fillRect(image, page_xf[kRowHeader].position_x, page_xf[kRowHeader].position_y,
             boxW(page_bounds[kRowHeader]), boxH(page_bounds[kRowHeader]),
             {.r = 43U, .g = 108U, .b = 176U, .a = 255U}); // header
    fillRect(image, body_xf[0].position_x, body_xf[0].position_y, boxW(body_bounds[0]), boxH(body_bounds[0]),
             {.r = 31U, .g = 36U, .b = 48U, .a = 255U}); // sidebar
    fillRect(image, grid_rect.world_x - pad, grid_rect.world_y - pad, grid_rect.width + 2.F * pad,
             grid_rect.height + 2.F * pad, {.r = 24U, .g = 28U, .b = 36U, .a = 255U}); // main backdrop

    const std::array<Color, kCards> card_colors{
        Color{.r = 128U, .g = 90U, .b = 213U, .a = 255U},  // hero: purple
        Color{.r = 221U, .g = 107U, .b = 32U, .a = 255U},  // orange
        Color{.r = 49U, .g = 151U, .b = 149U, .a = 255U},  // teal
        Color{.r = 213U, .g = 63U, .b = 140U, .a = 255U},  // pink
        Color{.r = 214U, .g = 158U, .b = 46U, .a = 255U},  // yellow
        Color{.r = 49U, .g = 130U, .b = 206U, .a = 255U},  // blue
        Color{.r = 90U, .g = 103U, .b = 216U, .a = 255U}}; // indigo
    const Color border{.r = 230U, .g = 235U, .b = 240U, .a = 255U};
    for (U32 i = 0U; i < kCards; ++i) {
        fillCard(image, card_xf[i].position_x, card_xf[i].position_y, boxW(card_bounds[i]), boxH(card_bounds[i]),
                 14.F, card_colors[i], border);
    }

    if (!writePng(out_path, image)) {
        std::printf("png write failed: %s\n", out_path);
        return 1;
    }

    // -- Console summary (the computed layout, for quick verification) ----------
    std::printf("page  : header (%.0f,%.0f) %.0fx%.0f | body (%.0f,%.0f) %.0fx%.0f\n",
                page_xf[kRowHeader].position_x, page_xf[kRowHeader].position_y,
                boxW(page_bounds[kRowHeader]), boxH(page_bounds[kRowHeader]),
                page_xf[kRowBody].position_x, page_xf[kRowBody].position_y,
                boxW(page_bounds[kRowBody]), boxH(page_bounds[kRowBody]));
    std::printf("flex  : sidebar (%.0f,%.0f) %.0f wide | main (%.0f,%.0f) %.0f wide\n",
                body_xf[0].position_x, body_xf[0].position_y, boxW(body_bounds[0]),
                body_xf[1].position_x, body_xf[1].position_y, boxW(body_bounds[1]));
    std::printf("grid  : columns [%.2f, %.2f, %.2f], rows [%.0f, %.0f] + implicit\n",
                column_sizes[0], column_sizes[1], column_sizes[2], rows[0].size, rows[1].size);
    for (U32 i = 0U; i < kCards; ++i) {
        std::printf("  card%u: cell (%u,%u) -> (%.1f, %.1f) %.1fx%.1f\n", i,
                    placement[i] >> 16U, placement[i] & 0xFFFFU,
                    card_xf[i].position_x, card_xf[i].position_y, boxW(card_bounds[i]), boxH(card_bounds[i]));
    }
    std::printf("wrote %s (%ux%u)\n", out_path, kPageW, kPageH);
    return 0;
}
