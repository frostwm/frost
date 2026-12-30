#version 300 es

precision highp float;

uniform vec4 u_color;
uniform vec2 u_caster_center;
uniform vec2 u_caster_half;
uniform float u_caster_radius;
uniform vec2 u_cutout_center;
uniform vec2 u_cutout_half;
uniform float u_cutout_radius;
uniform float u_round_power;
uniform float u_softness;

out vec4 frag_color;

float sd_rounded_box(vec2 p, vec2 b, float r, float power);

float shadow_falloff(float d, float softness) {
    float sigma = max(softness / 3.0, 1e-4);
    float x = clamp(d / sigma, -6.0, 6.0);
    float s = x * 0.79788456 * (1.0 + 0.044715 * x * x);
    float phi = 0.5 - 0.5 * tanh(s);
    const float edge = 0.0012124;
    return clamp((phi - edge) / (1.0 - edge), 0.0, 1.0);
}

void main() {
    float cut = 0.0;
    if (u_cutout_half.x > 0.0 && u_cutout_half.y > 0.0) {
        float d_cut = sd_rounded_box(gl_FragCoord.xy - u_cutout_center, u_cutout_half, u_cutout_radius, u_round_power);
        cut = clamp(0.5 - d_cut, 0.0, 1.0);
        if (cut >= 1.0) {
            discard;
        }
    }

    float d_shadow = sd_rounded_box(gl_FragCoord.xy - u_caster_center, u_caster_half, u_caster_radius, u_round_power);
    if (d_shadow >= u_softness) {
        discard;
    }

    float alpha = shadow_falloff(d_shadow, u_softness) * (1.0 - cut);
    if (alpha <= 0.0) {
        discard;
    }
    frag_color = u_color * alpha;
}
