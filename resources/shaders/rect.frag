#version 300 es

precision highp float;

uniform vec4 u_color;
uniform vec2 u_round_center;
uniform vec2 u_round_half;
uniform float u_round_radius;
uniform float u_round_power;

out vec4 frag_color;

float sd_rounded_box(vec2 p, vec2 b, float r, float power);

void main() {
    float mask = 1.0;
    if (u_round_radius > 0.0) {
        float d = sd_rounded_box(gl_FragCoord.xy - u_round_center, u_round_half, u_round_radius, u_round_power);
        mask = clamp(0.5 - d, 0.0, 1.0);
        if (mask <= 0.0) {
            discard;
        }
    }
    frag_color = u_color * mask;
}
