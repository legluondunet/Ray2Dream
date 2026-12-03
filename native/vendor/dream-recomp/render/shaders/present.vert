#version 450
// Two triangles form an exactly bounded quad, with no vertex buffer. A scaled oversized
// full-screen triangle would extend outside the intended letterbox area and clamp the edge
// texels into the bars. Keep every UV within [0,1] before aspect-ratio scaling.
//
// The block is declared whole in both stages because Vulkan gives the two one shared push-constant
// range; the fragment stage reads the two fields this one ignores.
layout(push_constant) uniform Push {
    vec2 scale;
    vec2 offset;
    vec2 texel;
    vec2 taps;
} push;

layout(location = 0) out vec2 v_uv;

void main() {
    const vec2 corners[6] = vec2[6](
        vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0),
        vec2(0.0, 1.0), vec2(1.0, 0.0), vec2(1.0, 1.0));
    v_uv = corners[gl_VertexIndex];
    const vec2 pos = v_uv * 2.0 - 1.0;
    gl_Position = vec4(pos * push.scale + push.offset, 0.0, 1.0);
}
