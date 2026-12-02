#version 300 es

precision highp float;

uniform mat3 u_proj;

const vec2 k_quad[4] = vec2[4](
    vec2(0.0, 0.0),
    vec2(1.0, 0.0),
    vec2(0.0, 1.0),
    vec2(1.0, 1.0)
);

void main() {
    vec3 pos = u_proj * vec3(k_quad[gl_VertexID], 1.0);
    gl_Position = vec4(pos.xy, 0.0, 1.0);
}
