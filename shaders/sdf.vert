#version 450

// Render2D::UI -- SDF quad vertex shader (Phase 2 of the SDF material path).
//
// One quad per element, sized on the CPU (UiSdfRenderRuntime) to cover the box
// plus a margin for the drop shadow. The CPU passes each corner already in NDC
// (placement math stays off the GPU) together with the element-CENTERED pixel
// coordinate the fragment shader needs, and a flat instance index into the
// std430 SdfParams[] storage buffer.

layout(location = 0) in vec2 in_ndc;    // clip-space position (CPU-placed)
layout(location = 1) in vec2 in_local;  // element-centered pixel coord (+x right, +y down)
layout(location = 2) in uint in_index;  // index into the SdfParams[] buffer

layout(location = 0) out vec2 v_local;
layout(location = 1) flat out uint v_index;

void main()
{
    v_local = in_local;
    v_index = in_index;
    gl_Position = vec4(in_ndc, 0.0, 1.0);
}
