#version 450

// Render2D::UI -- SDF rounded-box fragment shader (Phase 2 of the SDF material path).
//
// Draws one CSS box -- drop shadow, rounded-rect fill (solid or gradient), and a
// border ring -- analytically in a single pass from the per-element SdfParams. The
// std430 struct mirrors Render2D::UI::SdfMaterial FIELD-FOR-FIELD (all scalars, so
// the CPU block uploads verbatim). Compositing is back-to-front: shadow, then the
// body fill/gradient, then the border on top.
//
// Coordinates: v_local is element-centered pixels, +x right, +y down, so the top
// edge is y<0. Distances come from the IQ rounded-box SDF (negative inside).
//
// Known first-cut simplifications (documented as future refinement): the border
// uses one width (the max of the four sides) rather than per-side; inset shadow
// and conic gradient fall back to drop-shadow / radial-ish handling; the dash
// pattern is fitted to the total perimeter (so dashes distribute evenly) but is
// measured on the outer boundary, so corner dashes stretch slightly inside the
// ring.

layout(location = 0) in vec2 v_local;
layout(location = 1) flat in uint v_index;

layout(location = 0) out vec4 o_color;

struct SdfParams {
    float half_w; float half_h; uint border_style; float dash_len;
    float radius_tl; float radius_tr; float radius_br; float radius_bl;
    float border_top; float border_right; float border_bottom; float border_left;
    uint  fill_color; uint border_color; uint shadow_color; uint flags;
    float shadow_offset_x; float shadow_offset_y; float shadow_blur; float shadow_spread;
    uint  gradient_type; float gradient_angle; uint gradient_stop_count; uint reserved_2;
    uint  grad_color_0; uint grad_color_1; uint grad_color_2; uint grad_color_3;
    float grad_pos_0; float grad_pos_1; float grad_pos_2; float grad_pos_3;
};

layout(std430, set = 0, binding = 1) readonly buffer Params { SdfParams items[]; };

const uint FLAG_HAS_BORDER   = 2u;  // kSdfMatHasBorder
const uint FLAG_HAS_SHADOW   = 8u;  // kSdfMatHasShadow
const uint FLAG_HAS_GRADIENT = 16u; // kSdfMatHasGradient
const uint GRADIENT_RADIAL   = 2u;  // kGradientRadial
const uint BORDER_DASHED     = 2u;  // kBorderStyleDashed
const uint BORDER_DOTTED     = 3u;  // kBorderStyleDotted
const float PI_HALF = 1.5707963;
const float PI      = 3.1415927;

vec4 unpackRgba8(uint c)
{
    return vec4(float((c >> 24) & 0xFFu),
                float((c >> 16) & 0xFFu),
                float((c >>  8) & 0xFFu),
                float( c        & 0xFFu)) / 255.0;
}

// IQ signed rounded-box distance. p centered; b half-extents; r is per-corner
// (tl, tr, br, bl). Negative inside, positive outside.
float sdRoundBox(vec2 p, vec2 b, vec4 r)
{
    // pick the two radii on this x-side (top, bottom), then the one on this y-side.
    vec2 tb = (p.x > 0.0) ? vec2(r.y, r.z) : vec2(r.x, r.w); // x>0: (tr,br); x<0: (tl,bl)
    float rad = (p.y < 0.0) ? tb.x : tb.y;                   // y<0 is the top
    vec2 q = abs(p) - b + vec2(rad);
    return min(max(q.x, q.y), 0.0) + length(max(q, vec2(0.0))) - rad;
}

float segT(float t, float a, float b)
{
    return clamp((t - a) / max(b - a, 1e-5), 0.0, 1.0);
}

// Arc-length parameter of the point on the rounded-box BOUNDARY nearest to p,
// measured clockwise from the top edge's left end; also returns the perimeter.
// Straight edges and quarter-circle corner arcs (per-corner radii, same
// quadrant selection as sdRoundBox) sum to the full perimeter.
float borderArcLength(vec2 p, vec2 b, vec4 r, out float peri)
{
    float lt = max(2.0 * b.x - r.x - r.y, 0.0); // top
    float lr = max(2.0 * b.y - r.y - r.z, 0.0); // right
    float lb = max(2.0 * b.x - r.z - r.w, 0.0); // bottom
    float ll = max(2.0 * b.y - r.w - r.x, 0.0); // left
    float s_right  = lt + r.y * PI_HALF;
    float s_br     = s_right + lr;
    float s_bottom = s_br + r.z * PI_HALF;
    float s_bl     = s_bottom + lb;
    float s_left   = s_bl + r.w * PI_HALF;
    float s_tl     = s_left + ll;
    peri = s_tl + r.x * PI_HALF;

    vec2 tb = (p.x > 0.0) ? vec2(r.y, r.z) : vec2(r.x, r.w);
    float rad = (p.y < 0.0) ? tb.x : tb.y;
    vec2 ap = abs(p);
    vec2 cc = vec2(b.x - rad, b.y - rad); // this quadrant's corner centre (abs space)

    // Zone of the NEAREST boundary feature: the corner arc when p is past the
    // corner centre on both axes, else whichever straight edge is closer (the
    // ring's pixels sit INSIDE the box, so an outside-point test would miss).
    if (ap.x > cc.x && ap.y > cc.y) {
        vec2 c = vec2(sign(p.x) * cc.x, sign(p.y) * cc.y);
        float phi = atan(p.y - c.y, p.x - c.x); // -pi..pi
        if (p.x > 0.0 && p.y < 0.0) { return lt + rad * (phi + PI_HALF); }       // tr: -pi/2..0
        if (p.x > 0.0)              { return s_br + rad * phi; }                 // br: 0..pi/2
        if (p.y > 0.0)              { return s_bl + rad * (phi - PI_HALF); }     // bl: pi/2..pi
        return s_tl + rad * (phi + PI);                                          // tl: -pi..-pi/2
    }
    if (b.y - ap.y <= b.x - ap.x) {
        // top (runs +x from its left end) or bottom (runs -x from its right end)
        return p.y < 0.0 ? p.x + b.x - r.x : s_bottom + (b.x - r.z - p.x);
    }
    // right (runs +y) or left (runs -y)
    return p.x > 0.0 ? s_right + (p.y + b.y - r.y) : s_left + (b.y - r.w - p.y);
}

// Dash/dot coverage along the border ring. The period is fitted to the
// perimeter (count rounded to the nearest integer) so dashes distribute
// evenly instead of leaving a torn seam at the wrap point.
float dashCoverage(SdfParams m, vec2 p, vec2 b, vec4 r, float d_box, float bw, float aa)
{
    float peri;
    float s = borderArcLength(p, b, r, peri);
    if (peri <= 0.0) { return 1.0; }

    if (m.border_style == BORDER_DOTTED) {
        float spacing = m.dash_len > 0.0 ? m.dash_len : 2.0 * bw;
        spacing = peri / max(floor(peri / spacing + 0.5), 1.0);
        // distance from the nearest dot centre on the ring midline
        float ds = mod(s + 0.5 * spacing, spacing) - 0.5 * spacing;
        float radial = d_box + 0.5 * bw; // 0 at the ring midline
        float dist = length(vec2(ds, radial));
        return 1.0 - smoothstep(0.5 * bw - aa, 0.5 * bw + aa, dist);
    }

    // dashed: on-length defaults to 3x width, gap 2x (CSS-ish), then fitted.
    float on = m.dash_len > 0.0 ? m.dash_len : 3.0 * bw;
    float gap = m.dash_len > 0.0 ? m.dash_len * 0.6667 : 2.0 * bw;
    float period = on + gap;
    float n = max(floor(peri / period + 0.5), 1.0);
    period = peri / n;
    on = period * (on / (on + gap));
    float ds = mod(s, period);
    return smoothstep(-aa, aa, ds) * (1.0 - smoothstep(on - aa, on + aa, ds));
}

vec4 gradientColor(SdfParams m, vec2 p, vec2 b)
{
    float t;
    if (m.gradient_type == GRADIENT_RADIAL) {
        t = clamp(length(p) / max(length(b), 1e-3), 0.0, 1.0);
    } else { // linear (conic approximated as linear for now)
        vec2 dir = vec2(cos(m.gradient_angle), sin(m.gradient_angle));
        float ext = abs(b.x * dir.x) + abs(b.y * dir.y);
        t = clamp((dot(p, dir) + ext) / (2.0 * max(ext, 1e-3)), 0.0, 1.0);
    }
    vec4 c0 = unpackRgba8(m.grad_color_0);
    vec4 c1 = unpackRgba8(m.grad_color_1);
    vec4 c2 = unpackRgba8(m.grad_color_2);
    vec4 c3 = unpackRgba8(m.grad_color_3);
    vec4 c = mix(c0, c1, segT(t, m.grad_pos_0, m.grad_pos_1));
    if (m.gradient_stop_count >= 3u && t > m.grad_pos_1) { c = mix(c1, c2, segT(t, m.grad_pos_1, m.grad_pos_2)); }
    if (m.gradient_stop_count >= 4u && t > m.grad_pos_2) { c = mix(c2, c3, segT(t, m.grad_pos_2, m.grad_pos_3)); }
    return c;
}

void main()
{
    SdfParams m = items[v_index];
    vec2 p = v_local;
    vec2 b = vec2(m.half_w, m.half_h);
    vec4 r = vec4(m.radius_tl, m.radius_tr, m.radius_br, m.radius_bl);
    const float aa = 1.0; // ~1px analytic antialias

    float d_box = sdRoundBox(p, b, r);
    vec4 col = vec4(0.0);

    // outer drop shadow, behind the body.
    if ((m.flags & FLAG_HAS_SHADOW) != 0u) {
        vec2 sp = p - vec2(m.shadow_offset_x, m.shadow_offset_y);
        float d_s = sdRoundBox(sp, b + vec2(m.shadow_spread), r);
        float blur = max(m.shadow_blur, 1e-3);
        float sa = 1.0 - smoothstep(0.0, blur, d_s);
        vec4 sc = unpackRgba8(m.shadow_color);
        col = mix(col, sc, sc.a * sa);
    }

    // body fill (solid or gradient).
    float body_cov = 1.0 - smoothstep(-aa, aa, d_box);
    vec4 fill = ((m.flags & FLAG_HAS_GRADIENT) != 0u) ? gradientColor(m, p, b) : unpackRgba8(m.fill_color);
    col = mix(col, fill, fill.a * body_cov);

    // border ring on top of the fill, inset from the edge; dashed/dotted
    // styles modulate the ring with the perimeter dash pattern.
    if ((m.flags & FLAG_HAS_BORDER) != 0u) {
        float bw = max(max(m.border_top, m.border_right), max(m.border_bottom, m.border_left));
        float ring_cov = (1.0 - smoothstep(-aa, aa, d_box)) * smoothstep(-aa, aa, d_box + bw);
        if (m.border_style == BORDER_DASHED || m.border_style == BORDER_DOTTED) {
            ring_cov *= dashCoverage(m, p, b, r, d_box, bw, aa);
        }
        vec4 bc = unpackRgba8(m.border_color);
        col = mix(col, bc, bc.a * ring_cov);
    }

    o_color = col;
}
