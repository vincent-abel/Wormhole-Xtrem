#include "render/cockpit_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/hash.h"
#include "image/image_decode.h"
#include "model/gltf.h"
#include "model/tangents.h"
#include "render/gl_util.h"
#include "render/cockpit_mesh.h"
#include "render/pbr_glsl.h"
#include "render/runic_glsl.h"
#include "render/site_common.h"
#include "render/text.h"

namespace wx {

namespace {

using namespace cockpit;
constexpr float kPiF = float(kPi);

// What the shader needs to know of the framed canopy's panes to let the sun through them: for each, its
// plane and the four planes through its edges, which look into it.
std::vector<float> paneUniforms() {
    std::vector<float> out;
    for (const Pane& p : canopyPanes()) {
        const dvec3 centre = (p[0] + p[1] + p[2] + p[3]) * 0.25, n = normalize(cross(p[1] - p[0], p[3] - p[0]));
        auto put = [&](const dvec3& normal, const dvec3& through) {
            out.insert(out.end(), {float(normal.x), float(normal.y), float(normal.z), float(-dot(normal, through))});
        };
        put(n, p[0]);
        for (size_t k = 0; k < 4; ++k) {
            dvec3 e = normalize(cross(n, p[(k + 1) % 4] - p[k]));
            if (dot(e, centre - p[k]) < 0) e = -e;
            put(e, p[k]);
        }
    }
    return out;
}

// The grime of the glass, 512 pixels across and tileable: R = a haze of smudges, G = specks and fine
// scratches, B = streaks left by what ran down it.
std::vector<uint8_t> dirtPixels(int size) {
    auto lattice = [](int x, int y, int period, uint64_t seed) {
        x = ((x % period) + period) % period;
        y = ((y % period) + period) % period;
        return float(hashCombine(seed, uint64_t(x), uint64_t(y)) >> 40) * (1.0f / 16777216.0f);
    };
    auto noise = [&](float u, float v, int periodX, int periodY, uint64_t seed) {
        const float x = u * float(periodX), y = v * float(periodY);
        const int ix = int(std::floor(x)), iy = int(std::floor(y));
        float fx = x - float(ix), fy = y - float(iy);
        fx = fx * fx * (3.0f - 2.0f * fx);
        fy = fy * fy * (3.0f - 2.0f * fy);
        auto at = [&](int dx, int dy) {
            int px = ((ix + dx) % periodX + periodX) % periodX, py = ((iy + dy) % periodY + periodY) % periodY;
            return lattice(px, py, 4096, seed);
        };
        return (at(0, 0) * (1 - fx) + at(1, 0) * fx) * (1 - fy) + (at(0, 1) * (1 - fx) + at(1, 1) * fx) * fy;
    };
    auto fbm = [&](float u, float v, int periodX, int periodY, int octaves, uint64_t seed) {
        float sum = 0, weight = 0, gain = 1;
        for (int o = 0; o < octaves; ++o) {
            sum += gain * noise(u, v, periodX << o, periodY << o, seed + uint64_t(o));
            weight += gain;
            gain *= 0.5f;
        }
        return sum / weight;
    };
    std::vector<uint8_t> px(size_t(size) * size_t(size) * 4);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const float u = (float(x) + 0.5f) / float(size), v = (float(y) + 0.5f) / float(size);
            const float haze = std::clamp((fbm(u, v, 5, 5, 5, 11) - 0.42f) * 3.0f, 0.0f, 1.0f) * (0.6f + 0.4f * fbm(u, v, 40, 40, 2, 12));
            const float speck = std::clamp((noise(u, v, 170, 170, 13) - 0.93f) * 14.0f, 0.0f, 1.0f) * fbm(u, v, 9, 9, 3, 14);
            const float scratch = std::clamp((fbm(u + 0.35f * fbm(u, v, 3, 3, 2, 15), v, 260, 6, 2, 16) - 0.78f) * 7.0f, 0.0f, 1.0f);
            const float streak = std::clamp((fbm(u, v, 96, 3, 3, 17) - 0.52f) * 3.2f, 0.0f, 1.0f) * std::clamp((fbm(u, v, 6, 4, 3, 18) - 0.35f) * 2.5f, 0.0f, 1.0f);
            uint8_t* out = &px[(size_t(y) * size_t(size) + size_t(x)) * 4];
            out[0] = uint8_t(haze * 255.0f);
            out[1] = uint8_t(std::min(1.0f, speck + scratch) * 255.0f);
            out[2] = uint8_t(streak * 255.0f);
            out[3] = 255;
        }
    return px;
}

// The towers of a city may stand between the cockpit and the sun. One answer does for the whole room:
// it is worked out once a frame, at a point above the roof, into a texture of a single pixel.
const char* kTowersVs = R"(#version 450 core
void main() {
    gl_Position = vec4(0.0, 0.0, 0.0, 1.0);
    gl_PointSize = 1.0;
})";
const char* kTowersFsHead = "#version 450 core\n";
const char* kTowersFs = R"(
uniform vec3 uShadowAt;    // km from the camera
uniform vec3 uSiteOrigin;
uniform mat3 uSiteAxes;
out vec4 oCol;
void main() { oCol = vec4(cityShadow(transpose(uSiteAxes) * (uShadowAt - uSiteOrigin) * 1000.0)); })";

const char* kVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aPart;
layout(location=4) in vec2 aUv; layout(location=5) in float aOpen;
uniform mat4 uViewProj;
uniform mat3 uShip;        // the cockpit's axes -> world axes
uniform vec3 uEye;         // the eyes, in the cockpit's metres
uniform vec3 uLever;       // where the throttle is hinged
uniform vec3 uStickAt;     // where the stick is hinged
uniform float uThrottle;   // radians, forward
uniform vec2 uStick;       // radians: to the right, forward
uniform sampler2D uTowers; // one pixel: the share of the sun the towers of a city let through
out vec3 vModel; out vec3 vModelN; out vec3 vCol; out float vPart; out vec2 vUv; out float vOpen; flat out float vTowers;
void turnAbout(inout vec3 p, inout vec3 n, vec3 hinge, float forward, float right) {
    vec3 d = p - hinge;
    float c = cos(forward), s = sin(forward);
    d.yz = vec2(d.y * c + d.z * s, -d.y * s + d.z * c);
    n.yz = vec2(n.y * c + n.z * s, -n.y * s + n.z * c);
    c = cos(right); s = sin(right);
    d.xy = vec2(d.x * c + d.y * s, -d.x * s + d.y * c);
    n.xy = vec2(n.x * c + n.y * s, -n.x * s + n.y * c);
    p = hinge + d;
}
void main() {
    vec3 p = aPos, n = aNormal;
    // The moving parts carry their motion above their material: 16 for the throttle, 32 for the stick.
    float motion = floor(aPart / 16.0 + 0.01);
    if (motion == 1.0) turnAbout(p, n, uLever, uThrottle, 0.0);
    if (motion == 2.0) turnAbout(p, n, uStickAt, uStick.y, uStick.x);
    vModel = p;
    vModelN = n;
    vCol = aCol;
    vPart = aPart - 16.0 * motion;
    vUv = aUv;
    vOpen = aOpen;
    vTowers = texelFetch(uTowers, ivec2(0), 0).r;
    gl_Position = uViewProj * vec4(uShip * ((p - uEye) * 0.001), 1.0);
})";

const char* kFsHead = R"(#version 450 core
in vec3 vModel; in vec3 vModelN; in vec3 vCol; in float vPart; in vec2 vUv; in float vOpen; flat in float vTowers;
uniform mat3 uShip;
uniform vec3 uEye;
uniform vec3 uSunDir, uSunModel, uSunColor, uSkyUp, uSkyAbove, uSkyBelow;
uniform vec3 uBounce;          // sunlight thrown about the room by what it falls on
uniform vec3 uCabin;           // the strips of lamps under the roof
uniform float uAccent;         // the strips of accent light: what they send, 0..1
uniform float uTime, uTowersShare, uScreenGain, uKeysGain;
uniform vec4 uPane[35];        // per pane: its plane, then the planes through its four edges
uniform int uStrutCount;       // a bubble canopy's members (none: the framed canopy's panes)
uniform vec4 uStrut[128];      // per piece of a member: one end with its half width, the other end
uniform vec2 uBubbleEnds;      // where its glass starts and ends along the room
uniform int uLightCount;
uniform vec3 uLightAt[16];     // the screens and the accent strips as lamps: where, and what they send
uniform vec3 uLightColor[16];
uniform sampler2D uInstruments, uDirt;
out vec4 oCol;
float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash21(i), hash21(i + vec2(1, 0)), f.x), mix(hash21(i + vec2(0, 1)), hash21(i + vec2(1, 1)), f.x), f.y);
}
// Share of the sun that reaches a point of the room: what comes through a pane, with the soft edge of
// the shadow of the bars round it, wider further from the glass.
float sunThrough(vec3 p) {
    if (uStrutCount > 0) {
        // Under a bubble the sun gets in wherever it leaves the room above the sill, ahead of the
        // bulkhead: where it crosses the walls beside the sills, the roof or the ends.
        vec3 s = uSunModel;
        float t = 1e9;
        if (abs(s.x) > 1e-4) t = min(t, ((s.x > 0.0 ? 1.30 : -1.30) - p.x) / s.x);
        if (s.y > 1e-4) t = min(t, (0.95 - p.y) / s.y);
        if (abs(s.z) > 1e-4) t = min(t, ((s.z > 0.0 ? uBubbleEnds.y : uBubbleEnds.x) - p.z) / s.z);
        vec3 h = p + s * max(t, 0.0);
        float sill = mix(-0.89, -0.42, clamp((h.z + 2.75) / 2.2, 0.0, 1.0));
        float lit = smoothstep(-0.02, 0.03, h.y - sill) * (1.0 - smoothstep(uBubbleEnds.y - 0.03, uBubbleEnds.y - 0.005, h.z));
        // The members' shadows, softer further from them.
        for (int i = 0; i < uStrutCount && lit > 0.0; ++i) {
            vec3 a = uStrut[2 * i].xyz, ab = uStrut[2 * i + 1].xyz - a, w0 = p - a;
            float b = dot(s, ab), c = dot(ab, ab), d = dot(s, w0), e = dot(ab, w0), den = c - b * b;
            float u = den > 1e-7 ? clamp((e - b * d) / den, 0.0, 1.0) : 0.0;
            vec3 q = a + ab * u;
            float along = dot(q - p, s);
            if (along <= 0.0) continue;
            float miss = length(p + s * along - q), w = uStrut[2 * i].w, soft = 0.004 + 0.012 * along;
            lit *= smoothstep(w - soft, w + soft, miss);
        }
        return lit;
    }
    float lit = 0.0;
    for (int i = 0; i < 7; ++i) {
        vec4 plane = uPane[i * 5];
        float toward = dot(plane.xyz, uSunModel);
        if (abs(toward) < 1e-4) continue;
        float t = -(dot(plane.xyz, p) + plane.w) / toward;
        if (t <= 0.0) continue;
        vec3 h = p + uSunModel * t;
        float inside = min(min(dot(uPane[i * 5 + 1].xyz, h) + uPane[i * 5 + 1].w, dot(uPane[i * 5 + 2].xyz, h) + uPane[i * 5 + 2].w),
                           min(dot(uPane[i * 5 + 3].xyz, h) + uPane[i * 5 + 3].w, dot(uPane[i * 5 + 4].xyz, h) + uPane[i * 5 + 4].w));
        lit = max(lit, smoothstep(0.0, 0.012 + 0.02 * t, inside - 0.036));
    }
    return lit;
}
vec3 toDisplay(vec3 col) { return pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2)); }
)";

const char* kFsSolid = R"(
// A grain that fades out where it would be finer than the pixels.
float grain(vec2 q) {
    float fine = clamp(1.5 - 0.8 * (fwidth(q.x) + fwidth(q.y)), 0.0, 1.0);
    return mix(0.5, vnoise(q), fine);
}
void main() {
    vec3 nModel = normalize(vModelN);
    vec3 view = uShip * normalize(uEye - vModel);
    vec3 albedo = vCol, glow = vec3(0.0), bump = vec3(0.0);
    float metal = 0.0, rough = 0.6, coat = 0.0, glassy = 0.0;
    // Less of the sky's light low in the room and in its recesses.
    float ao = vOpen * (0.60 + 0.40 * smoothstep(-1.15, -0.30, vModel.y));
    // Two directions along the surface, for the materials that have a grain.
    vec3 t1 = normalize(cross(nModel, abs(nModel.y) < 0.8 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec3 t2 = cross(nModel, t1);
    vec2 st = vec2(dot(vModel, t1), dot(vModel, t2));
    if (vPart < 0.5) {
        // Satin paint, the livery's: a faint orange peel under a clear coat.
        float peel = grain(st * 900.0);
        albedo = vCol * (0.97 + 0.05 * vnoise(st * 6.0));
        bump = (t1 * (grain(st * 900.0 + 7.1) - 0.5) + t2 * (peel - 0.5)) * 0.05;
        rough = 0.34;
        coat = 0.6;
    } else if (vPart < 1.5) {
        // Padded and covered in a soft, finely grained skin, with a stitched seam along each joint
        // (v: metres from the nearest), or perforated where it is a rest (v below zero).
        float g = grain(st * 1500.0) * 0.6 + grain(st * 400.0) * 0.4;
        albedo = vCol * (0.88 + 0.22 * g);
        rough = 0.70 + 0.12 * g;
        bump = (t1 * (grain(st * 1500.0 + 3.7) - 0.5) + t2 * (g - 0.5)) * 0.18;
        if (vUv.y >= 0.0) {
            float row = 1.0 - smoothstep(0.0004, 0.0009, abs(vUv.y - 0.0065));
            float stitch = row * step(0.40, fract(vUv.x / 0.0055));
            float fade = clamp(1.6 - 1500.0 * fwidth(vUv.y), 0.0, 1.0);
            albedo = mix(albedo, vec3(0.32, 0.33, 0.35), stitch * fade);
            ao *= 0.55 + 0.45 * smoothstep(0.0, 0.0035, vUv.y);
        } else if (vUv.y < -1.5) {
            vec2 q = vec2(dot(vModel, t1), dot(vModel, t2)) / 0.006;
            vec2 f = fract(q + vec2(0.5 * step(0.5, fract(floor(q.y) * 0.5)), 0.0)) - 0.5;
            float hole = (1.0 - smoothstep(0.12, 0.20, length(f))) * clamp(1.6 - 2.0 * fwidth(q.x), 0.0, 1.0);
            albedo *= 1.0 - 0.55 * hole;
        }
    } else if (vPart < 2.5) {
        // Brushed metal: fine streaks along the surface.
        float streak = grain(vec2(st.x * 30.0, st.y * 2600.0)) * 0.6 + grain(vec2(st.x * 6.0, st.y * 900.0)) * 0.4;
        albedo = vCol * (0.82 + 0.30 * streak);
        metal = 1.0;
        rough = 0.26 + 0.14 * streak;
    } else if (vPart < 3.5) {
        // A screen: its picture behind glass, the dots of the panel just showing from close.
        vec3 picture = texture(uInstruments, vUv).rgb;
        vec2 dots = vUv * vec2(1024.0);
        float mesh = 0.90 + 0.10 * clamp(sin(dots.x * 6.2832) * sin(dots.y * 6.2832) + 0.7, 0.0, 1.0) * clamp(1.5 - 2.0 * fwidth(dots.x), 0.0, 1.0);
        glow = picture * mesh * uScreenGain;
        albedo = vec3(0.010);
        rough = 0.08;
        glassy = 1.0;
    } else if (vPart < 4.5) {
        // A key: a cap of satin plastic; on its top, the legend lit from behind.
        albedo = vCol * (0.92 + 0.12 * grain(st * 700.0));
        rough = 0.40;
        if (vUv.x >= 0.0) {
            vec3 legend = texture(uInstruments, vUv).rgb;
            glow = legend * uKeysGain;
            albedo += legend * 0.18;
        }
    } else if (vPart < 5.5) {
        // The seat: leather; its middle quilted in diamonds and perforated.
        float g = grain(st * 1300.0);
        albedo = vCol * (0.86 + 0.24 * g);
        rough = 0.62 + 0.1 * g;
        if (vUv.y < -1.5) {
            vec2 q = vec2(vModel.x + vModel.z, vModel.x - vModel.z) / 0.075;
            if (abs(nModel.y) < 0.6) q = vec2(vModel.x + vModel.y, vModel.x - vModel.y) / 0.075;
            vec2 f = abs(fract(q) - 0.5);
            float line = 1.0 - smoothstep(0.015, 0.05, min(f.x, f.y));
            albedo *= 1.0 - 0.45 * line * smoothstep(0.6, 0.3, abs(vModel.x) / 0.22);
            ao *= 1.0 - 0.3 * line;
        }
    } else if (vPart > 6.5 && vPart < 7.5) {
        // A lamp: the cabin's, an accent strip, or one that shows its own colour.
        float kind = vUv.x;
        glow = kind < 0.5 ? vCol * uCabin * 38.0 : (kind < 1.5 ? vCol * uAccent : vCol * 0.6);
        albedo = vec3(0.2);
        rough = 0.3;
    } else if (vPart < 8.5) {
        // The floor: a dark rubber with fine ribs across it.
        float rib = smoothstep(0.25, 0.45, abs(fract(vModel.z / 0.012) - 0.5));
        albedo = vCol * (0.75 + 0.35 * rib) * (0.9 + 0.2 * grain(vModel.xz * 40.0));
        bump = vec3(0.0, 0.0, (fract(vModel.z / 0.012) - 0.5) * rib * 0.6);
        rough = 0.82;
    } else if (vPart < 9.5) {
        // A hard panel: a dark composite under a satin coat.
        float g = grain(st * 1100.0);
        albedo = vCol * (0.90 + 0.16 * g);
        bump = (t1 * (g - 0.5) + t2 * (grain(st * 1100.0 + 9.3) - 0.5)) * 0.06;
        rough = 0.46 + 0.08 * g;
        coat = 0.25;
    } else if (vPart < 10.5) {
        // Over the door: the slanted black and yellow stripes of the hangar bays.
        float stripe = step(0.5, fract((vModel.x + vModel.y) * 9.0));
        albedo = mix(vec3(0.02), vec3(0.62, 0.42, 0.02), stripe);
        rough = 0.45;
        coat = 0.4;
    } else if (vPart < 11.5) {
        // Rubber: the grips, the boot, the pedals.
        float g = grain(st * 1800.0);
        albedo = vCol * (0.85 + 0.3 * g);
        rough = 0.80 + 0.1 * g;
    } else if (vPart > 12.5 && vPart < 13.5) {
        // Brushed alloy: fine streaks along the console, its plates parted by hair lines swept back from
        // their middle.
        bool skin = vUv.x > 5.0;
        vec2 b = skin ? vUv : st;
        float streak = grain(vec2(b.x * 12.0, b.y * 1500.0)) * 0.6 + grain(vec2(b.x * 3.0, b.y * 260.0)) * 0.4;
        albedo = vCol * (0.90 + 0.18 * streak);
        metal = 0.62;
        rough = 0.33 + 0.12 * streak;
        if (skin) {
            float x = (abs(b.x - 20.0) - 0.58 + 0.22 * abs(b.y)) / 0.44, d = abs(fract(x) - 0.5) * 0.44, w = fwidth(x) * 0.44;
            float seam = (1.0 - smoothstep(0.0007, 0.0007 + w, d)) * clamp(0.003 / w, 0.0, 1.0);
            albedo *= 1.0 - 0.60 * seam * step(0.6, abs(b.x - 20.0));
            albedo *= 0.97 + 0.06 * hash21(vec2(floor(x + 0.5), 3.0));
        }
    } else if (vPart > 13.5 && vPart < 14.5) {
        // The braid, its strands proud of a dark ground.
        float strand = runicBraid(vUv), e = 0.06;
        bump = (t1 * (runicBraid(vUv + vec2(e, 0.0)) - strand) + t2 * (runicBraid(vUv + vec2(0.0, e)) - strand)) * -0.5;
        float rim = smoothstep(0.90, 0.96, abs(vUv.y));
        albedo = mix(vCol * 0.07, vCol, max(strand, rim));
        metal = 0.62;
        rough = 0.36;
        glow = vec3(0.05, 0.16, 0.34) * (1.0 - max(strand, rim)) * uAccent * 0.35;
    } else if (vPart > 14.5) {
        // Signs: lit deep in a stone of dark crystal, or cut in the alloy with a breath of light in them.
        bool cut = vUv.x > 300.0;
        float d = runicSigns(vec2(mod(vUv.x, 300.0), vUv.y * (cut ? 1.15 : 1.0))), w = fwidth(d);
        float sign_ = 1.0 - smoothstep(0.10 - 0.5 * w, 0.15 + w, d);
        if (cut) {
            if (sign_ < 0.02) discard;
            albedo = vec3(0.03);
            glow = vCol * uAccent * 0.55 * sign_;
        } else {
            albedo = vec3(0.012, 0.016, 0.024);
            rough = 0.12;
            glassy = 1.0;
            glow = vCol * uAccent * (1.25 * sign_ + 0.20 * exp(-4.0 * d) + 0.05);
        }
    } else {
        // A placard: white letters printed on a dark plate.
        float ink = dot(texture(uInstruments, vUv).rgb, vec3(0.333));
        albedo = mix(vCol, vec3(0.62, 0.63, 0.65), clamp(ink * 1.4, 0.0, 1.0));
        rough = 0.5;
    }
    vec3 n = normalize(uShip * normalize(nModel + bump));
    // The sun through the panes, the light of the sky through them, what the sunlit parts throw back,
    // the lamps under the roof, and the screens and strips of light round the room.
    float sun = dot(uSunColor, vec3(1.0)) > 1e-4 ? sunThrough(vModel) * mix(1.0, vTowers, uTowersShare) * smoothstep(0.35, 0.8, vOpen) : 0.0;
    vec3 sunLight = uSunColor * (0.88 * sun);
    vec3 col = pbrLight(albedo, metal, rough, n, view, uSunDir, sunLight);
    // A clear coat: a second, sharper gloss over the paint.
    col += coat * 0.06 * pbrLight(vec3(1.0), 1.0, 0.12, n, view, uSunDir, sunLight);
    col += pbrAmbient(albedo, metal, rough, n, view, ao, uSkyUp, uSkyAbove, uSkyBelow) * 0.7;
    vec3 diffuse = albedo * (1.0 - 0.7 * metal) + 0.04 * metal;
    col += diffuse * ao * (uBounce + uCabin * (0.45 + 0.55 * max(nModel.y * -0.6 + 0.4, 0.0)));
    for (int i = 0; i < uLightCount; ++i) {
        vec3 l = uLightAt[i] - vModel;
        float d2 = dot(l, l);
        col += diffuse * uLightColor[i] * (0.20 + 0.80 * max(dot(nModel, l) * inversesqrt(d2), 0.0)) / (0.04 + d2) * (0.4 + 0.6 * vOpen);
    }
    // The glass over a display: the sky and the room mirrored in it, more at a glance, and a faint
    // band of sheen across it.
    if (glassy > 0.0) {
        float f = 0.03 + 0.97 * pow(1.0 - max(dot(n, view), 0.0), 5.0);
        float band = smoothstep(0.75, 1.0, sin(dot(vModel, vec3(9.0, 14.0, 4.0)))) * 0.6 + 0.4;
        col += (f + 0.012 * band) * (uSkyAbove * 0.8 + uBounce * 3.0 + uCabin * 10.0);
    }
    oCol = vec4(toDisplay(col + glow), 1.0);
})";

const char* kFsGlass = R"(
uniform float uOutside;        // 0 with the night outside .. 1 with a bright sky: reflections show less
uniform vec3 uRoomGlow;        // what the room sends to the glass
void main() {
    vec3 n = normalize(vModelN);                    // into the room
    vec3 ray = normalize(vModel - uEye);            // from the eye to the glass
    float facing = max(dot(-ray, n), 0.0);
    float fresnel = 0.035 + 0.965 * pow(1.0 - facing, 5.0);
    // Grime: smudges, specks and scratches, streaks, and what gathers along the frame.
    vec3 dirt = texture(uDirt, vCol.xy * 0.55).rgb;
    float edge = min(min(vUv.x, 1.0 - vUv.x), min(vUv.y, 1.0 - vUv.y));
    float rim = (1.0 - smoothstep(0.0, 0.07, edge)) * (0.4 + 0.6 * dirt.r + 0.4 * dirt.b);
    float grime = 0.40 * dirt.r + 0.12 * dirt.b + 0.55 * rim;
    float scratches = dirt.g;
    // Seen against the sun, the grime lights up round it and the scratches glint.
    float sunShare = mix(1.0, vTowers, uTowersShare);
    float toSun = max(dot(ray, uSunModel), 0.0);
    float through = step(0.0, dot(-n, uSunModel));              // the sun is on the far side of this pane
    float halo = through * (0.012 * pow(toSun, 10.0) + 0.20 * pow(toSun, 90.0));
    vec3 light = uSunColor * sunShare * (halo * (0.10 + grime - 0.35 * rim + 0.4 * scratches) + through * max(dot(-n, uSunModel), 0.0) * 0.012 * (grime + 0.5 * scratches));
    // The sky lights the grime too, faintly.
    light += (uSkyAbove + uSkyBelow) * 0.05 * grime;
    // The room mirrored in the glass: its lamps and screens, more where the eye glances along the pane.
    vec3 mirrored = reflect(ray, n);
    float low = smoothstep(0.5, -0.7, mirrored.y);
    light += uRoomGlow * (0.4 + 0.6 * low) * fresnel * (1.0 + 2.0 * grime) * mix(1.0, 0.25, uOutside);
    float veil = clamp(0.035 + 0.16 * grime + 0.10 * scratches + 0.30 * (fresnel - 0.035), 0.0, 0.85);
    oCol = vec4(toDisplay(light) * (1.0 - 0.5 * uOutside * (1.0 - through * toSun)), veil);
})";

const char* kGlbVs = R"(#version 450 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aTan;
layout(location=3) in vec2 aUv;
layout(location=4) in vec4 aCol;
uniform mat4 uViewProj;
uniform mat3 uShip;
uniform vec3 uEye;
uniform vec3 uLever;
uniform vec3 uStickAt;
uniform float uThrottle;
uniform vec2 uStick;
uniform float uTime;
uniform int uRole;
uniform sampler2D uTowers;
out vec3 vModel;
out vec3 vModelN;
out vec4 vT;
out vec2 vUv;
out vec4 vCol;
flat out float vTowers;
void turnAbout(inout vec3 p, inout vec3 n, inout vec3 t, vec3 hinge, float forward, float right) {
    vec3 d = p - hinge;
    float c = cos(forward), s = sin(forward);
    d.yz = vec2(d.y * c + d.z * s, -d.y * s + d.z * c);
    n.yz = vec2(n.y * c + n.z * s, -n.y * s + n.z * c);
    t.yz = vec2(t.y * c + t.z * s, -t.y * s + t.z * c);
    c = cos(right); s = sin(right);
    d.xy = vec2(d.x * c + d.y * s, -d.x * s + d.y * c);
    n.xy = vec2(n.x * c + n.y * s, -n.x * s + n.y * c);
    t.xy = vec2(t.x * c + t.y * s, -t.x * s + t.y * c);
    p = hinge + d;
}
void main() {
    vec3 p = aPos, n = aNormal, t = aTan.xyz;
    if (uRole == 10) turnAbout(p, n, t, uLever, uThrottle, 0.0);
    else if (uRole == 11) turnAbout(p, n, t, uStickAt, uStick.y, uStick.x);
    else if (uRole == 12) {
        p.y += 0.004 * sin(uTime * 2.2);
        turnAbout(p, n, t, uStickAt, uStick.y * 1.4, uStick.x * 1.4);
    }
    vModel = p;
    vModelN = n;
    vT = vec4(t, aTan.w);
    vUv = aUv;
    vCol = aCol;
    vTowers = texelFetch(uTowers, ivec2(0), 0).r;
    gl_Position = uViewProj * vec4(uShip * ((p - uEye) * 0.001), 1.0);
})";

const char* kGlbFsHead = R"(#version 450 core
in vec3 vModel;
in vec3 vModelN;
in vec4 vT;
in vec2 vUv;
in vec4 vCol;
flat in float vTowers;
uniform mat3 uShip;
uniform vec3 uEye;
uniform vec3 uSunDir, uSunModel, uSunColor, uSkyUp, uSkyAbove, uSkyBelow;
uniform vec3 uBounce, uCabin, uRoomGlow;
uniform float uAccent, uTime, uTowersShare, uScreenGain, uKeysGain, uOutside;
uniform int uDesign;
uniform vec4 uPane[35];
uniform int uStrutCount;
uniform vec4 uStrut[128];
uniform vec2 uBubbleEnds;
uniform int uLightCount;
uniform vec3 uLightAt[16];
uniform vec3 uLightColor[16];
uniform sampler2D uInstruments, uDirt;
uniform sampler2D uBaseTex, uMrTex, uNormalTex;
uniform vec4 uBaseColor;
uniform float uMetallic, uRoughness, uNormalScale, uEmissiveStrength, uClearcoat;
uniform vec3 uEmissive;
uniform int uRole;
out vec4 oCol;
float sunThrough(vec3 p) {
    if (uStrutCount > 0) {
        vec3 s = uSunModel;
        float t = 1e9;
        if (abs(s.x) > 1e-4) t = min(t, ((s.x > 0.0 ? 1.30 : -1.30) - p.x) / s.x);
        if (s.y > 1e-4) t = min(t, (0.95 - p.y) / s.y);
        if (abs(s.z) > 1e-4) t = min(t, ((s.z > 0.0 ? uBubbleEnds.y : uBubbleEnds.x) - p.z) / s.z);
        vec3 h = p + s * max(t, 0.0);
        float sill = mix(-0.89, -0.42, clamp((h.z + 2.75) / 2.2, 0.0, 1.0));
        float lit = smoothstep(-0.02, 0.03, h.y - sill) * (1.0 - smoothstep(uBubbleEnds.y - 0.03, uBubbleEnds.y - 0.005, h.z));
        for (int i = 0; i < uStrutCount && lit > 0.0; ++i) {
            vec3 a = uStrut[2 * i].xyz, ab = uStrut[2 * i + 1].xyz - a, w0 = p - a;
            float b = dot(s, ab), c = dot(ab, ab), d = dot(s, w0), e = dot(ab, w0), den = c - b * b;
            float u = den > 1e-7 ? clamp((e - b * d) / den, 0.0, 1.0) : 0.0;
            vec3 q = a + ab * u;
            float along = dot(q - p, s);
            if (along <= 0.0) continue;
            float miss = length(p + s * along - q), w = uStrut[2 * i].w, soft = 0.004 + 0.012 * along;
            lit *= smoothstep(w - soft, w + soft, miss);
        }
        return lit;
    }
    float lit = 0.0;
    for (int i = 0; i < 7; ++i) {
        vec4 plane = uPane[i * 5];
        float toward = dot(plane.xyz, uSunModel);
        if (abs(toward) < 1e-4) continue;
        float t = -(dot(plane.xyz, p) + plane.w) / toward;
        if (t <= 0.0) continue;
        vec3 h = p + uSunModel * t;
        float inside = min(min(dot(uPane[i * 5 + 1].xyz, h) + uPane[i * 5 + 1].w, dot(uPane[i * 5 + 2].xyz, h) + uPane[i * 5 + 2].w),
                           min(dot(uPane[i * 5 + 3].xyz, h) + uPane[i * 5 + 3].w, dot(uPane[i * 5 + 4].xyz, h) + uPane[i * 5 + 4].w));
        lit = max(lit, smoothstep(0.0, 0.012 + 0.02 * t, inside - 0.036));
    }
    return lit;
}
vec3 toDisplay(vec3 col) { return pow(1.0 - exp(-col * 1.15), vec3(1.0 / 2.2)); }
)";

const char* kGlbFsBody = R"(
void main() {
    vec3 gnModel = normalize(vModelN);
    vec3 view = uShip * normalize(uEye - vModel);

    // Role 20: Live dynamic MFD screen behind anti-reflective cockpit glass
    if (uRole == 20) {
        vec3 n = normalize(uShip * gnModel);
        vec3 picture = texture(uInstruments, vUv).rgb;
        vec2 dots = vUv * vec2(1024.0);
        float mesh = 0.90 + 0.10 * clamp(sin(dots.x * 6.2832) * sin(dots.y * 6.2832) + 0.7, 0.0, 1.0) * clamp(1.5 - 2.0 * fwidth(dots.x), 0.0, 1.0);
        vec3 glow = picture * mesh * uScreenGain;
        float f = 0.03 + 0.97 * pow(1.0 - max(dot(n, view), 0.0), 5.0);
        float band = smoothstep(0.75, 1.0, sin(dot(vModel, vec3(9.0, 14.0, 4.0)))) * 0.6 + 0.4;
        vec3 col = (f + 0.010 * band) * (uSkyAbove * 0.7 + uBounce * 2.5 + uCabin * 8.0);
        oCol = vec4(toDisplay(col + glow), 1.0);
        return;
    }

    // Role 21: Backlit keycap legends from live instrument atlas
    if (uRole == 21) {
        vec3 n = normalize(uShip * gnModel);
        vec3 legend = texture(uInstruments, vUv).rgb;
        vec3 albedo = vec3(0.05) + legend * 0.22;
        vec3 glow = legend * uKeysGain;
        vec3 col = pbrAmbient(albedo, 0.0, 0.40, n, view, 0.85, uSkyUp, uSkyAbove, uSkyBelow) * 0.6 + albedo * (uBounce + uCabin);
        oCol = vec4(toDisplay(col + glow), 1.0);
        return;
    }

    // Roles 3, 4, 5: Luminous recessed accent edge-lighting (cyan / gold / amber) with optical core falloff
    if (uRole >= 3 && uRole <= 5) {
        vec3 n = normalize(uShip * gnModel);
        float ndv = max(dot(n, view), 0.0);
        float core = 0.62 + 0.58 * pow(ndv, 1.3);
        vec3 hot = mix(uEmissive, vec3(1.0), 0.24 * pow(ndv, 2.4));
        vec3 glow = hot * uEmissiveStrength * core * (0.52 + 0.88 * uAccent);
        oCol = vec4(toDisplay(glow), 1.0);
        return;
    }

    // Role 6: Overhead cabin lamps
    if (uRole == 6) {
        vec3 glow = uEmissive * uCabin * 38.0;
        oCol = vec4(toDisplay(glow), 1.0);
        return;
    }

    // Role 7: Illuminated status LEDs & guarded pushbutton indicators with lens core highlight
    if (uRole == 7) {
        vec3 n = normalize(uShip * gnModel);
        float ndv = max(dot(n, view), 0.0);
        float core = 0.68 + 0.52 * pow(ndv, 1.5);
        vec3 hot = mix(uEmissive, vec3(1.0), 0.28 * pow(ndv, 2.8));
        vec3 glow = hot * uEmissiveStrength * core * (0.72 + 0.42 * uAccent);
        oCol = vec4(toDisplay(glow), 1.0);
        return;
    }

    // Role 12: Runic sculpted cyan-gold crystalline steering focal gem with deep sapphire-cyan core & crisp specular facets
    if (uRole == 12) {
        vec3 n = normalize(uShip * gnModel);
        float ndv = max(dot(n, view), 0.0);
        float fres = pow(1.0 - ndv, 3.0);
        float innerCore = pow(ndv, 3.2);
        float pulse = 0.92 + 0.08 * sin(uTime * 2.4 + vModel.y * 16.0);
        float caustic = 0.5 + 0.5 * sin(vModel.x * 130.0 + vModel.y * 90.0) * cos(vModel.z * 115.0 - vModel.y * 75.0);
        vec3 deepSapphire = vec3(0.014, 0.13, 0.28);
        vec3 midCyan = vec3(0.05, 0.48, 0.74);
        vec3 brightCore = vec3(0.32, 0.90, 1.0);
        vec3 goldRim = vec3(1.0, 0.78, 0.28);
        vec3 col = mix(deepSapphire, midCyan, pow(ndv, 1.1) * (0.78 + 0.22 * caustic));
        col += brightCore * innerCore * (0.65 + 0.35 * caustic) * pulse;
        col += mix(vec3(0.28, 0.85, 1.0), goldRim, 0.62) * fres * 1.35 * pulse;
        vec3 fwdWorld = normalize(uShip * vec3(0.22, 0.46, -0.86));
        col += pbrLight(vec3(1.0), 0.16, 0.05, n, view, uSunDir, uSunColor * 1.1 + vec3(0.28, 0.36, 0.45));
        col += pbrLight(vec3(1.0), 0.12, 0.07, n, view, fwdWorld, vec3(0.65, 0.76, 0.88));
        oCol = vec4(toDisplay(col), 1.0);
        return;
    }

    // Roles 0, 10, 11: Full PBR interior surfaces, throttle & flight stick/yoke with COLOR_0 curvature wear & cavity AO
    vec3 T = normalize(vT.xyz - gnModel * dot(vT.xyz, gnModel));
    vec3 B = cross(gnModel, T) * (vT.w < 0.0 ? -1.0 : 1.0);
    vec3 nmap = texture(uNormalTex, vUv).rgb * 2.0 - 1.0;
    nmap.xy *= uNormalScale;
    vec3 nModel = normalize(T * nmap.x + B * nmap.y + gnModel * max(nmap.z, 0.14));
    vec3 n = normalize(uShip * nModel);
    vec3 gn = normalize(uShip * gnModel);

    vec4 baseSample = texture(uBaseTex, vUv);
    vec4 mrSample = texture(uMrTex, vUv);
    float wear = vCol.r;
    float cavAo = vCol.g;
    float tone = vCol.b;

    vec3 albedo = baseSample.rgb * uBaseColor.rgb;
    albedo *= mix(0.90, 1.10, tone);
    albedo *= mix(1.0, 1.15, wear * 0.48);
    albedo *= mix(0.44, 1.0, cavAo);

    float metal = clamp(uMetallic * mrSample.b + wear * 0.10 * (1.0 - uMetallic), 0.0, 1.0);
    float rough = clamp(uRoughness * mrSample.g + 0.08 * (1.0 - cavAo) - 0.06 * wear, 0.07, 0.94);
    float ao = mix(0.46, 1.0, cavAo) * (0.62 + 0.38 * smoothstep(-1.15, -0.25, vModel.y));

    float sun = dot(uSunColor, vec3(1.0)) > 1e-4 ? sunThrough(vModel) * mix(1.0, vTowers, uTowersShare) : 0.0;
    vec3 sunLight = uSunColor * (0.95 * sun);
    vec3 col = pbrLight(albedo, metal, rough, n, view, uSunDir, sunLight);
    // Exterior planet/space key fill coming through the canopy from ahead-above so metals & bevels read crisply in orbit
    vec3 extKeyDir = normalize(uShip * vec3(0.08, 0.36, -0.93));
    vec3 extKeyCol = (uDesign == 2 ? vec3(0.28, 0.25, 0.21) : vec3(0.24, 0.26, 0.30)) * (0.55 + 0.45 * cavAo);
    col += pbrLight(albedo, metal, rough, n, view, extKeyDir, extKeyCol);
    if (uClearcoat > 0.5) {
        col += 0.48 * pbrLight(vec3(0.0), 0.0, 0.11, gn, view, uSunDir, sunLight);
        col += 0.35 * pbrLight(vec3(0.0), 0.0, 0.14, gn, view, extKeyDir, extKeyCol);
    }
    vec3 skyA = max(uSkyAbove, vec3(0.030, 0.036, 0.048));
    vec3 skyB = max(uSkyBelow, vec3(0.016, 0.018, 0.022));
    col += pbrAmbient(albedo, metal, rough, n, view, ao, uSkyUp, skyA, skyB) * 0.82;
    vec3 diffuse = albedo * (1.0 - 0.72 * metal) + 0.04 * metal;
    col += diffuse * ao * (uBounce + uCabin * (0.50 + 0.50 * max(nModel.y * -0.5 + 0.5, 0.0)) + vec3(0.018, 0.021, 0.028));
    // Analytic MFD, trim & orb bounce lighting (both GGX specular + soft wrap diffuse)
    float roughBounce = clamp(rough + 0.08, 0.14, 0.94);
    for (int i = 0; i < uLightCount; ++i) {
        vec3 lVec = uLightAt[i] - vModel;
        float d2 = dot(lVec, lVec);
        vec3 lModelDir = lVec * inversesqrt(max(d2, 1e-5));
        vec3 lWorldDir = normalize(uShip * lModelDir);
        float atten = 1.0 / (0.045 + d2 * 1.45);
        vec3 lRad = uLightColor[i] * atten * (0.35 + 0.65 * cavAo);
        col += pbrLight(albedo, metal, roughBounce, n, view, lWorldDir, lRad * 2.5);
        float wrap = max((dot(nModel, lModelDir) + 0.35) / 1.35, 0.0);
        col += diffuse * lRad * wrap * 0.52;
    }
    oCol = vec4(toDisplay(col), 1.0);
})";

const char* kGlbGlassFs = R"(
void main() {
    vec3 n = normalize(vModelN);
    vec3 ray = normalize(vModel - uEye);
    if (dot(n, -ray) < 0.0) n = -n;
    float facing = max(dot(-ray, n), 0.0);
    float fresnel = 0.030 + 0.970 * pow(1.0 - facing, 4.2);
    float grazing = pow(1.0 - facing, 2.6);

    // Edge distance from canopy framing (vUv.x: left..right, vUv.y: sill..header)
    float edgeU = min(vUv.x, 1.0 - vUv.x);
    float edgeV = min(vUv.y, 1.0 - vUv.y);
    float edge = min(edgeU, edgeV);
    float rim = 1.0 - smoothstep(0.0, 0.14, edge);
    float sideRim = 1.0 - smoothstep(0.0, 0.18, edgeU);

    // Delicate micro-roughness, dust specks & faint streaks concentrated near the frame edges
    vec3 dirt = texture(uDirt, vUv * vec2(2.4, 1.6)).rgb;
    float fineDust = dirt.g;
    float smudge = dirt.r * (0.16 + 0.84 * rim);
    float streak = dirt.b * (0.14 + 0.86 * rim);
    float grime = 0.26 * smudge + 0.10 * streak + 0.40 * rim * (0.35 + 0.65 * dirt.r);

    // Exterior sun glint & Mie scatter on micro-dust
    float sunShare = mix(1.0, vTowers, uTowersShare);
    float toSun = max(dot(ray, uSunModel), 0.0);
    float through = step(-0.25, dot(-n, uSunModel));
    float halo = through * (0.014 * pow(toSun, 8.0) + 0.22 * pow(toSun, 72.0));
    vec3 light = uSunColor * sunShare * (halo * (0.08 + 0.85 * grime + 0.50 * fineDust)
                 + through * max(dot(-n, uSunModel), 0.0) * 0.016 * (grime + 0.60 * fineDust));

    // Grazing Fresnel sky/planet sheen along curved canopy glass (keeps center ultra-clean!)
    vec3 extTint = max(uSkyAbove + uSkyBelow, vec3(0.18, 0.22, 0.28));
    vec3 designTint = uDesign == 0 ? vec3(0.76, 0.93, 1.0)
                    : (uDesign == 1 ? vec3(1.0, 0.92, 0.82) : vec3(1.0, 0.90, 0.70));
    light += extTint * designTint * (0.095 * fresnel + 0.060 * grazing * (0.30 + 0.70 * sideRim) + 0.028 * grime);
    // Subtle micro-dust & fine-scratch catch near edges under exterior planet/sunlight
    light += extTint * fineDust * (0.014 + 0.095 * rim) * (0.35 + 0.65 * fresnel);

    // Subtle faint MFD screen reflection along the LOWER glass (vFromBottom = 1 - vUv.y due to glTF V flip!)
    float vFromBottom = 1.0 - vUv.y;
    float lowerMask = smoothstep(0.34, 0.02, vFromBottom) * smoothstep(0.0, 0.05, vFromBottom);
    if (lowerMask > 0.001) {
        float refY = clamp((vFromBottom - 0.02) / 0.30, 0.0, 1.0);
        vec3 mfdRef = vec3(0.0);
        if (vUv.x > 0.24 && vUv.x < 0.76) {
            float mu = (vUv.x - 0.24) / 0.52;
            float mv = mix(0.73, 0.99, refY);
            float fade = smoothstep(0.0, 0.12, mu) * smoothstep(1.0, 0.88, mu);
            mfdRef = textureLod(uInstruments, vec2(mu, mv), 3.8).rgb * fade;
        } else if (vUv.x <= 0.24 && vUv.x > 0.03) {
            float mu = (vUv.x - 0.03) / 0.21 * 0.49;
            float mv = mix(0.41, 0.71, refY);
            float fade = smoothstep(0.03, 0.07, vUv.x) * smoothstep(0.24, 0.20, vUv.x);
            mfdRef = textureLod(uInstruments, vec2(mu, mv), 3.8).rgb * fade;
        } else if (vUv.x >= 0.76 && vUv.x < 0.97) {
            float mu = 0.505 + (vUv.x - 0.76) / 0.21 * 0.49;
            float mv = mix(0.41, 0.71, refY);
            float fade = smoothstep(0.76, 0.80, vUv.x) * smoothstep(0.97, 0.93, vUv.x);
            mfdRef = textureLod(uInstruments, vec2(mu, mv), 3.8).rgb * fade;
        }
        light += mfdRef * lowerMask * (0.20 + 0.80 * fresnel) * mix(0.11, 0.03, uOutside);
    }

    // Soft interior room/accent glow reflection on grazing angles
    vec3 mirrored = reflect(ray, n);
    float low = smoothstep(0.45, -0.65, mirrored.y);
    light += uRoomGlow * (0.35 + 0.65 * low) * (0.12 + 0.88 * fresnel) * (1.0 + 1.3 * grime) * mix(1.0, 0.25, uOutside);

    // Ultra-clean center alpha (~1.6%), delicate Fresnel + edge dust veil toward the frame
    float veil = clamp(0.012 + 0.048 * rim + 0.15 * (fresnel - 0.030) + 0.075 * grime + 0.045 * fineDust * rim, 0.0, 0.52);
    oCol = vec4(toDisplay(light) * (1.0 - 0.35 * uOutside * (1.0 - through * toSun)), veil);
})";

struct CockpitGlbVertex {
    float px, py, pz;
    float nx, ny, nz;
    float tx, ty, tz, tw;
    float u, v;
    float cr, cg, cb, ca;
};

GLuint makeSolidTex(uint8_t r, uint8_t g, uint8_t b) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    const uint8_t px[4] = {r, g, b, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

GLuint uploadCockpitTex(const Image& img, bool srgb) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, 8.0f);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return t;
}

int cockpitRoleFromName(const std::string& name) {
    if (name.find("cockpit_canopy_glass") != std::string::npos) return 30;
    if (name.find("cockpit_screen") != std::string::npos) return 20;
    if (name.find("cockpit_key_legend") != std::string::npos) return 21;
    if (name.find("cockpit_seam_cyan") != std::string::npos) return 3;
    if (name.find("cockpit_seam_gold") != std::string::npos) return 4;
    if (name.find("cockpit_seam_amber") != std::string::npos) return 5;
    if (name.find("cockpit_lamp_cabin") != std::string::npos) return 6;
    if (name.find("cockpit_lamp_status") != std::string::npos) return 7;
    if (name.find("cockpit_throttle") != std::string::npos) return 10;
    if (name.find("cockpit_stick") != std::string::npos) return 11;
    if (name.find("cockpit_orb_crystal") != std::string::npos) return 12;
    return 0;
}

bool cockpitClearcoatFromName(const std::string& name) {
    return name.find("ceramic") != std::string::npos || name.find("orange") != std::string::npos ||
           name.find("basalt") != std::string::npos;
}

}  // namespace

CockpitRenderer::CockpitRenderer(const std::string& assetsDirectory) {
    program_ = makeProgram("cockpit", kVs, (std::string(kFsHead) + kPbrGlsl + kRunicGlsl + kFsSolid).c_str());
    glbProgram_ = makeProgram("cockpit glb", kGlbVs, (std::string(kGlbFsHead) + kPbrGlsl + kGlbFsBody).c_str());
    glbGlassProgram_ = makeProgram("cockpit glb glass", kGlbVs, (std::string(kGlbFsHead) + kGlbGlassFs).c_str());
    glassProgram_ = makeProgram("cockpit glass", kVs, (std::string(kFsHead) + kFsGlass).c_str());
    towersProgram_ = makeProgram("cockpit towers", kTowersVs, (std::string(kTowersFsHead) + kSunShadowGlsl + kCityShadowGlsl + kTowersFs).c_str());
    whiteTex_ = makeSolidTex(255, 255, 255);
    flatNormalTex_ = makeSolidTex(128, 128, 255);
    glGenTextures(1, &towersTex_);
    glBindTexture(GL_TEXTURE_2D, towersTex_);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, 1, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &towersFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, towersFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, towersTex_, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    std::vector<Vertex> verts;
    for (int design = 0; design < kShipDesignCount; ++design) {
        const Mesh mesh = buildMesh(ShipDesign(design));
        Room& room = rooms_[design];
        room.solidFirst = GLint(verts.size());
        room.solidCount = GLsizei(mesh.glassStart);
        room.glassFirst = GLint(verts.size() + mesh.glassStart);
        room.glassCount = GLsizei(mesh.verts.size() - mesh.glassStart);
        verts.insert(verts.end(), mesh.verts.begin(), mesh.verts.end());
        // The lamps of the room: the three screens, whose colour is set each frame, then the strips of accent light.
        for (const dvec3& at : mesh.screens) room.lightAt.insert(room.lightAt.end(), {float(at.x), float(at.y), float(at.z)});
        for (const RoomLight& l : mesh.accents) {
            room.lightAt.insert(room.lightAt.end(), {float(l.at.x), float(l.at.y), float(l.at.z)});
            room.accentColor.insert(room.accentColor.end(), {l.r, l.g, l.b});
        }
        for (const auto& strut : mesh.struts) room.struts.insert(room.struts.end(), strut.begin(), strut.end());
        if (!assetsDirectory.empty()) {
            const std::string file = std::string("cockpit_") + shipDesignId(ShipDesign(design)) + ".glb";
            loadCockpitGlb(assetsDirectory + "/models/" + file, file.c_str(), room.glbBatches);
        }
    }
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(Vertex)), verts.data(), GL_STATIC_DRAW);
    const struct {
        GLint size;
        size_t offset;
    } attributes[] = {{3, offsetof(Vertex, px)}, {3, offsetof(Vertex, nx)}, {3, offsetof(Vertex, r)},
                      {1, offsetof(Vertex, part)}, {2, offsetof(Vertex, u)},  {1, offsetof(Vertex, open)}};
    for (GLuint i = 0; i < 6; ++i) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, attributes[i].size, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(attributes[i].offset));
    }
    glBindVertexArray(0);

    // The screens' texture, with mipmaps so that it stays clean when seen small.
    glGenTextures(1, &instrumentTex_);
    glBindTexture(GL_TEXTURE_2D, instrumentTex_);
    int levels = 1;
    while ((kAtlasW >> levels) > 0 && (kAtlasH >> levels) > 0) ++levels;
    glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, kAtlasW, kAtlasH);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, 8.0f);      // the keys are often seen at a slant
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &instrumentFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, instrumentFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, instrumentTex_, 0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGenerateMipmap(GL_TEXTURE_2D);

    const int dirtSize = 512;
    const std::vector<uint8_t> dirt = dirtPixels(dirtSize);
    glGenTextures(1, &dirtTex_);
    glBindTexture(GL_TEXTURE_2D, dirtTex_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, dirtSize, dirtSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, dirt.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glBindTexture(GL_TEXTURE_2D, 0);
}

CockpitRenderer::~CockpitRenderer() {
    for (Room& r : rooms_) {
        for (const GlbBatch& b : r.glbBatches) {
            glDeleteBuffers(1, &b.vbo);
            glDeleteBuffers(1, &b.ibo);
            glDeleteVertexArrays(1, &b.vao);
        }
    }
    for (GLuint t : glbTextures_) glDeleteTextures(1, &t);
    if (whiteTex_) glDeleteTextures(1, &whiteTex_);
    if (flatNormalTex_) glDeleteTextures(1, &flatNormalTex_);
    if (glbProgram_) glDeleteProgram(glbProgram_);
    if (glbGlassProgram_) glDeleteProgram(glbGlassProgram_);
    glDeleteFramebuffers(1, &instrumentFbo_);
    glDeleteFramebuffers(1, &towersFbo_);
    glDeleteTextures(1, &towersTex_);
    glDeleteProgram(towersProgram_);
    glDeleteTextures(1, &instrumentTex_);
    glDeleteTextures(1, &dirtTex_);
    glDeleteBuffers(1, &vbo_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(program_);
    glDeleteProgram(glassProgram_);
}

bool CockpitRenderer::loadCockpitGlb(const std::string& path, const char* label, std::vector<GlbBatch>& outBatches) {
    model::GltfFile file;
    std::string error;
    std::vector<std::string> warnings;
    if (!model::readGltf(path, file, error, warnings)) return false;

    std::unordered_map<int, GLuint> uploaded;
    auto getTex = [&](int imgIdx, bool srgb, GLuint fallback) -> GLuint {
        if (imgIdx < 0 || size_t(imgIdx) >= file.images.size()) return fallback;
        const int key = imgIdx * 2 + (srgb ? 1 : 0);
        if (auto it = uploaded.find(key); it != uploaded.end()) return it->second;
        Image decoded;
        std::string decErr;
        if (!decodeImage(file.images[size_t(imgIdx)].bytes, file.images[size_t(imgIdx)].mime, decoded, decErr)) {
            uploaded[key] = fallback;
            return fallback;
        }
        const GLuint tex = uploadCockpitTex(decoded, srgb);
        glbTextures_.push_back(tex);
        uploaded[key] = tex;
        return tex;
    };

    std::vector<GlbBatch> batches;
    for (const model::GltfNode& node : file.nodes) {
        if (node.mesh < 0 || size_t(node.mesh) >= file.meshes.size()) continue;
        for (const model::GltfPrimitive& srcPrim : file.meshes[size_t(node.mesh)]) {
            if (srcPrim.pos.empty() || srcPrim.idx.empty()) continue;
            model::GltfPrimitive prim = srcPrim;
            if (prim.tan.empty() && !prim.nrm.empty() && !prim.uv0.empty()) model::generateTangents(prim);
            const size_t nVerts = prim.vertexCount();
            std::vector<CockpitGlbVertex> verts(nVerts);
            for (size_t i = 0; i < nVerts; ++i) {
                float p[3], n[3] = {0, 1, 0}, t[3] = {1, 0, 0};
                model::matPoint(node.world, &prim.pos[i * 3], p);
                if (prim.nrm.size() >= (i + 1) * 3) model::matVector(node.world, &prim.nrm[i * 3], n);
                const float nLen = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (nLen > 1e-6f) { n[0] /= nLen; n[1] /= nLen; n[2] /= nLen; }
                float tw = 1.0f;
                if (prim.tan.size() >= (i + 1) * 4) {
                    model::matVector(node.world, &prim.tan[i * 4], t);
                    const float tLen = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
                    if (tLen > 1e-6f) { t[0] /= tLen; t[1] /= tLen; t[2] /= tLen; }
                    tw = prim.tan[i * 4 + 3];
                }
                const float u = prim.uv0.size() >= (i + 1) * 2 ? prim.uv0[i * 2] : 0.0f;
                const float v = prim.uv0.size() >= (i + 1) * 2 ? prim.uv0[i * 2 + 1] : 0.0f;
                float cr = 0.0f, cg = 1.0f, cb = 0.5f, ca = 1.0f;
                if (prim.col.size() >= (i + 1) * 4) {
                    cr = float(prim.col[i * 4 + 0]) / 255.0f;
                    cg = float(prim.col[i * 4 + 1]) / 255.0f;
                    cb = float(prim.col[i * 4 + 2]) / 255.0f;
                    ca = float(prim.col[i * 4 + 3]) / 255.0f;
                }
                verts[i] = {p[0], p[1], p[2], n[0], n[1], n[2], t[0], t[1], t[2], tw, u, v, cr, cg, cb, ca};
            }

            GlbBatch batch;
            batch.indexCount = GLsizei(prim.idx.size());
            batch.baseTex = whiteTex_;
            batch.mrTex = whiteTex_;
            batch.normalTex = flatNormalTex_;
            if (prim.material >= 0 && size_t(prim.material) < file.materials.size()) {
                const model::ModelMaterial& m = file.materials[size_t(prim.material)];
                std::memcpy(batch.baseColor, m.baseColor, sizeof(batch.baseColor));
                batch.metallic = m.metallic;
                batch.roughness = m.roughness;
                batch.normalScale = m.normalScale;
                std::memcpy(batch.emissive, m.emissive, sizeof(batch.emissive));
                batch.emissiveStrength = m.emissiveStrength;
                batch.role = cockpitRoleFromName(m.name);
                batch.clearcoat = cockpitClearcoatFromName(m.name);
                if (m.base.present()) batch.baseTex = getTex(m.base.image, true, whiteTex_);
                if (m.metalRough.present()) batch.mrTex = getTex(m.metalRough.image, false, whiteTex_);
                if (m.normal.present()) batch.normalTex = getTex(m.normal.image, false, flatNormalTex_);
            }

            glGenVertexArrays(1, &batch.vao);
            glGenBuffers(1, &batch.vbo);
            glGenBuffers(1, &batch.ibo);
            glBindVertexArray(batch.vao);
            glBindBuffer(GL_ARRAY_BUFFER, batch.vbo);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(CockpitGlbVertex)), verts.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, batch.ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(prim.idx.size() * sizeof(uint32_t)), prim.idx.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(CockpitGlbVertex), reinterpret_cast<void*>(offsetof(CockpitGlbVertex, px)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(CockpitGlbVertex), reinterpret_cast<void*>(offsetof(CockpitGlbVertex, nx)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(CockpitGlbVertex), reinterpret_cast<void*>(offsetof(CockpitGlbVertex, tx)));
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(CockpitGlbVertex), reinterpret_cast<void*>(offsetof(CockpitGlbVertex, u)));
            glEnableVertexAttribArray(4);
            glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(CockpitGlbVertex), reinterpret_cast<void*>(offsetof(CockpitGlbVertex, cr)));
            batches.push_back(batch);
        }
    }
    glBindVertexArray(0);
    if (batches.empty()) return false;
    std::fprintf(stderr, "cockpit: loaded %s (%zu batches)\n", label, batches.size());
    outBatches = std::move(batches);
    return true;
}

void CockpitRenderer::drawInstruments(TextRenderer& t, const CockpitInstruments& d) {
    // The screens are a texture of their own: their text has one size whatever the window's (the HUD
    // sets the renderer's scale from the window), and the HUD sets it again for its own frame.
    const float hudScale = t.scale();
    t.setScale(1.0f);
    // The graphs keep a sample every quarter of a second, the last half minute.
    constexpr size_t kSamples = 120;
    if (d.time < lastSample_ - 1.0) {
        speedHistory_.clear();
        rangeHistory_.clear();
        lastSample_ = -1;
    }
    if (lastSample_ < 0 || d.time >= lastSample_ + 0.25) {
        lastSample_ = d.time;
        speedHistory_.push_back(float(saturate(d.speedFraction)));
        rangeHistory_.push_back(float(saturate(d.rangeFraction)));
        if (speedHistory_.size() > kSamples) speedHistory_.erase(speedHistory_.begin());
        if (rangeHistory_.size() > kSamples) rangeHistory_.erase(rangeHistory_.begin());
    }
    const bool blink = std::fmod(d.time, 1.0) < 0.6;

    auto rgba = [](float r, float g, float b, float a = 1.0f) { return Rgba{r, g, b, a}; };
    const Rgba cyan = rgba(0.50f, 0.92f, 1.0f), bright = rgba(0.82f, 0.97f, 1.0f), dim = rgba(0.36f, 0.66f, 0.78f, 0.75f), faint = rgba(0.40f, 0.75f, 0.90f, 0.22f),
               label = rgba(0.60f, 0.80f, 0.90f, 0.85f), amber = rgba(1.0f, 0.72f, 0.25f), green = rgba(0.40f, 1.0f, 0.55f), red = rgba(1.0f, 0.32f, 0.24f),
               ink = rgba(0.01f, 0.03f, 0.05f), track = rgba(0.30f, 0.55f, 0.68f, 0.28f);
    const TextStyle small{FontFace::SemiBold, 17.0f, 1.5f, 0.0f}, medium{FontFace::SemiBold, 22.0f, 1.0f, 0.0f}, body{FontFace::Medium, 20.0f, 0.5f, 0.0f},
        big{FontFace::SemiBold, 44.0f, 0.0f, 0.0f};
    auto with = [](Rgba c, float a) { return Rgba{c.r, c.g, c.b, c.a * a}; };
    auto textRight = [&](float x, float y, const std::string& s, Rgba c, const TextStyle& st) { t.text(x - t.textWidth(s, st), y, s, c, st); };
    auto textCentre = [&](float x, float y, const std::string& s, Rgba c, const TextStyle& st) { t.text(x - 0.5f * t.textWidth(s, st), y, s, c, st); };
    // A text cut to a width, with a mark where it was cut.
    auto fit = [&](const std::string& s, float width, const TextStyle& st) {
        if (t.textWidth(s, st) <= width) return s;
        std::string cut = s;
        while (!cut.empty() && t.textWidth(cut + "~", st) > width) cut.pop_back();
        return cut + "~";
    };
    // The glass of a screen: a deep blue fading down, a fine grid, a frame of light along its edge.
    auto background = [&](const Rect& r) {
        t.box(r.x, r.y, r.w, r.h, {}, rgba(0.016f, 0.044f, 0.068f), rgba(0.006f, 0.018f, 0.030f));
        for (float x = r.x + 32; x < r.x + r.w; x += 32) t.rect(x, r.y + 34, 1, r.h - 40, rgba(0.4f, 0.75f, 0.9f, 0.035f));
        for (float y = r.y + 50; y < r.y + r.h; y += 32) t.rect(r.x + 4, y, r.w - 8, 1, rgba(0.4f, 0.75f, 0.9f, 0.035f));
        t.boxOutline(r.x + 2, r.y + 2, r.w - 4, r.h - 4, {6, 0}, 1.5f, with(cyan, 0.35f));
    };
    // The page's tabs along the top, the first one chosen, and a title on the right.
    auto tabs = [&](const Rect& r, std::initializer_list<const char*> names, const std::string& title, Rgba titleColor) {
        float x = r.x + 10;
        bool first = true;
        for (const char* name : names) {
            const float w = t.textWidth(name, small) + 20;
            if (first) {
                t.box(x, r.y + 8, w, 24, {3, 0}, cyan, with(cyan, 0.8f));
                textCentre(x + w / 2, r.y + 8 + (24 - t.lineHeight(small)) / 2, name, ink, small);
            } else {
                t.boxOutline(x, r.y + 8, w, 24, {3, 0}, 1.0f, faint);
                textCentre(x + w / 2, r.y + 8 + (24 - t.lineHeight(small)) / 2, name, dim, small);
            }
            x += w + 6;
            first = false;
        }
        textRight(r.x + r.w - 12, r.y + 8 + (24 - t.lineHeight(small)) / 2, title, titleColor, small);
        t.rect(r.x + 8, r.y + 38, r.w - 16, 1, faint);
    };
    // A dial of 270 degrees on a logarithmic scale: its track, the arc to the value, marks with names
    // and finer marks between, a pointer, and in its middle a name and the value.
    auto dial = [&](float cx, float cy, float radius, double fraction, Rgba color, const std::vector<std::pair<double, const char*>>& marks, double minorStep,
                    const std::string& name, const std::string& value) {
        const float from = 0.75f * kPiF, sweep = 1.5f * kPiF, f = float(saturate(fraction));
        t.arc(cx, cy, radius, from, from + sweep, 10.0f, track);
        if (f > 0.002f) t.arc(cx, cy, radius, from, from + sweep * f, 10.0f, color);
        t.arc(cx, cy, radius - 16, from, from + sweep, 1.2f, faint);
        for (double m = 0.0; m <= 1.0001; m += minorStep) {
            const float a = from + sweep * float(m), c = std::cos(a), s = std::sin(a);
            t.line(cx + c * (radius - 20), cy + s * (radius - 20), cx + c * (radius - 13), cy + s * (radius - 13), 1.2f, dim);
        }
        for (const auto& [at, text] : marks) {
            const float a = from + sweep * float(at), c = std::cos(a), s = std::sin(a);
            t.line(cx + c * (radius - 24), cy + s * (radius - 24), cx + c * (radius + 6), cy + s * (radius + 6), 2.0f, bright);
            const float lx = cx + c * (radius + 22), ly = cy + s * (radius + 20);
            textCentre(lx, ly - t.lineHeight(small) / 2, text, label, small);
        }
        const float a = from + sweep * f, c = std::cos(a), s = std::sin(a);
        // The pointer stays on the rim, clear of the figures in the middle.
        t.triangle(cx + c * (radius - 7), cy + s * (radius - 7), cx + c * (radius - 22) - s * 6, cy + s * (radius - 22) + c * 6, cx + c * (radius - 22) + s * 6,
                   cy + s * (radius - 22) - c * 6, bright);
        t.disc(cx + c * radius, cy + s * radius, 6.5f, bright);
        const float inner = 2.0f * (radius - 22.0f);
        textCentre(cx, cy - 36, name, label, small);
        const TextStyle& vs = t.textWidth(value, big) < inner ? big : medium;
        textCentre(cx, cy - 12, fit(value, inner, vs), color, vs);
    };
    // A bar of segments that light up to a share.
    auto segments = [&](float x, float y, float w, float h, double fraction, Rgba color, int count) {
        const float gap = 3, sw = (w - gap * float(count - 1)) / float(count);
        const int lit = int(std::lround(saturate(fraction) * count));
        for (int i = 0; i < count; ++i) t.box(x + float(i) * (sw + gap), y, sw, h, {1.5f, 0}, i < lit ? color : track, i < lit ? with(color, 0.75f) : track);
    };
    // A graph of the last moments: a grid, the line, the area under it.
    auto graph = [&](const Rect& g, const std::vector<float>& samples, Rgba color, const char* name) {
        t.box(g.x, g.y, g.w, g.h, {4, 0}, rgba(0.0f, 0.02f, 0.035f, 0.85f), rgba(0.0f, 0.03f, 0.05f, 0.85f));
        t.boxOutline(g.x, g.y, g.w, g.h, {4, 0}, 1.0f, faint);
        for (int i = 1; i < 4; ++i) t.rect(g.x + 2, g.y + g.h * float(i) / 4, g.w - 4, 1, rgba(0.4f, 0.75f, 0.9f, 0.10f));
        for (int i = 1; i < 6; ++i) t.rect(g.x + g.w * float(i) / 6, g.y + 2, 1, g.h - 4, rgba(0.4f, 0.75f, 0.9f, 0.07f));
        t.text(g.x + 8, g.y + 5, name, dim, small);
        textRight(g.x + g.w - 8, g.y + 5, "30 S", with(dim, 0.7f), small);
        if (samples.size() < 2) return;
        const float step = (g.w - 8) / float(kSamples - 1), x0 = g.x + g.w - 4 - step * float(samples.size() - 1);
        auto yOf = [&](float v) { return g.y + g.h - 4 - (g.h - 8) * v; };
        for (size_t i = 0; i + 1 < samples.size(); ++i) {
            const float xa = x0 + step * float(i), xb = xa + step;
            t.shape(xa, yOf(samples[i]), xb, yOf(samples[i + 1]), xb, g.y + g.h - 4, xa, g.y + g.h - 4, with(color, 0.16f));
            t.line(xa, yOf(samples[i]), xb, yOf(samples[i + 1]), 2.0f, color);
        }
        t.disc(x0 + step * float(samples.size() - 1), yOf(samples.back()), 4.0f, bright);
    };

    glBindFramebuffer(GL_FRAMEBUFFER, instrumentFbo_);
    glViewport(0, 0, kAtlasW, kAtlasH);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    // The wide display in the middle: the speed on a dial on the left, the distance to what is near on
    // one on the right, and between them the heading on a tape over the horizon.
    const Rect& r = kMainRect;
    const float ballX = r.x + 312, ballW = 400, ballY = r.y + 62, ballH = r.h - 70, cx = ballX + ballW / 2, cy = ballY + ballH / 2 + 4;
    const double degrees = std::fmod(d.heading * 180.0 / kPi + 720.0, 360.0);
    {
        background(r);
        t.text(r.x + 14, r.y + 10, d.speedAlert ? "FASTER THAN LIGHT" : "FLIGHT", d.speedAlert ? amber : label, small);
        textRight(r.x + r.w - 14, r.y + 10, d.driveBusy ? "DRIVE ACTIVE" : "NAVIGATION", d.driveBusy ? amber : label, small);
        dial(r.x + 150, r.y + 158, 82, d.speedFraction, d.speedAlert ? amber : cyan, {{0.0, "1"}, {0.354, "KM"}, {0.708, "1K"}, {1.0, "C"}}, 1.0 / 8.477, "SPEED",
             d.speedText);
        dial(r.x + r.w - 150, r.y + 158, 82, d.rangeFraction, d.rangeAlert ? amber : cyan, {{0.0, "1M"}, {0.188, "KM"}, {0.375, "1K"}, {0.699, "AU"}, {1.0, "LY"}}, 1.0 / 16.0,
             d.rangeTitle, d.rangeText);
        // The tape.
        const float tapeY = r.y + 8, tapeH = 46, tapeX = ballX, tapeW = ballW, mid = tapeX + tapeW / 2, perDegree = 4.2f;
        t.box(tapeX, tapeY, tapeW, tapeH, {4, 0}, rgba(0.0f, 0.03f, 0.05f, 0.9f), rgba(0.0f, 0.02f, 0.035f, 0.9f));
        t.boxOutline(tapeX, tapeY, tapeW, tapeH, {4, 0}, 1.0f, faint);
        for (int mark = 0; mark < 360; mark += 5) {
            const double away = std::remainder(double(mark) - degrees, 360.0);
            const float x = mid + float(away) * perDegree;
            if (x < tapeX + 6 || x > tapeX + tapeW - 6) continue;
            const bool major = mark % 10 == 0;
            t.rect(x, tapeY + tapeH - (major ? 14.0f : 8.0f), major ? 2.0f : 1.0f, major ? 12.0f : 6.0f, major ? label : dim);
            if (mark % 30 == 0 && std::fabs(away) < 42.0 && std::fabs(away) > 13.0) {
                char text[8];
                if (mark % 90 == 0) std::snprintf(text, sizeof text, "%c", "NESW"[mark / 90]);
                else std::snprintf(text, sizeof text, "%02d", mark / 10);
                textCentre(x, tapeY + 4, text, mark % 90 == 0 ? bright : label, medium);
            }
        }
        char hdg[16];
        std::snprintf(hdg, sizeof hdg, "%03d", int(degrees + 0.5) % 360);
        t.box(mid - 32, tapeY + 2, 64, 28, {4, 0}, ink, ink);
        t.boxOutline(mid - 32, tapeY + 2, 64, 28, {4, 0}, 1.5f, amber);
        t.triangle(mid - 7, tapeY + 30, mid + 7, tapeY + 30, mid, tapeY + 38, amber);
        textCentre(mid, tapeY + 4, hdg, amber, medium);
    }
    // Left: the throttle and the push of the engines, the pitch and the roll, the speed of the last moments.
    {
        const Rect& f = kFlightRect;
        background(f);
        const Rgba color = d.speedAlert ? amber : cyan;
        char throttle[24];
        std::snprintf(throttle, sizeof throttle, "THR x%.*f", d.throttle >= 10.0 ? 1 : 2, d.throttle);
        tabs(f, {"FLT", "ENG", "PWR", "SYS"}, "FLIGHT", label);
        const float x = f.x + 14, w = f.w - 28;
        t.text(x, f.y + 46, throttle, bright, medium);
        textRight(x + w, f.y + 48, "THROTTLE", label, small);
        segments(x, f.y + 74, w, 10, std::log(d.throttle / 0.02) / std::log(2500.0), cyan, 32);
        t.text(x, f.y + 90, "PWR", bright, medium);
        char thrust[16];
        std::snprintf(thrust, sizeof thrust, "%d %%", int(std::lround(saturate(d.thrust) * 100.0)));
        textRight(x + w, f.y + 92, thrust, amber, small);
        segments(x, f.y + 118, w, 10, d.thrust, amber, 32);
        // The pitch and the roll in figures, side by side.
        auto readout = [&](float bx, const char* name, double value) {
            char text[16];
            std::snprintf(text, sizeof text, "%+.1f", value);
            t.box(bx, f.y + 140, 230, 60, {5, 0}, rgba(0.0f, 0.03f, 0.05f, 0.9f), rgba(0.0f, 0.02f, 0.04f, 0.9f));
            t.boxOutline(bx, f.y + 140, 230, 60, {5, 0}, 1.0f, faint);
            t.text(bx + 10, f.y + 146, name, label, small);
            textRight(bx + 208, f.y + 150, text, bright, big);
            t.text(bx + 212, f.y + 152, "o", dim, small);
        };
        readout(x, "PITCH", d.pitch * 180.0 / kPi);
        readout(x + w - 230, "ROLL", d.roll * 180.0 / kPi);
        textRight(x + w, f.y + 206, d.ground ? "REF  GROUND" : "REF  GALACTIC", dim, small);
        graph({x, f.y + 232, w, 78}, speedHistory_, color, "SPD");
    }
    // Right: the target, the hyperdrive and its charge, four lamps, the distance of the last moments.
    {
        const Rect& n = kNavRect;
        background(n);
        const Rgba color = d.rangeAlert ? amber : cyan;
        tabs(n, {"NAV", "MAP", "JMP", "COM"}, d.driveBusy ? "DRIVE ACTIVE" : "NAVIGATION", d.driveBusy ? amber : label);
        const float x = n.x + 14, w = n.w - 28;
        t.box(x, n.y + 46, w, 30, {4, 0}, with(d.hasTarget ? amber : dim, 0.12f), with(d.hasTarget ? amber : dim, 0.06f));
        t.boxOutline(x, n.y + 46, w, 30, {4, 0}, 1.0f, with(d.hasTarget ? amber : dim, 0.6f));
        t.text(x + 8, n.y + 46 + (30 - t.lineHeight(body)) / 2, fit(d.targetText, w - 16, body), d.hasTarget ? amber : dim, body);
        const Rgba drive = d.driveBusy ? amber : green;
        t.disc(x + 7, n.y + 96, 5.0f, drive);
        if (d.driveBusy) t.boxGlow(x + 2, n.y + 91, 10, 10, {5, 0}, 6, with(amber, 0.5f));
        t.text(x + 20, n.y + 84, fit(d.driveText, w - 20, medium), drive, medium);
        segments(x, n.y + 112, w, 8, d.driveProgress >= 0 ? d.driveProgress : (d.driveBusy ? 0.0 : 1.0), d.driveProgress >= 0 ? amber : with(green, 0.6f), 36);
        t.text(x, n.y + 124, fit(d.driveHint, w, small), label, small);
        // The four lamps: the gear, the ground, the drive and the warning.
        const struct {
            const char* name;
            bool on;
            Rgba color;
        } lamps[4] = {{"GEAR", d.gearDown, green}, {"LAND", d.landed, green}, {"HYPR", d.driveBusy, amber}, {"WARN", d.warning && blink, red}};
        for (int i = 0; i < 4; ++i) {
            const float lw = (w - 18) / 4, lx = x + float(i) * (lw + 6), ly = n.y + 152, lh = 48;
            const Rgba c = lamps[i].color;
            if (lamps[i].on) {
                t.boxGlow(lx, ly, lw, lh, {6, 0}, 8, with(c, 0.45f));
                t.box(lx, ly, lw, lh, {6, 0}, c, with(c, 0.8f));
            } else {
                t.box(lx, ly, lw, lh, {6, 0}, with(c, 0.07f), with(c, 0.04f));
            }
            t.boxOutline(lx, ly, lw, lh, {6, 0}, 1.5f, with(c, lamps[i].on ? 1.0f : 0.45f));
            textCentre(lx + lw / 2, ly + (lh - t.lineHeight(medium)) / 2, lamps[i].name, lamps[i].on ? ink : with(c, 0.55f), medium);
        }
        graph({x, n.y + 214, w, 96}, rangeHistory_, color, d.rangeTitle.c_str());
    }
    // The small displays of the side consoles.
    {
        // The power's distribution: four bars, the engines' following the thrust.
        const Rect& p = smallDisplayRect(kPowerDisplay);
        background(p);
        t.text(p.x + 10, p.y + 6, "PWR DIST", label, small);
        const double share[4] = {0.25 + 0.7 * saturate(d.thrust), 0.62, 0.48, 0.80};
        const char* names[4] = {"ENG", "SHLD", "SYS", "LIFE"};
        for (int i = 0; i < 4; ++i) {
            const float x = p.x + 112 + float(i) * 34, h = 58, y = p.y + 8;
            t.box(x, y, 22, h, {2, 0}, track, track);
            const float lit = float(h * saturate(share[i]));
            t.box(x, y + h - lit, 22, lit, {2, 0}, i == 0 ? amber : cyan, with(i == 0 ? amber : cyan, 0.7f));
            textCentre(x + 11, y + h + 2, names[i], dim, small);
        }
        char total[16];
        std::snprintf(total, sizeof total, "%d %%", int(std::lround(100.0 * (share[0] + share[1] + share[2] + share[3]) / 4.0)));
        t.text(p.x + 10, p.y + 30, total, bright, medium);
        t.text(p.x + 10, p.y + 58, "REACTOR", dim, small);
    }
    {
        // The systems: a line each, with its lamp.
        const Rect& p = smallDisplayRect(kSystemsDisplay);
        background(p);
        const struct {
            const char* name;
            const char* value;
            Rgba color;
        } rows[4] = {{"COOLANT", "72 %", green}, {"O2", "98 %", green}, {"HULL", "100 %", green}, {"GEAR", d.gearDown ? "DOWN" : "UP", d.gearDown ? green : cyan}};
        for (int i = 0; i < 4; ++i) {
            const float y = p.y + 6 + float(i) * 20;
            t.disc(p.x + 14, y + 9, 4.0f, rows[i].color);
            t.text(p.x + 26, y, rows[i].name, label, small);
            textRight(p.x + p.w - 10, y, rows[i].value, rows[i].color, small);
        }
    }
    {
        // The radios: two frequencies and the transponder, with the signal's strength moving.
        const Rect& p = smallDisplayRect(kCommsDisplay);
        background(p);
        t.text(p.x + 10, p.y + 6, "COM 1", label, small);
        textRight(p.x + 170, p.y + 4, "121.50", bright, medium);
        t.text(p.x + 10, p.y + 32, "COM 2", label, small);
        textRight(p.x + 170, p.y + 30, "243.00", dim, medium);
        t.text(p.x + 10, p.y + 60, "IFF  MODE 3", dim, small);
        for (int i = 0; i < 5; ++i) {
            const float h = 8.0f + 10.0f * float(i), on = float(0.5 + 0.5 * std::sin(d.time * 1.3 + i)) > 0.25f ? 1.0f : 0.3f;
            t.box(p.x + 190 + float(i) * 11, p.y + 70 - h, 7, h, {1, 0}, with(green, on), with(green, on * 0.7f));
        }
    }
    {
        // A radar scope: rings, the sweep turning, a few echoes.
        const Rect& p = smallDisplayRect(kRadarDisplay);
        background(p);
        const float cx = p.x + 62, cy = p.y + 44, rr = 38;
        for (float k : {1.0f, 0.66f, 0.33f}) t.arc(cx, cy, rr * k, 0.0f, 2.0f * kPiF, 1.2f, faint);
        t.line(cx - rr, cy, cx + rr, cy, 1.0f, faint);
        t.line(cx, cy - rr, cx, cy + rr, 1.0f, faint);
        const float sweep = float(std::fmod(d.time * 1.6, 2.0 * kPi));
        for (int k = 0; k < 6; ++k) {
            const float a = sweep - float(k) * 0.08f;
            t.line(cx, cy, cx + std::cos(a) * rr, cy + std::sin(a) * rr, 2.0f, with(green, 0.8f - 0.13f * float(k)));
        }
        const float echoes[3][2] = {{0.7f, 0.5f}, {2.4f, 0.8f}, {4.1f, 0.35f}};
        for (const auto& e : echoes) t.disc(cx + std::cos(e[0]) * rr * e[1], cy + std::sin(e[0]) * rr * e[1], 3.0f, d.hasTarget ? amber : green);
        t.text(p.x + 116, p.y + 8, "RADAR", label, small);
        t.text(p.x + 116, p.y + 32, d.hasTarget ? "1 TARGET" : "CLEAR", d.hasTarget ? amber : green, medium);
        t.text(p.x + 116, p.y + 60, "RNG 50 KM", dim, small);
    }
    // The legends of the keys, each lit or not, with its little lamp over it; the placards.
    {
        const bool live[kLiveLegends] = {d.gearDown, d.landed, d.driveBusy, d.warning && blink, d.hasTarget, d.thrust > 0.02};
        for (int i = 0; i < kLegendCount; ++i) {
            const Rect c = legendCell(i);
            const Legend& l = kLegends[i];
            const bool on = i < kLiveLegends ? live[i] : l.lit;
            const Rgba tint = l.glow == Glow::Cyan ? cyan : l.glow == Glow::Amber ? amber : l.glow == Glow::Green ? green : l.glow == Glow::Red ? red : rgba(0.92f, 0.94f, 0.96f);
            t.box(c.x + c.w / 2 - 22, c.y + 4, 44, 5, {2, 0}, on ? tint : with(tint, 0.12f), on ? tint : with(tint, 0.12f));
            textCentre(c.x + c.w / 2, c.y + 12, l.text, on ? tint : with(rgba(0.80f, 0.84f, 0.88f), 0.42f), medium);
        }
        for (int i = 0; i < kPlacardCount; ++i) {
            const Rect c = placardCell(i);
            textCentre(c.x + c.w / 2, c.y + (c.h - t.lineHeight(small)) / 2, kPlacards[i], rgba(1.0f, 1.0f, 1.0f), small);
        }
    }
    t.flush(kAtlasW, kAtlasH);
    // The horizon, cut to its window: the sky and the ground turn and slide behind a fixed symbol.
    {
        glEnable(GL_SCISSOR_TEST);
        glScissor(int(ballX), kAtlasH - int(ballY + ballH), int(ballW), int(ballH));
        const float perRadian = 260.0f;
        const float upX = float(std::sin(d.roll)), upY = float(-std::cos(d.roll)), alongX = -upY, alongY = upX;
        const float hx = cx - upX * float(d.pitch) * perRadian, hy = cy - upY * float(d.pitch) * perRadian, reach = 600.0f;
        const Rgba sky = d.ground ? rgba(0.10f, 0.34f, 0.60f) : rgba(0.03f, 0.12f, 0.24f), ground = d.ground ? rgba(0.36f, 0.22f, 0.10f) : rgba(0.02f, 0.06f, 0.11f);
        t.shape(hx - alongX * reach, hy - alongY * reach, hx + alongX * reach, hy + alongY * reach, hx + alongX * reach + upX * reach, hy + alongY * reach + upY * reach,
                hx - alongX * reach + upX * reach, hy - alongY * reach + upY * reach, sky);
        t.shape(hx - alongX * reach, hy - alongY * reach, hx + alongX * reach, hy + alongY * reach, hx + alongX * reach - upX * reach, hy + alongY * reach - upY * reach,
                hx - alongX * reach - upX * reach, hy - alongY * reach - upY * reach, ground);
        t.line(hx - alongX * reach, hy - alongY * reach, hx + alongX * reach, hy + alongY * reach, 2.0f, rgba(0.92f, 0.96f, 1.0f));
        for (int mark = -90; mark <= 90; mark += 5) {
            if (mark == 0) continue;
            const float offset = float(mark * kPi / 180.0) * perRadian, half = mark % 10 == 0 ? 40.0f : 18.0f;
            const float mx = hx + upX * offset, my = hy + upY * offset;
            t.line(mx - alongX * half, my - alongY * half, mx + alongX * half, my + alongY * half, mark % 10 == 0 ? 2.0f : 1.2f, rgba(0.92f, 0.96f, 1.0f, 0.85f));
            if (mark % 10 == 0) {
                const std::string n = std::to_string(std::abs(mark));
                for (float side : {-1.0f, 1.0f}) textCentre(mx + alongX * (half + 18) * side, my + alongY * (half + 18) * side - 9, n, rgba(0.92f, 0.96f, 1.0f, 0.85f), small);
            }
        }
        t.flush(kAtlasW, kAtlasH);
        glDisable(GL_SCISSOR_TEST);
        // The roll's scale over it, its pointer turning with the horizon, and the fixed symbol of the ship.
        const float rollR = ballH * 0.5f - 6;
        for (int mark : {-60, -45, -30, -20, -10, 0, 10, 20, 30, 45, 60}) {
            const float a = -0.5f * kPiF + float(mark) * kPiF / 180.0f, c = std::cos(a), s = std::sin(a), len = mark % 30 == 0 ? 14.0f : 8.0f;
            t.line(cx + c * rollR, cy + s * rollR, cx + c * (rollR - len), cy + s * (rollR - len), 2.0f, rgba(0.92f, 0.96f, 1.0f, 0.9f));
        }
        t.arc(cx, cy, rollR, -0.5f * kPiF - kPiF / 3, -0.5f * kPiF + kPiF / 3, 1.2f, rgba(0.92f, 0.96f, 1.0f, 0.6f));
        {
            const float a = -0.5f * kPiF - float(d.roll), c = std::cos(a), s = std::sin(a), rr = rollR - 16;
            t.triangle(cx + c * rr, cy + s * rr, cx + c * (rr - 13) - s * 7, cy + s * (rr - 13) + c * 7, cx + c * (rr - 13) + s * 7, cy + s * (rr - 13) - c * 7, amber);
        }
        t.line(cx - 78, cy, cx - 30, cy, 4.0f, ink);
        t.line(cx + 30, cy, cx + 78, cy, 4.0f, ink);
        t.line(cx - 76, cy, cx - 32, cy, 2.5f, amber);
        t.line(cx + 32, cy, cx + 76, cy, 2.5f, amber);
        t.line(cx - 32, cy, cx - 16, cy + 12, 2.5f, amber);
        t.line(cx - 16, cy + 12, cx, cy, 2.5f, amber);
        t.line(cx, cy, cx + 16, cy + 12, 2.5f, amber);
        t.line(cx + 16, cy + 12, cx + 32, cy, 2.5f, amber);
        t.disc(cx, cy, 3.0f, amber);
        t.boxOutline(ballX, ballY, ballW, ballH, {6, 0}, 1.5f, with(cyan, 0.5f));
        t.flush(kAtlasW, kAtlasH);
    }
    t.setScale(hudScale);
    glBindTexture(GL_TEXTURE_2D, instrumentTex_);
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void CockpitRenderer::draw(const CockpitView& view) {
    const ShipView& ship = view.ship;
    const Room& room = rooms_[int(ship.design)];
    const ShipMeasures& measures = shipMeasures(ship.design);
    const Basis& b = ship.ship;
    // In hyperspace the light is the tunnel's: it comes from the bright end ahead. It takes a moment
    // to take over from the star's and to give way to it again.
    const double dt = lastTime_ < 0 ? 0.0 : clampd(ship.time - lastTime_, 0.0, 0.1);
    lastTime_ = ship.time;
    hyper_ += ((ship.hyperspace ? 1.0 : 0.0) - hyper_) * std::min(1.0, 2.5 * dt);
    const double flicker = 0.85 + 0.15 * std::sin(ship.time * 23.0) * std::sin(ship.time * 7.1);
    auto toModel = [&](const dvec3& v) { return dvec3(dot(v, b.right), dot(v, b.up), -dot(v, b.fwd)); };
    auto toWorld = [&](const dvec3& v) { return b.right * v.x + b.up * v.y - b.fwd * v.z; };
    const dvec3 sunModel = normalize(toModel(ship.sunDir) * (1.0 - hyper_) + dvec3(0.0, 0.08, -1.0) * hyper_);
    const dvec3 sunWorld = toWorld(sunModel);
    const float tunnel[3] = {0.50f, 0.72f, 1.0f};
    float sunColor[3], skyAbove[3], skyBelow[3], bounce[3], cabin[3], roomGlow[3];
    // How much of the sun finds its way in: all of it from ahead or above, little from behind.
    const double sunIn = saturate(0.55 + 0.75 * dot(sunModel, normalize(dvec3(0, 0.55, -0.8))));
    double sunLuma = 0, skyLuma = 0;
    for (int i = 0; i < 3; ++i) {
        sunColor[i] = float(lerp(ship.sunColor[i] * view.sunVisible, tunnel[i] * 0.9 * flicker, hyper_));
        skyAbove[i] = float(lerp(ship.skyAbove[i], tunnel[i] * 0.16 * flicker, hyper_));
        skyBelow[i] = float(lerp(ship.skyBelow[i], tunnel[i] * 0.10 * flicker, hyper_));
        bounce[i] = float(0.055 * sunColor[i] * sunIn);
        sunLuma += sunColor[i] / 3.0;
        skyLuma += (skyAbove[i] + skyBelow[i]) / 6.0;
    }
    // The lamps under the roof are turned down by day; the screens and the keys keep their brightness.
    const double bright = saturate(2.2 * skyLuma + 0.25 * sunLuma * sunIn);
    const bool runic = view.ship.design == ShipDesign::Runic;      // lit by cool lamps
    const float lampTint[3] = {runic ? 0.62f : 1.0f, runic ? 0.84f : 0.88f, runic ? 1.0f : 0.70f};
    for (int i = 0; i < 3; ++i) {
        cabin[i] = float((0.030 - 0.016 * bright) * lampTint[i]);
        roomGlow[i] = float(0.25 * cabin[i] + 0.35 * bounce[i] + (i == 0 ? 0.010 : i == 1 ? 0.022 : 0.028));
    }

    auto toWorldKm = [&](const dvec3& metres) { return toWorld(metres - view.headM) / 1000.0; };
    const float siteAxes[9] = {float(ship.siteEast.x), float(ship.siteEast.y), float(ship.siteEast.z), float(ship.siteUp.x),    float(ship.siteUp.y),
                               float(ship.siteUp.z),   float(ship.siteNorth.x), float(ship.siteNorth.y), float(ship.siteNorth.z)};
    // The city's shadow, read once above the roof.
    glBindFramebuffer(GL_FRAMEBUFFER, towersFbo_);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(towersProgram_);
    setVec3(towersProgram_, "uShadowAt", toWorldKm(dvec3(0.0, 1.3, -0.4)));
    glUniformMatrix3fv(glGetUniformLocation(towersProgram_, "uSiteAxes"), 1, GL_FALSE, siteAxes);
    setVec3(towersProgram_, "uSiteOrigin", ship.siteOriginKm);
    bindSunShadows(towersProgram_, ship.siteOriginKm, ship.siteEast, ship.siteUp, ship.siteNorth);
    setVec3(towersProgram_, "uSunSite", ship.cityHeightTex ? dvec3(dot(ship.sunDir, ship.siteEast), dot(ship.sunDir, ship.siteUp), dot(ship.sunDir, ship.siteNorth)) : dvec3(0, 1, 0));
    setFloat(towersProgram_, "uCityMap", ship.cityHeightTex ? 1.0 : 0.0);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, ship.cityHeightTex);
    setInt(towersProgram_, "uCityHeight", 5);
    glBindVertexArray(vao_);
    glDrawArrays(GL_POINTS, 0, 1);

    glBindFramebuffer(GL_FRAMEBUFFER, view.pictureFbo);
    glViewport(0, 0, view.width, view.height);
    // What is already in the picture is outside: the cockpit is drawn over it with a depth buffer of
    // its own, from a few centimetres in front of the eyes.
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

    const Mat4 viewProj = viewProjection(view.camera, view.fovY, view.aspect, 0.00004);
    const float axes[9] = {float(b.right.x), float(b.right.y), float(b.right.z), float(b.up.x), float(b.up.y), float(b.up.z), float(-b.fwd.x), float(-b.fwd.y), float(-b.fwd.z)};
    static const std::vector<float> panes = paneUniforms();
    const bool useGlb = !room.glbBatches.empty();
    bool hasGlbGlass = false;
    for (const GlbBatch& batch : room.glbBatches) {
        if (batch.role == 30) { hasGlbGlass = true; break; }
    }
    const int designIdx = ship.design == ShipDesign::Modern ? 0 : (ship.design == ShipDesign::Classic ? 1 : 2);

    // Analytic MFD, trim & focal-orb bounce lighting (brighter at night/space, tailored per ship design).
    const double accent = 0.48 + 0.34 * (1.0 - bright);
    std::vector<float> lightAt;
    std::vector<float> lightColor;
    if (useGlb) {
        auto addLight = [&](float x, float y, float z, float r, float g, float bCol) {
            lightAt.insert(lightAt.end(), {x, y, z});
            lightColor.insert(lightColor.end(), {r, g, bCol});
        };
        const float aScale = float(accent);
        if (ship.design == ShipDesign::Modern) {
            // Crisp cyan-white MFD bounce onto titanium bezels, ceramic bolsters & HOTAS
            addLight( 0.00f, -0.34f, -0.82f, 0.048f, 0.135f, 0.185f);  // Center main MFD
            addLight(-0.52f, -0.26f, -0.71f, 0.036f, 0.105f, 0.145f);  // Left flight MFD
            addLight( 0.52f, -0.26f, -0.71f, 0.036f, 0.105f, 0.145f);  // Right nav MFD
            addLight( 0.00f, -0.21f, -0.86f, 0.022f * aScale, 0.080f * aScale, 0.105f * aScale);  // Brow cyan strip
            addLight(-0.55f, -0.36f, -0.52f, 0.022f * aScale, 0.075f * aScale, 0.100f * aScale);  // Left throttle bounce
            addLight( 0.55f, -0.36f, -0.52f, 0.022f * aScale, 0.075f * aScale, 0.100f * aScale);  // Right stick bounce
            addLight( 0.00f,  0.56f, -0.52f, 0.055f, 0.064f, 0.078f);  // Overhead cabin fill
        } else if (ship.design == ShipDesign::Classic) {
            // Warm amber avionics + cyan MFD bounce onto riveted alloy bezels, yoke & throttle
            addLight( 0.00f, -0.34f, -0.82f, 0.085f, 0.095f, 0.080f);  // Center main MFD
            addLight(-0.52f, -0.26f, -0.71f, 0.045f, 0.095f, 0.115f);  // Left flight MFD
            addLight( 0.52f, -0.26f, -0.71f, 0.045f, 0.095f, 0.115f);  // Right nav MFD
            addLight( 0.00f, -0.20f, -0.85f, 0.115f * aScale, 0.062f * aScale, 0.018f * aScale);  // Warm amber brow
            addLight(-0.54f, -0.36f, -0.52f, 0.085f * aScale, 0.048f * aScale, 0.016f * aScale);  // Throttle amber bounce
            addLight( 0.00f, -0.44f, -0.56f, 0.055f * aScale, 0.045f * aScale, 0.030f * aScale);  // Yoke center fill
            addLight( 0.00f,  0.56f, -0.52f, 0.072f, 0.062f, 0.050f);  // Overhead warm cabin fill
        } else {
            // Runic: warm burnished-gold conduit bounce + luminous cyan-gold crystal orb glow!
            addLight( 0.00f, -0.34f, -0.82f, 0.095f, 0.088f, 0.055f);  // Center main MFD (warm-tinted)
            addLight(-0.52f, -0.26f, -0.71f, 0.055f, 0.085f, 0.088f);  // Left flight MFD
            addLight( 0.52f, -0.26f, -0.71f, 0.055f, 0.085f, 0.088f);  // Right nav MFD
            addLight( 0.00f, -0.19f, -0.86f, 0.145f * aScale, 0.102f * aScale, 0.032f * aScale);  // Gold brow conduit
            addLight(-0.48f, -0.35f, -0.54f, 0.115f * aScale, 0.080f * aScale, 0.025f * aScale);  // Left gravitic throttle gold bounce
            addLight( 0.44f, -0.27f, -0.56f, 0.085f, 0.220f, 0.260f);  // Floating astrolabe crystal orb glow!
            addLight( 0.44f, -0.38f, -0.58f, 0.135f * aScale, 0.098f * aScale, 0.030f * aScale);  // Astrolabe gold ring warm fill
            addLight( 0.00f,  0.58f, -0.55f, 0.092f, 0.074f, 0.044f);  // Overhead warm meridian gold fill
        }
    } else {
        lightAt = room.lightAt;
        for (int i = 0; i < 3; ++i) lightColor.insert(lightColor.end(), {0.0036f, 0.0085f, 0.0100f});
        for (size_t i = 0; i < room.accentColor.size(); ++i) lightColor.push_back(float(room.accentColor[i] * 0.013 * accent));
    }
    const GLsizei lightCount = GLsizei(std::min<size_t>(lightAt.size() / 3, 16));
    const GLsizei strutCount = GLsizei(std::min<size_t>(room.struts.size() / 8, 64));
    const dvec3 leverHinge = useGlb
        ? (ship.design == ShipDesign::Classic ? dvec3(-0.54, -0.47, -0.54)
           : ship.design == ShipDesign::Runic ? dvec3(-0.46, -0.44, -0.56)
                                              : dvec3(-0.56, -0.47, -0.54))
        : dvec3(kLeverX, kLeverY, kLeverZ);
    const dvec3 stickHinge = useGlb
        ? (ship.design == ShipDesign::Classic ? dvec3(0.0, -0.565, -0.58)
           : ship.design == ShipDesign::Runic ? dvec3(0.44, -0.30, -0.58)
                                              : dvec3(0.56, -0.50, -0.54))
        : dvec3(kStickX, kStickY, kStickZ);
    const GLuint solidProgram = useGlb ? glbProgram_ : program_;
    const GLuint activeGlassProgram = (useGlb && hasGlbGlass) ? glbGlassProgram_ : glassProgram_;
    for (GLuint program : {solidProgram, activeGlassProgram}) {
        glUseProgram(program);
        setMat4(program, "uViewProj", viewProj);
        glUniformMatrix3fv(glGetUniformLocation(program, "uShip"), 1, GL_FALSE, axes);
        setVec3(program, "uEye", view.headM);
        setVec3(program, "uLever", leverHinge);
        setVec3(program, "uStickAt", stickHinge);
        setFloat(program, "uThrottle", lerp(-0.38, 0.38, saturate(ship.hyperspace ? 1.0 : ship.thrust)));
        glUniform2f(glGetUniformLocation(program, "uStick"), float(0.22 * clampd(view.stickRoll, -1.0, 1.0)), float(0.18 * clampd(view.stickPitch, -1.0, 1.0)));
        setVec3(program, "uSunDir", sunWorld);
        setVec3(program, "uSunModel", sunModel);
        glUniform3fv(glGetUniformLocation(program, "uSunColor"), 1, sunColor);
        setVec3(program, "uSkyUp", ship.skyUp);
        glUniform3fv(glGetUniformLocation(program, "uSkyAbove"), 1, skyAbove);
        glUniform3fv(glGetUniformLocation(program, "uSkyBelow"), 1, skyBelow);
        glUniform3fv(glGetUniformLocation(program, "uBounce"), 1, bounce);
        glUniform3fv(glGetUniformLocation(program, "uCabin"), 1, cabin);
        glUniform3fv(glGetUniformLocation(program, "uRoomGlow"), 1, roomGlow);
        setFloat(program, "uOutside", saturate(2.5 * skyLuma));
        setInt(program, "uDesign", designIdx);
        setFloat(program, "uTime", std::fmod(ship.time, 3600.0));
        setFloat(program, "uTowersShare", 1.0 - hyper_);
        setFloat(program, "uScreenGain", 1.25);
        setFloat(program, "uKeysGain", 0.45);
        glUniform4fv(glGetUniformLocation(program, "uPane"), kPaneCount * 5, panes.data());
        setFloat(program, "uAccent", accent);
        glUniform1i(glGetUniformLocation(program, "uLightCount"), lightCount);
        glUniform3fv(glGetUniformLocation(program, "uLightAt"), lightCount, lightAt.data());
        glUniform1i(glGetUniformLocation(program, "uStrutCount"), strutCount);
        if (strutCount > 0) {
            glUniform4fv(glGetUniformLocation(program, "uStrut"), 2 * strutCount, room.struts.data());
            glUniform2f(glGetUniformLocation(program, "uBubbleEnds"), float(measures.bubble[0].z), float(measures.bubble[measures.bubbleCount - 1].z));
        }
        glUniform3fv(glGetUniformLocation(program, "uLightColor"), lightCount, lightColor.data());
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, towersTex_);
        setInt(program, "uTowers", 4);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, dirtTex_);
        setInt(program, "uDirt", 3);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, instrumentTex_);
        setInt(program, "uInstruments", 2);
    }
    if (useGlb) {
        glUseProgram(glbProgram_);
        setInt(glbProgram_, "uBaseTex", 0);
        setInt(glbProgram_, "uMrTex", 1);
        setInt(glbProgram_, "uNormalTex", 5);
        for (const GlbBatch& batch : room.glbBatches) {
            if (batch.role == 30) continue;  // Drawn in transparent canopy glass pass
            setInt(glbProgram_, "uRole", batch.role);
            glUniform4fv(glGetUniformLocation(glbProgram_, "uBaseColor"), 1, batch.baseColor);
            setFloat(glbProgram_, "uMetallic", batch.metallic);
            setFloat(glbProgram_, "uRoughness", batch.roughness);
            setFloat(glbProgram_, "uNormalScale", batch.normalScale);
            glUniform3fv(glGetUniformLocation(glbProgram_, "uEmissive"), 1, batch.emissive);
            setFloat(glbProgram_, "uEmissiveStrength", batch.emissiveStrength);
            setFloat(glbProgram_, "uClearcoat", batch.clearcoat ? 1.0 : 0.0);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, batch.baseTex);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, batch.mrTex);
            glActiveTexture(GL_TEXTURE5);
            glBindTexture(GL_TEXTURE_2D, batch.normalTex);
            glBindVertexArray(batch.vao);
            glDrawElements(GL_TRIANGLES, batch.indexCount, GL_UNSIGNED_INT, nullptr);
        }
    } else {
        glBindVertexArray(vao_);
        glUseProgram(program_);
        glDrawArrays(GL_TRIANGLES, room.solidFirst, room.solidCount);
    }
    // The canopy glass: delicate curved Fresnel sheen, micro-roughness/dust & faint MFD reflection.
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    if (useGlb && hasGlbGlass) {
        glUseProgram(glbGlassProgram_);
        setInt(glbGlassProgram_, "uRole", 30);
        for (const GlbBatch& batch : room.glbBatches) {
            if (batch.role != 30) continue;
            glBindVertexArray(batch.vao);
            glDrawElements(GL_TRIANGLES, batch.indexCount, GL_UNSIGNED_INT, nullptr);
        }
    } else {
        glBindVertexArray(vao_);
        glUseProgram(glassProgram_);
        glDrawArrays(GL_TRIANGLES, room.glassFirst, room.glassCount);
    }
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
