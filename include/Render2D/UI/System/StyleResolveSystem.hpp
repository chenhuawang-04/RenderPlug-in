#pragma once

// Render2D::UI -- StyleResolveSystem: selectors -> materialized style.
//
// THE MODEL (UI_DESIGN.md §5)
// Selectors are an authoring convenience. This system is a discrete pass that
// matches a stylesheet's rules against each entity's numeric ElementId/ClassList
// (plus pseudo-state from InputState), resolves the cascade by specificity, and
// MATERIALIZES the winning value as a concrete style component. Downstream systems
// then read only concrete values -- zero selector matching on the hot path.
//
// Scope: `#id`, `.class`, universal `*`, pseudo-classes (:hover/:active/...)
// expressed as a required InputState bit-mask, and DESCENDANT (`A B`) / CHILD
// (`A > B`) combinators -- a single ancestor clause joined to the subject
// selector. The ancestor is found by walking parent ROW INDICES (the same
// `parents` convention LayoutSystem/EventRouteSystem use, kNoRow for a root), so
// the combinator-aware resolve() overload takes a parent_rows_ span; the simple
// overload omits it and combinators stay inert.
//
// Specificity is CSS place values (id, class, type) packed into one U32 and
// SUMMED across the simple selectors of a compound, and the cascade tiers are
// !important > inline > specificity > source order (inline is its own tier so a
// high-specificity compound never overrides a value carried on the entity).
// Ancestor pseudo-state (e.g. `.menu:hover .item`) and attribute selectors are
// later work.
//
// id/class are plain U32 (decision §2.2), so matching is integer equality.

#include "Render2D/UI/Component/Interaction.hpp"
#include "Render2D/UI/Component/Tag.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

// Selector kinds.
inline constexpr U32 kSelectorUniversal = 0U; // *
inline constexpr U32 kSelectorClass     = 1U; // .class
inline constexpr U32 kSelectorId        = 2U; // #id

// Combinators: how an (optional) ancestor selector joins the subject selector.
inline constexpr U32 kCombinatorNone       = 0U; // subject only (a simple selector)
inline constexpr U32 kCombinatorDescendant = 1U; // "A B"  : some ancestor matches A
inline constexpr U32 kCombinatorChild      = 2U; // "A > B": the direct parent matches A

// Specificity = CSS place values (id, class, type) packed into one U32 and summed
// across a compound's simple selectors. A binary combinator sums at most two
// simple selectors, so these weights leave ample headroom. Universal contributes
// 0 (CSS (0,0,0)); a pseudo-class adds one class place.
inline constexpr U32 kSpecPlaceType  = 0x1U;
inline constexpr U32 kSpecPlaceClass = 0x100U;
inline constexpr U32 kSpecPlaceId    = 0x10000U;

// StyleRule flags.
inline constexpr U32 kStyleRuleImportant = 1U << 0;

// A single declaration: "if this (compound) selector and pseudo-state matches,
// apply value". With combinator == kCombinatorNone it is a plain simple selector
// and the ancestor_* fields are ignored (they default-init to a universal clause,
// so legacy designated-initializers that omit them keep their original meaning).
template<class Provider, class Dim, class StyleComponent>
struct StyleRule {
    U32 selector_kind;   // kSelector* of the SUBJECT (rightmost) selector
    U32 selector_value;  // numeric id/class of the subject (ignored for universal)
    // The combinator fields carry defaults so a plain simple-selector rule can omit
    // them entirely (designated init leaves them at "no ancestor clause"), and the
    // -Werror missing-field-initializer check exempts defaulted members.
    U32 combinator = kCombinatorNone;        // kCombinator*; None => ancestor_* ignored
    U32 ancestor_kind = kSelectorUniversal;  // kSelector* of the ancestor (combinator != None)
    U32 ancestor_value = 0U;                 // numeric id/class of the ancestor (universal => any)
    U32 order;           // source order; later wins on equal specificity
    U32 flags;           // kStyleRule* (e.g. !important)
    U32 pseudo_mask;     // required InputState bits on the SUBJECT (0 = none)
    StyleComponent value;
};

template<class Provider, class Dim>
struct StyleResolveSystem {
    // "no parent row" sentinel; matches the LayoutSystem/EventRouteSystem parents
    // convention (parent_rows_[row] is a row index, kNoRow for a root).
    static constexpr U32 kNoRow = 0xFFFF'FFFFU;

    // Resolve one property family for every row (simple selectors only).
    //   rules_         : the stylesheet rules for this property family
    //   element_ids_   : ElementId per row
    //   class_lists_   : ClassList per row
    //   input_states_  : InputState per row (for pseudo-class matching)
    //   inline_mask_   : 1 if the row carries an inline value (a cascade tier)
    //   inline_values_ : the inline values (read only where inline_mask_ == 1)
    //   out_resolved_  : the materialized winning value per row
    //   out_matched_   : 1 if the row received any value, else 0
    template<class StyleComponent>
    static SystemResult resolve(
        std::span<const StyleRule<Provider, Dim, StyleComponent>> rules_,
        std::span<const ElementId<Provider, Dim>> element_ids_,
        std::span<const ClassList<Provider, Dim>> class_lists_,
        std::span<const InputState<Provider, Dim>> input_states_,
        std::span<const U32> inline_mask_,
        std::span<const StyleComponent> inline_values_,
        std::span<StyleComponent> out_resolved_,
        std::span<U32> out_matched_) noexcept
    {
        return resolveImpl<StyleComponent>(rules_, element_ids_, class_lists_, input_states_,
                                           inline_mask_, inline_values_, out_resolved_,
                                           out_matched_, std::span<const U32>{});
    }

    // Combinator-aware overload: parent_rows_ supplies the hierarchy (the parent
    // ROW INDEX per row, kNoRow for roots) so descendant/child combinators match
    // by walking the ancestor chain. parent_rows_ must be empty (no hierarchy ->
    // combinators inert) or the same length as the row arrays.
    template<class StyleComponent>
    static SystemResult resolve(
        std::span<const StyleRule<Provider, Dim, StyleComponent>> rules_,
        std::span<const ElementId<Provider, Dim>> element_ids_,
        std::span<const ClassList<Provider, Dim>> class_lists_,
        std::span<const InputState<Provider, Dim>> input_states_,
        std::span<const U32> inline_mask_,
        std::span<const StyleComponent> inline_values_,
        std::span<StyleComponent> out_resolved_,
        std::span<U32> out_matched_,
        std::span<const U32> parent_rows_) noexcept
    {
        return resolveImpl<StyleComponent>(rules_, element_ids_, class_lists_, input_states_,
                                           inline_mask_, inline_values_, out_resolved_,
                                           out_matched_, parent_rows_);
    }

private:
    template<class StyleComponent>
    static SystemResult resolveImpl(
        std::span<const StyleRule<Provider, Dim, StyleComponent>> rules_,
        std::span<const ElementId<Provider, Dim>> element_ids_,
        std::span<const ClassList<Provider, Dim>> class_lists_,
        std::span<const InputState<Provider, Dim>> input_states_,
        std::span<const U32> inline_mask_,
        std::span<const StyleComponent> inline_values_,
        std::span<StyleComponent> out_resolved_,
        std::span<U32> out_matched_,
        std::span<const U32> parent_rows_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = element_ids_.size();
            if (!isSystemResultCountRepresentable(n) || !isSystemResultCountRepresentable(rules_.size())) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (class_lists_.size() != n || input_states_.size() != n || inline_mask_.size() != n ||
                inline_values_.size() != n || out_resolved_.size() != n || out_matched_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            // The hierarchy is optional, but if present it must be row-aligned.
            if (!parent_rows_.empty() && parent_rows_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const auto rule_count = static_cast<U32>(rules_.size());
            const auto* const rules = rules_.data();
            const auto* const ids = element_ids_.data();
            const auto* const classes = class_lists_.data();
            const auto* const states = input_states_.data();
            const U32* const inline_mask = inline_mask_.data();
            const auto* const inline_values = inline_values_.data();
            auto* const out = out_resolved_.data();
            U32* const matched = out_matched_.data();
            const U32* const parents = parent_rows_.data();
            const auto parent_count = static_cast<U32>(parent_rows_.size());

            U32 write_count = 0U;
            for (U32 row = 0U; row < count; ++row) {
                bool have = false;
                bool best_inline = false;
                bool best_important = false;
                U32 best_spec = 0U;
                U32 best_order = 0U;

                // Seed the cascade with the inline value -- its own tier, above any
                // selector and below !important (CSS: important > inline > spec > order).
                if (inline_mask[row] != 0U) {
                    out[row] = inline_values[row];
                    have = true;
                    best_inline = true;
                }

                for (U32 r = 0U; r < rule_count; ++r) {
                    if (!matches(rules[r], row, ids, classes, states, parents, parent_count)) {
                        continue;
                    }
                    const bool important = (rules[r].flags & kStyleRuleImportant) != 0U;
                    const U32 spec = specificityOf(rules[r]);
                    if (!have || beats(important, false, spec, rules[r].order,
                                       best_important, best_inline, best_spec, best_order)) {
                        out[row] = rules[r].value;
                        have = true;
                        best_important = important;
                        best_inline = false;
                        best_spec = spec;
                        best_order = rules[r].order;
                    }
                }

                matched[row] = have ? 1U : 0U;
                if (have) {
                    ++write_count;
                }
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = write_count};
        }
    }

    // One simple selector (universal / #id / .class) against one node's tags.
    static bool simpleMatches(
        U32 kind_, U32 value_,
        const ElementId<Provider, Dim>& id_,
        const ClassList<Provider, Dim>& classes_) noexcept
    {
        switch (kind_) {
        case kSelectorUniversal:
            return true;
        case kSelectorId:
            return id_.id != kNoTagId && id_.id == value_;
        case kSelectorClass: {
            const U32 listed = classes_.count < kMaxClassesPerList ? classes_.count : kMaxClassesPerList;
            for (U32 i = 0U; i < listed; ++i) {
                if (classes_.class_id[i] == value_) {
                    return true;
                }
            }
            return false;
        }
        default:
            return false;
        }
    }

    template<class StyleComponent>
    static bool matches(
        const StyleRule<Provider, Dim, StyleComponent>& rule_,
        U32 row_,
        const ElementId<Provider, Dim>* ids_,
        const ClassList<Provider, Dim>* classes_,
        const InputState<Provider, Dim>* states_,
        const U32* parents_, U32 parent_count_) noexcept
    {
        // Pseudo-state gate on the subject: every required bit must be present.
        if ((states_[row_].state_flags & rule_.pseudo_mask) != rule_.pseudo_mask) {
            return false;
        }
        // Subject (rightmost) simple selector must match this row.
        if (!simpleMatches(rule_.selector_kind, rule_.selector_value, ids_[row_], classes_[row_])) {
            return false;
        }
        if (rule_.combinator == kCombinatorNone) {
            return true;
        }
        // A combinator needs the hierarchy; without it the rule cannot match.
        if (parent_count_ == 0U) {
            return false;
        }
        if (rule_.combinator == kCombinatorChild) {
            const U32 parent = parents_[row_];
            return parent != kNoRow && parent < parent_count_ &&
                   simpleMatches(rule_.ancestor_kind, rule_.ancestor_value, ids_[parent], classes_[parent]);
        }
        // kCombinatorDescendant: any ancestor on the chain matches. Parent indices
        // strictly decrease (depth-sorted rows), but bound the walk defensively so
        // a malformed chain can never loop.
        U32 ancestor = parents_[row_];
        for (U32 guard = 0U; ancestor != kNoRow && guard < parent_count_; ++guard) {
            if (ancestor >= parent_count_) {
                break;
            }
            if (simpleMatches(rule_.ancestor_kind, rule_.ancestor_value, ids_[ancestor], classes_[ancestor])) {
                return true;
            }
            ancestor = parents_[ancestor];
        }
        return false;
    }

    static U32 placeOf(U32 kind_) noexcept
    {
        switch (kind_) {
        case kSelectorId:    return kSpecPlaceId;
        case kSelectorClass: return kSpecPlaceClass;
        default:             return 0U; // universal contributes nothing
        }
    }

    template<class StyleComponent>
    static U32 specificityOf(const StyleRule<Provider, Dim, StyleComponent>& rule_) noexcept
    {
        U32 spec = placeOf(rule_.selector_kind);
        if (rule_.pseudo_mask != 0U) {
            spec += kSpecPlaceClass; // a pseudo-class adds one class place
        }
        if (rule_.combinator != kCombinatorNone) {
            spec += placeOf(rule_.ancestor_kind); // a compound sums all its simple selectors
        }
        return spec;
    }

    // CSS cascade order: !important first, then the inline tier, then specificity,
    // then source order.
    static bool beats(
        bool cand_important_, bool cand_inline_, U32 cand_spec_, U32 cand_order_,
        bool cur_important_, bool cur_inline_, U32 cur_spec_, U32 cur_order_) noexcept
    {
        if (cand_important_ != cur_important_) {
            return cand_important_;
        }
        if (cand_inline_ != cur_inline_) {
            return cand_inline_;
        }
        if (cand_spec_ != cur_spec_) {
            return cand_spec_ > cur_spec_;
        }
        return cand_order_ >= cur_order_; // later source order wins ties
    }
};

} // namespace Render2D::UI
