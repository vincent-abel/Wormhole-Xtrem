// Physically based shading shared by the shaders of solid things: a GGX highlight, a Lambert body, and
// the light of the surroundings taken from a simple sky (a colour above, a colour below, a brighter band
// at the horizon), which metal and glass mirror.
#pragma once

namespace wx {

inline const char* const kPbrGlsl = R"(
const float kPbrPi = 3.14159265;
float pbrD(float nh, float a) {
    float a2 = a * a, d = nh * nh * (a2 - 1.0) + 1.0;
    return a2 / (kPbrPi * d * d);
}
float pbrV(float nv, float nl, float a) {
    float a2 = a * a;
    return 0.5 / max(nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2), 1e-4);
}
// Light arriving from direction l. `radiance` is what a white matt surface facing the light sends back.
vec3 pbrLight(vec3 albedo, float metal, float rough, vec3 n, vec3 v, vec3 l, vec3 radiance) {
    float nl = dot(n, l);
    if (nl <= 0.0) return vec3(0.0);
    vec3 h = normalize(v + l);
    float nv = max(dot(n, v), 1e-3), nh = max(dot(n, h), 0.0), vh = max(dot(v, h), 0.0);
    float a = max(rough * rough, 0.003);
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    vec3 f = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    vec3 spec = min(f * (pbrD(nh, a) * pbrV(nv, nl, a) * kPbrPi), vec3(12.0));
    return (albedo * (1.0 - metal) * (1.0 - f) + spec) * nl * radiance;
}
// The sky seen in direction d by a surface of that roughness.
vec3 pbrSky(vec3 d, vec3 up, vec3 above, vec3 below, float rough) {
    float h = dot(d, up), soft = 0.08 + 0.9 * rough;
    vec3 c = mix(below, above, smoothstep(-soft, soft, h));
    return c + above * 0.35 * exp(-abs(h) * 6.0) * (1.0 - rough);
}
// Light of the surroundings: `above` and `below` are the colours of the sky and of the ground.
vec3 pbrAmbient(vec3 albedo, float metal, float rough, vec3 n, vec3 v, float ao, vec3 up, vec3 above, vec3 below) {
    float nv = max(dot(n, v), 1e-3);
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    vec3 diffuse = albedo * (1.0 - metal) * mix(below, above, 0.5 + 0.5 * dot(n, up));
    // Share of the surroundings that a surface mirrors (Karis's fit of the split-sum integral).
    vec4 r = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    vec3 mirror = pbrSky(reflect(-v, n), up, above, below, rough) * (f0 * ab.x + ab.y);
    return (diffuse + mirror) * ao;
}
)";

}  // namespace wx
