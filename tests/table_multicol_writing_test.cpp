// render2d.ui.table_multicol_writing -- decision #38: CSS Table layout (auto &
// fixed column width algorithms, colspan/rowspan, border-spacing/collapse),
// Multi-Column layout (column count/width resolution, balanced vs fixed-height
// columns, column-span:all), and Writing-Mode logical->physical mapping
// (horizontal-tb LTR/RTL, vertical-rl, vertical-lr).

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
using CoreTransform = Render2D::Transform<Provider, Dim>;
using CoreBounds = Render2D::LocalBounds<Provider, Dim>;
using TableSys = Render2D::UI::TableLayoutSystem<Provider, Dim>;
using MultiColSys = Render2D::UI::MultiColLayoutSystem<Provider, Dim>;
using WritingSys = Render2D::UI::WritingModeSystem<Provider, Dim>;
using Render2D::UI::BoxSize;
using Render2D::UI::LogicalRect;
using Render2D::UI::MultiColContainer;
using Render2D::UI::MultiColResolved;
using Render2D::UI::TableCell;
using Render2D::UI::TableContainer;
using Render2D::UI::TableResolved;
using Render2D::UI::WritingModeStyle;

static_assert(Render2D::UI::SupportedUiComponent<Provider, Dim, TableContainer<Provider, Dim>>);
static_assert(Render2D::UI::SupportedUiComponent<Provider, Dim, TableCell<Provider, Dim>>);
static_assert(Render2D::UI::SupportedUiComponent<Provider, Dim, MultiColContainer<Provider, Dim>>);
static_assert(Render2D::UI::SupportedUiComponent<Provider, Dim, WritingModeStyle<Provider, Dim>>);

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.01F && (b_ - a_) < 0.01F; }
float boxW(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).x - Render2D::aabb2Min(b_.bounds).x; }
float boxH(const CoreBounds& b_) noexcept { return Render2D::aabb2Max(b_.bounds).y - Render2D::aabb2Min(b_.bounds).y; }

TableCell<Provider, Dim> cell(U32 r_, U32 c_, float min_w_, float max_w_, float h_, U32 rs_ = 1U, U32 cs_ = 1U) noexcept
{
    return {.row = r_, .column = c_, .row_span = rs_, .col_span = cs_,
            .min_content_w = min_w_, .max_content_w = max_w_, .content_h = h_,
            .vertical_align = Render2D::UI::kTableAlignTop};
}

BoxSize<Provider, Dim> pxBox(float w_, float h_) noexcept
{
    return {.width = w_, .height = h_, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizePx, .height_mode = Render2D::UI::kSizePx};
}
BoxSize<Provider, Dim> autoBox() noexcept
{
    return {.width = 0.F, .height = 0.F, .min_w = 0.F, .min_h = 0.F, .max_w = 0.F, .max_h = 0.F,
            .width_mode = Render2D::UI::kSizeAuto, .height_mode = Render2D::UI::kSizeAuto};
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    // --- S1: Table auto column width (between sum_min & sum_max + border-spacing)
    {
        // 2x2 table, border-spacing h=10, v=5 -> total_gap_h = 3*10 = 30.
        // Col 0: min=40, max=100 (flex 60). Col 1: min=60, max=180 (flex 120).
        // sum_min=100, sum_max=280, flex_total=180.
        // Target table width = 220 -> avail_cols_w = 220 - 30 = 190 (halfway between 100 & 280 -> ratio 0.5).
        // Resolved cols: col0 = 40 + 30 = 70, col1 = 60 + 60 = 120.
        // Rows: row0 = max(20, 30) = 30, row1 = max(25, 15) = 25.
        const TableContainer<Provider, Dim> tbl{
            .column_count = 2U, .row_count = 2U, .layout_mode = Render2D::UI::kTableLayoutAuto,
            .border_collapse = Render2D::UI::kBorderSeparate, .border_spacing_h = 10.F, .border_spacing_v = 5.F};
        const std::array<TableCell<Provider, Dim>, 4> cells{
            cell(0U, 0U, 40.F, 100.F, 20.F), cell(0U, 1U, 60.F, 180.F, 30.F),
            cell(1U, 0U, 30.F, 80.F, 25.F),  cell(1U, 1U, 50.F, 100.F, 15.F)};
        std::array<float, 2> col_min{};
        std::array<float, 2> col_max{};
        std::array<float, 2> row_h{};
        std::array<CoreTransform, 4> xf{};
        std::array<CoreBounds, 4> bounds{};
        TableResolved resolved{};

        const auto r = TableSys::run(
            tbl, {.world_x = 10.F, .world_y = 20.F, .width = 220.F},
            cells, {}, col_min, col_max, row_h, xf, bounds, &resolved);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(col_max[0], 70.F));
        R2D_TEST_CHECK(ctx, approx(col_max[1], 120.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 20.F));  // 10 + gap_h(10)
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 25.F));  // 20 + gap_v(5)
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 70.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 30.F));
        R2D_TEST_CHECK(ctx, approx(xf[1].position_x, 100.F)); // 20 + 70 + 10
        R2D_TEST_CHECK(ctx, approx(xf[2].position_y, 60.F));  // 25 + 30 + 5
        R2D_TEST_CHECK(ctx, approx(resolved.table_width, 220.F));
        R2D_TEST_CHECK(ctx, approx(resolved.table_height, 70.F)); // 5+30+5+25+5
    }

    // --- S2: Table colspan/rowspan + border-collapse + fixed layout ----------
    {
        // Border-collapse (spacing 0), 3x2, auto table width (rect.width = 0 -> shrink to max_content):
        // Single-span: col0=40, col1=40, col2=40; row0=20, row1=20.
        // Cell spanning cols 0..1 with max_w=120 -> deficit 40 -> +20 each -> [60, 60, 40].
        // Cell spanning rows 0..1 at col 2 with h=70 -> deficit 30 -> +15 each -> rows [35, 35].
        const TableContainer<Provider, Dim> tbl{
            .column_count = 3U, .row_count = 2U, .layout_mode = Render2D::UI::kTableLayoutAuto,
            .border_collapse = Render2D::UI::kBorderCollapse, .border_spacing_h = 10.F, .border_spacing_v = 10.F};
        const std::array<TableCell<Provider, Dim>, 4> cells{
            cell(0U, 0U, 40.F, 40.F, 20.F),
            cell(0U, 1U, 40.F, 40.F, 20.F),
            cell(1U, 0U, 120.F, 120.F, 20.F, 1U, 2U),
            cell(0U, 2U, 40.F, 40.F, 70.F, 2U, 1U)};
        std::array<float, 3> col_min{};
        std::array<float, 3> col_max{};
        std::array<float, 2> row_h{};
        std::array<CoreTransform, 4> xf{};
        std::array<CoreBounds, 4> bounds{};
        TableResolved resolved{};

        const auto r = TableSys::run(
            tbl, {.world_x = 0.F, .world_y = 0.F, .width = 0.F},
            cells, {}, col_min, col_max, row_h, xf, bounds, &resolved);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(col_max[0], 60.F));
        R2D_TEST_CHECK(ctx, approx(col_max[1], 60.F));
        R2D_TEST_CHECK(ctx, approx(col_max[2], 40.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[2]), 120.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[3]), 70.F));
        R2D_TEST_CHECK(ctx, approx(resolved.table_width, 160.F));
        R2D_TEST_CHECK(ctx, approx(resolved.table_height, 70.F));

        // Fixed layout: 3 cols over 300px, col0 fixed 100px, cols 1..2 auto -> 100px each.
        const TableContainer<Provider, Dim> fixed_tbl{
            .column_count = 3U, .row_count = 1U, .layout_mode = Render2D::UI::kTableLayoutFixed,
            .border_collapse = Render2D::UI::kBorderCollapse, .border_spacing_h = 0.F, .border_spacing_v = 0.F};
        const std::array<TableCell<Provider, Dim>, 3> fcells{
            cell(0U, 0U, 10.F, 10.F, 20.F), cell(0U, 1U, 10.F, 10.F, 20.F), cell(0U, 2U, 10.F, 10.F, 20.F)};
        const std::array<BoxSize<Provider, Dim>, 3> fboxes{pxBox(100.F, 20.F), autoBox(), autoBox()};
        std::array<CoreTransform, 3> fxf{};
        std::array<CoreBounds, 3> fb{};
        const auto rf = TableSys::run(
            fixed_tbl, {.world_x = 0.F, .world_y = 0.F, .width = 300.F},
            fcells, fboxes, col_min, col_max, row_h, fxf, fb, &resolved);
        R2D_TEST_CHECK_EQ(ctx, rf.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(boxW(fb[0]), 100.F));
        R2D_TEST_CHECK(ctx, approx(boxW(fb[1]), 100.F));
        R2D_TEST_CHECK(ctx, approx(boxW(fb[2]), 100.F));
    }

    // --- S3: Multi-Column layout (balanced + column-span:all + fixed height) -
    {
        // Width=320, gap=20, column_count=3 -> col_w = (320-40)/3 ... use 340, gap=20 -> col_w=100!
        // Balanced auto height over 4 items of height 30 each (total 120, avg 40 -> target 40 ->
        // col0: item0 (30), col1: item1 (30), col2: item2+item3 (60)).
        // Better exact balance: 6 items of height 20 -> total 120, avg 40 -> 2 items per column (h=40 each)!
        const MultiColContainer<Provider, Dim> mc{
            .column_count = 3U, .column_width = 0.F, .column_gap = 20.F, .max_height = 0.F, .flags = 0U};
        const std::array<float, 6> heights{20.F, 20.F, 20.F, 20.F, 20.F, 20.F};
        std::array<CoreTransform, 6> xf{};
        std::array<CoreBounds, 6> bounds{};
        MultiColResolved res{};

        const auto r = MultiColSys::run(
            mc, {.world_x = 0.F, .world_y = 0.F, .width = 340.F}, heights, {}, xf, bounds, res);
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, res.used_column_count, 3U);
        R2D_TEST_CHECK(ctx, approx(res.used_column_width, 100.F));
        R2D_TEST_CHECK(ctx, approx(res.content_height, 40.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 0.F));
        R2D_TEST_CHECK(ctx, approx(xf[2].position_x, 120.F));
        R2D_TEST_CHECK(ctx, approx(xf[4].position_x, 240.F));
        R2D_TEST_CHECK(ctx, approx(xf[5].position_y, 20.F));

        // column-width auto count + column-span:all header in the middle.
        // Width=220, column_width=100, gap=20 -> floor((220+20)/120) = 2 cols, col_w=100.
        const MultiColContainer<Provider, Dim> mc_w{
            .column_count = 0U, .column_width = 100.F, .column_gap = 20.F, .max_height = 0.F, .flags = 0U};
        const std::array<float, 4> h2{30.F, 30.F, 25.F, 40.F};
        const std::array<U32, 4> span_all{0U, 0U, 1U, 0U};
        std::array<CoreTransform, 4> xf2{};
        std::array<CoreBounds, 4> b2{};
        const auto r2 = MultiColSys::run(
            mc_w, {.world_x = 10.F, .world_y = 5.F, .width = 220.F}, h2, span_all, xf2, b2, res);
        R2D_TEST_CHECK_EQ(ctx, r2.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, res.used_column_count, 2U);
        // Items 0 & 1 balanced across 2 cols -> y=5, band advances by 30 to y=35.
        R2D_TEST_CHECK(ctx, approx(xf2[0].position_x, 10.F));
        R2D_TEST_CHECK(ctx, approx(xf2[1].position_x, 130.F));
        // Item 2 is column-span:all -> x=10, y=35, full width 220, h=25 -> band advances to y=60.
        R2D_TEST_CHECK(ctx, approx(xf2[2].position_x, 10.F));
        R2D_TEST_CHECK(ctx, approx(xf2[2].position_y, 35.F));
        R2D_TEST_CHECK(ctx, approx(boxW(b2[2]), 220.F));
        // Item 3 starts below spanner at y=60.
        R2D_TEST_CHECK(ctx, approx(xf2[3].position_y, 60.F));
        R2D_TEST_CHECK(ctx, approx(res.content_height, 95.F));
    }

    // --- S4: Writing-Mode logical -> physical (RTL, vertical-rl, vertical-lr)
    {
        // Container 200x100 at (10, 20). Logical box: inline_start=15, block_start=5, inline_size=40, block_size=20.
        const std::array<LogicalRect, 1> rects{
            LogicalRect{.inline_start = 15.F, .block_start = 5.F, .inline_size = 40.F, .block_size = 20.F}};
        const WritingSys::ContainerRect crect{.world_x = 10.F, .world_y = 20.F, .width = 200.F, .height = 100.F};
        std::array<CoreTransform, 1> xf{};
        std::array<CoreBounds, 1> bounds{};

        // horizontal-tb + RTL: x = 10 + 200 - 15 - 40 = 155, y = 20 + 5 = 25, w=40, h=20
        R2D_TEST_CHECK_EQ(ctx, WritingSys::mapLogicalToPhysical(
            {.writing_mode = Render2D::UI::kWritingHorizontalTb, .direction = Render2D::UI::kDirectionRtl},
            crect, rects, xf, bounds).code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 155.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 25.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 40.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 20.F));

        // vertical-rl + LTR (traditional CJK vertical): w=block_size=20, h=inline_size=40;
        // x = 10 + 200 - 5 - 20 = 185, y = 20 + 15 = 35
        R2D_TEST_CHECK_EQ(ctx, WritingSys::mapLogicalToPhysical(
            {.writing_mode = Render2D::UI::kWritingVerticalRl, .direction = Render2D::UI::kDirectionLtr},
            crect, rects, xf, bounds).code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 185.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 35.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 20.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 40.F));

        // vertical-lr + RTL: w=20, h=40; x = 10 + 5 = 15, y = 20 + 100 - 15 - 40 = 65
        R2D_TEST_CHECK_EQ(ctx, WritingSys::mapLogicalToPhysical(
            {.writing_mode = Render2D::UI::kWritingVerticalLr, .direction = Render2D::UI::kDirectionRtl},
            crect, rects, xf, bounds).code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK(ctx, approx(xf[0].position_x, 15.F));
        R2D_TEST_CHECK(ctx, approx(xf[0].position_y, 65.F));
        R2D_TEST_CHECK(ctx, approx(boxW(bounds[0]), 20.F));
        R2D_TEST_CHECK(ctx, approx(boxH(bounds[0]), 40.F));
    }

    // --- S5: error guards ----------------------------------------------------
    {
        const TableContainer<Provider, Dim> bad_tbl{
            .column_count = 0U, .row_count = 1U, .layout_mode = Render2D::UI::kTableLayoutAuto,
            .border_collapse = Render2D::UI::kBorderCollapse, .border_spacing_h = 0.F, .border_spacing_v = 0.F};
        std::array<float, 1> s{};
        R2D_TEST_CHECK_EQ(ctx, TableSys::run(bad_tbl, {.world_x = 0.F, .world_y = 0.F, .width = 100.F},
                                             {}, {}, s, s, s, {}, {}).code,
                          Render2D::SystemStatusCode::InvalidInput);

        std::array<CoreTransform, 1> xf{};
        std::array<CoreBounds, 1> b{};
        const std::array<LogicalRect, 1> lr{LogicalRect{.inline_start = 0.F, .block_start = 0.F, .inline_size = 10.F, .block_size = 10.F}};
        R2D_TEST_CHECK_EQ(ctx, WritingSys::mapLogicalToPhysical(
            {.writing_mode = 99U, .direction = Render2D::UI::kDirectionLtr},
            {.world_x = 0.F, .world_y = 0.F, .width = 100.F, .height = 100.F},
            lr, xf, b).code, Render2D::SystemStatusCode::InvalidInput);
    }

    return ctx.result();
}
