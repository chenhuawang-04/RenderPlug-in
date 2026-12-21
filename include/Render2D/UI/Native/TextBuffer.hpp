#pragma once

// Render2D::UI -- TextBuffer: the Native UTF-8 side table behind TextContent.
//
// Variable-length text can't live in a Strict-POD component (UI_DESIGN.md §1, §8),
// so TextContent carries only a slice/handle; the actual UTF-8 bytes live here.
// This is the text analog of how ImagePng's source bytes live in a host PNG store
// -- and, like PngDecodeRuntime, it is CPU-ONLY with ZERO INTERNAL ALLOCATION: the
// caller supplies the byte arena AND the slot table, so the runtime owns no dynamic
// storage. It pulls neither McVector nor MemoryCenter, the UI lib's lean
// (fast_math-only) build is preserved, and -- like every Native runtime -- it is
// never reached from the public umbrella UI.hpp.
//
// MODEL: one contiguous UTF-8 arena identified by a single buffer_id. intern()
// appends bytes (bump-allocated) and hands back an (id+generation) handle into a
// slot table; fillContent() stamps the slot's (buffer_id, offset, size,
// codepoint_count) onto a TextContent -- which maps 1:1 onto the core Text's
// utf8_buffer_id/offset/size, so TextSystem forwards it to the glyph pipeline
// unchanged. The generation guards slot reuse exactly like the core's id+generation
// refs: a handle to a released-then-reused slot is rejected as stale.
//
// SIMPLIFICATION (first cut, noted for later): the arena is bump-only -- release()
// frees the SLOT (so the handle goes stale) but does not reclaim its bytes; reset()
// reclaims the whole arena at once. A compacting / free-list arena is future work,
// mirroring how the SDF runtime documented its first-cut simplifications.

#include "Render2D/UI/Component/Media.hpp"

#include <Render2D/Core/Types.hpp>

#include <span>

namespace Render2D::UI {

// Outcome of a TextBuffer call.
enum class TextBufferStatus : U32 {
    Ok = 0U,
    InvalidInput, // not initialized / null-with-size span / size exceeds U32
    OutOfArena,   // not enough free bytes in the caller's arena
    OutOfSlots,   // no free slot in the caller's slot table
    StaleHandle,  // generation mismatch / slot released (and maybe reused)
    NotFound,     // handle id is zero or out of range
};

// A handle to one interned string. id is (slot index + 1) so a zero-init handle
// {0,0} is always the null handle; generation is matched against the slot.
struct TextHandle {
    U32 id;
    U32 generation;
};

[[nodiscard]] inline constexpr bool isNullTextHandle(TextHandle handle_) noexcept
{
    return handle_.id == 0U;
}

template<class Provider, class Dim>
class TextBuffer {
public:
    // One slot per interned string. Plain POD; the caller owns the backing array.
    struct Slot {
        U32 offset;          // byte offset into the arena
        U32 size;            // byte length
        U32 codepoint_count; // cached UTF-8 codepoint count
        U32 generation;      // bumped on release; matched on resolve
        U32 in_use;          // 1 while live, 0 when free
    };

    TextBuffer() = default;

    // Bind caller storage. buffer_id is the host-level id of this whole arena -- it
    // becomes TextContent.utf8_buffer_id / core Text.utf8_buffer_id. Slots start at
    // generation 1 so any zero-init handle is stale against a fresh slot.
    void initialize(U32 buffer_id_, std::span<U8> arena_, std::span<Slot> slots_) noexcept
    {
        buffer_id = buffer_id_;
        arena = arena_;
        slots = slots_;
        used_bytes = 0U;
        live_count = 0U;
        for (Slot& slot : slots) {
            slot = {.offset = 0U, .size = 0U, .codepoint_count = 0U, .generation = 1U, .in_use = 0U};
        }
        initialized = true;
    }

    // Copy utf8 bytes into the arena and allocate a slot. Empty input is valid (a
    // zero-length string -> size 0). OutOfArena/OutOfSlots when storage is exhausted.
    TextBufferStatus intern(std::span<const U8> utf8_, TextHandle& out_handle_) noexcept
    {
        out_handle_ = {.id = 0U, .generation = 0U};
        if (!initialized) {
            return TextBufferStatus::InvalidInput;
        }
        const Usize size = utf8_.size();
        if ((utf8_.data() == nullptr && size != 0U) || size > kMaxStringBytes) {
            return TextBufferStatus::InvalidInput;
        }
        if (size > arena.size() - used_bytes) { // used_bytes <= arena.size() invariant
            return TextBufferStatus::OutOfArena;
        }
        U32 slot_index = 0U;
        if (!allocateSlot(slot_index)) {
            return TextBufferStatus::OutOfSlots;
        }

        const U32 offset = used_bytes;
        for (Usize i = 0U; i < size; ++i) {
            arena[offset + i] = utf8_[i];
        }
        used_bytes = offset + static_cast<U32>(size);

        Slot& slot = slots[slot_index];
        slot.offset = offset;
        slot.size = static_cast<U32>(size);
        slot.codepoint_count = countCodepoints(utf8_);
        slot.in_use = 1U;
        ++live_count;

        out_handle_ = {.id = slot_index + 1U, .generation = slot.generation};
        return TextBufferStatus::Ok;
    }

    // Generation-checked view of an interned string's bytes.
    TextBufferStatus resolve(TextHandle handle_, std::span<const U8>& out_bytes_) const noexcept
    {
        const Slot* slot = nullptr;
        const TextBufferStatus status = lookup(handle_, slot);
        if (status != TextBufferStatus::Ok) {
            return status;
        }
        out_bytes_ = std::span<const U8>(arena.data() + slot->offset, slot->size);
        return TextBufferStatus::Ok;
    }

    // Stamp the slice onto a TextContent: (buffer_id, offset, size, codepoint_count).
    // The component's flags are preserved.
    TextBufferStatus fillContent(TextHandle handle_, TextContent<Provider, Dim>& out_) const noexcept
    {
        const Slot* slot = nullptr;
        const TextBufferStatus status = lookup(handle_, slot);
        if (status != TextBufferStatus::Ok) {
            return status;
        }
        out_.utf8_buffer_id = buffer_id;
        out_.utf8_offset = slot->offset;
        out_.utf8_size = slot->size;
        out_.codepoint_count = slot->codepoint_count;
        return TextBufferStatus::Ok;
    }

    // Invalidate a handle: bump the slot's generation (so the handle and any copy of
    // it go stale) and free the slot. Bytes are not reclaimed (bump arena).
    TextBufferStatus release(TextHandle handle_) noexcept
    {
        const Slot* probe = nullptr;
        const TextBufferStatus status = lookup(handle_, probe);
        if (status != TextBufferStatus::Ok) {
            return status;
        }
        Slot& slot = slots[handle_.id - 1U];
        ++slot.generation;
        slot.in_use = 0U;
        slot.size = 0U;
        --live_count;
        return TextBufferStatus::Ok;
    }

    // Drop all strings and reclaim the whole arena; bump every live slot's
    // generation so outstanding handles go stale. Storage stays bound.
    void reset() noexcept
    {
        for (Slot& slot : slots) {
            if (slot.in_use != 0U) {
                ++slot.generation;
            }
            slot.in_use = 0U;
            slot.size = 0U;
        }
        used_bytes = 0U;
        live_count = 0U;
    }

    [[nodiscard]] U32 bufferId() const noexcept { return buffer_id; }
    [[nodiscard]] U32 usedBytes() const noexcept { return used_bytes; }
    [[nodiscard]] U32 capacityBytes() const noexcept { return static_cast<U32>(arena.size()); }
    [[nodiscard]] U32 liveCount() const noexcept { return live_count; }
    [[nodiscard]] bool isInitialized() const noexcept { return initialized; }

    // Count UTF-8 codepoints = bytes that are not continuation bytes (0b10xxxxxx).
    // Assumes well-formed UTF-8 (the upstream string compiler emits valid UTF-8).
    [[nodiscard]] static U32 countCodepoints(std::span<const U8> utf8_) noexcept
    {
        U32 count = 0U;
        for (const U8 byte : utf8_) {
            if ((byte & 0xC0U) != 0x80U) {
                ++count;
            }
        }
        return count;
    }

private:
    static constexpr Usize kMaxStringBytes = 0xFFFFFFFFULL;

    // Validate a handle (range + generation + in_use) and yield its live slot.
    TextBufferStatus lookup(TextHandle handle_, const Slot*& out_slot_) const noexcept
    {
        out_slot_ = nullptr;
        if (!initialized) {
            return TextBufferStatus::InvalidInput;
        }
        if (handle_.id == 0U || handle_.id > slots.size()) {
            return TextBufferStatus::NotFound;
        }
        const Slot& slot = slots[handle_.id - 1U];
        if (slot.in_use == 0U || slot.generation != handle_.generation) {
            return TextBufferStatus::StaleHandle;
        }
        out_slot_ = &slot;
        return TextBufferStatus::Ok;
    }

    // First free slot (reuses released slots; their generation is already bumped).
    bool allocateSlot(U32& out_index_) noexcept
    {
        for (Usize i = 0U; i < slots.size(); ++i) {
            if (slots[i].in_use == 0U) {
                out_index_ = static_cast<U32>(i);
                return true;
            }
        }
        return false;
    }

    U32 buffer_id = 0U;
    std::span<U8> arena{};
    std::span<Slot> slots{};
    U32 used_bytes = 0U;
    U32 live_count = 0U;
    bool initialized = false;
};

} // namespace Render2D::UI
