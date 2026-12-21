#pragma once

// Render2D::UI -- TextLayoutSystem: multi-line text layout for ONE text node.
//
// Turns a UTF-8 span + TextStyle + caller-resolved FontMetricsView into line
// boxes: greedy wrapping at break opportunities, explicit '\n', text-align x
// offsets, and the content measurement (line count / max width / height) the
// host feeds back into block layout (the measured height becomes the node's
// BoxSize -- the two-pass host flow documented in UI_DESIGN.md).
//
// Break opportunities (first cut, documented): after U+0020 SPACE (the space
// stays on the old line, trimmed from its width), and between any two
// codepoints >= U+2E80 (CJK -- per-character breaking). Words with no break
// opportunity that overflow are hard-broken at the box edge. white_space:
// Normal collapses leading spaces per line and wraps; NoWrap/Pre wrap only at
// '\n' (Pre keeps the spaces, Normal/NoWrap trim them). text-align: justify
// falls back to left. A trailing newline does NOT produce an extra empty
// line; empty input produces zero lines.
//
// Font metrics are DATA, not a callback (FontMetricsView in Typography.hpp):
// the host resolves its font runtime into per-codepoint advances; the system
// stays pure POD span->span with zero allocation.
//
// One text node per call -- the caller composes over rows, exactly like
// FlexLayoutSystem handles one container.

#include "Render2D/UI/Component/Typography.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

// One wrapped line: a byte slice of the input span plus its resolved width
// and text-align offset (relative to the box's left edge, px).
struct TextLine {
    U32   byte_offset;
    U32   byte_count;
    float width;
    float x_offset;
};

// Summary of a layout run: the measurement block layout needs, plus the
// first-baseline offset used for inline baseline alignment.
// min_content_width is the longest UNBREAKABLE segment (word, or single CJK
// codepoint; under NoWrap/Pre the longest line) -- the min-content intrinsic
// width LayoutSystem's decision-#31 pass 0 consumes. The max-content width is
// max_line_width of a no-wrap (available_width <= 0) measuring pass.
struct TextMetrics {
    U32   line_count;
    float max_line_width;
    float content_height;     // line_count * line_height
    float line_height;        // resolved
    float ascent;             // top of the box -> first baseline
    float min_content_width;  // longest unbreakable segment
};

template<class Provider, class Dim>
struct TextLayoutSystem {
    // Lay out one text node.
    //   utf8_             -> the node's text (caller resolves TextContent via TextBuffer)
    //   style_            -> resolved TextStyle (pixel_size, line_height, align,
    //                        white_space, letter_spacing consumed)
    //   metrics_          -> caller-resolved font metrics for style_.font_id/pixel_size
    //   available_width_  -> wrap width (the node's content box); <= 0 = no wrapping
    //   out_lines_        -> caller scratch, one TextLine per wrapped line
    //   out_metrics_      -> measurement summary (valid on Ok)
    static SystemResult layout(
        std::span<const char> utf8_,
        const TextStyle<Provider, Dim>& style_,
        const FontMetricsView& metrics_,
        float available_width_,
        std::span<TextLine> out_lines_,
        TextMetrics& out_metrics_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = utf8_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (n != 0U && utf8_.data() == nullptr) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (metrics_.advance_count != 0U && metrics_.advances == nullptr) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            const auto size = static_cast<U32>(n);
            const float line_height = style_.line_height > 0.F ? style_.line_height
                : (metrics_.line_gap > 0.F ? metrics_.line_gap : 1.2F * style_.pixel_size);
            const float ascent = metrics_.ascent > 0.F ? metrics_.ascent : 0.8F * style_.pixel_size;

            out_metrics_ = {.line_count = 0U, .max_line_width = 0.F,
                            .content_height = 0.F, .line_height = line_height, .ascent = ascent,
                            .min_content_width = 0.F};
            if (size == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }

            const char* const text = utf8_.data();
            const bool wraps = available_width_ > 0.F && style_.white_space == kWhiteSpaceNormal;
            const bool preserve = style_.white_space == kWhiteSpacePre;

            U32 line_count = 0U;
            float max_width = 0.F;
            U32 line_start = 0U;
            // Min-content tracking: the longest UNBREAKABLE segment. Break
            // opportunities exist only under white_space:Normal (after a space
            // run / after each CJK codepoint); NoWrap/Pre break only at '\n',
            // so there a segment is a whole line. A word hard-broken at the
            // box edge keeps accumulating across the lines it spans.
            const bool break_anywhere = style_.white_space == kWhiteSpaceNormal;
            float seg_width = 0.F;
            float min_content = 0.F;
            const auto close_seg = [&seg_width, &min_content]() noexcept {
                if (seg_width > min_content) { min_content = seg_width; }
                seg_width = 0.F;
            };
            while (line_start < size) {
                // Trim leading spaces of the line (Normal/NoWrap collapse).
                if (!preserve) {
                    while (line_start < size && text[line_start] == ' ') {
                        ++line_start;
                    }
                    if (line_start >= size) {
                        break;
                    }
                }

                // Walk one line: find its end and width. Spaces never trigger
                // an overflow break themselves -- a line may end in (trimmed)
                // spaces, matching CSS trailing-space hanging.
                U32 i = line_start;
                float width = 0.F;         // incl. pending trailing spaces
                float content_width = 0.F; // excl. trailing spaces
                U32 pend_emit = kNoBreak;  // line end if broken at the pending opportunity
                U32 pend_resume = kNoBreak; // where the next line would start
                float pend_width = 0.F;
                float pend_seg = 0.F; // seg_width snapshot: codepoints past the
                                      // opportunity are RE-WALKED on the next
                                      // line, so a break there must roll the
                                      // segment accumulator back
                U32 line_end = size;
                float line_width = 0.F;
                bool hard_break = false;
                while (i < size) {
                    const U32 cp_start = i;
                    const U32 cp = decodeUtf8(text, size, i); // advances i past cp
                    if (cp == '\n') {
                        close_seg();
                        line_end = cp_start;
                        line_width = content_width;
                        i = cp_start + 1U; // consume the newline for the next line
                        hard_break = true;
                        break;
                    }
                    const float w = advanceOf(metrics_, cp) + style_.letter_spacing;
                    if (wraps && cp != kSpace && width + w > available_width_) {
                        if (pend_resume != kNoBreak) {
                            line_end = pend_emit;
                            line_width = pend_width;
                            i = pend_resume;
                            seg_width = pend_seg; // the re-walked piece uncounts
                        } else if (cp_start > line_start) {
                            // no break opportunity: hard-break before this codepoint
                            line_end = cp_start;
                            line_width = content_width;
                            i = cp_start;
                        } else {
                            // a single codepoint wider than the box: emit it alone
                            // (must make progress); it IS consumed here
                            seg_width += w;
                            if (break_anywhere && cp >= 0x2E80U) { close_seg(); }
                            line_end = i;
                            line_width = w;
                        }
                        hard_break = true;
                        break;
                    }
                    width += w;
                    if (cp == kSpace) {
                        if (break_anywhere) { close_seg(); } else { seg_width += w; }
                        // Break opportunity after a space run: the emitted line
                        // ends BEFORE the run (spaces trimmed); the next line
                        // resumes after it. pend_resume == cp_start means the
                        // previous codepoint already ended a break point here
                        // (space run or CJK), so the run's start stays.
                        if (pend_resume != cp_start) {
                            pend_emit = cp_start;
                        }
                        pend_resume = i;
                        pend_width = content_width;
                        pend_seg = seg_width;
                    } else {
                        content_width = width;
                        seg_width += w;
                        if (break_anywhere && cp >= 0x2E80U) { close_seg(); }
                        if (cp >= 0x2E80U) {
                            // CJK: per-character break opportunity
                            pend_emit = i;
                            pend_resume = i;
                            pend_width = width;
                            pend_seg = seg_width;
                        }
                    }
                }
                if (!hard_break) {
                    line_end = size;
                    line_width = content_width;
                }

                if (line_count >= out_lines_.size()) {
                    return {.code = SystemStatusCode::InsufficientCapacity, .read_count = 0U,
                            .write_count = line_count};
                }
                float x_offset = 0.F;
                if (available_width_ > 0.F) {
                    if (style_.align == kTextAlignCenter) {
                        x_offset = (available_width_ - line_width) * 0.5F;
                    } else if (style_.align == kTextAlignRight) {
                        x_offset = available_width_ - line_width;
                    } // left / justify-as-left: 0
                }
                out_lines_[line_count] = {.byte_offset = line_start, .byte_count = line_end - line_start,
                                          .width = line_width, .x_offset = x_offset};
                ++line_count;
                if (line_width > max_width) {
                    max_width = line_width;
                }
                line_start = i;
            }

            close_seg(); // the final segment has no trailing break opportunity
            out_metrics_.line_count = line_count;
            out_metrics_.max_line_width = max_width;
            out_metrics_.content_height = static_cast<float>(line_count) * line_height;
            out_metrics_.min_content_width = min_content;
            return {.code = SystemStatusCode::Ok, .read_count = size, .write_count = line_count};
        }
    }

private:
    static constexpr U32 kNoBreak = 0xFFFFFFFFU;
    static constexpr U32 kSpace = 0x20U;

    static float advanceOf(const FontMetricsView& metrics_, U32 codepoint_) noexcept
    {
        return codepoint_ < metrics_.advance_count ? metrics_.advances[codepoint_]
                                                   : metrics_.fallback_advance;
    }

    // Decode one UTF-8 codepoint, advancing io_index_ past it. Malformed input
    // yields U+FFFD and advances one byte (never stalls, never overruns).
    static U32 decodeUtf8(const char* text_, U32 size_, U32& io_index_) noexcept
    {
        const auto b0 = static_cast<U8>(text_[io_index_]);
        if (b0 < 0x80U) {
            ++io_index_;
            return b0;
        }
        U32 cp;
        U32 extra;
        if ((b0 & 0xE0U) == 0xC0U)      { cp = b0 & 0x1FU; extra = 1U; }
        else if ((b0 & 0xF0U) == 0xE0U) { cp = b0 & 0x0FU; extra = 2U; }
        else if ((b0 & 0xF8U) == 0xF0U) { cp = b0 & 0x07U; extra = 3U; }
        else { ++io_index_; return 0xFFFDU; }
        if (io_index_ + extra >= size_) {
            io_index_ = size_;
            return 0xFFFDU;
        }
        for (U32 k = 1U; k <= extra; ++k) {
            const auto bk = static_cast<U8>(text_[io_index_ + k]);
            if ((bk & 0xC0U) != 0x80U) {
                ++io_index_;
                return 0xFFFDU;
            }
            cp = (cp << 6U) | (bk & 0x3FU);
        }
        io_index_ += extra + 1U;
        return cp;
    }
};

} // namespace Render2D::UI
