// render2d.ui.ui_transform -- authored CSS `transform` (incl. skew) composed into
// the core WorldTransform.affine by UiTransformSystem.
//
// The core Render2D::Transform is TRS and cannot shear, so skew has no TRS form;
// this system writes the full affine Mat3. The system POST-MULTIPLIES each row's
// local CSS transform  T(O)*T(t)*R*K*S*T(-O)  into the WorldTransform.affine the
// core TransformSystem already built from layout -- world placement stays in the
// core. This test proves, on hand-checked matrices:
//   * translate / scale / rotate / skew each compose correctly about the origin;
//   * skew (a shear) round-trips through the affine -- the whole reason for this path;
//   * a CSS transform post-multiplies onto an existing (layout) world translation;
//   * transform-origin keeps its fixed point fixed (rotate/scale about a centre);
//   * an inactive (zero-init) row is a no-op -- zero scale never degenerates;
//   * source_id is preserved and read/write counts report scanned vs transformed;
//   * a mis-sized world span is rejected.

#include <Render2D/UI/UI.hpp>

#include <support/TestHarness.hpp>

#include <array>
#include <cmath>
#include <span>

namespace {

using Provider = Render2D::VulkanNativeProvider;
using Dim = Render2D::Dim2;
using Render2D::U32;
using World = Render2D::WorldTransform<Provider, Dim>;
using T2D = Render2D::UI::Transform2D<Provider, Dim>;
using Sys = Render2D::UI::UiTransformSystem<Provider, Dim>;

constexpr float kPi = 3.14159265358979323846F;

bool approx(float a_, float b_) noexcept { return (a_ - b_ < 1e-4F) && (b_ - a_ < 1e-4F); }

World identityWorld(U32 src_) noexcept
{
    return {.source_id = src_, .affine = MMath::mat3Identity()};
}
World translateWorld(U32 src_, float px_, float py_) noexcept
{
    return {.source_id = src_, .affine = MMath::mat3FromTranslation(Render2D::makeVec2(px_, py_))};
}

// An ACTIVE identity transform (scale 1) -- cases tweak the fields they exercise.
// Every field is listed so the -Werror missing-designated-field check stays happy.
T2D base() noexcept
{
    return {.translate_x = 0.F, .translate_y = 0.F, .scale_x = 1.F, .scale_y = 1.F,
            .rotate_radians = 0.F, .skew_x_radians = 0.F, .skew_y_radians = 0.F,
            .origin_x = 0.F, .origin_y = 0.F, .flags = Render2D::UI::kTransform2DActive};
}

bool mapsTo(const World& w_, float x_, float y_, float ex_, float ey_) noexcept
{
    const Render2D::Vec2 p = MMath::mat3TransformPoint(w_.affine, Render2D::makeVec2(x_, y_));
    return approx(p.x, ex_) && approx(p.y, ey_);
}

// Apply one transform to one world row in place, returning the row.
World applyOne(const T2D& t_, World w_, Render2D::SystemStatusCode& code_, U32& reads_, U32& writes_) noexcept
{
    std::array<T2D, 1> ts{t_};
    std::array<World, 1> ws{w_};
    const auto r = Sys::apply(std::span<const T2D>(ts), std::span<World>(ws));
    code_ = r.code;
    reads_ = r.read_count;
    writes_ = r.write_count;
    return ws[0];
}

} // namespace

int main()
{
    Render2D::TestSupport::TestContext ctx;
    Render2D::SystemStatusCode code{};
    U32 reads = 0U;
    U32 writes = 0U;

    // ===== A) inactive (zero-init) row -> no-op, even with a layout translation ==
    {
        const World out = applyOne(T2D{}, translateWorld(7U, 5.F, 7.F), code, reads, writes);
        R2D_TEST_CHECK_EQ(ctx, code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, reads, 1U);
        R2D_TEST_CHECK_EQ(ctx, writes, 0U);                 // skipped
        R2D_TEST_CHECK(ctx, approx(out.affine.m02, 5.F) && approx(out.affine.m12, 7.F));
        R2D_TEST_CHECK(ctx, approx(out.affine.m00, 1.F) && approx(out.affine.m11, 1.F));
        R2D_TEST_CHECK_EQ(ctx, out.source_id, 7U);          // untouched
    }

    // ===== B) pure translate from identity =====================================
    {
        T2D t = base();
        t.translate_x = 3.F;
        t.translate_y = 4.F;
        const World out = applyOne(t, identityWorld(0U), code, reads, writes);
        R2D_TEST_CHECK_EQ(ctx, writes, 1U);
        R2D_TEST_CHECK(ctx, approx(out.affine.m00, 1.F) && approx(out.affine.m11, 1.F));
        R2D_TEST_CHECK(ctx, approx(out.affine.m02, 3.F) && approx(out.affine.m12, 4.F));
    }

    // ===== C) scale about a centre origin -- the centre is a fixed point ========
    {
        T2D t = base();
        t.scale_x = 2.F;
        t.scale_y = 3.F;
        t.origin_x = 10.F;
        t.origin_y = 20.F;
        const World out = applyOne(t, identityWorld(0U), code, reads, writes);
        R2D_TEST_CHECK(ctx, approx(out.affine.m00, 2.F) && approx(out.affine.m11, 3.F));
        R2D_TEST_CHECK(ctx, approx(out.affine.m02, -10.F) && approx(out.affine.m12, -40.F));
        R2D_TEST_CHECK(ctx, mapsTo(out, 10.F, 20.F, 10.F, 20.F)); // origin fixed
    }

    // ===== D) skewX = 45deg (tan = 1) -- the shear the core TRS cannot express ==
    {
        T2D t = base();
        t.skew_x_radians = kPi / 4.F;
        const World out = applyOne(t, identityWorld(0U), code, reads, writes);
        R2D_TEST_CHECK(ctx, approx(out.affine.m00, 1.F) && approx(out.affine.m11, 1.F));
        R2D_TEST_CHECK(ctx, approx(out.affine.m01, 1.F) && approx(out.affine.m10, 0.F));
        R2D_TEST_CHECK(ctx, mapsTo(out, 0.F, 1.F, 1.F, 1.F)); // (0,1) shears in x
    }

    // ===== E) skewY with tan = 0.5 =============================================
    {
        T2D t = base();
        t.skew_y_radians = std::atan(0.5F);
        const World out = applyOne(t, identityWorld(0U), code, reads, writes);
        R2D_TEST_CHECK(ctx, approx(out.affine.m10, 0.5F) && approx(out.affine.m01, 0.F));
        R2D_TEST_CHECK(ctx, approx(out.affine.m00, 1.F) && approx(out.affine.m11, 1.F));
    }

    // ===== F) skew POST-MULTIPLIED onto a layout world translation =============
    {
        T2D t = base();
        t.skew_x_radians = kPi / 4.F;
        const World out = applyOne(t, translateWorld(0U, 100.F, 200.F), code, reads, writes);
        R2D_TEST_CHECK(ctx, approx(out.affine.m01, 1.F));
        R2D_TEST_CHECK(ctx, approx(out.affine.m02, 100.F) && approx(out.affine.m12, 200.F));
        R2D_TEST_CHECK(ctx, mapsTo(out, 0.F, 0.F, 100.F, 200.F)); // placement preserved
        R2D_TEST_CHECK(ctx, mapsTo(out, 0.F, 1.F, 101.F, 201.F)); // local skew, then placed
    }

    // ===== G) rotate 90deg about the origin ====================================
    {
        T2D t = base();
        t.rotate_radians = kPi / 2.F;
        const World out = applyOne(t, identityWorld(0U), code, reads, writes);
        R2D_TEST_CHECK(ctx, approx(out.affine.m00, 0.F) && approx(out.affine.m11, 0.F));
        R2D_TEST_CHECK(ctx, approx(out.affine.m01, -1.F) && approx(out.affine.m10, 1.F));
    }

    // ===== H) rotate 90deg about a centre origin -- centre fixed ===============
    {
        T2D t = base();
        t.rotate_radians = kPi / 2.F;
        t.origin_x = 10.F;
        t.origin_y = 20.F;
        const World out = applyOne(t, identityWorld(0U), code, reads, writes);
        R2D_TEST_CHECK(ctx, approx(out.affine.m02, 30.F) && approx(out.affine.m12, 10.F));
        R2D_TEST_CHECK(ctx, mapsTo(out, 10.F, 20.F, 10.F, 20.F)); // origin fixed
    }

    // ===== I) multi-row: counts, skip, and source_id preservation ==============
    {
        std::array<T2D, 3> ts{};
        ts[0] = base();
        ts[0].translate_x = 3.F;
        ts[0].translate_y = 4.F;
        ts[1] = T2D{};                 // inactive -> skipped
        ts[2] = base();
        ts[2].scale_x = 2.F;
        ts[2].scale_y = 2.F;

        std::array<World, 3> ws{identityWorld(100U), identityWorld(101U), identityWorld(102U)};
        const auto r = Sys::apply(std::span<const T2D>(ts), std::span<World>(ws));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::Ok);
        R2D_TEST_CHECK_EQ(ctx, r.read_count, 3U);
        R2D_TEST_CHECK_EQ(ctx, r.write_count, 2U);
        R2D_TEST_CHECK(ctx, approx(ws[0].affine.m02, 3.F) && approx(ws[0].affine.m12, 4.F));
        R2D_TEST_CHECK(ctx, approx(ws[1].affine.m00, 1.F) && approx(ws[1].affine.m02, 0.F)); // untouched
        R2D_TEST_CHECK(ctx, approx(ws[2].affine.m00, 2.F) && approx(ws[2].affine.m11, 2.F));
        R2D_TEST_CHECK_EQ(ctx, ws[0].source_id, 100U);
        R2D_TEST_CHECK_EQ(ctx, ws[1].source_id, 101U);
        R2D_TEST_CHECK_EQ(ctx, ws[2].source_id, 102U);
    }

    // ===== J) a mis-sized world span is rejected ===============================
    {
        std::array<T2D, 2> ts{base(), base()};
        std::array<World, 3> ws{identityWorld(0U), identityWorld(1U), identityWorld(2U)};
        const auto r = Sys::apply(std::span<const T2D>(ts), std::span<World>(ws));
        R2D_TEST_CHECK_EQ(ctx, r.code, Render2D::SystemStatusCode::InvalidInput);
    }

    if (ctx.ok()) {
        std::cout << "render2d.ui.ui_transform: " << ctx.checks() << " checks passed\n";
    }
    return ctx.result();
}
