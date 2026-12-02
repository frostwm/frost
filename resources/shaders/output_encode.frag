#version 300 es

precision highp float;

in vec2 v_uv;

uniform sampler2D u_tex;
uniform highp sampler3D u_lut;
uniform float u_lut_scale;
uniform float u_lut_offset;

out vec4 frag_color;

void main() {
    vec4 color = texture(u_tex, v_uv);
    float a = color.a;
    if (a <= 1e-6) {
        frag_color = vec4(0.0);
        return;
    }
    vec3 rgb = clamp(color.rgb / a, 0.0, 1.0);
    vec3 shaped = pow(rgb, vec3(1.0 / 2.2));
    vec3 lut_coord = shaped * u_lut_scale + vec3(u_lut_offset);
    vec3 encoded = texture(u_lut, lut_coord).rgb;
    frag_color = vec4(encoded * a, a);
}
