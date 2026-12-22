// render2d.ui.grid_layout -- explicit-track CSS Grid over a container's
// children, writing the children's CORE Transform + LocalBounds.
//
// Scenario A (explicit + fr): content rect 400x300 at world (10,20), gap 10,
//   columns [100px, 1fr, 2fr], rows [50px, 1fr].
//   -> columns: 100, 280/3=93.33, 560/3=186.67  (leftover = 400-100-2*10 = 280)
//   -> rows:    50, 240                          (leftover = 300-50-10 = 240)
//   itemA explicit (col 0, row 0), itemB explicit (col 1, row 1).
// Scenario B (auto-flow + implicit row): columns [1fr, 1fr], rows [50px],
//   3 auto items -> (0,0), (1,0), and (0,1) in an implicit Auto row sized to
//   the item's px content height.
// Scenario C (auto column content sizing + span + alignment).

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
using Render2D::UI::BoxSize;
using Render2D::UI::GridContainer;
using Render2D::UI::GridItem;
using Render2D::UI::GridTemplateView;
using Render2D::UI::GridTrack;
using Grid = Render2D::UI::GridLayoutSystem<Provider, Dim>;
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;

constexpr U32 kMaxItems = 4U;
constexpr U32 kMaxColumns = 4U;
constexpr U32 kRowCapacity = 8U; // template rows + items (implicit-row upper bound)

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

BoxSize<Provider, Dim> px(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx};
}

GridItem<Provider, Dim> at(U32 column_, U32 row_, U32 column_span_ = 1U, U32 row_span_ = 1U) noexcept
{
    return {.column_start = column_, .column_span = column_span_, .row_start = row_, .row_span = row_span_,
            .justify_self = Render2D::UI::kAlignStretch, .align_self = Render2D::UI::kAlignStretch};
}

GridItem<Provider, Dim> flow() noexcept
{
    return {.column_start = Render2D::UI::kGridAuto, .column_span = 1U,
            .row_start = Render2D::UI::kGridAuto, .row_span = 1U,
            .justify_self = Render2D::UI::kAlignStretch, .align_self = Render2D::UI::kAlignStretch};
}

GridContainer<Provider, Dim> container() noexcept
{
    return {.template_id = 1U, .template_generation = 1U,
            .justify_items = Render2D::UI::kAlignStretch, .align_items = Render2D::UI::kAlignStretch,
            .auto_flow = Render2D::UI::kGridAutoFlowRow, .flags = 0U};
}

struct Workspace {
    std::array<U32, kMaxItems> placement{};
    std::array<float, kMaxColumns> column_sizes{};
    std::array<float, kRowCapacity> row_sizes{};
    std::array<U32, static_cast<Render2D::Usize>(kMaxColumns) * kRowCapacity> occupancy{};
    std::array<CoreTransform, kMaxItems> transforms{};
    std::array<CoreBounds, kMaxItems> bounds{};

    Render2D::SystemResult run(GridContainer<Provider, Dim> container_,
                               Grid::ContentRect rect_,
                               GridTemplateView template_,
                               std::span<const BoxSize<Provider, Dim>> boxes_,
                               std::span<const GridItem<Provider, Dim>> items_) noexcept
    {
        return Grid::run(container_, rect_, template_, boxes_, items_,
                         {}, {}, {}, {},
                         std::span<U32>(placement), std::span<float>(column_sizes),
                         std::span<float>(row_sizes), std::span<U32>(occupancy),
                         std::span<CoreTransform>(transforms.data(), items_.size()),
                         std::span<CoreBounds>(bounds.data(), items_.size()));
    }
};

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- Scenario A: explicit placement, px + fr tracks, gaps ---------------
    {
        const std::array<GridTrack, 3> columns{
            GridTrack{.mode = Render2D::UI::kGridTrackPx, .size = 100.F, .size_min = 0.F, .size_max = 0.F},
            GridTrack{.mode = Render2D::UI::kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 0.F},
            GridTrack{.mode = Render2D::UI::kGridTrackFr, .size = 2.F, .size_min = 0.F, .size_max = 0.F}};
        const std::array<GridTrack, 2> rows{
            GridTrack{.mode = Render2D::UI::kGridTrackPx, .size = 50.F, .size_min = 0.F, .size_max = 0.F},
            GridTrack{.mode = Render2D::UI::kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 0.F}};
        const GridTemplateView view{.columns = columns.data(), .column_count = 3U,
                                    .rows = rows.data(), .row_count = 2U,
                                    .gap_column = 10.F, .gap_row = 10.F};
        const std::array<BoxSize<Provider, Dim>, 2> boxes{px(0.F, 0.F), px(0.F, 0.F)};
        const std::array<GridItem<Provider, Dim>, 2> items{at(0U, 0U), at(1U, 1U)};

        Workspace ws;
        const auto r = ws.run(container(), {.world_x = 10.F, .world_y = 20.F, .width = 400.F, .height = 300.F},
                              view, std::span<const BoxSize<Provider, Dim>>(boxes),
                              std::span<const GridItem<Provider, Dim>>(items));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 2U);

        // itemA: cell (0,0) = 100x50 at (10,20); stretch fills the cell.
        R2D_TEST_CHECK(ctx, approx(ws.transforms[0].position_x, 10.F));
        R2D_TEST_CHECK(ctx, approx(ws.transforms[0].position_y, 20.F));
        R2D_TEST_CHECK(ctx, approx(boxW(ws.bounds[0]), 100.F));
        R2D_TEST_CHECK(ctx, approx(boxH(ws.bounds[0]), 50.F));

        // itemB: cell (1,1): x = 10 + 100 + 10 = 120, w = 280/3; y = 20+50+10 = 80, h = 240.
        R2D_TEST_CHECK(ctx, approx(ws.transforms[1].position_x, 120.F));
        R2D_TEST_CHECK(ctx, approx(ws.transforms[1].position_y, 80.F));
        R2D_TEST_CHECK(ctx, approx(boxW(ws.bounds[1]), 280.F / 3.F));
        R2D_TEST_CHECK(ctx, approx(boxH(ws.bounds[1]), 240.F));
    }

    // --- Scenario B: row-major auto-flow + implicit row ---------------------
    {
        const std::array<GridTrack, 2> columns{
            GridTrack{.mode = Render2D::UI::kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 0.F},
            GridTrack{.mode = Render2D::UI::kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 0.F}};
        const std::array<GridTrack, 1> rows{GridTrack{.mode = Render2D::UI::kGridTrackPx, .size = 50.F, .size_min = 0.F, .size_max = 0.F}};
        const GridTemplateView view{.columns = columns.data(), .column_count = 2U,
                                    .rows = rows.data(), .row_count = 1U,
                                    .gap_column = 0.F, .gap_row = 0.F};
        const std::array<BoxSize<Provider, Dim>, 3> boxes{px(10.F, 10.F), px(10.F, 30.F), px(10.F, 10.F)};
        const std::array<GridItem<Provider, Dim>, 3> items{flow(), flow(), flow()};

        Workspace ws;
        const auto r = ws.run(container(), {.world_x = 0.F, .world_y = 0.F, .width = 200.F, .height = 400.F},
                              view, std::span<const BoxSize<Provider, Dim>>(boxes),
                              std::span<const GridItem<Provider, Dim>>(items));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);

        // columns: 1fr+1fr over 200 -> 100 each. item0 (0,0), item1 (1,0).
        R2D_TEST_CHECK(ctx, approx(ws.transforms[0].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(boxW(ws.bounds[0]), 100.F));
        R2D_TEST_CHECK(ctx, approx(ws.transforms[1].position_x, 100.F));
        // row 0 is px 50 (the 1fr items stretch to it).
        R2D_TEST_CHECK(ctx, approx(boxH(ws.bounds[0]), 50.F));

        // item2 wraps to implicit row 1: y = 50, sized Auto = its own content = 10.
        R2D_TEST_CHECK(ctx, approx(ws.transforms[2].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(ws.transforms[2].position_y, 50.F));
        R2D_TEST_CHECK(ctx, approx(boxH(ws.bounds[2]), 10.F));
    }

    // --- Scenario C: auto column content sizing + span + alignment ----------
    {
        const std::array<GridTrack, 3> columns{
            GridTrack{.mode = Render2D::UI::kGridTrackAuto, .size = 0.F, .size_min = 0.F, .size_max = 0.F},
            GridTrack{.mode = Render2D::UI::kGridTrackAuto, .size = 0.F, .size_min = 0.F, .size_max = 0.F},
            GridTrack{.mode = Render2D::UI::kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 0.F}};
        const std::array<GridTrack, 1> rows{GridTrack{.mode = Render2D::UI::kGridTrackPx, .size = 40.F, .size_min = 0.F, .size_max = 0.F}};
        const GridTemplateView view{.columns = columns.data(), .column_count = 3U,
                                    .rows = rows.data(), .row_count = 1U,
                                    .gap_column = 10.F, .gap_row = 0.F};
        // item0: auto column 0, content width 80 -> track 0 = 80.
        // item1: spans columns 1-2 (multi-span: no auto contribution).
        // item2: column 2, px 30x20 with center/end alignment inside its cell.
        GridItem<Provider, Dim> aligned = at(2U, 0U);
        aligned.justify_self = Render2D::UI::kAlignCenter;
        aligned.align_self = Render2D::UI::kAlignEnd;
        const std::array<BoxSize<Provider, Dim>, 3> boxes{px(80.F, 10.F), px(10.F, 10.F), px(30.F, 20.F)};
        const std::array<GridItem<Provider, Dim>, 3> items{at(0U, 0U), at(1U, 0U, 2U), aligned};

        Workspace ws;
        const auto r = ws.run(container(), {.world_x = 0.F, .world_y = 0.F, .width = 400.F, .height = 40.F},
                              view, std::span<const BoxSize<Provider, Dim>>(boxes),
                              std::span<const GridItem<Provider, Dim>>(items));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);

        // auto column 0 sized to content 80; auto column 1 has no single-span
        // content -> 0; fr column 2 = 400 - 80 - 0 - 2*10 = 300.
        R2D_TEST_CHECK(ctx, approx(boxW(ws.bounds[0]), 80.F));
        // item1 spans columns 1..2: x = 80+10 = 90, w = 0 + 10 + 300 = 310.
        R2D_TEST_CHECK(ctx, approx(ws.transforms[1].position_x, 90.F));
        R2D_TEST_CHECK(ctx, approx(boxW(ws.bounds[1]), 310.F));
        // item2: cell x = 90+... column 2 starts at 80+10+0+10 = 100, w = 300;
        // center x = 100 + (300-30)/2 = 235; end y = (40-20) = 20; size 30x20.
        R2D_TEST_CHECK(ctx, approx(ws.transforms[2].position_x, 235.F));
        R2D_TEST_CHECK(ctx, approx(ws.transforms[2].position_y, 20.F));
        R2D_TEST_CHECK(ctx, approx(boxW(ws.bounds[2]), 30.F));
        R2D_TEST_CHECK(ctx, approx(boxH(ws.bounds[2]), 20.F));
    }

    // --- Scenario D: minmax() clamps on px / fr / auto tracks ----------------
    {
        const std::array<GridTrack, 3> columns{
            GridTrack{.mode = Render2D::UI::kGridTrackPx, .size = 100.F, .size_min = 150.F, .size_max = 0.F}, // 100 -> 150
            GridTrack{.mode = Render2D::UI::kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 60.F},   // fr -> clamp 60
            GridTrack{.mode = Render2D::UI::kGridTrackAuto, .size = 0.F, .size_min = 0.F, .size_max = 50.F}}; // content 80 -> 50
        const std::array<GridTrack, 1> rows{
            GridTrack{.mode = Render2D::UI::kGridTrackAuto, .size = 0.F, .size_min = 40.F, .size_max = 0.F}}; // content 20 -> 40
        const GridTemplateView view{.columns = columns.data(), .column_count = 3U,
                                    .rows = rows.data(), .row_count = 1U,
                                    .gap_column = 0.F, .gap_row = 0.F};
        const std::array<BoxSize<Provider, Dim>, 3> boxes{px(0.F, 20.F), px(0.F, 20.F), px(80.F, 20.F)};
        const std::array<GridItem<Provider, Dim>, 3> items{at(0U, 0U), at(1U, 0U), at(2U, 0U)};

        Workspace ws;
        const auto r = ws.run(container(), {.world_x = 0.F, .world_y = 0.F, .width = 400.F, .height = 100.F},
                              view, std::span<const BoxSize<Provider, Dim>>(boxes),
                              std::span<const GridItem<Provider, Dim>>(items));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);

        // fr resolved against the UNCLAMPED fixed sum (100), then clamped:
        // leftover = 400 - 100 - 80(auto, unclamped) = 220 -> clamp 60. The
        // shortfall is NOT redistributed (documented first cut).
        R2D_TEST_CHECK(ctx, approx(boxW(ws.bounds[0]), 150.F)); // px raised to min
        R2D_TEST_CHECK(ctx, approx(boxW(ws.bounds[1]), 60.F));  // fr capped by max
        R2D_TEST_CHECK(ctx, approx(boxW(ws.bounds[2]), 50.F));  // auto 80 capped by max
        R2D_TEST_CHECK(ctx, approx(ws.transforms[1].position_x, 150.F));
        R2D_TEST_CHECK(ctx, approx(ws.transforms[2].position_x, 210.F));
        // auto row content 20 raised to min 40 (stretch fills the row).
        R2D_TEST_CHECK(ctx, approx(boxH(ws.bounds[0]), 40.F));
    }

    // --- error paths ---------------------------------------------------------
    {
        const std::array<GridTrack, 1> columns{GridTrack{.mode = Render2D::UI::kGridTrackPx, .size = 10.F, .size_min = 0.F, .size_max = 0.F}};
        const std::array<GridTrack, 1> rows{GridTrack{.mode = Render2D::UI::kGridTrackPx, .size = 10.F, .size_min = 0.F, .size_max = 0.F}};
        const GridTemplateView view{.columns = columns.data(), .column_count = 1U,
                                    .rows = rows.data(), .row_count = 1U,
                                    .gap_column = 0.F, .gap_row = 0.F};
        const std::array<BoxSize<Provider, Dim>, 1> boxes{px(10.F, 10.F)};

        // explicit placement outside the template -> InvalidInput.
        {
            const std::array<GridItem<Provider, Dim>, 1> items{at(1U, 0U)};
            Workspace ws;
            const auto r = ws.run(container(), {.world_x = 0.F, .world_y = 0.F, .width = 10.F, .height = 10.F},
                                  view, std::span<const BoxSize<Provider, Dim>>(boxes),
                                  std::span<const GridItem<Provider, Dim>>(items));
            R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::InvalidInput);
        }
        // mismatched input span lengths -> InvalidInput.
        {
            const std::array<GridItem<Provider, Dim>, 2> items{flow(), flow()};
            Workspace ws;
            const auto r = ws.run(container(), {.world_x = 0.F, .world_y = 0.F, .width = 10.F, .height = 10.F},
                                  view, std::span<const BoxSize<Provider, Dim>>(boxes),
                                  std::span<const GridItem<Provider, Dim>>(items));
            R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::InvalidInput);
        }
        // occupancy scratch too small -> InsufficientCapacity.
        {
            const std::array<GridItem<Provider, Dim>, 1> items{flow()};
            std::array<U32, 1> placement{};
            std::array<float, 1> column_sizes{};
            std::array<float, 1> row_sizes{};
            std::array<U32, 1> occupancy{}; // needs 1 column * (1 row + 1 item) = 2
            std::array<CoreTransform, 1> transforms{};
            std::array<CoreBounds, 1> bounds{};
            const auto r = Grid::run(container(), {.world_x = 0.F, .world_y = 0.F, .width = 10.F, .height = 10.F},
                                     view, std::span<const BoxSize<Provider, Dim>>(boxes),
                                     std::span<const GridItem<Provider, Dim>>(items),
                                     {}, {}, {}, {},
                                     std::span<U32>(placement), std::span<float>(column_sizes),
                                     std::span<float>(row_sizes), std::span<U32>(occupancy),
                                     std::span<CoreTransform>(transforms), std::span<CoreBounds>(bounds));
            R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::InsufficientCapacity);
        }
    }

    return ctx.result();
}
