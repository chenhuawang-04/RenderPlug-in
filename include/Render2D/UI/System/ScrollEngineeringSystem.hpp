#pragma once

// Render2D::UI -- ScrollbarSystem, ScrollSnapSystem, SmoothScrollSystem,
// VirtualScrollSystem, and IncrementalLayoutSystem (decision #39):
//   1. ScrollbarSystem: resolves track/thumb rects from viewport/content/scroll
//      state (vertical & horizontal, min_thumb_length, auto_hide) plus inverse
//      thumb-drag -> scroll-offset mapping.
//   2. ScrollSnapSystem: CSS Scroll Snap Level 1 mandatory/proximity snap
//      target resolution (start/center/end + scroll-padding).
//   3. SmoothScrollSystem: critically-damped / spring-damper or exponential
//      scroll animation advancing ScrollOffset toward SmoothScrollState target
//      and settling cleanly with zero drift.
//   4. VirtualScrollSystem: O(1) uniform-height and O(log N) prefix-sum
//      variable-height visible-window calculation with overscan for arbitrarily
//      large scroll lists.
//   5. IncrementalLayoutSystem: bottom-up dirty-subtree propagation, top-down
//      constraint-change detection against LayoutCacheEntry, and selective
//      clean-subtree skipping so large DOMs avoid redundant full relayouts.
//
// Zero allocation, pure POD spans, umbrella-visible, lean-clean.

#include "Render2D/UI/Component/Clip.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <cmath>
#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct ScrollbarSystem {
    struct ViewportRect {
        float world_x, world_y;
        float width, height;
    };

    // Compute scrollbar track & thumb geometry for one scroll container.
    static SystemResult compute(
        ScrollbarStyle<Provider, Dim> style_,
        ViewportRect viewport_,
        float content_extent_,
        float scroll_offset_,
        ScrollbarMetrics& out_metrics_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            out_metrics_ = {.track_x = 0.F, .track_y = 0.F, .track_w = 0.F, .track_h = 0.F,
                            .thumb_x = 0.F, .thumb_y = 0.F, .thumb_w = 0.F, .thumb_h = 0.F,
                            .visible = 0U};
            if (viewport_.width < 0.F || viewport_.height < 0.F || content_extent_ < 0.F ||
                style_.thickness < 0.F || style_.min_thumb_length < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const bool is_vert = style_.axis == kScrollAxisVertical;
            const float vp_extent = is_vert ? viewport_.height : viewport_.width;
            const float max_scroll = content_extent_ > vp_extent ? content_extent_ - vp_extent : 0.F;
            const bool overflows = max_scroll > 0.F;

            if (is_vert) {
                out_metrics_.track_x = viewport_.world_x + viewport_.width - style_.thickness;
                out_metrics_.track_y = viewport_.world_y;
                out_metrics_.track_w = style_.thickness;
                out_metrics_.track_h = viewport_.height;
            } else {
                out_metrics_.track_x = viewport_.world_x;
                out_metrics_.track_y = viewport_.world_y + viewport_.height - style_.thickness;
                out_metrics_.track_w = viewport_.width;
                out_metrics_.track_h = style_.thickness;
            }

            if (!overflows && style_.auto_hide != 0U) {
                out_metrics_.visible = 0U;
                return {.code = SystemStatusCode::Ok, .read_count = 1U, .write_count = 1U};
            }
            out_metrics_.visible = 1U;

            float thumb_len = vp_extent;
            if (overflows && content_extent_ > 0.F) {
                thumb_len = vp_extent * (vp_extent / content_extent_);
                if (thumb_len < style_.min_thumb_length) { thumb_len = style_.min_thumb_length; }
                if (thumb_len > vp_extent) { thumb_len = vp_extent; }
            }

            const float clamped_scroll = scroll_offset_ < 0.F ? 0.F
                                       : (scroll_offset_ > max_scroll ? max_scroll : scroll_offset_);
            const float ratio = max_scroll > 0.F ? clamped_scroll / max_scroll : 0.F;
            const float travel = vp_extent > thumb_len ? vp_extent - thumb_len : 0.F;
            const float thumb_pos = ratio * travel;

            if (is_vert) {
                out_metrics_.thumb_x = out_metrics_.track_x;
                out_metrics_.thumb_y = out_metrics_.track_y + thumb_pos;
                out_metrics_.thumb_w = style_.thickness;
                out_metrics_.thumb_h = thumb_len;
            } else {
                out_metrics_.thumb_x = out_metrics_.track_x + thumb_pos;
                out_metrics_.thumb_y = out_metrics_.track_y;
                out_metrics_.thumb_w = thumb_len;
                out_metrics_.thumb_h = style_.thickness;
            }
            return {.code = SystemStatusCode::Ok, .read_count = 1U, .write_count = 1U};
        }
    }

    // Inverse mapping: convert a thumb travel delta (px along track) into the
    // corresponding content scroll delta (px).
    static float thumbDeltaToScrollDelta(
        float track_length_,
        float thumb_length_,
        float viewport_extent_,
        float content_extent_,
        float thumb_delta_) noexcept
    {
        const float max_scroll = content_extent_ > viewport_extent_ ? content_extent_ - viewport_extent_ : 0.F;
        const float travel = track_length_ > thumb_length_ ? track_length_ - thumb_length_ : 0.F;
        if (max_scroll <= 0.F || travel <= 0.F) {
            return 0.F;
        }
        return thumb_delta_ * (max_scroll / travel);
    }
};

template<class Provider, class Dim>
struct ScrollSnapSystem {
    // Resolve the snapped scroll offset along one axis from current_scroll_
    // against snap items (CSS Scroll Snap Level 1). Writes clamped result into
    // out_snapped_scroll_ (write_count = 1 if snapped, 0 if unchanged).
    static SystemResult resolve(
        ScrollSnapConfig<Provider, Dim> config_,
        float viewport_extent_,
        float content_extent_,
        float current_scroll_,
        std::span<const ScrollSnapItem> items_,
        float& out_snapped_scroll_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            if (viewport_extent_ < 0.F || content_extent_ < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const float max_scroll = content_extent_ > viewport_extent_ ? content_extent_ - viewport_extent_ : 0.F;
            const float clamped = current_scroll_ < 0.F ? 0.F
                                : (current_scroll_ > max_scroll ? max_scroll : current_scroll_);
            out_snapped_scroll_ = clamped;

            if (config_.strictness == kScrollSnapNone || items_.empty()) {
                return {.code = SystemStatusCode::Ok, .read_count = static_cast<U32>(items_.size()), .write_count = 0U};
            }

            const float snapport_size = viewport_extent_ - config_.padding_start - config_.padding_end;
            const float eff_port = snapport_size > 0.F ? snapport_size : 0.F;

            bool found = false;
            float best_pos = clamped;
            float best_dist = 0.F;
            for (Usize i = 0U; i < items_.size(); ++i) {
                const ScrollSnapItem& it = items_[i];
                if (it.align == kScrollSnapAlignNone) { continue; }
                float target = 0.F;
                if (it.align == kScrollSnapAlignStart) {
                    target = it.start - config_.padding_start;
                } else if (it.align == kScrollSnapAlignCenter) {
                    target = it.start + it.size * 0.5F - (config_.padding_start + eff_port * 0.5F);
                } else { // kScrollSnapAlignEnd
                    target = it.start + it.size - (viewport_extent_ - config_.padding_end);
                }
                if (target < 0.F) { target = 0.F; }
                if (target > max_scroll) { target = max_scroll; }
                const float dist = target > clamped ? (target - clamped) : (clamped - target);
                if (!found || dist < best_dist) {
                    found = true;
                    best_dist = dist;
                    best_pos = target;
                }
            }

            if (!found) {
                return {.code = SystemStatusCode::Ok, .read_count = static_cast<U32>(items_.size()), .write_count = 0U};
            }
            if (config_.strictness == kScrollSnapProximity && best_dist > config_.proximity_threshold) {
                return {.code = SystemStatusCode::Ok, .read_count = static_cast<U32>(items_.size()), .write_count = 0U};
            }
            out_snapped_scroll_ = best_pos;
            return {.code = SystemStatusCode::Ok, .read_count = static_cast<U32>(items_.size()), .write_count = 1U};
        }
    }
};

template<class Provider, class Dim>
struct SmoothScrollSystem {
    // Advance ScrollOffset rows smoothly toward SmoothScrollState targets by dt_s_.
    // Uses semi-implicit spring-damper when stiffness > 0 (default critical damping
    // 2*sqrt(stiffness) when damping <= 0), or exponential smoothing when stiffness <= 0.
    // write_count reports the number of active rows updated.
    static SystemResult step(
        float dt_s_,
        std::span<ScrollOffset<Provider, Dim>> scroll_offsets_,
        std::span<SmoothScrollState<Provider, Dim>> states_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = scroll_offsets_.size();
            if (!isSystemResultCountRepresentable(n) || states_.size() != n || dt_s_ < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(n);
            if (count == 0U || dt_s_ == 0.F) {
                return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = 0U};
            }

            const float dt = dt_s_ > 0.1F ? 0.1F : dt_s_; // stability cap
            constexpr float kEpsPos = 0.05F;
            constexpr float kEpsVel = 0.5F;
            U32 updated = 0U;

            for (U32 i = 0U; i < count; ++i) {
                SmoothScrollState<Provider, Dim>& st = states_[i];
                if (st.active == 0U) { continue; }
                ScrollOffset<Provider, Dim>& off = scroll_offsets_[i];

                if (st.stiffness > 0.F) {
                    const float damp = st.damping > 0.F ? st.damping : (2.F * std::sqrt(st.stiffness));
                    const float ax = st.stiffness * (st.target_x - off.x) - damp * st.velocity_x;
                    const float ay = st.stiffness * (st.target_y - off.y) - damp * st.velocity_y;
                    st.velocity_x += ax * dt;
                    st.velocity_y += ay * dt;
                    off.x += st.velocity_x * dt;
                    off.y += st.velocity_y * dt;
                } else {
                    const float alpha = 1.F - std::exp(-12.F * dt);
                    off.x += (st.target_x - off.x) * alpha;
                    off.y += (st.target_y - off.y) * alpha;
                    st.velocity_x = 0.F;
                    st.velocity_y = 0.F;
                }

                const float dx = st.target_x - off.x;
                const float dy = st.target_y - off.y;
                if (std::fabs(dx) < kEpsPos && std::fabs(dy) < kEpsPos &&
                    std::fabs(st.velocity_x) < kEpsVel && std::fabs(st.velocity_y) < kEpsVel) {
                    off.x = st.target_x;
                    off.y = st.target_y;
                    st.velocity_x = 0.F;
                    st.velocity_y = 0.F;
                    st.active = 0U;
                }
                ++updated;
            }
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = updated};
        }
    }
};

template<class Provider, class Dim>
struct VirtualScrollSystem {
    // O(1) visible window for uniform-height virtualized list (e.g. 1,000,000 rows).
    static SystemResult computeUniform(
        U32 total_items_,
        float item_extent_,
        float gap_,
        float viewport_extent_,
        float scroll_offset_,
        U32 overscan_,
        VirtualWindow& out_window_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            out_window_ = {.first_index = 0U, .visible_count = 0U, .content_extent = 0.F, .first_offset = 0.F};
            if (item_extent_ <= 0.F || gap_ < 0.F || viewport_extent_ < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (total_items_ == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 1U};
            }
            const float stride = item_extent_ + gap_;
            const float content_extent = static_cast<float>(total_items_) * item_extent_ +
                                         static_cast<float>(total_items_ - 1U) * gap_;
            const float clamped_scroll = scroll_offset_ < 0.F ? 0.F : scroll_offset_;
            const auto raw_first = static_cast<U32>(clamped_scroll / stride);
            const U32 first_clamped = raw_first < total_items_ ? raw_first : (total_items_ - 1U);
            const U32 first = first_clamped > overscan_ ? (first_clamped - overscan_) : 0U;

            const float view_end = clamped_scroll + viewport_extent_;
            const auto raw_last = static_cast<U32>(view_end / stride) + 1U;
            U32 end = raw_last + overscan_;
            if (end > total_items_) { end = total_items_; }

            out_window_ = {
                .first_index = first,
                .visible_count = end > first ? (end - first) : 0U,
                .content_extent = content_extent,
                .first_offset = static_cast<float>(first) * stride,
            };
            return {.code = SystemStatusCode::Ok, .read_count = 1U, .write_count = 1U};
        }
    }

    // Build inclusive prefix-sum table out_prefix_[i] = end offset of item i
    // (length = item_extents_.size()) for variable-height virtualization.
    static SystemResult buildPrefixOffsets(
        std::span<const float> item_extents_,
        float gap_,
        std::span<float> out_prefix_ends_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = item_extents_.size();
            if (!isSystemResultCountRepresentable(n) || gap_ < 0.F || out_prefix_ends_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            float acc = 0.F;
            for (Usize i = 0U; i < n; ++i) {
                if (item_extents_[i] < 0.F) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                }
                if (i > 0U) { acc += gap_; }
                acc += item_extents_[i];
                out_prefix_ends_[i] = acc;
            }
            return {.code = SystemStatusCode::Ok, .read_count = static_cast<U32>(n), .write_count = static_cast<U32>(n)};
        }
    }

    // O(log N) visible window over prefix_ends_ (built by buildPrefixOffsets).
    static SystemResult computeVariable(
        std::span<const float> prefix_ends_,
        float gap_,
        float viewport_extent_,
        float scroll_offset_,
        U32 overscan_,
        VirtualWindow& out_window_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            out_window_ = {.first_index = 0U, .visible_count = 0U, .content_extent = 0.F, .first_offset = 0.F};
            const Usize n = prefix_ends_.size();
            if (!isSystemResultCountRepresentable(n) || gap_ < 0.F || viewport_extent_ < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(n);
            if (count == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 1U};
            }

            const float clamped_scroll = scroll_offset_ < 0.F ? 0.F : scroll_offset_;
            // Binary search for first item with prefix_ends_[i] > clamped_scroll.
            U32 lo = 0U;
            U32 hi = count;
            while (lo < hi) {
                const U32 mid = lo + (hi - lo) / 2U;
                if (prefix_ends_[mid] <= clamped_scroll) {
                    lo = mid + 1U;
                } else {
                    hi = mid;
                }
            }
            const U32 first_vis = lo < count ? lo : (count - 1U);
            const U32 first = first_vis > overscan_ ? (first_vis - overscan_) : 0U;

            const float view_end = clamped_scroll + viewport_extent_;
            lo = first_vis;
            hi = count;
            while (lo < hi) {
                const U32 mid = lo + (hi - lo) / 2U;
                const float item_start = mid == 0U ? 0.F : (prefix_ends_[mid - 1U] + gap_);
                if (item_start < view_end) {
                    lo = mid + 1U;
                } else {
                    hi = mid;
                }
            }
            U32 end = lo + overscan_;
            if (end > count) { end = count; }

            const float first_off = first == 0U ? 0.F : (prefix_ends_[first - 1U] + gap_);
            out_window_ = {
                .first_index = first,
                .visible_count = end > first ? (end - first) : 0U,
                .content_extent = prefix_ends_[count - 1U],
                .first_offset = first_off,
            };
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = 1U};
        }
    }
};

template<class Provider, class Dim>
struct IncrementalLayoutSystem {
    static constexpr U32 kNoRow = 0xFFFFFFFFU;

    // 1) Mark rows whose input_hash or available constraints changed as kDirtySelf,
    //    then propagate kDirtySubtree bottom-up along parent_rows_ (pre-order /
    //    parent < child flat tree order, same convention as LayoutSystem), and
    //    compute kDirtyRelayout top-down so clean subtrees are skipped cleanly.
    //    write_count = number of rows needing relayout this frame.
    static SystemResult planRelayout(
        std::span<const U32> parent_rows_,
        std::span<const float> avail_widths_,
        std::span<const float> avail_heights_,
        std::span<const U32> input_hashes_,
        std::span<LayoutCacheEntry> cache_,
        std::span<LayoutDirty<Provider, Dim>> dirty_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = parent_rows_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (avail_widths_.size() != n || avail_heights_.size() != n ||
                input_hashes_.size() != n || cache_.size() != n || dirty_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(n);
            if (count == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }

            // Validate tree order: parent_rows_[i] is either kNoRow or < i.
            for (U32 i = 0U; i < count; ++i) {
                const U32 p = parent_rows_[i];
                if (p != kNoRow && p >= i) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                }
            }

            // Pass 1: detect input / constraint invalidations per row.
            for (U32 i = 0U; i < count; ++i) {
                const LayoutCacheEntry& c = cache_[i];
                const bool changed = c.valid == 0U ||
                                     c.input_hash != input_hashes_[i] ||
                                     c.width_avail != avail_widths_[i] ||
                                     c.height_avail != avail_heights_[i];
                dirty_[i].flags &= ~(kDirtySubtree | kDirtyRelayout);
                if (changed) {
                    dirty_[i].flags |= kDirtySelf;
                }
            }

            // Pass 2 (bottom-up): propagate kDirtySubtree to ancestors.
            for (U32 i = count; i-- > 0U;) {
                if ((dirty_[i].flags & (kDirtySelf | kDirtySubtree)) != 0U) {
                    const U32 p = parent_rows_[i];
                    if (p != kNoRow) {
                        dirty_[p].flags |= kDirtySubtree;
                    }
                }
            }

            // Pass 3 (top-down): mark kDirtyRelayout for every row that is dirty
            // itself, has a dirty subtree, or whose parent is kDirtySelf (parent
            // geometry change invalidates direct children's positions/sizes).
            U32 relayout_count = 0U;
            for (U32 i = 0U; i < count; ++i) {
                const U32 p = parent_rows_[i];
                const bool parent_self_dirty = (p != kNoRow) && ((dirty_[p].flags & kDirtySelf) != 0U);
                if ((dirty_[i].flags & (kDirtySelf | kDirtySubtree)) != 0U || parent_self_dirty) {
                    dirty_[i].flags |= kDirtyRelayout;
                    if (parent_self_dirty) {
                        dirty_[i].flags |= kDirtySelf; // cascade geometry invalidation down affected subtree
                    }
                    ++relayout_count;
                }
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = relayout_count};
        }
    }

    // 2) Commit after the host finishes re-laying out rows flagged kDirtyRelayout:
    //    updates cache entries, bumps generation on relaid rows, clears dirty bits.
    static SystemResult commitRelayout(
        std::span<const float> avail_widths_,
        std::span<const float> avail_heights_,
        std::span<const U32> input_hashes_,
        std::span<LayoutCacheEntry> cache_,
        std::span<LayoutDirty<Provider, Dim>> dirty_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = cache_.size();
            if (!isSystemResultCountRepresentable(n) ||
                avail_widths_.size() != n || avail_heights_.size() != n ||
                input_hashes_.size() != n || dirty_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto count = static_cast<U32>(n);
            U32 committed = 0U;
            for (U32 i = 0U; i < count; ++i) {
                if ((dirty_[i].flags & kDirtyRelayout) != 0U) {
                    cache_[i] = {
                        .width_avail = avail_widths_[i],
                        .height_avail = avail_heights_[i],
                        .input_hash = input_hashes_[i],
                        .valid = 1U,
                    };
                    ++dirty_[i].generation;
                    ++committed;
                }
                dirty_[i].flags = kDirtyNone;
            }
            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = committed};
        }
    }
};

} // namespace Render2D::UI
