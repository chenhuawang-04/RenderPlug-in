#pragma once

// Render2D::UI -- FontMatchSystem & AdvancedTextLayoutSystem (decision #36):
//   1. FontMatchSystem: CSS Fonts 4 §5.2 font-style & font-weight matching plus
//      codepoint-range fallback-chain resolution over caller-owned face catalogs.
//   2. AdvancedTextLayoutSystem:
//      * UAX #14 core line breaking: non-breaking glue (GL: NBSP/WJ), line-start
//        prohibited punctuation/kinsoku (CL/CP/EX/IS/NS), line-end prohibited
//        opening punctuation (OP), hyphen break-after (HY/BA), CJK ID breaking.
//      * CSS word-break (Normal / BreakAll / KeepAll), hyphens (None / Manual
//        at U+00AD soft hyphen, zero-width unless broken -> adds '-' width &
//        kTextLineFlagHyphenated), text-overflow: ellipsis (NoWrap single-line
//        or multi-line max_lines clamping -> kTextLineFlagEllipsized).
//      * Kerning pairs on the codepoint path (layoutAdvanced), and a full
//        HarfBuzz-level shaped-glyph wrapping path (layoutShaped) that wraps
//        pre-shaped ShapedGlyph runs (kerning, ligatures, multi-font fallback)
//        strictly on cluster boundaries.
//
// Zero allocation, pure POD spans, lean-safe (no FreeType/HarfBuzz/Vulkan
// headers pulled into UI.hpp -- the host shaper fills ShapedGlyph / catalog).

#include "Render2D/UI/Component/Typography.hpp"
#include "Render2D/UI/System/TextLayoutSystem.hpp" // reuses TextMetrics

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct FontMatchSystem {
    // Match the best face in catalog_ for ONE family_id, desired weight/style,
    // and codepoint (CSS Fonts 4 §5.2). Returns true if a covering face exists.
    static bool matchFace(
        U32 family_id_,
        U32 desired_weight_,
        U32 desired_style_,
        U32 codepoint_,
        std::span<const FontFaceDescriptor> catalog_,
        U32& out_font_id_) noexcept
    {
        bool found = false;
        U32 best_style_rank = 0xFFFFFFFFU;
        U32 best_weight_tier = 0xFFFFFFFFU;
        U32 best_weight_dist = 0xFFFFFFFFU;
        U32 best_id = 0U;

        const U32 w = desired_weight_ == 0U ? 400U : desired_weight_;
        for (Usize i = 0U; i < catalog_.size(); ++i) {
            const FontFaceDescriptor& f = catalog_[i];
            if (f.family_id != family_id_) { continue; }
            if (!coversCodepoint(f, codepoint_)) { continue; }

            const U32 sr = styleRank(desired_style_, f.style);
            U32 wt = 0U;
            U32 wd = 0U;
            weightScore(w, f.weight, wt, wd);

            if (!found || sr < best_style_rank ||
                (sr == best_style_rank && (wt < best_weight_tier ||
                 (wt == best_weight_tier && wd < best_weight_dist)))) {
                found = true;
                best_style_rank = sr;
                best_weight_tier = wt;
                best_weight_dist = wd;
                best_id = f.font_id;
            }
        }
        out_font_id_ = best_id;
        return found;
    }

    // Walk a CSS font-family fallback chain in priority order; returns the
    // first family that provides a face covering codepoint_.
    static SystemResult matchFallbackChain(
        std::span<const U32> family_chain_,
        U32 desired_weight_,
        U32 desired_style_,
        U32 codepoint_,
        std::span<const FontFaceDescriptor> catalog_,
        U32& out_font_id_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            out_font_id_ = 0U;
            if ((!family_chain_.empty() && family_chain_.data() == nullptr) ||
                (!catalog_.empty() && catalog_.data() == nullptr)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            for (Usize i = 0U; i < family_chain_.size(); ++i) {
                if (matchFace(family_chain_[i], desired_weight_, desired_style_, codepoint_, catalog_, out_font_id_)) {
                    return {.code = SystemStatusCode::Ok,
                            .read_count = static_cast<U32>(i + 1U),
                            .write_count = 1U};
                }
            }
            return {.code = SystemStatusCode::Ok,
                    .read_count = static_cast<U32>(family_chain_.size()),
                    .write_count = 0U};
        }
    }

private:
    static bool coversCodepoint(const FontFaceDescriptor& face_, U32 cp_) noexcept
    {
        if (face_.codepoint_min == 0U && face_.codepoint_max == 0U) {
            return true;
        }
        return cp_ >= face_.codepoint_min && cp_ <= face_.codepoint_max;
    }

    static U32 styleRank(U32 desired_, U32 actual_) noexcept
    {
        if (desired_ == actual_) { return 0U; }
        if (desired_ == kFontStyleItalic) { return actual_ == kFontStyleOblique ? 1U : 2U; }
        if (desired_ == kFontStyleOblique) { return actual_ == kFontStyleItalic ? 1U : 2U; }
        return actual_ == kFontStyleOblique ? 1U : 2U; // desired Normal
    }

    // CSS Fonts 4 §5.2 weight matching order.
    static void weightScore(U32 desired_, U32 actual_, U32& out_tier_, U32& out_dist_) noexcept
    {
        if (actual_ == desired_) {
            out_tier_ = 0U;
            out_dist_ = 0U;
            return;
        }
        if (desired_ >= 400U && desired_ <= 500U) {
            if (actual_ > desired_ && actual_ <= 500U) {
                out_tier_ = 1U;
                out_dist_ = actual_ - desired_;
            } else if (actual_ < desired_) {
                out_tier_ = 2U;
                out_dist_ = desired_ - actual_;
            } else {
                out_tier_ = 3U;
                out_dist_ = actual_ - desired_;
            }
        } else if (desired_ < 400U) {
            if (actual_ < desired_) {
                out_tier_ = 1U;
                out_dist_ = desired_ - actual_;
            } else {
                out_tier_ = 2U;
                out_dist_ = actual_ - desired_;
            }
        } else { // desired > 500
            if (actual_ > desired_) {
                out_tier_ = 1U;
                out_dist_ = actual_ - desired_;
            } else {
                out_tier_ = 2U;
                out_dist_ = desired_ - actual_;
            }
        }
    }
};

template<class Provider, class Dim>
struct AdvancedTextLayoutSystem {
    // Public UAX #14 helper: true if a line break is permitted between prev_cp_
    // and next_cp_ under word_break_ (kWordBreak*).
    static bool canBreakBetween(U32 prev_cp_, U32 next_cp_, U32 word_break_) noexcept
    {
        if (isGlue(prev_cp_) || isGlue(next_cp_)) {
            return false; // LB12 / LB12a: NBSP / WJ never break on either side
        }
        if (isLineEndProhibited(prev_cp_)) {
            return false; // LB14: opening brackets/quotes stay with next char
        }
        if (isLineStartProhibited(next_cp_)) {
            return false; // LB13: closing punctuation/kinsoku stay with prev char
        }
        if (prev_cp_ == kSpace) {
            return true; // LB18: break after space
        }
        if (isHyphenBreakAfter(prev_cp_)) {
            // Keep negative numbers like "-5" together; break hyphenated words.
            return !(next_cp_ >= '0' && next_cp_ <= '9');
        }
        if (word_break_ == kWordBreakBreakAll) {
            return true;
        }
        if (word_break_ == kWordBreakKeepAll) {
            return false;
        }
        return isCjkIdeograph(prev_cp_) || isCjkIdeograph(next_cp_);
    }

    // Codepoint-based advanced layout: UAX #14 rules, word-break, soft-hyphen
    // manual hyphenation, kerning pairs, max_lines + text-overflow: ellipsis.
    static SystemResult layoutAdvanced(
        std::span<const char> utf8_,
        const TextStyle<Provider, Dim>& style_,
        const FontMetricsView& metrics_,
        float available_width_,
        const TextLayoutOptions& options_,
        std::span<AdvancedTextLine> out_lines_,
        TextMetrics& out_metrics_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = utf8_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if ((n != 0U && utf8_.data() == nullptr) ||
                (metrics_.advance_count != 0U && metrics_.advances == nullptr) ||
                (options_.kerning_count != 0U && options_.kerning_pairs == nullptr)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto size = static_cast<U32>(n);
            const float line_height = style_.line_height > 0.F ? style_.line_height
                : (metrics_.line_gap > 0.F ? metrics_.line_gap : 1.2F * style_.pixel_size);
            const float ascent = metrics_.ascent > 0.F ? metrics_.ascent : 0.8F * style_.pixel_size;
            out_metrics_ = {.line_count = 0U, .max_line_width = 0.F, .content_height = 0.F,
                            .line_height = line_height, .ascent = ascent, .min_content_width = 0.F};
            if (size == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }

            const char* const text = utf8_.data();
            const bool wraps = available_width_ > 0.F && style_.white_space == kWhiteSpaceNormal;
            const bool preserve = style_.white_space == kWhiteSpacePre;
            const bool want_ellipsis = available_width_ > 0.F && style_.overflow == kTextOverflowEllipsis;
            const bool manual_hyphens = options_.hyphens == kHyphensManual;
            const float hyphen_w = advanceOf(metrics_, '-') + style_.letter_spacing;
            const float ellipsis_w = options_.ellipsis_width > 0.F
                ? options_.ellipsis_width
                : 3.F * (advanceOf(metrics_, '.') + style_.letter_spacing);

            U32 line_count = 0U;
            float max_width = 0.F;
            U32 line_start = 0U;

            while (line_start < size) {
                if (!preserve) {
                    while (line_start < size && text[line_start] == ' ') {
                        ++line_start;
                    }
                    if (line_start >= size) {
                        break;
                    }
                }

                const bool is_last_allowed_line =
                    (options_.max_lines > 0U && line_count + 1U == options_.max_lines) ||
                    (style_.white_space == kWhiteSpaceNoWrap && want_ellipsis);

                U32 i = line_start;
                float width = 0.F;         // incl. pending trailing spaces
                float content_width = 0.F; // excl. trailing spaces
                U32 prev_cp = kNoCodepoint;

                U32 pend_emit = kNoBreak;
                U32 pend_resume = kNoBreak;
                float pend_width = 0.F;
                U32 pend_flags = kTextLineFlagNone;

                U32 line_end = size;
                float line_width = 0.F;
                U32 line_flags = kTextLineFlagNone;
                bool overflowed = false;
                bool saw_newline = false;

                while (i < size) {
                    const U32 cp_start = i;
                    const U32 cp = decodeUtf8(text, size, i);
                    if (cp == '\n') {
                        line_end = cp_start;
                        line_width = content_width;
                        saw_newline = true;
                        break;
                    }

                    // Soft hyphen U+00AD: zero width unless broken here under kHyphensManual.
                    if (cp == kSoftHyphen) {
                        if (manual_hyphens && wraps && content_width + hyphen_w <= available_width_) {
                            pend_emit = cp_start;
                            pend_resume = i;
                            pend_width = content_width + hyphen_w;
                            pend_flags = kTextLineFlagHyphenated;
                        }
                        continue;
                    }

                    // Check UAX #14 break opportunity BEFORE placing cp (when prev_cp exists).
                    if (wraps && prev_cp != kNoCodepoint && prev_cp != kSpace &&
                        canBreakBetween(prev_cp, cp, options_.word_break)) {
                        pend_emit = cp_start;
                        pend_resume = cp_start;
                        pend_width = content_width;
                        pend_flags = kTextLineFlagNone;
                    }

                    const float kern = (prev_cp != kNoCodepoint && prev_cp != kSpace && cp != kSpace)
                        ? lookupKerning(options_, prev_cp, cp)
                        : 0.F;
                    const float step_w = advanceOf(metrics_, cp) + style_.letter_spacing + kern;

                    if (wraps && cp != kSpace && width + step_w > available_width_) {
                        overflowed = true;
                        if (pend_resume != kNoBreak) {
                            line_end = pend_emit;
                            line_width = pend_width;
                            line_flags = pend_flags;
                            i = pend_resume;
                        } else if (cp_start > line_start) {
                            line_end = cp_start;
                            line_width = content_width;
                            i = cp_start;
                        } else {
                            line_end = i;
                            line_width = step_w;
                        }
                        break;
                    }

                    width += step_w;
                    if (cp == kSpace) {
                        if (pend_resume != cp_start) {
                            pend_emit = cp_start;
                        }
                        pend_resume = i;
                        pend_width = content_width;
                        pend_flags = kTextLineFlagNone;
                    } else {
                        content_width = width;
                    }
                    prev_cp = cp;
                }

                if (!overflowed && !saw_newline) {
                    line_end = size;
                    line_width = content_width;
                }

                // Check whether ellipsis truncation applies to this line.
                const bool has_more_after =
                    (overflowed && i < size) ||
                    (saw_newline && i < size) ||
                    (!wraps && line_width > available_width_);
                if (want_ellipsis && is_last_allowed_line && (overflowed || line_width > available_width_ || has_more_after)) {
                    const float budget = available_width_ > ellipsis_w ? available_width_ - ellipsis_w : 0.F;
                    U32 k = line_start;
                    U32 best_end = line_start;
                    float best_w = 0.F;
                    float acc = 0.F;
                    U32 p_cp = kNoCodepoint;
                    while (k < size) {
                        const U32 c_start = k;
                        const U32 c = decodeUtf8(text, size, k);
                        if (c == '\n') { break; }
                        if (c == kSoftHyphen) { continue; }
                        const float kern = (p_cp != kNoCodepoint && p_cp != kSpace && c != kSpace)
                            ? lookupKerning(options_, p_cp, c)
                            : 0.F;
                        const float sw = advanceOf(metrics_, c) + style_.letter_spacing + kern;
                        if (c != kSpace && acc + sw > budget) {
                            break;
                        }
                        acc += sw;
                        if (c != kSpace || preserve) {
                            best_end = k;
                            best_w = acc;
                        }
                        p_cp = c;
                        (void)c_start;
                    }
                    line_end = best_end;
                    line_width = best_w + ellipsis_w;
                    line_flags = kTextLineFlagEllipsized;
                    i = size; // clamp: no further lines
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
                    }
                }
                out_lines_[line_count] = {
                    .byte_offset = line_start,
                    .byte_count = line_end - line_start,
                    .glyph_offset = 0U,
                    .glyph_count = 0U,
                    .width = line_width,
                    .x_offset = x_offset,
                    .flags = line_flags,
                };
                ++line_count;
                if (line_width > max_width) {
                    max_width = line_width;
                }
                if (options_.max_lines > 0U && line_count >= options_.max_lines) {
                    break;
                }
                line_start = i;
            }

            out_metrics_.line_count = line_count;
            out_metrics_.max_line_width = max_width;
            out_metrics_.content_height = static_cast<float>(line_count) * line_height;
            return {.code = SystemStatusCode::Ok, .read_count = size, .write_count = line_count};
        }
    }

    // Shaped-glyph layout: wraps HarfBuzz-level ShapedGlyph runs strictly on
    // cluster boundaries (preserving ligatures, kerning, and multi-font ids),
    // applying UAX #14 rules, word-break, and text-overflow: ellipsis.
    static SystemResult layoutShaped(
        std::span<const char> utf8_,
        std::span<const ShapedGlyph> glyphs_,
        const TextStyle<Provider, Dim>& style_,
        float line_height_,
        float ascent_,
        float available_width_,
        const TextLayoutOptions& options_,
        std::span<AdvancedTextLine> out_lines_,
        TextMetrics& out_metrics_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            if (!isSystemResultCountRepresentable(utf8_.size()) ||
                !isSystemResultCountRepresentable(glyphs_.size())) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if ((!utf8_.empty() && utf8_.data() == nullptr) ||
                (!glyphs_.empty() && glyphs_.data() == nullptr)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const float resolved_lh = line_height_ > 0.F ? line_height_
                : (style_.line_height > 0.F ? style_.line_height : 1.2F * style_.pixel_size);
            const float resolved_asc = ascent_ > 0.F ? ascent_ : 0.8F * style_.pixel_size;
            out_metrics_ = {.line_count = 0U, .max_line_width = 0.F, .content_height = 0.F,
                            .line_height = resolved_lh, .ascent = resolved_asc, .min_content_width = 0.F};

            const auto byte_size = static_cast<U32>(utf8_.size());
            const auto glyph_count = static_cast<U32>(glyphs_.size());
            if (glyph_count == 0U) {
                return {.code = SystemStatusCode::Ok, .read_count = 0U, .write_count = 0U};
            }
            // Verify cluster indices are within utf8_ and monotonically non-decreasing.
            for (U32 g = 0U; g < glyph_count; ++g) {
                if (glyphs_[g].cluster >= byte_size ||
                    (g > 0U && glyphs_[g].cluster < glyphs_[g - 1U].cluster)) {
                    return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
                }
            }

            const char* const text = utf8_.data();
            const bool wraps = available_width_ > 0.F && style_.white_space == kWhiteSpaceNormal;
            const bool preserve = style_.white_space == kWhiteSpacePre;
            const bool want_ellipsis = available_width_ > 0.F && style_.overflow == kTextOverflowEllipsis;
            const float ellipsis_w = options_.ellipsis_width > 0.F
                ? options_.ellipsis_width
                : 0.9F * style_.pixel_size;

            // Advance g_idx across one cluster (all glyphs sharing the same cluster byte offset).
            const auto read_cluster = [&](U32 g_idx_, U32& out_g_end_, U32& out_b_start_,
                                          U32& out_b_end_, float& out_adv_, U32& out_first_cp_,
                                          U32& out_last_cp_) noexcept {
                const U32 c_byte = glyphs_[g_idx_].cluster;
                U32 g_end = g_idx_;
                float adv = 0.F;
                while (g_end < glyph_count && glyphs_[g_end].cluster == c_byte) {
                    adv += glyphs_[g_end].x_advance + style_.letter_spacing;
                    ++g_end;
                }
                const U32 b_end = g_end < glyph_count ? glyphs_[g_end].cluster : byte_size;
                U32 scan = c_byte;
                const U32 first_cp = decodeUtf8(text, b_end, scan);
                U32 last_cp = first_cp;
                while (scan < b_end) {
                    last_cp = decodeUtf8(text, b_end, scan);
                }
                out_g_end_ = g_end;
                out_b_start_ = c_byte;
                out_b_end_ = b_end;
                out_adv_ = adv;
                out_first_cp_ = first_cp;
                out_last_cp_ = last_cp;
            };

            U32 line_count = 0U;
            float max_width = 0.F;
            U32 line_g_start = 0U;

            while (line_g_start < glyph_count) {
                // Skip leading spaces on the line unless white_space:Pre.
                if (!preserve) {
                    while (line_g_start < glyph_count) {
                        U32 ge = 0U;
                        U32 bs = 0U;
                        U32 be = 0U;
                        float adv = 0.F;
                        U32 fcp = 0U;
                        U32 lcp = 0U;
                        read_cluster(line_g_start, ge, bs, be, adv, fcp, lcp);
                        if (fcp == kSpace && be - bs == 1U) {
                            line_g_start = ge;
                        } else {
                            break;
                        }
                    }
                    if (line_g_start >= glyph_count) {
                        break;
                    }
                }

                const bool is_last_allowed =
                    (options_.max_lines > 0U && line_count + 1U == options_.max_lines) ||
                    (style_.white_space == kWhiteSpaceNoWrap && want_ellipsis);

                const U32 line_b_start = glyphs_[line_g_start].cluster;
                U32 g = line_g_start;
                float width = 0.F;
                float content_width = 0.F;
                U32 prev_last_cp = kNoCodepoint;

                U32 pend_g_emit = kNoBreak;
                U32 pend_b_emit = kNoBreak;
                U32 pend_g_resume = kNoBreak;
                float pend_width = 0.F;

                U32 line_g_end = glyph_count;
                U32 line_b_end = byte_size;
                float line_width = 0.F;
                U32 line_flags = kTextLineFlagNone;
                bool overflowed = false;
                bool saw_newline = false;

                while (g < glyph_count) {
                    U32 ge = 0U;
                    U32 bs = 0U;
                    U32 be = 0U;
                    float adv = 0.F;
                    U32 fcp = 0U;
                    U32 lcp = 0U;
                    read_cluster(g, ge, bs, be, adv, fcp, lcp);

                    if (fcp == '\n') {
                        line_g_end = g;
                        line_b_end = bs;
                        line_width = content_width;
                        g = ge;
                        saw_newline = true;
                        break;
                    }

                    const bool is_space = (fcp == kSpace && be - bs == 1U);
                    if (wraps && prev_last_cp != kNoCodepoint && prev_last_cp != kSpace &&
                        canBreakBetween(prev_last_cp, fcp, options_.word_break)) {
                        pend_g_emit = g;
                        pend_b_emit = bs;
                        pend_g_resume = g;
                        pend_width = content_width;
                    }

                    if (wraps && !is_space && width + adv > available_width_) {
                        overflowed = true;
                        if (pend_g_resume != kNoBreak) {
                            line_g_end = pend_g_emit;
                            line_b_end = pend_b_emit;
                            line_width = pend_width;
                            g = pend_g_resume;
                        } else if (g > line_g_start) {
                            line_g_end = g;
                            line_b_end = bs;
                            line_width = content_width;
                        } else {
                            line_g_end = ge;
                            line_b_end = be;
                            line_width = adv;
                            g = ge;
                        }
                        break;
                    }

                    width += adv;
                    if (is_space) {
                        if (pend_g_resume != g) {
                            pend_g_emit = g;
                            pend_b_emit = bs;
                        }
                        pend_g_resume = ge;
                        pend_width = content_width;
                    } else {
                        content_width = width;
                    }
                    prev_last_cp = lcp;
                    g = ge;
                }

                if (!overflowed && !saw_newline) {
                    line_g_end = glyph_count;
                    line_b_end = byte_size;
                    line_width = content_width;
                }

                const bool has_more =
                    (overflowed && g < glyph_count) ||
                    (saw_newline && g < glyph_count) ||
                    (!wraps && line_width > available_width_);
                if (want_ellipsis && is_last_allowed && (overflowed || line_width > available_width_ || has_more)) {
                    const float budget = available_width_ > ellipsis_w ? available_width_ - ellipsis_w : 0.F;
                    U32 k = line_g_start;
                    U32 best_ge = line_g_start;
                    U32 best_be = line_b_start;
                    float best_w = 0.F;
                    float acc = 0.F;
                    while (k < glyph_count) {
                        U32 ge = 0U;
                        U32 bs = 0U;
                        U32 be = 0U;
                        float adv = 0.F;
                        U32 fcp = 0U;
                        U32 lcp = 0U;
                        read_cluster(k, ge, bs, be, adv, fcp, lcp);
                        if (fcp == '\n') { break; }
                        const bool is_sp = (fcp == kSpace && be - bs == 1U);
                        if (!is_sp && acc + adv > budget) { break; }
                        acc += adv;
                        if (!is_sp || preserve) {
                            best_ge = ge;
                            best_be = be;
                            best_w = acc;
                        }
                        k = ge;
                    }
                    line_g_end = best_ge;
                    line_b_end = best_be;
                    line_width = best_w + ellipsis_w;
                    line_flags = kTextLineFlagEllipsized;
                    g = glyph_count;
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
                    }
                }
                out_lines_[line_count] = {
                    .byte_offset = line_b_start,
                    .byte_count = line_b_end - line_b_start,
                    .glyph_offset = line_g_start,
                    .glyph_count = line_g_end - line_g_start,
                    .width = line_width,
                    .x_offset = x_offset,
                    .flags = line_flags,
                };
                ++line_count;
                if (line_width > max_width) {
                    max_width = line_width;
                }
                if (options_.max_lines > 0U && line_count >= options_.max_lines) {
                    break;
                }
                line_g_start = g;
            }

            out_metrics_.line_count = line_count;
            out_metrics_.max_line_width = max_width;
            out_metrics_.content_height = static_cast<float>(line_count) * resolved_lh;
            return {.code = SystemStatusCode::Ok, .read_count = glyph_count, .write_count = line_count};
        }
    }

private:
    static constexpr U32 kNoBreak = 0xFFFFFFFFU;
    static constexpr U32 kNoCodepoint = 0xFFFFFFFFU;
    static constexpr U32 kSpace = 0x20U;
    static constexpr U32 kSoftHyphen = 0x00ADU;

    static bool isGlue(U32 cp_) noexcept
    {
        return cp_ == 0x00A0U || cp_ == 0x202FU || cp_ == 0x2060U || cp_ == 0xFEFFU;
    }

    static bool isLineEndProhibited(U32 cp_) noexcept
    {
        return cp_ == '(' || cp_ == '[' || cp_ == '{' ||
               cp_ == 0x2018U || cp_ == 0x201CU ||
               cp_ == 0x3008U || cp_ == 0x300AU || cp_ == 0x300CU ||
               cp_ == 0x300EU || cp_ == 0x3010U || cp_ == 0x3014U ||
               cp_ == 0xFF08U || cp_ == 0xFF3BU || cp_ == 0xFF5BU;
    }

    static bool isLineStartProhibited(U32 cp_) noexcept
    {
        switch (cp_) {
            case '!': case '?': case ':': case ';': case ',': case '.':
            case ')': case ']': case '}':
            case 0x2019U: case 0x201DU:
            case 0x3001U: case 0x3002U: case 0x3005U: case 0x3009U: case 0x300BU:
            case 0x300DU: case 0x300FU: case 0x3011U: case 0x3015U: case 0x30FCU:
            case 0xFF01U: case 0xFF09U: case 0xFF0CU: case 0xFF0EU:
            case 0xFF1AU: case 0xFF1BU: case 0xFF1FU: case 0xFF3DU: case 0xFF5DU:
            case 0x3041U: case 0x3043U: case 0x3045U: case 0x3047U: case 0x3049U:
            case 0x3063U: case 0x3083U: case 0x3085U: case 0x3087U: case 0x308EU:
            case 0x30A1U: case 0x30A3U: case 0x30A5U: case 0x30A7U: case 0x30A9U:
            case 0x30C3U: case 0x30E3U: case 0x30E5U: case 0x30E7U: case 0x30EEU:
                return true;
            default:
                return false;
        }
    }

    static bool isHyphenBreakAfter(U32 cp_) noexcept
    {
        return cp_ == '-' || cp_ == 0x2010U;
    }

    static bool isCjkIdeograph(U32 cp_) noexcept
    {
        return cp_ >= 0x2E80U && !isLineStartProhibited(cp_) && !isLineEndProhibited(cp_);
    }

    static float advanceOf(const FontMetricsView& metrics_, U32 cp_) noexcept
    {
        return cp_ < metrics_.advance_count ? metrics_.advances[cp_] : metrics_.fallback_advance;
    }

    static float lookupKerning(const TextLayoutOptions& options_, U32 left_, U32 right_) noexcept
    {
        for (U32 i = 0U; i < options_.kerning_count; ++i) {
            if (options_.kerning_pairs[i].left_cp == left_ &&
                options_.kerning_pairs[i].right_cp == right_) {
                return options_.kerning_pairs[i].adjust_x;
            }
        }
        return 0.F;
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
