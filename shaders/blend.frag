#version 450

// UiBlendRenderRuntime fragment stage: converts the interpolated straight
// RGBA to PREMULTIPLIED form -- the pipeline's blend state is
// (srcColor ONE, dstColor ONE_MINUS_SRC_ALPHA, ADD), so the shader must emit
// rgb already scaled by alpha (decision UI_DESIGN.md #27).

layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 o_color;

void main()
{
    o_color = vec4(v_color.rgb * v_color.a, v_color.a);
}
