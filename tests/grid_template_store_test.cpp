// render2d.ui.grid_template_store -- the Native side table behind GridContainer:
// intern / resolve / release / stale-generation / reset, caller-owned storage,
// zero internal allocation (UI_DESIGN.md §8 side-table discipline).

#include <Render2D/UI/Native/GridTemplateStore.hpp>

#include <support/TestHarness.hpp>

#include <array>

namespace {

using Render2D::U32;
using Render2D::UI::GridTemplateHandle;
using Render2D::UI::GridTemplateStatus;
using Render2D::UI::GridTemplateStore;
using Render2D::UI::GridTemplateView;
using Render2D::UI::GridTrack;
using Render2D::UI::kGridTrackAuto;
using Render2D::UI::kGridTrackFr;
using Render2D::UI::kGridTrackPx;

bool approx(float a_, float b_) noexcept { return (a_ - b_) < 0.001F && (b_ - a_) < 0.001F; }

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;

    std::array<GridTrack, 16> arena{};
    std::array<GridTemplateStore::Slot, 2> slots{};
    GridTemplateStore store;
    store.initialize(std::span<GridTrack>(arena), std::span<GridTemplateStore::Slot>(slots));
    R2D_TEST_CHECK(ctx, store.isInitialized());

    // intern: tracks copied into the arena, handle issued.
    const std::array<GridTrack, 3> columns{
        GridTrack{.mode = kGridTrackPx, .size = 100.F, .size_min = 0.F, .size_max = 0.F},
        GridTrack{.mode = kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 0.F},
        GridTrack{.mode = kGridTrackAuto, .size = 0.F, .size_min = 0.F, .size_max = 0.F}};
    const std::array<GridTrack, 1> rows{GridTrack{.mode = kGridTrackPx, .size = 50.F, .size_min = 0.F, .size_max = 0.F}};
    GridTemplateHandle handle{};
    R2D_TEST_CHECK_EQ(ctx,
        store.intern(std::span<const GridTrack>(columns), std::span<const GridTrack>(rows), 8.F, 4.F, handle),
        GridTemplateStatus::Ok);
    R2D_TEST_CHECK(ctx, handle.id != 0U);
    R2D_TEST_CHECK_EQ(ctx, store.liveCount(), 1U);
    R2D_TEST_CHECK_EQ(ctx, store.usedTracks(), 4U);

    // resolve: the view mirrors the interned lists + gaps.
    GridTemplateView view{};
    R2D_TEST_CHECK_EQ(ctx, store.resolve(handle, view), GridTemplateStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx, view.column_count, 3U);
    R2D_TEST_CHECK_EQ(ctx, view.row_count, 1U);
    R2D_TEST_CHECK_EQ(ctx, view.columns[0].mode, kGridTrackPx);
    R2D_TEST_CHECK(ctx, approx(view.columns[0].size, 100.F));
    R2D_TEST_CHECK_EQ(ctx, view.columns[1].mode, kGridTrackFr);
    R2D_TEST_CHECK_EQ(ctx, view.columns[2].mode, kGridTrackAuto);
    R2D_TEST_CHECK(ctx, approx(view.rows[0].size, 50.F));
    R2D_TEST_CHECK(ctx, approx(view.gap_column, 8.F));
    R2D_TEST_CHECK(ctx, approx(view.gap_row, 4.F));

    // release: the handle goes stale; the arena bytes stay (bump-only).
    R2D_TEST_CHECK_EQ(ctx, store.release(handle), GridTemplateStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx, store.liveCount(), 0U);
    R2D_TEST_CHECK_EQ(ctx, store.resolve(handle, view), GridTemplateStatus::StaleHandle);

    // slot reuse: a NEW handle works; the OLD one stays stale (generation guard).
    GridTemplateHandle second{};
    R2D_TEST_CHECK_EQ(ctx,
        store.intern(std::span<const GridTrack>(rows), std::span<const GridTrack>(rows), 0.F, 0.F, second),
        GridTemplateStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx, second.id, handle.id); // same slot recycled
    R2D_TEST_CHECK(ctx, second.generation != handle.generation);
    R2D_TEST_CHECK_EQ(ctx, store.resolve(handle, view), GridTemplateStatus::StaleHandle);
    R2D_TEST_CHECK_EQ(ctx, store.resolve(second, view), GridTemplateStatus::Ok);

    // capacity: arena exhaustion -> OutOfArena (nothing allocated).
    const std::array<GridTrack, 12> big{};
    GridTemplateHandle third{};
    R2D_TEST_CHECK_EQ(ctx,
        store.intern(std::span<const GridTrack>(big), std::span<const GridTrack>(rows), 0.F, 0.F, third),
        GridTemplateStatus::OutOfArena);

    // slots exhausted (1 live, arena fits) -> OutOfSlots.
    R2D_TEST_CHECK_EQ(ctx,
        store.intern(std::span<const GridTrack>(rows), std::span<const GridTrack>(rows), 0.F, 0.F, third),
        GridTemplateStatus::Ok); // second slot used
    R2D_TEST_CHECK_EQ(ctx,
        store.intern(std::span<const GridTrack>(rows), std::span<const GridTrack>(rows), 0.F, 0.F, third),
        GridTemplateStatus::OutOfSlots);

    // unknown ids -> NotFound.
    R2D_TEST_CHECK_EQ(ctx, store.resolve({.id = 0U, .generation = 1U}, view), GridTemplateStatus::NotFound);
    R2D_TEST_CHECK_EQ(ctx, store.resolve({.id = 99U, .generation = 1U}, view), GridTemplateStatus::NotFound);

    // reset: everything reclaimed, all handles stale.
    store.reset();
    R2D_TEST_CHECK_EQ(ctx, store.liveCount(), 0U);
    R2D_TEST_CHECK_EQ(ctx, store.usedTracks(), 0U);
    R2D_TEST_CHECK_EQ(ctx, store.resolve(second, view), GridTemplateStatus::StaleHandle);

    // internRepeat: repeat(3, [100px, 1fr]) expands to six plain column tracks.
    const std::array<GridTrack, 2> pattern{
        GridTrack{.mode = kGridTrackPx, .size = 100.F, .size_min = 0.F, .size_max = 0.F},
        GridTrack{.mode = kGridTrackFr, .size = 1.F, .size_min = 0.F, .size_max = 0.F}};
    GridTemplateHandle repeated{};
    R2D_TEST_CHECK_EQ(ctx,
        store.internRepeat(3U, std::span<const GridTrack>(pattern), std::span<const GridTrack>(rows), 6.F, 4.F, repeated),
        GridTemplateStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx, store.usedTracks(), 7U); // 6 columns + 1 row
    R2D_TEST_CHECK_EQ(ctx, store.resolve(repeated, view), GridTemplateStatus::Ok);
    R2D_TEST_CHECK_EQ(ctx, view.column_count, 6U);
    R2D_TEST_CHECK_EQ(ctx, view.row_count, 1U);
    for (U32 i = 0U; i < 6U; ++i) {
        R2D_TEST_CHECK_EQ(ctx, view.columns[i].mode, i % 2U == 0U ? kGridTrackPx : kGridTrackFr);
        R2D_TEST_CHECK(ctx, approx(view.columns[i].size, i % 2U == 0U ? 100.F : 1.F));
    }
    R2D_TEST_CHECK(ctx, approx(view.gap_column, 6.F));

    // internRepeat guards: count 0 -> InvalidInput; overflow -> OutOfArena.
    R2D_TEST_CHECK_EQ(ctx,
        store.internRepeat(0U, std::span<const GridTrack>(pattern), std::span<const GridTrack>(rows), 0.F, 0.F, third),
        GridTemplateStatus::InvalidInput);
    R2D_TEST_CHECK_EQ(ctx,
        store.internRepeat(5U, std::span<const GridTrack>(pattern), std::span<const GridTrack>(rows), 0.F, 0.F, third),
        GridTemplateStatus::OutOfArena); // 5x2+1 = 11 > 16-7 free

    return ctx.result();
}
