#version 450

// UiBlendRenderRuntime vertex stage: CPU-placed clip-space quad + straight
// RGBA color per vertex. See blend.frag for the premultiplied contract.

layout(location = 0) in vec2 in_ndc;
layout(location = 1) in vec4 in_color; // straight RGBA, 0..1

layout(location = 0) out vec4 v_color;

void main()
{
    v_color = in_color;
    gl_Position = vec4(in_ndc, 0.0, 1.0);
}
