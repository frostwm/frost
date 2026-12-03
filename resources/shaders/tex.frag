#version 300 es

#ifdef EXTERNAL_OES
#extension GL_OES_EGL_image_external_essl3 : require
#endif

precision highp float;

in vec2 v_uv;

#ifdef EXTERNAL_OES
uniform samplerExternalOES u_tex;
#else
uniform sampler2D u_tex;
#endif

uniform float u_alpha;
uniform int u_has_alpha;

uniform int u_tf;
uniform int u_has_color_matrix;
uniform mat3 u_color_matrix;
uniform float u_luminance_mult;
uniform int u_encode_output;
uniform vec2 u_round_center;
uniform vec2 u_round_half;
uniform float u_round_radius;
uniform float u_round_power;

out vec4 frag_color;

float sd_rounded_box(vec2 p, vec2 b, float r, float power) {
    vec2 q = abs(p) - b + vec2(r);
    if (q.x <= 0.0 || q.y <= 0.0) {
        return max(q.x, q.y) - r;
    }
    if (r <= 0.0 || abs(power - 2.0) < 1e-3) {
        return length(q) - r;
    }
    float m = max(q.x, q.y);
    vec2 u = q / m;
    float L = m * pow(pow(u.x, power) + pow(u.y, power), 1.0 / power);
    vec2 g = pow(max(q / L, vec2(1e-6)), vec2(power - 1.0));
    return (L - r) / length(g);
}

vec3 eotf_srgb(vec3 v) {
    vec3 lo = v / 12.92;
    vec3 hi = pow((v + 0.055) / 1.055, vec3(2.4));
    return mix(hi, lo, lessThanEqual(v, vec3(0.04045)));
}

vec3 eotf_pq(vec3 v) {
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 32.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 128.0;
    const float c3 = 2392.0 / 128.0;
    vec3 p = pow(max(v, vec3(0.0)), vec3(1.0 / m2));
    vec3 num = max(p - c1, vec3(0.0));
    vec3 den = max(c2 - c3 * p, vec3(1e-6));
    return pow(num / den, vec3(1.0 / m1));
}

vec3 eotf_bt1886(vec3 v) {
    const float lb = 0.01;
    const float lw = 100.0;
    const float lb_pow = 0.14677992676220694; // pow(0.01, 1.0 / 2.4)
    const float lw_pow = 6.812920690579612;   // pow(100.0, 1.0 / 2.4)
    const float a = pow(lw_pow - lb_pow, 2.4);
    const float b = lb_pow / (lw_pow - lb_pow);
    return max((a * pow(max(v + b, vec3(0.0)), vec3(2.4)) - lb) / (lw - lb), vec3(0.0));
}

vec3 decode_tf(vec3 v, int tf) {
    if (tf == 1) {
        return eotf_srgb(clamp(v, 0.0, 1.0));
    }
    if (tf == 2) {
        return pow(max(v, vec3(0.0)), vec3(2.2));
    }
    if (tf == 3) {
        return eotf_pq(clamp(v, 0.0, 1.0));
    }
    if (tf == 4) {
        return eotf_bt1886(clamp(v, 0.0, 1.0));
    }
    return v;
}

void main() {
    float mask = 1.0;
    if (u_round_radius > 0.0) {
        float d = sd_rounded_box(gl_FragCoord.xy - u_round_center, u_round_half, u_round_radius, u_round_power);
        mask = clamp(0.5 - d, 0.0, 1.0);
        if (mask <= 0.0) {
            discard;
        }
    }

    vec4 color = texture(u_tex, v_uv);
    if (u_has_alpha == 0) {
        color.a = 1.0;
    }

    if (u_tf != 0) {
        float a = color.a;
        vec3 rgb = (a > 1e-5) ? (color.rgb / a) : vec3(0.0);
        rgb = decode_tf(rgb, u_tf);
        if (u_has_color_matrix != 0) {
            rgb = u_color_matrix * rgb;
        }
        rgb *= u_luminance_mult;
        if (u_encode_output != 0) {
            rgb = pow(clamp(rgb, 0.0, 1.0), vec3(1.0 / 2.2));
        }
        color.rgb = rgb * a;
    }

    frag_color = color * (u_alpha * mask);
}
