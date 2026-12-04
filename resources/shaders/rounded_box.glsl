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
