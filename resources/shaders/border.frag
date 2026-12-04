#version 300 es

precision highp float;

uniform vec4 u_color;
uniform vec2 u_outer_center;
uniform vec2 u_outer_half;
uniform float u_outer_radius;
uniform vec2 u_inner_center;
uniform vec2 u_inner_half;
uniform float u_inner_radius;
uniform float u_round_power;

out vec4 frag_color;

float sd_rounded_box(vec2 p, vec2 b, float r, float power);

void main() {
    float d_out = sd_rounded_box(gl_FragCoord.xy - u_outer_center, u_outer_half, u_outer_radius, u_round_power);
    float outer_cov = clamp(0.5 - d_out, 0.0, 1.0);
    float inner_cov = 1.0;
    if (u_inner_half.x > 0.0 && u_inner_half.y > 0.0) {
        float d_in = sd_rounded_box(gl_FragCoord.xy - u_inner_center, u_inner_half, u_inner_radius, u_round_power);
        inner_cov = clamp(0.5 + d_in, 0.0, 1.0);
    }
    float cov = outer_cov * inner_cov;
    if (cov <= 0.0) {
        discard;
    }
    frag_color = u_color * cov;
}
