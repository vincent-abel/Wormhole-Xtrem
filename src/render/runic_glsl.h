// The engravings of the runic design, in GLSL, for its hull and its cockpit: a braid of three strands,
// and a row of signs made of straight strokes.
#pragma once

namespace wx {

inline constexpr const char* kRunicGlsl = R"(
// The braid runs along p.x; p.y goes from -1 to 1 across its band. 1 on a strand, 0 between them; a
// strand that passes under another stops short of it.
float runicBraid(vec2 p) {
    float best = -9.0, strand = 0.0;
    for (int k = 0; k < 3; ++k) {
        float t = p.x * 2.2 + float(k) * 2.0944;
        float d = abs(p.y - 0.62 * sin(t)) / sqrt(1.0 + 1.86 * cos(t) * cos(t)), depth = sin(2.0 * t);
        if (d < 0.30 && depth > best) {
            best = depth;
            strand = 1.0 - smoothstep(0.13, 0.20, d);
        }
    }
    return strand;
}
float runicStroke(vec2 p, vec2 a, vec2 b) {
    vec2 ab = b - a;
    return length(p - a - ab * clamp(dot(p - a, ab) / dot(ab, ab), 0.0, 1.0));
}
// Signs one after the other along p.x (one a unit), p.y from -1 to 1: how far the nearest stroke is.
float runicSigns(vec2 p) {
    float id = floor(p.x), a = fract(sin(id * 12.9898 + 4.1) * 43758.5453), b = fract(sin(id * 78.233 + 1.7) * 43758.5453);
    vec2 q = vec2((fract(p.x) - 0.5) * 1.15, p.y);
    float stem = a < 0.55 ? -0.18 : 0.0, top = 0.72 - 0.36 * floor(b * 3.0);
    float d = runicStroke(q, vec2(stem, -0.75), vec2(stem, 0.75));
    d = min(d, runicStroke(q, vec2(stem, top), vec2(stem + 0.36, top - (a < 0.3 ? -0.30 : 0.34))));
    if (b > 0.35) d = min(d, runicStroke(q, vec2(stem, top - 0.50), vec2(stem + 0.36, top - 0.84)));
    if (a > 0.80) d = min(d, runicStroke(q, vec2(-0.32, top - 0.34), vec2(0.0, top)));
    if (a < 0.25) d = min(d, runicStroke(q, vec2(stem + 0.36, -0.75), vec2(stem + 0.36, 0.40)));
    return d;
}
)";

}  // namespace wx
