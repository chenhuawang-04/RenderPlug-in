// render2d.ui.grid_spec -- decision #34 grid completion: auto-flow column +
// implicit columns, dense back-packing (row & column), partially-explicit
// placement, multi-span Auto track deficit distribution (ascending span),
// per-item box model (padding/border/margin/box-sizing), and the subgrid
// resolved-track seam.
//
// S1: auto-flow: column + implicit Auto columns + ResolvedTracks output.
// S2: dense back-packing in row flow (sparse vs dense comparison).
// S3: dense back-packing in column flow.
// S4: partially-explicit placement (column-locked and row-locked).
// S5: multi-span Auto track deficit distribution (ascending span, Px+Auto, rows).
// S6: per-item box model (content-box vs border-box, border:none, stretch/align margins).
// S7: subgrid seam (ResolvedTracks + sliceSubgridTracks feeding nested Grid).
// S8: error guards (empty fixed axis, optional span mismatch, scratch capacity).

#include <Render2D/UI/UI.hpp>

#include <Render2D/Component/Bounds.hpp>
#include <Render2D/Component/Transform.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using Render2D::Usize;
using Grid = Render2D::UI::GridLayoutSystem<Provider, Dim>;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;
using Render2D::UI::Border;
using Render2D::UI::BoxSize;
using Render2D::UI::GridContainer;
using Render2D::UI::GridItem;
using Render2D::UI::GridTemplateView;
using Render2D::UI::GridTrack;
using Render2D::UI::LayoutMode;
using Render2D::UI::Margin;
using Render2D::UI::Padding;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

GridTrack pxTrack(float size_) noexcept
{
    return {.mode = Render2D::UI::kGridTrackPx, .size = size_, .size_min = 0.F, .size_max = 0.F};
}
GridTrack frTrack(float weight_) noexcept
{
    return {.mode = Render2D::UI::kGridTrackFr, .size = weight_, .size_min = 0.F, .size_max = 0.F};
}
GridTrack autoTrack() noexcept
{
    return {.mode = Render2D::UI::kGridTrackAuto, .size = 0.F, .size_min = 0.F, .size_max = 0.F};
}

BoxSize<Provider, Dim> pxBox(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx};
}

GridItem<Provider, Dim> flowItem(U32 col_span_ = 1U, U32 row_span_ = 1U,
                                 U32 justify_ = Render2D::UI::kAlignStretch,
                                 U32 align_ = Render2D::UI::kAlignStretch) noexcept
{
    return {.column_start = Render2D::UI::kGridAuto, .column_span = col_span_,
            .row_start = Render2D::UI::kGridAuto, .row_span = row_span_,
            .justify_self = justify_, .align_self = align_};
}

GridItem<Provider, Dim> atItem(U32 col_, U32 row_, U32 col_span_ = 1U, U32 row_span_ = 1U,
                               U32 justify_ = Render2D::UI::kAlignStretch,
                               U32 align_ = Render2D::UI::kAlignStretch) noexcept
{
    return {.column_start = col_, .column_span = col_span_,
            .row_start = row_, .row_span = row_span_,
            .justify_self = justify_, .align_self = align_};
}

GridContainer<Provider, Dim> makeContainer(U32 auto_flow_, U32 flags_) noexcept
{
    return {.template_id = 1U, .template_generation = 1U,
            .justify_items = Render2D::UI::kAlignStretch, .align_items = Render2D::UI::kAlignStretch,
            .auto_flow = auto_flow_, .flags = flags_};
}

LayoutMode<Provider, Dim> makeBoxMode(U32 box_sizing_) noexcept
{
    return {.display = Render2D::UI::kDisplayBlock, .position = Render2D::UI::kPositionStatic,
            .box_sizing = box_sizing_, .overflow_x = Render2D::UI::kOverflowVisible,
            .overflow_y = Render2D::UI::kOverflowVisible};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1: auto-flow: column + implicit Auto columns + ResolvedTracks ------
    {
        const std::array<GridTrack, 1> cols{pxTrack(100.F)};
        const std::array<GridTrack, 2> rows{pxTrack(40.F), pxTrack(60.F)};
        const GridTemplateView view{.columns = cols.data(), .column_count = 1U,
                                    .rows = rows.data(), .row_count = 2U,
                                    .gap_column = 10.F, .gap_row = 5.F};
        // 4 auto items fill col 0 (rows 0, 1) then implicit col 1 (rows 0, 1).
        // Implicit col 1 is Auto: sized to max(width(item2)=50, width(item3)=80) = 80.
        const std::array<BoxSize<Provider, Dim>, 4> boxes{
            pxBox(20.F, 10.F), pxBox(20.F, 10.F), pxBox(50.F, 10.F), pxBox(80.F, 10.F)};
        const std::array<GridItem<Provider, Dim>, 4> items{flowItem(), flowItem(), flowItem(), flowItem()};

        std::array<U32, 4> placement{};
        std::array<float, 5> col_sizes{}; // col_cap = 1 + 4 = 5
        std::array<float, 2> row_sizes{}; // row_cap = 2
        std::array<U32, 10> occupancy{};
        std::array<CoreTransform, 4> xf{};
        std::array<CoreBounds, 4> bounds{};
        Grid::ResolvedTracks resolved{};

        const auto r = Grid::run(
            makeContainer(Render2D::UI::kGridAutoFlowColumn, 0U),
            {.world_x = 0.F, .world_y = 0.F, .width = 400.F, .height = 200.F},
            view, boxes, items, {}, {}, {}, {},
            placement, col_sizes, row_sizes, occupancy, xf, bounds, &resolved);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, resolved.column_count, 2U);
        R2D_TEST_CHECK_EQ(ctx, resolved.row_count, 2U);
        // item0 -> (0,0), item1 -> (0,1) at y=45
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 45.F));
        // item2 -> (1,0) at x=110, w=80; item3 -> (1,1) at (110, 45), w=80, h=60
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 110.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 0.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 80.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_x, 110.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 45.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[3]), 80.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[3]), 60.F));
    }

    // --- S2: dense back-packing in row flow (sparse vs dense) ----------------
    {
        const std::array<GridTrack, 3> cols{pxTrack(50.F), pxTrack(50.F), pxTrack(50.F)};
        const std::array<GridTrack, 2> rows{pxTrack(30.F), pxTrack(30.F)};
        const GridTemplateView view{.columns = cols.data(), .column_count = 3U,
                                    .rows = rows.data(), .row_count = 2U,
                                    .gap_column = 0.F, .gap_row = 0.F};
        // item0: span 2 -> (0..1, 0). item1: span 2 -> wraps to (0..1, 1), leaving (2,0) empty.
        // item2: span 1 -> sparse places at (2, 1); dense back-packs into (2, 0).
        const std::array<BoxSize<Provider, Dim>, 3> boxes{pxBox(0.F, 0.F), pxBox(0.F, 0.F), pxBox(0.F, 0.F)};
        const std::array<GridItem<Provider, Dim>, 3> items{flowItem(2U, 1U), flowItem(2U, 1U), flowItem(1U, 1U)};

        std::array<U32, 3> placement{};
        std::array<float, 3> col_sizes{};
        std::array<float, 5> row_sizes{};
        std::array<U32, 15> occupancy{};
        std::array<CoreTransform, 3> xf{};
        std::array<CoreBounds, 3> bounds{};

        const auto r_sparse = Grid::run(
            makeContainer(Render2D::UI::kGridAutoFlowRow, 0U),
            {.world_x = 0.F, .world_y = 0.F, .width = 150.F, .height = 60.F},
            view, boxes, items, {}, {}, {}, {},
            placement, col_sizes, row_sizes, occupancy, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r_sparse.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 100.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 30.F)); // row 1

        const auto r_dense = Grid::run(
            makeContainer(Render2D::UI::kGridAutoFlowRow, Render2D::UI::kGridAutoFlowDense),
            {.world_x = 0.F, .world_y = 0.F, .width = 150.F, .height = 60.F},
            view, boxes, items, {}, {}, {}, {},
            placement, col_sizes, row_sizes, occupancy, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r_dense.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 100.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 0.F)); // back-packed into row 0 hole
    }

    // --- S3: dense back-packing in column flow -------------------------------
    {
        const std::array<GridTrack, 2> cols{pxTrack(40.F), pxTrack(40.F)};
        const std::array<GridTrack, 3> rows{pxTrack(25.F), pxTrack(25.F), pxTrack(25.F)};
        const GridTemplateView view{.columns = cols.data(), .column_count = 2U,
                                    .rows = rows.data(), .row_count = 3U,
                                    .gap_column = 0.F, .gap_row = 0.F};
        // item0: row_span 2 -> (0, 0..1). item1: row_span 2 -> wraps to (1, 0..1), leaving (0, 2).
        // item2: 1x1 -> dense back-packs into (0, 2) at x=0, y=50.
        const std::array<BoxSize<Provider, Dim>, 3> boxes{pxBox(0.F, 0.F), pxBox(0.F, 0.F), pxBox(0.F, 0.F)};
        const std::array<GridItem<Provider, Dim>, 3> items{flowItem(1U, 2U), flowItem(1U, 2U), flowItem(1U, 1U)};

        std::array<U32, 3> placement{};
        std::array<float, 5> col_sizes{};
        std::array<float, 3> row_sizes{};
        std::array<U32, 15> occupancy{};
        std::array<CoreTransform, 3> xf{};
        std::array<CoreBounds, 3> bounds{};

        const auto r = Grid::run(
            makeContainer(Render2D::UI::kGridAutoFlowColumn, Render2D::UI::kGridAutoFlowDense),
            {.world_x = 0.F, .world_y = 0.F, .width = 80.F, .height = 75.F},
            view, boxes, items, {}, {}, {}, {},
            placement, col_sizes, row_sizes, occupancy, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 50.F));
    }

    // --- S4: partially-explicit placement (column-locked and row-locked) -----
    {
        const std::array<GridTrack, 3> cols{pxTrack(30.F), pxTrack(30.F), pxTrack(30.F)};
        const std::array<GridTrack, 2> rows{pxTrack(20.F), pxTrack(20.F)};
        const GridTemplateView view{.columns = cols.data(), .column_count = 3U,
                                    .rows = rows.data(), .row_count = 2U,
                                    .gap_column = 0.F, .gap_row = 0.F};
        // item0: explicit at (1, 0)
        // item1: col 1, row auto -> skips (1, 0), lands at (1, 1)
        // item2: row 0, col auto -> lands at (0, 0)
        // item3: row 0, col auto -> skips (0,0) and (1,0), lands at (2, 0)
        const std::array<BoxSize<Provider, Dim>, 4> boxes{
            pxBox(0.F, 0.F), pxBox(0.F, 0.F), pxBox(0.F, 0.F), pxBox(0.F, 0.F)};
        const std::array<GridItem<Provider, Dim>, 4> items{
            atItem(1U, 0U),
            atItem(1U, Render2D::UI::kGridAuto),
            atItem(Render2D::UI::kGridAuto, 0U),
            atItem(Render2D::UI::kGridAuto, 0U)};

        std::array<U32, 4> placement{};
        std::array<float, 3> col_sizes{};
        std::array<float, 6> row_sizes{};
        std::array<U32, 18> occupancy{};
        std::array<CoreTransform, 4> xf{};
        std::array<CoreBounds, 4> bounds{};

        const auto r = Grid::run(
            makeContainer(Render2D::UI::kGridAutoFlowRow, 0U),
            {.world_x = 0.F, .world_y = 0.F, .width = 90.F, .height = 40.F},
            view, boxes, items, {}, {}, {}, {},
            placement, col_sizes, row_sizes, occupancy, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 30.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 20.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_x, 60.F));
        R2D_TEST_CHECK(ctx, approx(xf[3].position_y, 0.F));
    }

    // --- S5: multi-span Auto track deficit distribution (ascending span) -----
    {
        const std::array<GridTrack, 3> cols{autoTrack(), autoTrack(), autoTrack()};
        const std::array<GridTrack, 2> rows{autoTrack(), autoTrack()};
        const GridTemplateView view{.columns = cols.data(), .column_count = 3U,
                                    .rows = rows.data(), .row_count = 2U,
                                    .gap_column = 10.F, .gap_row = 10.F};
        // Listed out of span order (span 3 before span 2) to prove ascending-span sorting:
        // item0 (span 1, col 0): w=40 -> cols [40, 0, 0]
        // item1 (span 3, cols 0..2): w=230 (processed AFTER span 2!)
        // item2 (span 2, cols 0..1): w=130 -> current=40+0+10=50, deficit=80 -> +40 each -> [80, 40, 0]
        // then item1 (span 3): current=80+40+0+20=140, deficit=90 -> +30 each -> [110, 70, 30]
        // Rows: item0 (row 0, span 1): h=20 -> rows [20, 0].
        //       item1 (rows 0..1, span 2): h=90 -> current=20+0+10=30, deficit=60 -> +30 each -> [50, 30].
        const std::array<BoxSize<Provider, Dim>, 3> boxes{
            pxBox(40.F, 20.F), pxBox(230.F, 90.F), pxBox(130.F, 10.F)};
        const std::array<GridItem<Provider, Dim>, 3> items{
            atItem(0U, 0U, 1U, 1U),
            atItem(0U, 0U, 3U, 2U),
            atItem(0U, 0U, 2U, 1U)};

        std::array<U32, 3> placement{};
        std::array<float, 3> col_sizes{};
        std::array<float, 5> row_sizes{};
        std::array<U32, 15> occupancy{};
        std::array<CoreTransform, 3> xf{};
        std::array<CoreBounds, 3> bounds{};

        const auto r = Grid::run(
            makeContainer(Render2D::UI::kGridAutoFlowRow, 0U),
            {.world_x = 0.F, .world_y = 0.F, .width = 500.F, .height = 200.F},
            view, boxes, items, {}, {}, {}, {},
            placement, col_sizes, row_sizes, occupancy, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(col_sizes[0], 110.F));
        R2D_TEST_CHECK(ctx, approx(col_sizes[1], 70.F));
        R2D_TEST_CHECK(ctx, approx(col_sizes[2], 30.F));
        R2D_TEST_CHECK(ctx, approx(row_sizes[0], 50.F));
        R2D_TEST_CHECK(ctx, approx(row_sizes[1], 30.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 230.F)); // 110 + 10 + 70 + 10 + 30
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[1]), 90.F));  // 50 + 10 + 30
    }

    // --- S6: per-item box model (padding, border, margin, box-sizing) --------
    {
        const std::array<GridTrack, 3> cols{autoTrack(), autoTrack(), pxTrack(100.F)};
        const std::array<GridTrack, 1> rows{pxTrack(80.F)};
        const GridTemplateView view{.columns = cols.data(), .column_count = 3U,
                                    .rows = rows.data(), .row_count = 1U,
                                    .gap_column = 0.F, .gap_row = 0.F};
        // item0 (col 0, Auto, start): content-box px 50 + pad 5/5 + solid border 2/2 -> bb=64, margin 4/6 -> outer=74.
        // item1 (col 1, Auto, center): border-box px 50 + pad 5/5 + none border 4/4 -> bb=50, margin 5/5 -> outer=60.
        // item2 (col 2, 100px, stretch): margin 10/15, max_w=0 -> stretched width = 100 - 25 = 75 at x = 74+60+10 = 144.
        const std::array<BoxSize<Provider, Dim>, 3> boxes{
            pxBox(50.F, 20.F), pxBox(50.F, 20.F), pxBox(0.F, 0.F)};
        const std::array<GridItem<Provider, Dim>, 3> items{
            atItem(0U, 0U, 1U, 1U, Render2D::UI::kAlignStart, Render2D::UI::kAlignStart),
            atItem(1U, 0U, 1U, 1U, Render2D::UI::kAlignCenter, Render2D::UI::kAlignEnd),
            atItem(2U, 0U, 1U, 1U, Render2D::UI::kAlignStretch, Render2D::UI::kAlignStretch)};
        const std::array<Padding<Provider, Dim>, 3> pads{
            Padding<Provider, Dim>{.top = 0.F, .right = 5.F, .bottom = 0.F, .left = 5.F},
            Padding<Provider, Dim>{.top = 0.F, .right = 5.F, .bottom = 0.F, .left = 5.F},
            Padding<Provider, Dim>{.top = 0.F, .right = 0.F, .bottom = 0.F, .left = 0.F}};
        const std::array<Margin<Provider, Dim>, 3> margins{
            Margin<Provider, Dim>{.top = 3.F, .right = 6.F, .bottom = 0.F, .left = 4.F},
            Margin<Provider, Dim>{.top = 0.F, .right = 5.F, .bottom = 8.F, .left = 5.F},
            Margin<Provider, Dim>{.top = 5.F, .right = 15.F, .bottom = 5.F, .left = 10.F}};
        const std::array<Border<Provider, Dim>, 3> borders{
            Border<Provider, Dim>{.width_top = 0.F, .width_right = 2.F, .width_bottom = 0.F, .width_left = 2.F,
                                  .color_rgba8 = 0xFFFFFFFFU, .style = Render2D::UI::kBorderStyleSolid, .dash_len = 0.F},
            Border<Provider, Dim>{.width_top = 0.F, .width_right = 4.F, .width_bottom = 0.F, .width_left = 4.F,
                                  .color_rgba8 = 0xFFFFFFFFU, .style = Render2D::UI::kBorderStyleNone, .dash_len = 0.F},
            Border<Provider, Dim>{.width_top = 0.F, .width_right = 0.F, .width_bottom = 0.F, .width_left = 0.F,
                                  .color_rgba8 = 0U, .style = Render2D::UI::kBorderStyleNone, .dash_len = 0.F}};
        const std::array<LayoutMode<Provider, Dim>, 3> modes{
            makeBoxMode(Render2D::UI::kBoxSizingContentBox),
            makeBoxMode(Render2D::UI::kBoxSizingBorderBox),
            makeBoxMode(Render2D::UI::kBoxSizingContentBox)};

        std::array<U32, 3> placement{};
        std::array<float, 3> col_sizes{};
        std::array<float, 4> row_sizes{};
        std::array<U32, 12> occupancy{};
        std::array<CoreTransform, 3> xf{};
        std::array<CoreBounds, 3> bounds{};

        const auto r = Grid::run(
            makeContainer(Render2D::UI::kGridAutoFlowRow, 0U),
            {.world_x = 0.F, .world_y = 0.F, .width = 300.F, .height = 80.F},
            view, boxes, items, pads, margins, borders, modes,
            placement, col_sizes, row_sizes, occupancy, xf, bounds);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(col_sizes[0], 74.F));
        R2D_TEST_CHECK(ctx, approx(col_sizes[1], 60.F));
        // item0: start -> x = 0 + mar_l(4) = 4, y = 0 + mar_t(3) = 3, w = 64, h = 20
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 4.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 3.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 64.F));
        // item1: col 1 starts at 74, w=60; center x = 74 + 5 + (60-60)/2 = 79; end y = 80 - 8 - 20 = 52
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 79.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_y, 52.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[1]), 50.F));
        // item2: col 2 starts at 134, w=100; stretch -> x = 134+10 = 144, w = 75, y = 5, h = 70
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 144.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 5.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 75.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[2]), 70.F));
    }

    // --- S7: subgrid seam (ResolvedTracks + sliceSubgridTracks) --------------
    {
        const std::array<GridTrack, 3> p_cols{pxTrack(100.F), frTrack(1.F), frTrack(2.F)};
        const std::array<GridTrack, 1> p_rows{pxTrack(100.F)};
        const GridTemplateView p_view{.columns = p_cols.data(), .column_count = 3U,
                                      .rows = p_rows.data(), .row_count = 1U,
                                      .gap_column = 10.F, .gap_row = 0.F};
        // Parent child spans columns 1..2 (width = 280/3 + 10 + 560/3 = 290, at x = 110).
        const std::array<BoxSize<Provider, Dim>, 1> p_boxes{pxBox(0.F, 0.F)};
        const std::array<GridItem<Provider, Dim>, 1> p_items{atItem(1U, 0U, 2U, 1U)};

        std::array<U32, 1> p_place{};
        std::array<float, 3> p_col_sizes{};
        std::array<float, 2> p_row_sizes{};
        std::array<U32, 6> p_occ{};
        std::array<CoreTransform, 1> p_xf{};
        std::array<CoreBounds, 1> p_bounds{};
        Grid::ResolvedTracks p_resolved{};

        const auto pr = Grid::run(
            makeContainer(Render2D::UI::kGridAutoFlowRow, 0U),
            {.world_x = 0.F, .world_y = 0.F, .width = 400.F, .height = 100.F},
            p_view, p_boxes, p_items, {}, {}, {}, {},
            p_place, p_col_sizes, p_row_sizes, p_occ, p_xf, p_bounds, &p_resolved);
        R2D_TEST_CHECK_EQ(ctx, pr.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, p_resolved.column_count, 3U);

        // Slice parent's resolved columns [1..3) into a child subgrid template.
        std::array<GridTrack, 2> sub_cols{};
        const auto sr = Grid::sliceSubgridTracks(
            std::span<const float>(p_col_sizes.data(), p_resolved.column_count), 1U, 2U, sub_cols);
        R2D_TEST_CHECK_EQ(ctx, sr.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, sr.write_count, 2U);

        const std::array<GridTrack, 1> sub_rows{pxTrack(50.F)};
        const GridTemplateView sub_view{.columns = sub_cols.data(), .column_count = 2U,
                                        .rows = sub_rows.data(), .row_count = 1U,
                                        .gap_column = p_view.gap_column, .gap_row = 0.F};
        const std::array<BoxSize<Provider, Dim>, 2> sub_boxes{pxBox(0.F, 0.F), pxBox(0.F, 0.F)};
        const std::array<GridItem<Provider, Dim>, 2> sub_items{flowItem(), flowItem()};
        std::array<U32, 2> s_place{};
        std::array<float, 2> s_col_sizes{};
        std::array<float, 3> s_row_sizes{};
        std::array<U32, 6> s_occ{};
        std::array<CoreTransform, 2> s_xf{};
        std::array<CoreBounds, 2> s_bounds{};

        const auto cr = Grid::run(
            makeContainer(Render2D::UI::kGridAutoFlowRow, 0U),
            {.world_x = p_xf[0].position_x, .world_y = p_xf[0].position_y,
             .width = boxW(p_bounds[0]), .height = boxH(p_bounds[0])},
            sub_view, sub_boxes, sub_items, {}, {}, {}, {},
            s_place, s_col_sizes, s_row_sizes, s_occ, s_xf, s_bounds);
        R2D_TEST_CHECK_EQ(ctx, cr.code, Render2D::SystemStatusCode::Ok);
        // Subgrid col 0 aligns to parent col 1 (x = 110, w = 280/3);
        // subgrid col 1 aligns to parent col 2 (x = 110 + 280/3 + 10, w = 560/3).
        R2D_TEST_CHECK(ctx, approx(s_xf[0].position_x, 110.F));
        R2D_TEST_CHECK(ctx, approx(boxW(s_bounds[0]), 280.F / 3.F));
        R2D_TEST_CHECK(ctx, approx(s_xf[1].position_x, 120.F + 280.F / 3.F));
        R2D_TEST_CHECK(ctx, approx(boxW(s_bounds[1]), 560.F / 3.F));

        // sliceSubgridTracks guards
        std::array<GridTrack, 1> tiny_out{};
        R2D_TEST_CHECK_EQ(ctx, Grid::sliceSubgridTracks(p_col_sizes, 1U, 0U, sub_cols).code,
                          Render2D::SystemStatusCode::InvalidInput);
        R2D_TEST_CHECK_EQ(ctx, Grid::sliceSubgridTracks(p_col_sizes, 2U, 2U, sub_cols).code,
                          Render2D::SystemStatusCode::InvalidInput);
        R2D_TEST_CHECK_EQ(ctx, Grid::sliceSubgridTracks(p_col_sizes, 1U, 2U, tiny_out).code,
                          Render2D::SystemStatusCode::InsufficientCapacity);
    }

    // --- S8: error guards ----------------------------------------------------
    {
        const std::array<GridTrack, 1> cols{pxTrack(50.F)};
        const std::array<GridTrack, 1> rows{pxTrack(50.F)};
        const std::array<BoxSize<Provider, Dim>, 1> boxes{pxBox(10.F, 10.F)};
        const std::array<GridItem<Provider, Dim>, 1> items{flowItem()};
        std::array<U32, 1> place{};
        std::array<float, 2> col_sizes{};
        std::array<float, 2> row_sizes{};
        std::array<U32, 4> occ{};
        std::array<CoreTransform, 1> xf{};
        std::array<CoreBounds, 1> bounds{};

        // column flow with 0 explicit rows -> InvalidInput
        const GridTemplateView zero_rows{.columns = cols.data(), .column_count = 1U,
                                         .rows = nullptr, .row_count = 0U,
                                         .gap_column = 0.F, .gap_row = 0.F};
        R2D_TEST_CHECK_EQ(ctx,
                          Grid::run(makeContainer(Render2D::UI::kGridAutoFlowColumn, 0U),
                                    {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 100.F},
                                    zero_rows, boxes, items, {}, {}, {}, {},
                                    place, col_sizes, row_sizes, occ, xf, bounds).code,
                          Render2D::SystemStatusCode::InvalidInput);

        // optional padding span wrong length -> InvalidInput
        const GridTemplateView view{.columns = cols.data(), .column_count = 1U,
                                    .rows = rows.data(), .row_count = 1U,
                                    .gap_column = 0.F, .gap_row = 0.F};
        const std::array<Padding<Provider, Dim>, 2> bad_pads{};
        R2D_TEST_CHECK_EQ(ctx,
                          Grid::run(makeContainer(Render2D::UI::kGridAutoFlowRow, 0U),
                                    {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 100.F},
                                    view, boxes, items, bad_pads, {}, {}, {},
                                    place, col_sizes, row_sizes, occ, xf, bounds).code,
                          Render2D::SystemStatusCode::InvalidInput);

        // column flow scratch_column_sizes too small (needs 1 + 1 = 2) -> InsufficientCapacity
        std::array<float, 1> small_cols{};
        R2D_TEST_CHECK_EQ(ctx,
                          Grid::run(makeContainer(Render2D::UI::kGridAutoFlowColumn, 0U),
                                    {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 100.F},
                                    view, boxes, items, {}, {}, {}, {},
                                    place, small_cols, row_sizes, occ, xf, bounds).code,
                          Render2D::SystemStatusCode::InsufficientCapacity);
    }

    return ctx.result();
}
