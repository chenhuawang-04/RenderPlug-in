#pragma once

// Render2D::UI -- IfcLayoutSystem: full Inline Formatting Context (IFC) layout
// over a mixed stream of UTF-8 text runs, atomic inline-level boxes (icons,
// inline-block subtrees), and non-replaced inline boxes (<span> with
// padding/border/margin).
//
// Scope (UI_DESIGN.md decision #35):
//   * True cross-item line breaking: text runs fragment around atomic boxes
//     and inline boxes in one continuous flow (unlike the atomic-only
//     InlineLayoutSystem, where text must be pre-split per line).
//   * Break opportunities: after space runs and CJK codepoints (>= U+2E80)
//     under white_space:Normal, before/after every atomic box, and at explicit
//     '\n'. Contiguous chunks from the same text item on the same line coalesce
//     into one IfcFragment; trailing spaces at line wrap are trimmed (unless
//     white_space:Pre).
//   * Non-replaced inline boxes (kIfcItemInlineStart..kIfcItemInlineEnd, up to
//     kIfcMaxInlineDepth = 16 nested levels): CSS box-decoration-break:slice --
//     left margin/border/padding apply on the first fragment only, right
//     padding/border/margin on the last fragment only; an inline box that wraps
//     before its first content moves cleanly to the next line without leaving
//     an empty stub. Vertical padding/border size the emitted kIfcFragInlineBox
//     visual rect without growing line-box height (CSS 2.1 §10.6.1).
//   * CSS 2.1 §10.8.1 strut line-height model: every non-empty line starts
//     from container.strut_line_height / strut_ascent; text fragments apply
//     CSS half-leading around their font em-box; baseline-aligned atomic boxes
//     include vertical margins above/below the baseline; top/middle/bottom
//     aligned atomic boxes align inside the resolved line box.
//   * text-align: Left / Center / Right (Justify falls back to Left, matching
//     TextLayoutSystem).
//   * Zero allocation: all outputs live in caller-owned out_fragments_ and
//     out_lines_ spans; InsufficientCapacity is returned if either fills up.

#include "Render2D/UI/Component/Inline.hpp"
#include "Render2D/UI/Component/Typography.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct IfcLayoutSystem {
    static SystemResult layout(
        IfcContainer container_,
        std::span<const char> utf8_,
        std::span<const IfcItem> items_,
        std::span<const TextStyle<Provider, Dim>> styles_,
        std::span<const FontMetricsView> fonts_,
        std::span<IfcFragment> out_fragments_,
        std::span<IfcLineBox> out_lines_,
        IfcMetrics& out_metrics_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            out_metrics_ = {.line_count = 0U, .fragment_count = 0U, .max_line_width = 0.F,
                            .content_height = 0.F, .first_baseline = 0.F};

            if (container_.width < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (!isSystemResultCountRepresentable(items_.size()) ||
                !isSystemResultCountRepresentable(utf8_.size())) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if ((!utf8_.empty() && utf8_.data() == nullptr) ||
                (!items_.empty() && items_.data() == nullptr) ||
                (!styles_.empty() && styles_.data() == nullptr) ||
                (!fonts_.empty() && fonts_.data() == nullptr)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto item_count = static_cast<U32>(items_.size());
            if (item_count == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }

            // Pre-validate item kinds, indices, UTF-8 slices, and inline nesting.
            U32 check_depth = 0U;
            for (U32 i = 0U; i < item_count; ++i) {
                const IfcItem& it = items_[i];
                if (it.kind == kIfcItemText) {
                    if (it.byte_offset > utf8_.size() || it.byte_count > utf8_.size() - it.byte_offset ||
                        it.style_index >= styles_.size() || it.font_index >= fonts_.size()) {
                        return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                    }
                    const FontMetricsView& fm = fonts_[it.font_index];
                    if (fm.advance_count != 0U && fm.advances == nullptr) {
                        return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                    }
                } else if (it.kind == kIfcItemAtomic) {
                    if (it.width < 0.F || it.height < 0.F) {
                        return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                    }
                } else if (it.kind == kIfcItemInlineStart) {
                    if (check_depth >= kIfcMaxInlineDepth ||
                        it.style_index >= styles_.size() || it.font_index >= fonts_.size()) {
                        return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                    }
                    ++check_depth;
                } else if (it.kind == kIfcItemInlineEnd) {
                    if (check_depth == 0U) {
                        return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                    }
                    --check_depth;
                } else {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                }
            }
            if (check_depth != 0U) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            struct InlineFrame {
                U32   item_index;
                float start_x;
                float left_margin;
                float left_edge; // border_left + padding_left
                bool  started_ever;
                bool  open_on_line;
            };

            InlineFrame stack[kIfcMaxInlineDepth]{};
            U32 depth = 0U;

            U32 frag_count = 0U;
            U32 line_count = 0U;
            U32 line_frag_begin = 0U;
            float line_top = container_.world_y;
            float max_line_w = 0.F;
            float first_baseline = 0.F;
            float x = 0.F;
            bool line_has_content = false;
            U32 trailing_space_frag = kNoIndex;
            U32 trailing_space_bytes = 0U;
            float trailing_space_w = 0.F;

            const auto push_fragment = [&](const IfcFragment& frag_) noexcept -> bool {
                if (frag_count >= out_fragments_.size()) {
                    return false;
                }
                out_fragments_[frag_count] = frag_;
                ++frag_count;
                return true;
            };

            const auto pending_open_width = [&]() noexcept -> float {
                float w = 0.F;
                for (U32 d = 0U; d < depth; ++d) {
                    if (!stack[d].started_ever) {
                        w += stack[d].left_margin + stack[d].left_edge;
                    }
                }
                return w;
            };

            const auto activate_open_frames = [&]() noexcept {
                for (U32 d = 0U; d < depth; ++d) {
                    if (!stack[d].started_ever) {
                        x += stack[d].left_margin;
                        stack[d].start_x = x;
                        x += stack[d].left_edge;
                        stack[d].started_ever = true;
                        stack[d].open_on_line = true;
                    } else if (!stack[d].open_on_line) {
                        stack[d].start_x = x;
                        stack[d].open_on_line = true;
                    }
                }
            };

            const auto inline_box_metrics = [&](const IfcItem& it_, float& out_h_, float& out_asc_) noexcept {
                const TextStyle<Provider, Dim>& st = styles_[it_.style_index];
                const FontMetricsView& fm = fonts_[it_.font_index];
                const float font_asc = fm.ascent > 0.F ? fm.ascent : 0.8F * st.pixel_size;
                out_asc_ = font_asc + it_.border_top + it_.padding_top;
                out_h_ = st.pixel_size + it_.padding_top + it_.padding_bottom + it_.border_top + it_.border_bottom;
            };

            const auto commit_line = [&](bool allow_empty_) noexcept -> bool {
                if (!line_has_content && !allow_empty_) {
                    return true;
                }
                // Trim trailing hangable spaces at line end.
                float trimmed_x = x;
                if (trailing_space_bytes > 0U && trailing_space_frag != kNoIndex &&
                    trailing_space_frag >= line_frag_begin && trailing_space_frag < frag_count) {
                    IfcFragment& tf = out_fragments_[trailing_space_frag];
                    tf.byte_count -= trailing_space_bytes;
                    tf.width -= trailing_space_w;
                    if (tf.width < 0.F) { tf.width = 0.F; }
                    trimmed_x -= trailing_space_w;
                    if (trimmed_x < 0.F) { trimmed_x = 0.F; }
                    if (tf.byte_count == 0U && trailing_space_frag + 1U == frag_count) {
                        --frag_count;
                    }
                }

                // Emit sliced inline-box fragments for any inline boxes still open across the wrap.
                for (U32 d = 0U; d < depth; ++d) {
                    if (stack[d].open_on_line) {
                        const IfcItem& it = items_[stack[d].item_index];
                        float ib_h = 0.F;
                        float ib_asc = 0.F;
                        inline_box_metrics(it, ib_h, ib_asc);
                        const float span_w = trimmed_x > stack[d].start_x ? trimmed_x - stack[d].start_x : 0.F;
                        if (!push_fragment({.kind = kIfcFragInlineBox,
                                            .item_index = stack[d].item_index,
                                            .source_id = it.source_id,
                                            .line_index = line_count,
                                            .byte_offset = 0U,
                                            .byte_count = 0U,
                                            .x = stack[d].start_x,
                                            .y = 0.F,
                                            .width = span_w,
                                            .height = ib_h,
                                            .ascent = ib_asc})) {
                            return false;
                        }
                        stack[d].open_on_line = false;
                        stack[d].start_x = 0.F;
                    }
                }

                if (line_count >= out_lines_.size()) {
                    return false;
                }

                // Resolve line height + baseline using CSS 2.1 §10.8.1 strut model.
                float max_above = 0.F;
                float max_below = 0.F;
                if (container_.strut_line_height > 0.F) {
                    const float strut_asc = container_.strut_ascent > 0.F
                        ? container_.strut_ascent
                        : 0.8F * container_.strut_line_height;
                    max_above = strut_asc;
                    max_below = container_.strut_line_height - strut_asc;
                    if (max_below < 0.F) { max_below = 0.F; }
                }
                float max_non_baseline_h = 0.F;
                for (U32 f = line_frag_begin; f < frag_count; ++f) {
                    const IfcFragment& frag = out_fragments_[f];
                    if (frag.kind == kIfcFragText) {
                        const float above = frag.ascent;
                        const float below = frag.height - frag.ascent;
                        if (above > max_above) { max_above = above; }
                        if (below > max_below) { max_below = below; }
                    } else if (frag.kind == kIfcFragAtomic) {
                        const IfcItem& it = items_[frag.item_index];
                        if (it.vertical_align == kVerticalAlignBaseline) {
                            const float above = it.margin_top + frag.ascent;
                            const float below = (frag.height - frag.ascent) + it.margin_bottom;
                            if (above > max_above) { max_above = above; }
                            if (below > max_below) { max_below = below; }
                        } else {
                            const float outer_h = it.margin_top + frag.height + it.margin_bottom;
                            if (outer_h > max_non_baseline_h) { max_non_baseline_h = outer_h; }
                        }
                    }
                }

                float line_h = max_above + max_below;
                if (max_non_baseline_h > line_h) { line_h = max_non_baseline_h; }
                const float baseline = max_above;

                float align_shift = 0.F;
                if (container_.width > 0.F) {
                    if (container_.text_align == kTextAlignCenter) {
                        align_shift = (container_.width - trimmed_x) * 0.5F;
                    } else if (container_.text_align == kTextAlignRight) {
                        align_shift = container_.width - trimmed_x;
                    }
                }

                for (U32 f = line_frag_begin; f < frag_count; ++f) {
                    IfcFragment& frag = out_fragments_[f];
                    frag.line_index = line_count;
                    frag.x += container_.world_x + align_shift;
                    if (frag.kind == kIfcFragText || frag.kind == kIfcFragInlineBox) {
                        frag.y = line_top + baseline - frag.ascent;
                    } else { // kIfcFragAtomic
                        const IfcItem& it = items_[frag.item_index];
                        if (it.vertical_align == kVerticalAlignBaseline) {
                            frag.y = line_top + baseline - frag.ascent;
                        } else if (it.vertical_align == kVerticalAlignTop) {
                            frag.y = line_top + it.margin_top;
                        } else if (it.vertical_align == kVerticalAlignMiddle) {
                            const float outer_h = it.margin_top + frag.height + it.margin_bottom;
                            frag.y = line_top + it.margin_top + (line_h - outer_h) * 0.5F;
                        } else { // kVerticalAlignBottom
                            frag.y = line_top + line_h - frag.height - it.margin_bottom;
                        }
                    }
                }

                out_lines_[line_count] = {
                    .first_fragment = line_frag_begin,
                    .fragment_count = frag_count - line_frag_begin,
                    .x = container_.world_x + align_shift,
                    .y = line_top,
                    .width = trimmed_x,
                    .height = line_h,
                    .baseline = baseline,
                };
                if (line_count == 0U) {
                    first_baseline = baseline;
                }
                if (trimmed_x > max_line_w) {
                    max_line_w = trimmed_x;
                }
                ++line_count;
                line_top += line_h;
                line_frag_begin = frag_count;
                x = 0.F;
                line_has_content = false;
                trailing_space_frag = kNoIndex;
                trailing_space_bytes = 0U;
                trailing_space_w = 0.F;
                return true;
            };

            const auto append_text_chunk = [&](U32 item_idx_, U32 chunk_off_, U32 chunk_len_,
                                               float chunk_w_, float text_lh_, float text_asc_,
                                               bool is_space_) noexcept -> bool {
                const IfcItem& it = items_[item_idx_];
                const float start_x = x;
                x += chunk_w_;
                line_has_content = true;

                // Coalesce contiguous chunks of the same text item on the same line.
                if (frag_count > line_frag_begin) {
                    IfcFragment& prev = out_fragments_[frag_count - 1U];
                    if (prev.kind == kIfcFragText && prev.item_index == item_idx_ &&
                        prev.byte_offset + prev.byte_count == chunk_off_) {
                        prev.byte_count += chunk_len_;
                        prev.width += chunk_w_;
                        if (is_space_) {
                            if (trailing_space_frag != frag_count - 1U) {
                                trailing_space_frag = frag_count - 1U;
                                trailing_space_bytes = 0U;
                                trailing_space_w = 0.F;
                            }
                            trailing_space_bytes += chunk_len_;
                            trailing_space_w += chunk_w_;
                        } else {
                            trailing_space_frag = kNoIndex;
                            trailing_space_bytes = 0U;
                            trailing_space_w = 0.F;
                        }
                        return true;
                    }
                }

                if (!push_fragment({.kind = kIfcFragText,
                                    .item_index = item_idx_,
                                    .source_id = it.source_id,
                                    .line_index = line_count,
                                    .byte_offset = chunk_off_,
                                    .byte_count = chunk_len_,
                                    .x = start_x,
                                    .y = 0.F,
                                    .width = chunk_w_,
                                    .height = text_lh_,
                                    .ascent = text_asc_})) {
                    return false;
                }
                if (is_space_) {
                    trailing_space_frag = frag_count - 1U;
                    trailing_space_bytes = chunk_len_;
                    trailing_space_w = chunk_w_;
                } else {
                    trailing_space_frag = kNoIndex;
                    trailing_space_bytes = 0U;
                    trailing_space_w = 0.F;
                }
                return true;
            };

            const char* const text_buf = utf8_.data();
            for (U32 item_idx = 0U; item_idx < item_count; ++item_idx) {
                const IfcItem& it = items_[item_idx];
                if (it.kind == kIfcItemInlineStart) {
                    stack[depth] = {
                        .item_index = item_idx,
                        .start_x = 0.F,
                        .left_margin = it.margin_left,
                        .left_edge = it.border_left + it.padding_left,
                        .started_ever = false,
                        .open_on_line = false,
                    };
                    ++depth;
                } else if (it.kind == kIfcItemInlineEnd) {
                    --depth;
                    InlineFrame& frame = stack[depth];
                    const IfcItem& open_it = items_[frame.item_index];
                    if (!frame.started_ever) {
                        // Empty inline box: open it on the current line.
                        x += frame.left_margin;
                        frame.start_x = x;
                        x += frame.left_edge;
                        frame.started_ever = true;
                        frame.open_on_line = true;
                    } else if (!frame.open_on_line) {
                        frame.start_x = x;
                        frame.open_on_line = true;
                    }
                    const float right_edge = open_it.padding_right + open_it.border_right;
                    x += right_edge;
                    const float end_x = x;
                    float ib_h = 0.F;
                    float ib_asc = 0.F;
                    inline_box_metrics(open_it, ib_h, ib_asc);
                    if (!push_fragment({.kind = kIfcFragInlineBox,
                                        .item_index = frame.item_index,
                                        .source_id = open_it.source_id,
                                        .line_index = line_count,
                                        .byte_offset = 0U,
                                        .byte_count = 0U,
                                        .x = frame.start_x,
                                        .y = 0.F,
                                        .width = end_x > frame.start_x ? end_x - frame.start_x : 0.F,
                                        .height = ib_h,
                                        .ascent = ib_asc})) {
                        return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                    }
                    x += open_it.margin_right;
                    if (frame.left_edge > 0.F || right_edge > 0.F || frame.left_margin != 0.F || open_it.margin_right != 0.F) {
                        line_has_content = true;
                        trailing_space_frag = kNoIndex;
                        trailing_space_bytes = 0U;
                        trailing_space_w = 0.F;
                    }
                } else if (it.kind == kIfcItemAtomic) {
                    const float outer_w = it.margin_left + it.width + it.margin_right;
                    const float open_w = pending_open_width();
                    if (container_.width > 0.F && line_has_content && x + open_w + outer_w > container_.width) {
                        if (!commit_line(false)) {
                            return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                        }
                    }
                    activate_open_frames();
                    const float box_x = x + it.margin_left;
                    x += outer_w;
                    line_has_content = true;
                    trailing_space_frag = kNoIndex;
                    trailing_space_bytes = 0U;
                    trailing_space_w = 0.F;
                    if (!push_fragment({.kind = kIfcFragAtomic,
                                        .item_index = item_idx,
                                        .source_id = it.source_id,
                                        .line_index = line_count,
                                        .byte_offset = 0U,
                                        .byte_count = 0U,
                                        .x = box_x,
                                        .y = 0.F,
                                        .width = it.width,
                                        .height = it.height,
                                        .ascent = it.ascent})) {
                        return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                    }
                } else { // kIfcItemText
                    const TextStyle<Provider, Dim>& st = styles_[it.style_index];
                    const FontMetricsView& fm = fonts_[it.font_index];
                    const float text_lh = st.line_height > 0.F ? st.line_height
                        : (fm.line_gap > 0.F ? fm.line_gap : 1.2F * st.pixel_size);
                    const float font_asc = fm.ascent > 0.F ? fm.ascent : 0.8F * st.pixel_size;
                    const float half_leading = (text_lh - st.pixel_size) * 0.5F;
                    const float text_asc = half_leading + font_asc;
                    const bool wraps = container_.width > 0.F && st.white_space == kWhiteSpaceNormal;
                    const bool preserve = st.white_space == kWhiteSpacePre;

                    U32 pos = it.byte_offset;
                    const U32 end = it.byte_offset + it.byte_count;
                    while (pos < end) {
                        const U32 cp_start = pos;
                        U32 next_pos = pos;
                        const U32 cp = decodeUtf8(text_buf, end, next_pos);

                        // Explicit newline: commit current line (even if empty when preceded by content/newline).
                        if (cp == '\n') {
                            if (!commit_line(true)) {
                                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                            }
                            pos = next_pos;
                            continue;
                        }

                        // Space run.
                        if (cp == kSpace) {
                            if (!preserve && !line_has_content) {
                                // Collapse leading spaces at start of line.
                                pos = next_pos;
                                continue;
                            }
                            const float sp_w = advanceOf(fm, cp) + st.letter_spacing;
                            activate_open_frames();
                            if (!append_text_chunk(item_idx, cp_start, next_pos - cp_start,
                                                   sp_w, text_lh, text_asc, !preserve)) {
                                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                            }
                            pos = next_pos;
                            continue;
                        }

                        // CJK codepoint: single breakable character under Normal.
                        if (wraps && cp >= 0x2E80U) {
                            const float cw = advanceOf(fm, cp) + st.letter_spacing;
                            const float open_w = pending_open_width();
                            if (line_has_content && x + open_w + cw > container_.width) {
                                if (!commit_line(false)) {
                                    return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                                }
                            }
                            activate_open_frames();
                            if (!append_text_chunk(item_idx, cp_start, next_pos - cp_start,
                                                   cw, text_lh, text_asc, false)) {
                                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                            }
                            pos = next_pos;
                            continue;
                        }

                        // Word / non-CJK unbreakable run (under NoWrap/Pre, runs until '\n' or end).
                        U32 run_end = next_pos;
                        float run_w = advanceOf(fm, cp) + st.letter_spacing;
                        while (run_end < end) {
                            U32 peek = run_end;
                            const U32 next_cp = decodeUtf8(text_buf, end, peek);
                            if (next_cp == '\n') { break; }
                            if (wraps && (next_cp == kSpace || next_cp >= 0x2E80U)) { break; }
                            if (!wraps && next_cp == kSpace) { break; }
                            run_w += advanceOf(fm, next_cp) + st.letter_spacing;
                            run_end = peek;
                        }

                        const float open_w = pending_open_width();
                        if (wraps && line_has_content && x + open_w + run_w > container_.width) {
                            if (!commit_line(false)) {
                                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                            }
                        }

                        // If the single word still exceeds container width on a fresh line, hard-break by codepoint.
                        if (wraps && x + pending_open_width() + run_w > container_.width) {
                            activate_open_frames();
                            U32 piece_start = cp_start;
                            U32 cursor = cp_start;
                            float piece_w = 0.F;
                            while (cursor < run_end) {
                                U32 step = cursor;
                                const U32 c = decodeUtf8(text_buf, run_end, step);
                                const float cw = advanceOf(fm, c) + st.letter_spacing;
                                if (cursor > piece_start && x + piece_w + cw > container_.width) {
                                    if (!append_text_chunk(item_idx, piece_start, cursor - piece_start,
                                                           piece_w, text_lh, text_asc, false) ||
                                        !commit_line(false)) {
                                        return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                                    }
                                    activate_open_frames();
                                    piece_start = cursor;
                                    piece_w = 0.F;
                                }
                                piece_w += cw;
                                cursor = step;
                            }
                            if (cursor > piece_start) {
                                if (!append_text_chunk(item_idx, piece_start, cursor - piece_start,
                                                       piece_w, text_lh, text_asc, false)) {
                                    return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                                }
                            }
                        } else {
                            activate_open_frames();
                            if (!append_text_chunk(item_idx, cp_start, run_end - cp_start,
                                                   run_w, text_lh, text_asc, false)) {
                                return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                            }
                        }
                        pos = run_end;
                    }
                }
            }

            if (line_has_content) {
                if (!commit_line(false)) {
                    return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U, .write_count = frag_count};
                }
            }

            out_metrics_ = {
                .line_count = line_count,
                .fragment_count = frag_count,
                .max_line_width = max_line_w,
                .content_height = line_top - container_.world_y,
                .first_baseline = first_baseline,
            };
            return {.code = SystemStatusCode::Ok, .read_count = item_count, .write_count = frag_count};
        }
    }

private:
    static constexpr U32 kNoIndex = 0xFFFFFFFFU;
    static constexpr U32 kSpace = 0x20U;

    static float advanceOf(const FontMetricsView& metrics_, U32 codepoint_) noexcept
    {
        return codepoint_ < metrics_.advance_count ? metrics_.advances[codepoint_]
                                                   : metrics_.fallback_advance;
    }

    static U32 decodeUtf8(const char* data_, U32 size_, U32& io_index_) noexcept
    {
        const auto b0 = static_cast<U8>(data_[io_index_]);
        if (b0 < 0x80U) {
            ++io_index_;
            return b0;
        }
        if ((b0 & 0xE0U) == 0xC0U && io_index_ + 1U < size_) {
            const auto b1 = static_cast<U8>(data_[io_index_ + 1U]);
            if ((b1 & 0xC0U) == 0x80U) {
                io_index_ += 2U;
                return (static_cast<U32>(b0 & 0x1FU) << 6U) | static_cast<U32>(b1 & 0x3FU);
            }
        } else if ((b0 & 0xF0U) == 0xE0U && io_index_ + 2U < size_) {
            const auto b1 = static_cast<U8>(data_[io_index_ + 1U]);
            const auto b2 = static_cast<U8>(data_[io_index_ + 2U]);
            if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U) {
                io_index_ += 3U;
                return (static_cast<U32>(b0 & 0x0FU) << 12U) |
                       (static_cast<U32>(b1 & 0x3FU) << 6U) |
                       static_cast<U32>(b2 & 0x3FU);
            }
        } else if ((b0 & 0xF8U) == 0xF0U && io_index_ + 3U < size_) {
            const auto b1 = static_cast<U8>(data_[io_index_ + 1U]);
            const auto b2 = static_cast<U8>(data_[io_index_ + 2U]);
            const auto b3 = static_cast<U8>(data_[io_index_ + 3U]);
            if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U) {
                io_index_ += 4U;
                return (static_cast<U32>(b0 & 0x07U) << 18U) |
                       (static_cast<U32>(b1 & 0x3FU) << 12U) |
                       (static_cast<U32>(b2 & 0x3FU) << 6U) |
                       static_cast<U32>(b3 & 0x3FU);
            }
        }
        ++io_index_;
        return 0xFFFDU;
    }
};

} // namespace Render2D::UI
