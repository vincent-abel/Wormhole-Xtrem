// Physically based shading shared by the shaders of solid things: a GGX highlight, a Lambert body, and
// the light of the surroundings taken from a simple sky (a colour above, a colour below, a brighter band
// at the horizon), which metal and glass mirror. Near the ground of a world, for the shaders that work
// in the site's axes (up = +y), a photographed sky (render/environment.h) gives that light its shapes:
// its clouds and bright side are mirrored, blurred with the roughness, and its spherical harmonics light
// the matt surfaces, at the brightness of the simple sky.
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
layout(std140, binding = 6) uniform PbrEnvironment {
    vec4 uEnvRot[3];      // rows: the site's axes to the picture's
    vec4 uEnvSh[9];       // irradiance / pi
    vec4 uEnvParams;      // strength, 1 / brightness of the picture's upper half, last mip level, night
};
layout(binding = 15) uniform sampler2D uEnvMap;
float pbrLuma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
// How much of the photographed sky to use: only where up is the site's +y.
float pbrEnvShare(vec3 up) { return uEnvParams.x * step(0.999, up.y); }
vec3 pbrEnvDir(vec3 d) { return vec3(dot(uEnvRot[0].xyz, d), dot(uEnvRot[1].xyz, d), dot(uEnvRot[2].xyz, d)); }
vec3 pbrEnvRadiance(vec3 d, float rough) {
    d = pbrEnvDir(d);
    vec2 uv = vec2(atan(d.z, d.x) * (0.5 / kPbrPi), acos(clamp(d.y, -1.0, 1.0)) / kPbrPi);
    return textureLod(uEnvMap, uv, max(rough * 1.2, 0.0) * uEnvParams.z * 0.75).rgb;
}
vec3 pbrEnvIrradiance(vec3 n) {
    n = pbrEnvDir(n);
    vec3 e = uEnvSh[0].rgb + uEnvSh[1].rgb * n.y + uEnvSh[2].rgb * n.z + uEnvSh[3].rgb * n.x
           + uEnvSh[4].rgb * (n.x * n.y) + uEnvSh[5].rgb * (n.y * n.z) + uEnvSh[6].rgb * (3.0 * n.z * n.z - 1.0)
           + uEnvSh[7].rgb * (n.x * n.z) + uEnvSh[8].rgb * (n.x * n.x - n.y * n.y);
    return max(e, vec3(0.0));
}
// The photographed sky at the brightness of the simple one (whose colour above is `above`).
float pbrEnvScale(vec3 above) { return pbrLuma(above) * uEnvParams.y; }
// The sky seen in direction d by a surface of that roughness.
vec3 pbrSky(vec3 d, vec3 up, vec3 above, vec3 below, float rough) {
    float h = dot(d, up), soft = 0.08 + 0.9 * rough;
    vec3 c = mix(below, above, smoothstep(-soft, soft, h));
    c += above * 0.35 * exp(-abs(h) * 6.0) * (1.0 - rough);
    float share = pbrEnvShare(up);
    if (share > 0.0) {
        // Below the horizon the picture holds its own ground: keep the simple sky's colour there.
        vec3 photo = pbrEnvRadiance(d, rough) * pbrEnvScale(above);
        photo = mix(c, photo, smoothstep(-0.12, 0.02, h));
        c = mix(c, photo, share);
    }
    return c;
}
// Light of the surroundings: `above` and `below` are the colours of the sky and of the ground.
vec3 pbrAmbient(vec3 albedo, float metal, float rough, vec3 n, vec3 v, float ao, vec3 up, vec3 above, vec3 below) {
    float nv = max(dot(n, v), 1e-3);
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    vec3 around = mix(below, above, 0.5 + 0.5 * dot(n, up));
    float share = pbrEnvShare(up);
    if (share > 0.0) {
        // The picture's light round the normal, its lower half replaced by the simple ground colour.
        vec3 photo = pbrEnvIrradiance(n) * pbrEnvScale(above);
        around = mix(around, mix(around, photo, 0.5 + 0.5 * n.y), share);
    }
    vec3 diffuse = albedo * (1.0 - metal) * around;
    // Share of the surroundings that a surface mirrors (Karis's fit of the split-sum integral).
    vec4 r = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    vec3 mirror = pbrSky(reflect(-v, n), up, above, below, rough) * (f0 * ab.x + ab.y);
    return (diffuse + mirror) * ao;
}
)";

}  // namespace wx
