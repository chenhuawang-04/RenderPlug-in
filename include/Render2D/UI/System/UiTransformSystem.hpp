#pragma once

// Render2D::UI -- UiTransformSystem: authored CSS `transform` -> core affine.
//
// THE MODEL (UI_DESIGN.md §2.6, §10)
// The core Render2D::Transform is TRS (translate / rotate / scale) and so CANNOT
// represent a shear; CSS `skew()` is a shear. This pure pass composes each row's
// Transform2D (translate / rotate / skew / scale about transform-origin) into an
// element-LOCAL affine Mat3 and POST-MULTIPLIES it into the core
// Render2D::WorldTransform.affine that the core TransformSystem already produced
// from layout. World PLACEMENT therefore stays in the core pipeline; this system
// only contributes the local CSS transform, in place:
//
//     world.affine := world.affine * ( T(O) * T(t) * R * K * S * T(-O) )
//
// where O is transform-origin (local px), t/R/S are translate/rotate/scale and K
// is the CSS `skew(ax, ay)` shear  [[1, tan ax, 0], [tan ay, 1, 0], [0, 0, 1]].
// The fixed compose order (translate, rotate, skew, scale, all about the origin)
// is the canonical flattening of the otherwise author-ordered CSS transform list.
// A point p maps as world.affine * p: the local CSS transform runs first, then the
// element's world placement -- the correct CSS local-coordinate semantics.
//
// Rows without kTransform2DActive are left untouched (identity), so a zero-init
// Transform2D never injects a degenerate (zero-scale) matrix.

#include "Render2D/UI/Component/Transform2D.hpp"

#include <Render2D/Component/Transform.hpp>
#include <Render2D/Core/Result.hpp>
#include <Render2D/Core/Types.hpp>
#include <Render2D/Meta/Domain.hpp>

#include <cmath>
#include <span>

namespace Render2D::UI {

template<class Provider, class Dim>
struct UiTransformSystem {
    // Post-multiply every active row's local CSS transform into its core
    // WorldTransform.affine (in place). transforms_ and world_transforms_ are row
    // aligned (same length). source_id is preserved; only affine is touched.
    //   read_count  = rows scanned
    //   write_count = rows actually transformed (kTransform2DActive set)
    static SystemResult apply(
        std::span<const Transform2D<Provider, Dim>> transforms_,
        std::span<Render2D::WorldTransform<Provider, Dim>> world_transforms_) noexcept
    {
        if constexpr (!Render2D::SupportedRenderDomain<Provider, Dim>) {
            return {.code = SystemStatusCode::UnsupportedDomain, .read_count = 0U, .write_count = 0U};
        } else {
            const Usize n = transforms_.size();
            if (!isSystemResultCountRepresentable(n) || world_transforms_.size() != n) {
                return {.code = SystemStatusCode::InvalidInput, .read_count = 0U, .write_count = 0U};
            }

            const auto count = static_cast<U32>(n);
            const auto* const transforms = transforms_.data();
            auto* const world = world_transforms_.data();

            U32 write_count = 0U;
            for (U32 row = 0U; row < count; ++row) {
                if ((transforms[row].flags & kTransform2DActive) == 0U) {
                    continue;
                }
                world[row].affine = MMath::mat3MultiplyAffine(world[row].affine, localMatrix(transforms[row]));
                ++write_count;
            }

            return {.code = SystemStatusCode::Ok, .read_count = count, .write_count = write_count};
        }
    }

private:
    // The CSS `skew(ax, ay)` shear matrix (row-major): x' = x + y*tan(ax),
    // y' = y + x*tan(ay). Built inline because fast_math has no skew helper.
    static Render2D::Mat3 skewMatrix(float skew_x_radians_, float skew_y_radians_) noexcept
    {
        return Render2D::Mat3{
            1.0F,                      std::tan(skew_x_radians_), 0.0F,
            std::tan(skew_y_radians_), 1.0F,                      0.0F,
            0.0F,                      0.0F,                      1.0F,
        };
    }

    // T(O) * T(t) * R * K * S * T(-O), folded left to right with affine multiplies
    // (each mat3MultiplyAffine(a, b) = a*b, applying b to the point first).
    static Render2D::Mat3 localMatrix(const Transform2D<Provider, Dim>& t_) noexcept
    {
        Render2D::Mat3 m = MMath::mat3FromTranslation(Render2D::makeVec2(t_.origin_x, t_.origin_y));
        m = MMath::mat3MultiplyAffine(m, MMath::mat3FromTranslation(Render2D::makeVec2(t_.translate_x, t_.translate_y)));
        m = MMath::mat3MultiplyAffine(m, MMath::mat3FromRotation(t_.rotate_radians));
        m = MMath::mat3MultiplyAffine(m, skewMatrix(t_.skew_x_radians, t_.skew_y_radians));
        m = MMath::mat3MultiplyAffine(m, MMath::mat3FromScale(Render2D::makeVec2(t_.scale_x, t_.scale_y)));
        m = MMath::mat3MultiplyAffine(m, MMath::mat3FromTranslation(Render2D::makeVec2(-t_.origin_x, -t_.origin_y)));
        return m;
    }
};

} // namespace Render2D::UI
