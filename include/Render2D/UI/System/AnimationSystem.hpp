#pragma once

// Render2D::UI -- AnimationSystem: advance scalar transitions over time.
//
// Stateless and span-only. Given dt (seconds), it advances each Transition's
// elapsed, computes the eased interpolated value, clamps at completion (clearing
// the Active flag), and writes the current value to an output span. A trivial
// per-target apply step (driven by Transition.target) then writes the value into
// the core component (Sprite alpha, Transform.position, ...). Keeping the produced
// value generic keeps the system unaware of the target type -- pure data in/out.

#include "Render2D/UI/Component/Animation.hpp"

#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct AnimationSystem {
    // Advance every transition by dt_ (seconds).
    //   transitions_   -> advanced in place (elapsed, Active flag)
    //   dt_            -> frame delta in seconds (>= 0)
    //   out_values_    -> the current interpolated value per row
    static SystemResult advance(
        std::span<Transition<Provider, Dim>> transitions_,
        float dt_,
        std::span<float> out_values_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = transitions_.size();
            if (!isSystemResultCountRepresentable(n)) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }
            if (out_values_.size() != n || dt_ < 0.F) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            auto* const tr = transitions_.data();
            float* const out = out_values_.data();

            for (U32 row = 0U; row < count; ++row) {
                const float duration = tr[row].duration > 0.F ? tr[row].duration : 1.F;
                float elapsed = tr[row].elapsed + dt_;
                float t; // normalized 0..1
                if (elapsed >= duration) {
                    elapsed = duration;
                    t = 1.F;
                    tr[row].flags &= ~kTransitionActive; // completed
                } else {
                    t = elapsed / duration;
                }
                tr[row].elapsed = elapsed;

                const float eased = ease(tr[row].easing, t);
                out[row] = tr[row].from + (tr[row].to - tr[row].from) * eased;
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = count};
        }
    }

private:
    static float ease(U32 easing_, float t_) noexcept
    {
        switch (easing_) {
        case kEaseIn:
            return t_ * t_;
        case kEaseOut:
            return t_ * (2.F - t_);
        case kEaseInOut:
            return t_ < 0.5F ? 2.F * t_ * t_ : -1.F + (4.F - 2.F * t_) * t_;
        case kEaseLinear:
        default:
            return t_;
        }
    }
};

} // namespace Render2D::UI
