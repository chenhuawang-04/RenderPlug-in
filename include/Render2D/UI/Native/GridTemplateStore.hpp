#pragma once

// Render2D::UI -- GridTemplateStore: the Native side table behind GridContainer.
//
// grid-template-columns/rows are variable-length and can't live in a Strict-POD
// component (UI_DESIGN.md §2.4, §8), so GridContainer carries only an
// id+generation handle; the actual track lists live here. This is the grid
// analog of TextBuffer behind TextContent -- CPU-ONLY with ZERO INTERNAL
// ALLOCATION: the caller supplies the track arena AND the slot table, so the
// store owns no dynamic storage, pulls neither McVector nor MemoryCenter, keeps
// the lean (fast_math-only) build intact, and -- like every Native runtime --
// is never reached from the public umbrella UI.hpp.
//
// MODEL: one contiguous GridTrack arena + a slot table of templates. intern()
// copies the column and row track lists into the arena (bump-allocated) and
// hands back an (id+generation) handle; resolve() turns a handle into a
// GridTemplateView for GridLayoutSystem. The generation guards slot reuse
// exactly like the core's id+generation refs: a handle to a released-then-
// reused slot is rejected as stale.
//
// SIMPLIFICATION (first cut, same note as TextBuffer): the arena is bump-only --
// release() frees the SLOT (the handle goes stale) but does not reclaim its
// tracks; reset() reclaims the whole arena at once.

#include "Render2D/UI/Component/Grid.hpp"

#include <Render2D/Core/Types.hpp>

#include <span>

namespace Render2D::UI {

// Outcome of a GridTemplateStore call.
enum class GridTemplateStatus : U32 {
    Ok = 0U,
    InvalidInput, // not initialized / null-with-size span / count exceeds U32 range
    OutOfArena,   // not enough free tracks in the caller's arena
    OutOfSlots,   // no free slot in the caller's slot table
    StaleHandle,  // generation mismatch / slot released (and maybe reused)
    NotFound,     // handle id is zero or out of range
};

// A handle to one interned grid template. id is (slot index + 1) so a zero-init
// handle {0,0} is always the null handle; generation is matched against the slot.
struct GridTemplateHandle {
    U32 id;
    U32 generation;
};

[[nodiscard]] inline constexpr bool isNullGridTemplateHandle(GridTemplateHandle handle_) noexcept
{
    return handle_.id == 0U;
}

class GridTemplateStore {
public:
    // One slot per interned template. Plain POD; the caller owns the backing array.
    struct Slot {
        U32   column_first;  // first column track in the arena
        U32   column_count;
        U32   row_first;     // first row track in the arena
        U32   row_count;
        float gap_column;
        float gap_row;
        U32   generation;    // bumped on release; matched on resolve
        U32   in_use;        // 1 while live, 0 when free
    };

    GridTemplateStore() = default;

    // Bind caller storage. Slots start at generation 1 so any zero-init handle is
    // stale against a fresh slot.
    void initialize(std::span<GridTrack> track_arena_, std::span<Slot> slots_) noexcept
    {
        arena = track_arena_;
        slots = slots_;
        used_tracks = 0U;
        live_count = 0U;
        for (Slot& slot : slots) {
            slot = {.column_first = 0U, .column_count = 0U, .row_first = 0U, .row_count = 0U,
                    .gap_column = 0.F, .gap_row = 0.F, .generation = 1U, .in_use = 0U};
        }
        initialized = true;
    }

    // Copy column+row track lists into the arena and allocate a slot. Either list
    // may be empty (a 0-track axis lays out as zero-size). OutOfArena/OutOfSlots
    // when storage is exhausted.
    GridTemplateStatus intern(std::span<const GridTrack> columns_, std::span<const GridTrack> rows_,
                              float gap_column_, float gap_row_, GridTemplateHandle& out_handle_) noexcept
    {
        out_handle_ = {.id = 0U, .generation = 0U};
        if (!initialized) {
            return GridTemplateStatus::InvalidInput;
        }
        if ((columns_.data() == nullptr && !columns_.empty()) || (rows_.data() == nullptr && !rows_.empty())) {
            return GridTemplateStatus::InvalidInput;
        }
        if (columns_.size() > kMaxTrackCount || rows_.size() > kMaxTrackCount) {
            return GridTemplateStatus::InvalidInput;
        }
        const U32 column_count = static_cast<U32>(columns_.size());
        const U32 row_count = static_cast<U32>(rows_.size());
        if (column_count + row_count > arena.size() - used_tracks) { // used_tracks <= arena.size() invariant
            return GridTemplateStatus::OutOfArena;
        }
        U32 slot_index = 0U;
        if (!allocateSlot(slot_index)) {
            return GridTemplateStatus::OutOfSlots;
        }

        Slot& slot = slots[slot_index];
        slot.column_first = used_tracks;
        slot.column_count = column_count;
        slot.row_first = used_tracks + column_count;
        slot.row_count = row_count;
        slot.gap_column = gap_column_;
        slot.gap_row = gap_row_;
        for (U32 i = 0U; i < column_count; ++i) {
            arena[slot.column_first + i] = columns_[i];
        }
        for (U32 i = 0U; i < row_count; ++i) {
            arena[slot.row_first + i] = rows_[i];
        }
        used_tracks += column_count + row_count;
        slot.in_use = 1U;
        ++live_count;

        out_handle_ = {.id = slot_index + 1U, .generation = slot.generation};
        return GridTemplateStatus::Ok;
    }

    // CSS repeat(N, pattern) on the COLUMN axis: interns column_pattern_
    // repeated column_repeat_count_ times (N x pattern.size() column tracks)
    // plus the explicit row tracks. The expansion happens here, at authoring
    // time, so GridLayoutSystem sees only plain tracks. Named lines/areas stay
    // upstream (decision #7).
    GridTemplateStatus internRepeat(U32 column_repeat_count_,
                                    std::span<const GridTrack> column_pattern_,
                                    std::span<const GridTrack> rows_,
                                    float gap_column_, float gap_row_, GridTemplateHandle& out_handle_) noexcept
    {
        out_handle_ = {.id = 0U, .generation = 0U};
        if (!initialized) {
            return GridTemplateStatus::InvalidInput;
        }
        if (column_repeat_count_ == 0U ||
            (column_pattern_.data() == nullptr && !column_pattern_.empty()) ||
            (rows_.data() == nullptr && !rows_.empty())) {
            return GridTemplateStatus::InvalidInput;
        }
        if (column_pattern_.size() > kMaxTrackCount / column_repeat_count_ ||
            rows_.size() > kMaxTrackCount) {
            return GridTemplateStatus::InvalidInput;
        }
        const Usize total_columns = column_pattern_.size() * column_repeat_count_;
        if (total_columns > kMaxTrackCount) {
            return GridTemplateStatus::InvalidInput;
        }
        const U32 column_count = static_cast<U32>(total_columns);
        const U32 row_count = static_cast<U32>(rows_.size());
        if (column_count + row_count > arena.size() - used_tracks) {
            return GridTemplateStatus::OutOfArena;
        }
        U32 slot_index = 0U;
        if (!allocateSlot(slot_index)) {
            return GridTemplateStatus::OutOfSlots;
        }

        Slot& slot = slots[slot_index];
        slot.column_first = used_tracks;
        slot.column_count = column_count;
        slot.row_first = used_tracks + column_count;
        slot.row_count = row_count;
        slot.gap_column = gap_column_;
        slot.gap_row = gap_row_;
        const Usize pattern_size = column_pattern_.size();
        for (U32 i = 0U; i < column_count; ++i) {
            arena[slot.column_first + i] = column_pattern_[i % pattern_size];
        }
        for (U32 i = 0U; i < row_count; ++i) {
            arena[slot.row_first + i] = rows_[i];
        }
        used_tracks += column_count + row_count;
        slot.in_use = 1U;
        ++live_count;

        out_handle_ = {.id = slot_index + 1U, .generation = slot.generation};
        return GridTemplateStatus::Ok;
    }

    // Resolve a handle to the template view consumed by GridLayoutSystem. The view
    // points into the caller's arena; it stays valid until reset().
    GridTemplateStatus resolve(GridTemplateHandle handle_, GridTemplateView& out_view_) const noexcept
    {
        out_view_ = {.columns = nullptr, .column_count = 0U, .rows = nullptr, .row_count = 0U,
                     .gap_column = 0.F, .gap_row = 0.F};
        const Slot* slot = findSlot(handle_);
        if (slot == nullptr) {
            return handle_.id == 0U || handle_.id > slots.size() ? GridTemplateStatus::NotFound
                                                                 : GridTemplateStatus::StaleHandle;
        }
        out_view_ = {.columns = arena.data() + slot->column_first, .column_count = slot->column_count,
                     .rows = arena.data() + slot->row_first, .row_count = slot->row_count,
                     .gap_column = slot->gap_column, .gap_row = slot->gap_row};
        return GridTemplateStatus::Ok;
    }

    // Free the slot: the handle goes stale (generation bump). Bump-only arena: the
    // tracks are NOT reclaimed.
    GridTemplateStatus release(GridTemplateHandle handle_) noexcept
    {
        Slot* slot = findSlot(handle_);
        if (slot == nullptr) {
            return handle_.id == 0U || handle_.id > slots.size() ? GridTemplateStatus::NotFound
                                                                 : GridTemplateStatus::StaleHandle;
        }
        slot->in_use = 0U;
        ++slot->generation;
        --live_count;
        return GridTemplateStatus::Ok;
    }

    // Reclaim the whole arena and all slots (every outstanding handle goes stale).
    void reset() noexcept
    {
        if (!initialized) {
            return;
        }
        used_tracks = 0U;
        live_count = 0U;
        for (Slot& slot : slots) {
            slot.in_use = 0U;
            ++slot.generation;
        }
    }

    [[nodiscard]] bool isInitialized() const noexcept { return initialized; }
    [[nodiscard]] U32 liveCount() const noexcept { return live_count; }
    [[nodiscard]] U32 usedTracks() const noexcept { return used_tracks; }

private:
    static constexpr Usize kMaxTrackCount = 65535U; // per-axis sanity bound

    bool allocateSlot(U32& out_index_) const noexcept
    {
        for (U32 i = 0U; i < slots.size(); ++i) {
            if (slots[i].in_use == 0U) {
                out_index_ = i;
                return true;
            }
        }
        return false;
    }

    const Slot* findSlot(GridTemplateHandle handle_) const noexcept
    {
        if (handle_.id == 0U || handle_.id > slots.size()) {
            return nullptr;
        }
        const Slot& slot = slots[handle_.id - 1U];
        return slot.in_use != 0U && slot.generation == handle_.generation ? &slot : nullptr;
    }

    Slot* findSlot(GridTemplateHandle handle_) noexcept
    {
        return const_cast<Slot*>(static_cast<const GridTemplateStore*>(this)->findSlot(handle_));
    }

    std::span<GridTrack> arena{};
    std::span<Slot> slots{};
    U32 used_tracks = 0U;
    U32 live_count = 0U;
    bool initialized = false;
};

} // namespace Render2D::UI
