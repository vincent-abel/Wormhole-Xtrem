#include "render/settlement_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string>

#include "core/hash.h"
#include "planet/drawn_ground.h"
#include "render/gl_util.h"
#include "render/site_common.h"

namespace wx {

namespace {

// What hides the ground from a camera high above it, as the terrain shader has it: the clouds, over
// what lies under them, and the veil of the air. The dissolve between two ways of drawing the same
// thing: a pattern of sixteen levels on the screen, each way taking the pixels the other leaves.
const char* kFarAirGlsl = R"(
uniform sampler3D uNoise;
uniform vec3 uSeed;           // of the planet's clouds
uniform float uClock, uClouds, uAlt, uShell;
uniform vec3 uSunDir, uSunColor, uSky;
uniform float uAir;
float cloudNoise(vec3 p) { return textureLod(uNoise, p, 0.0).r - 0.5; }
// Share of the ground hidden by the clouds; `dir`: in the planet's own frame.
float cloudCover(vec3 dir) {
    if (uClouds <= 0.0 || uAlt < 5.0) return 0.0;
    vec3 q = dir * 2.3 + uSeed + vec3(uClock * 0.0006, 0.0, 0.0);
    float f = cloudNoise(q) * 0.6 + cloudNoise(q * 2.7 + 0.4) * 0.3 + cloudNoise(q * 7.9 + 0.8) * 0.15 + cloudNoise(q * 23.0) * 0.07;
    return min(smoothstep(0.02, 0.13, f) * uClouds * smoothstep(5.0, 30.0, uAlt) * 1.4, 1.0);
}
vec3 farLit(vec3 albedo, vec3 n, vec3 up) {
    vec3 ambient = vec3(0.015) + uSky * uAir * 0.20 * (0.65 + 0.35 * max(dot(n, up), 0.0));
    return albedo * (max(dot(n, uSunDir), 0.0) * uSunColor + ambient);
}
// `sinDown`: sine of the angle the view makes with the ground.
vec3 farVeil(vec3 col, float distKm, float sinDown) {
    float path = min(distKm, uShell / max(sinDown, 0.05));
    float weight = max(exp(-uAlt * 3.0 / uShell), 0.06);
    return mix(col, uSky, (1.0 - exp(-path * weight * 0.22 / uShell)) * min(uAir, 1.0));
}
)";
const char* kDissolveGlsl = R"(
float dissolveLevel() {
    const int kBayer[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
    ivec2 p = ivec2(gl_FragCoord.xy) & 3;
    return (float(kBayer[p.y * 4 + p.x]) + 0.5) / 16.0;
}
)";

// Lights: points of the ground in the planet's own frame. Each glows as a soft disc a few metres
// across; from further than that it stays a pixel and a half wide and dims, so that a village far
// away is a speck and a city a patch of light.
const char* kLightVs = R"(
layout(location=0) in vec4 aPos;      // km from the planet's centre, in its own frame; w: brightness
layout(location=1) in vec3 aColour;
uniform mat4 uViewProj;
uniform mat3 uSpin;
uniform vec3 uCentre, uSunBody;
uniform float uPpr;
out vec3 vColour;
void main() {
    vec3 up = normalize(aPos.xyz);
    float night = 1.0 - smoothstep(-0.10, 0.06, dot(up, uSunBody));
    vec3 rel = uCentre + uSpin * aPos.xyz;
    float dist = length(rel);
    // Raised a little with the distance, above the coarse ground of the far terrain.
    rel += uSpin * up * (0.003 + dist * 0.0012);
    gl_Position = uViewProj * vec4(rel, 1.0);
    // Close by, the windows and lamps of the buildings take over.
    float b = aPos.w * night * smoothstep(0.5, 1.6, dist) * pow(min(4.5 / dist, 1.0), 1.5) * (1.0 - cloudCover(up));
    gl_PointSize = clamp(0.012 / dist * uPpr, 2.0, 6.0);
    vColour = aColour * b;
    if (b <= 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kLightFs = R"(#version 450 core
in vec3 vColour;
out vec4 oCol;
void main() {
    vec2 c = gl_PointCoord * 2.0 - 1.0;
    float f = max(0.0, 1.0 - dot(c, c));
    oCol = vec4(vColour * f * f, 1.0);
})";

// Where a point of the ground is drawn: at its place on the screen, but at the depth it would have
// raised above the terrain by more than the coarse mesh of the terrain can be wrong by at that
// distance. So nothing of it sinks into the relief, at any angle, and the hills still hide it.
const char* kOverGroundGlsl = R"(
vec3 overGround(vec3 rel, vec3 up, float moreKm) {
    float dist = max(length(rel), 1e-4);
    float down = max(-dot(rel, up) / dist, 0.02);
    float lift = 0.003 + dist * 0.0022 + moreKm;
    return rel * (1.0 - min(max(0.018, lift / down) / dist, 0.45));
}
)";

// The same layout of the ground round a settlement as settlements.cpp works out (fieldParcelAt,
// roadDistanceM), so that what is drawn is where the trees keep off; and the colours of the crops.
const char* kGroundLayoutGlsl = R"(
uint ghash(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
float gunit(uint h) { return float(h >> 8u) * (1.0 / 16777216.0); }
const vec2 kParcel = vec2(74.0, 46.0);
const float kPi = 3.14159265;
vec2 parcelPoint(uint seed, ivec2 c, out uint h) {
    h = ghash(uint(c.x) ^ ghash(uint(c.y) ^ ghash(seed)));
    return (vec2(c) + 0.5 + (vec2(gunit(h), gunit(ghash(h))) - 0.5) * 0.8) * kParcel;
}
// The parcel under a point: its hash, the distance to its edge, its middle, and the point in the
// turned frame of the parcels.
uint parcelAt(uint seed, vec2 p, out float edge, out vec2 centre, out vec2 q) {
    float turn = gunit(ghash(seed ^ 7u)) * kPi;
    float c = cos(turn), s = sin(turn);
    q = vec2(p.x * c + p.y * s, -p.x * s + p.y * c);
    ivec2 g = ivec2(floor(q / kParcel)), best = g;
    float d = 1e30;
    uint id = 0u;
    vec2 a = vec2(0.0);
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            uint h;
            vec2 pt = parcelPoint(seed, g + ivec2(i, j), h);
            float dd = dot(q - pt, q - pt);
            if (dd < d) { d = dd; a = pt; id = h; best = g + ivec2(i, j); }
        }
    edge = 1e30;
    for (int i = -1; i <= 1; ++i)
        for (int j = -1; j <= 1; ++j) {
            if (i == 0 && j == 0) continue;
            uint h;
            vec2 pt = parcelPoint(seed, best + ivec2(i, j), h);
            vec2 dir = pt - a;
            float len = length(dir);
            if (len < 1e-4) continue;
            edge = min(edge, dot((pt + a) * 0.5 - q, dir / len));
        }
    centre = a;
    return id;
}
bool parcelSown(uint id, vec2 centre, float builtM, float fieldsM) {
    float r = length(centre), out01 = (r - builtM) / max(fieldsM - builtM, 1.0);
    return r > builtM * 0.85 && r < fieldsM * (0.72 + 0.28 * gunit(ghash(id ^ 3u))) && gunit(ghash(id ^ 5u)) < 1.08 - 0.55 * out01;
}
float roadOffset(uint seed, int exit, float t) {
    float phase = gunit(ghash(seed ^ (0x9E37u * uint(exit + 1)))) * 2.0 * kPi;
    return 9.0 * sin(t * (2.0 * kPi / 160.0) + phase) * smoothstep(0.0, 50.0, t);
}
// The first `joined` roads go as far as `reach`, the others end at `trackEnd`.
float roadDistance(uint seed, vec4 exits, int count, int joined, vec2 p, float reach, float trackEnd) {
    float best = 1e9;
    for (int k = 0; k < count; ++k) {
        float c = cos(exits[k]), s = sin(exits[k]);
        float t = p.x * c + p.y * s;
        if (t < 0.0 || t > (k < joined ? reach : min(reach, trackEnd))) continue;
        best = min(best, abs(-p.x * s + p.y * c - roadOffset(seed, k, t)));
    }
    return best;
}

vec3 cropColour(float h, int era) {
    if (era == 1) return h < 0.4 ? vec3(0.40, 0.335, 0.19) : h < 0.6 ? vec3(0.27, 0.205, 0.14) : h < 0.82 ? vec3(0.20, 0.25, 0.11) : vec3(0.31, 0.31, 0.18);
    if (era == 4) return h < 0.35 ? vec3(0.125, 0.18, 0.08) : h < 0.65 ? vec3(0.19, 0.25, 0.11) : h < 0.85 ? vec3(0.40, 0.335, 0.16) : vec3(0.31, 0.32, 0.31);
    // Ripe wheat, pale barley, young green, dark fodder, ploughed earth, fallow; rape in flower later on.
    if (h < 0.22) return vec3(0.46, 0.375, 0.17);
    if (h < 0.34) return vec3(0.44, 0.395, 0.24);
    if (h < 0.52) return vec3(0.195, 0.255, 0.105);
    if (h < 0.64) return vec3(0.125, 0.16, 0.075);
    if (h < 0.80) return vec3(0.235, 0.175, 0.12);
    if (era == 3 && h < 0.84) return vec3(0.52, 0.45, 0.11);
    return vec3(0.265, 0.26, 0.15);
}
// How much of a parcel covers the natural ground: less and less towards the edge of the farmland,
// each in its own measure, so that it thins out into the country.
float parcelCover(uint id, vec2 centre, float builtM, float fieldsM) {
    float out01 = clamp((length(centre) - builtM) / max(fieldsM - builtM, 1.0), 0.0, 1.0);
    return mix(0.95, 0.42, smoothstep(0.35, 1.0, out01 + 0.3 * (gunit(ghash(id ^ 0x31u)) - 0.5)));
}
// Earth of the lanes and roads.
vec3 earthColour(int era) { return era >= 4 ? vec3(0.36, 0.37, 0.40) : era == 3 ? vec3(0.31, 0.275, 0.225) : vec3(0.43, 0.35, 0.24); }
)";

// Every program that draws a place near the camera is given its frame.
const char* kPlaceGlsl = R"(
uniform vec3 uOrigin, uEast, uUp, uNorth;   // the levelled ground at its centre (km from the camera) and its axes
uniform vec3 uDir;                          // the same direction in the planet's own frame
uniform mat4 uViewProj;
uniform float uPlanetR, uPpr, uFarKm;       // uFarKm: where the far patch has taken over from what is drawn near
vec3 placeRel(vec3 m) { return uOrigin + (uEast * m.x + uUp * m.y + uNorth * m.z) * 0.001; }
// 1 near .. 0 where only the far patch is left.
float nearShare(float dist) { return 1.0 - smoothstep(uFarKm * 0.78, uFarKm, dist); }
)";

// Blocks: a box from the ground to the building's height, and on the older houses a gabled roof
// along their longer side, turned as the building stands. Far off, where a house would be less than
// a pixel or two, it grows a little, so that a village stays a cluster of roofs and not a haze.
const char* kBlockVs = R"(
layout(location=0) in vec3 aPos;      // box: x, z in -1..1, y in 0..1; roof: the same, ridge at y = 1
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;      // x, z, half width, half depth (metres)
layout(location=3) in vec4 aInfo;     // height, height of a spire (0: an ordinary roof), seed (1 more: from a model), yaw
uniform int uPart;                    // 0 walls, 1 roofs, 2 shadows on the ground
uniform int uEra;
uniform vec3 uSunSite;                // the sun in the place's axes
out vec3 vNormal, vRel, vLocalNormal;
out vec3 vLocal;                      // metres in the building: along x, height, along z
flat out float vSeed, vRoof, vHeight, vGrow, vMark, vShare;
void main() {
    float h = aInfo.x, hw = aBox.z, hd = aBox.w;
    vec3 centre = placeRel(vec3(aBox.x, 0.0, aBox.y));
    float dist = length(centre);
    float px = dist * 1000.0 / uPpr;                    // metres a pixel spans there
    float grow = clamp(1.35 * px / max(min(hw, hd), 0.5), 1.0, 2.6);
    hw *= grow;
    hd *= grow;
    h *= mix(1.0, grow, 0.55);
    vec3 p = aPos, n = aNormal;
    float roofH = 0.0;
    if (uPart == 1) {
        bool pitched = uEra <= 2 || (uEra == 3 && h < 16.0);
        roofH = aInfo.y > 0.0 ? aInfo.y * mix(1.0, grow, 0.55) : pitched ? min(hw, hd) * (uEra == 1 ? 1.25 : 0.8) : 0.0;
        // The ridge runs along the longer side; a spire comes to a point.
        if (hd > hw) { p = vec3(p.z, p.y, p.x); n = vec3(n.z, n.y, n.x); }
        p.xz *= aInfo.y > 0.0 && p.y > 0.5 ? 0.0 : 1.1;
    }
    vec3 local = vec3(p.x * hw, uPart == 1 ? h + p.y * roofH : mix(uPart == 2 ? 0.0 : -3.0, h, p.y), p.z * hd);
    vLocalNormal = n;
    float c = cos(aInfo.w), sn = sin(aInfo.w);
    vec3 m = vec3(aBox.x + local.x * c - local.z * sn, local.y, aBox.y + local.x * sn + local.z * c);
    vec3 nm = vec3(n.x * c - n.z * sn, n.y, n.x * sn + n.z * c);
    if (uPart == 2) {
        // Laid on the ground along the sun's rays, no longer than three times the height.
        m.xz -= uSunSite.xz * min(m.y / max(uSunSite.y, 0.01), 3.0 * h / max(length(uSunSite.xz), 0.05));
        m.y = 0.2;
    }
    m.y -= (m.x * m.x + m.z * m.z) / (2.0 * uPlanetR);
    vRel = placeRel(m);
    vNormal = uEast * nm.x + uUp * nm.y + uNorth * nm.z;
    vLocal = local;
    vSeed = aInfo.z;
    vRoof = uPart == 1 ? 1.0 : 0.0;
    vHeight = h;
    vGrow = grow;
    vMark = aInfo.y > 0.0 ? 1.0 : 0.0;
    vShare = nearShare(dist) * (1.0 - cloudCover(uDir));
    gl_Position = uViewProj * vec4(uPart == 2 ? overGround(vRel, uUp, 0.0) : vRel, 1.0);
    if ((uPart == 1 && roofH <= 0.0) || vShare <= 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kBlockFs = R"(
in vec3 vNormal, vRel, vLocal, vLocalNormal;
flat in float vSeed, vRoof, vHeight, vGrow, vMark, vShare;
uniform vec3 uUp, uSoil;
uniform int uPart, uEra, uRuins;
uniform float uNight, uFull;      // uFull: share of the place drawn in full by its own renderer
out vec4 oCol;
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
void main() {
    float level = dissolveLevel();
    if (level < uFull || level > vShare) discard;
    float sinDown = -dot(normalize(vRel), uUp);
    if (uPart == 2) {
        // The ground out of the sun; kept where something darker is already there (GL_MIN).
        vec3 ground = mix(uSoil, vec3(0.30, 0.26, 0.18), 0.5);
        oCol = vec4(farVeil(farLit(ground, -uSunDir, uUp) + ground * uSunColor * 0.10 * max(dot(uUp, uSunDir), 0.0), length(vRel), sinDown), 1.0);
        return;
    }
    vec3 n = normalize(vNormal);
    float k = fract(vSeed * 7.31), k2 = fract(vSeed * 13.7);
    // Colours of what the houses are built of (linear albedo, as the ground's).
    vec3 wall, roof;
    if (uEra == 1) {
        wall = mix(vec3(0.20, 0.145, 0.095), vec3(0.28, 0.21, 0.13), k);
        roof = mix(vec3(0.34, 0.27, 0.15), vec3(0.44, 0.36, 0.20), k2);
    } else if (uEra == 2) {
        // Dark timber over rubble, and the odd wall of plaster.
        wall = k < 0.75 ? mix(vec3(0.15, 0.105, 0.075), vec3(0.21, 0.15, 0.105), k2) : vec3(0.40, 0.36, 0.29);
        roof = k2 < 0.7 ? mix(vec3(0.36, 0.115, 0.06), vec3(0.46, 0.175, 0.09), k) : mix(vec3(0.25, 0.13, 0.095), vec3(0.22, 0.15, 0.12), k);
    } else if (uEra == 3) {
        wall = k < 0.6 ? mix(vec3(0.32, 0.135, 0.085), vec3(0.40, 0.19, 0.115), k2) : vec3(0.40, 0.385, 0.35);
        roof = k2 < 0.8 ? mix(vec3(0.10, 0.105, 0.125), vec3(0.17, 0.165, 0.17), k) : mix(vec3(0.34, 0.13, 0.07), vec3(0.42, 0.19, 0.11), k);
    } else {
        wall = mix(vec3(0.62, 0.65, 0.69), vec3(0.40, 0.46, 0.52), step(0.7, k));
        roof = mix(vec3(0.38, 0.41, 0.46), vec3(0.58, 0.61, 0.66), k2);
    }
    // The models of houses, which the place's own renderer draws there, are darker than its plain ones.
    if (vSeed >= 1.0 && uEra == 2) {
        wall = mix(vec3(0.115, 0.085, 0.062), vec3(0.17, 0.135, 0.10), k);
        roof = mix(vec3(0.16, 0.050, 0.034), vec3(0.23, 0.076, 0.050), k2);
    } else if (vSeed >= 1.0 && uEra == 3) {
        wall = k < 0.6 ? mix(vec3(0.19, 0.085, 0.062), vec3(0.25, 0.115, 0.08), k2) : vec3(0.22, 0.185, 0.14);
        roof = k2 < 0.4 ? mix(vec3(0.38, 0.36, 0.29), vec3(0.48, 0.45, 0.37), k) : mix(vec3(0.085, 0.095, 0.12), vec3(0.14, 0.15, 0.175), k);
    } else if (vSeed >= 1.0 && uEra == 1) {
        roof = mix(vec3(0.27, 0.185, 0.095), vec3(0.34, 0.25, 0.135), k2);
    }
    roof *= 0.8 + 0.45 * fract(vSeed * 29.3);
    // The tower that marks the place from afar: stone up to its point.
    if (vMark > 0.5 && uEra < 4) { wall = vec3(0.24, 0.215, 0.18); roof = vec3(0.21, 0.195, 0.175); }
    if (uRuins == 1) { wall *= 0.62; roof *= 0.55; }
    bool top = vRoof > 0.5 || n.y > 0.5 || dot(n, uUp) > 0.7;
    // Rows of windows on the walls, a share of them lit at night; from afar, where a pane is less
    // than a pixel, their mean glow.
    float glow = 0.0;
    if (!top && uRuins == 0 && uEra >= 2) {
        float along = abs(vLocalNormal.x) > abs(vLocalNormal.z) ? vLocal.z : vLocal.x;
        vec2 cell = vec2(floor(along / 3.6), floor(vLocal.y / 3.4));
        vec2 f = vec2(fract(along / 3.6), fract(vLocal.y / 3.4));
        float pane = step(0.3, f.x) * step(f.x, 0.7) * step(0.35, f.y) * step(f.y, 0.75) * step(1.0, vLocal.y);
        float share = uEra == 2 ? 0.40 : 0.55;
        float fine = pane * step(hash(cell + vSeed * 13.0), share);
        float tiny = smoothstep(0.4, 1.5, fwidth(along) / 3.6);
        wall *= 1.0 - 0.35 * pane * (1.0 - tiny);
        glow = mix(fine, 0.16 * share * 1.8, tiny) * uNight;
    }
    // The walls darker at their foot, where the ground keeps the light off.
    float foot = top ? 1.0 : mix(0.65, 1.0, smoothstep(0.0, 3.0, vLocal.y));
    vec3 albedo = (top ? roof : wall) * foot;
    // The light of the sky and what the ground throws back, as their own renderer has it (site_common.h),
    // so that walls in the shade keep their own colour.
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2)) * uAir, upward = 0.5 + 0.5 * dot(n, uUp);
    vec3 ambient = mix(vec3(grey), uSky * uAir, 0.45) * (0.22 + 0.30 * upward) + vec3(0.10, 0.09, 0.08) * grey * (1.0 - upward);
    vec3 col = albedo * (max(dot(n, uSunDir), 0.0) * uSunColor + ambient + 0.02);
    vec3 lamp = uEra == 4 ? vec3(0.75, 0.88, 1.0) : vec3(1.0, 0.62, 0.28);
    col += lamp * glow * 2.4;
    oCol = vec4(farVeil(col, length(vRel), sinDown), 1.0);
})";

// The ground of a settlement: gardens, yards and its lanes where it is built, the roads that leave
// it, and round it the parcels of its fields in their crops, with hedges between them, drawn over the
// terrain without hiding anything drawn after it.
const char* kPatchVs = R"(
layout(location=0) in vec3 aPos;      // metres
layout(location=1) in float aFertile; // how well the ground bears crops, 0..1
out vec3 vRel;
out vec2 vSite;
out float vFertile;
flat out float vCloud;
void main() {
    vRel = placeRel(aPos + vec3(0.0, 0.3, 0.0));
    vSite = aPos.xz;
    vFertile = aFertile;
    vCloud = cloudCover(uDir);
    gl_Position = uViewProj * vec4(overGround(vRel, uUp, 0.0012 * max(length(vRel) - 2.0, 0.0)), 1.0);   // the far terrain is coarse
})";
const char* kPatchFs = R"(
in vec3 vRel;
in vec2 vSite;
in float vFertile;
flat in float vCloud;
uniform uvec4 uLayout;          // seed, 0, roads, how many of these go on to a neighbour
uniform vec4 uSizes;            // built radius, fields radius, road half width, where the fields start
uniform vec4 uExits;
uniform float uTrackEnd;
uniform sampler2D uLaneMap;     // distance to the edge of the nearest lane (metres), over 2 uLaneHalf metres
uniform float uLaneHalf;
uniform vec2 uGrid;             // blocks of a city's streets (metres; 0: none), and from where they start
uniform vec3 uSoil;             // the natural ground there
uniform int uEra, uFields;
uniform float uNight, uFull;
out vec4 oCol;
float laneDistance(vec2 p) {
    float best = 48.0;
    vec2 uv = p / (2.0 * max(uLaneHalf, 1.0)) + 0.5;
    if (uLaneHalf > 0.0 && all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)))) best = texture(uLaneMap, uv).r;
    // Only as far as the houses go, and no longer once the place's own renderer draws its streets.
    if (uGrid.x > 0.0 && length(p) > uGrid.y) {
        vec2 d = abs(fract(p / uGrid.x) - 0.5) * uGrid.x;
        best = min(best, min(d.x, d.y) - 0.1 * uGrid.x + 60.0 * max(smoothstep(0.5, 0.9, uFull), smoothstep(0.66, 0.8, length(p) / uSizes.x)));
    }
    return best;
}
float vhash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(vhash(i), vhash(i + vec2(1, 0)), f.x), mix(vhash(i + vec2(0, 1)), vhash(i + vec2(1, 1)), f.x), f.y);
}
void main() {
    float dist = length(vRel);
    float px = dist * 1000.0 / uPpr;                    // metres a pixel spans here
    uint seed = uLayout.x;
    float builtM = uSizes.x, fieldsM = uSizes.y, roadHalf = uSizes.z;
    float r = length(vSite);
    if (r > fieldsM + 60.0) discard;
    float alpha = 0.0;
    vec3 ground = vec3(0.0);
    vec3 earth = earthColour(uEra);
    float road = roadDistance(seed, uExits, int(uLayout.z), int(uLayout.w), vSite, fieldsM + 10.0, uTrackEnd);
    float roadCover = 1.0 - smoothstep(max(roadHalf, px * 0.7), max(roadHalf, px * 0.7) + max(0.6, px * 0.5), road);
    float lampLine = 0.0;
    float edge = 0.0;
    vec2 centre = vec2(0.0), q = vec2(0.0);
    uint id = 0u;
    bool sown = false;
    if (uFields == 1 && r > builtM * 0.7) {
        id = parcelAt(seed, vSite, edge, centre, q);
        sown = parcelSown(id, centre, uSizes.w, fieldsM);
    }
    // Whole parcels, so that the fields meet the houses along their hedges and not on a circle.
    bool field = sown && length(centre) > max(builtM, uSizes.w) && r > builtM - 45.0;
    if (r < builtM && !field) {
        // Built ground: gardens and yards, and the lanes between the houses. It gives way to the ground
        // of the place's own renderer once that covers it.
        // Only the gardens between the last houses and the first fields stay.
        float plots = uFields == 1 ? smoothstep(0.55, 0.8, r / builtM) : 0.0;
        float left = max(1.0 - smoothstep(0.5, 1.0, uFull), plots);
        float outer = smoothstep(builtM * 0.8, builtM * 0.95, r);
        if (left <= 0.0) {
            if (roadCover <= 0.0 || outer <= 0.0) discard;
            ground = earth;
            alpha = roadCover * outer;
        } else {
            float lane = min(laneDistance(vSite), road - roadHalf);
            float n = vnoise(vSite / 9.0);
            vec3 garden = mix(mix(vec3(0.17, 0.205, 0.10), uSoil, 0.35), vec3(0.28, 0.24, 0.16), smoothstep(0.35, 0.75, n));
            if (builtM > 220.0) garden = mix(garden, earth * 0.8, 0.85 * (1.0 - smoothstep(10.0, 26.0, lane + (n - 0.5) * 14.0)));
            // From afar, where the lanes are thinner than a pixel, trodden earth between the houses:
            // paler than the crops, it sets the roofs off.
            float yards = (1.0 - smoothstep(8.0, 34.0, lane + (n - 0.5) * 16.0)) * smoothstep(5.0, 14.0, px);
            ground = mix(garden, earth * 1.08, 0.75 * yards);
            float w = max(0.0, px * 0.6 - 1.5);
            float onLane = 1.0 - smoothstep(w, w + max(0.6, px * 0.5), lane);
            ground = mix(ground, earth, max(onLane, roadCover));
            lampLine = (1.0 - smoothstep(0.0, 3.0 + px, lane)) * step(2.0, float(uEra));
            float rim = 1.0 - smoothstep(0.62, 1.0, r / builtM + (n - 0.5) * 0.25);
            alpha = 0.92 * max(rim, (1.0 - smoothstep(12.0, 40.0, lane)) * (1.0 - smoothstep(0.85, 1.0, r / builtM)));
            alpha = max(alpha, max(roadCover, onLane * (1.0 - smoothstep(0.9, 1.0, r / builtM))));
            if (plots > 0.0 && lane > 0.0) {
                // Kitchen gardens and orchards, each in its own green or earth, hedged in from the fields.
                float gap;
                vec2 at, own;
                uint plot = parcelAt(seed ^ 0x5A5Au, vSite * 2.6, gap, at, own);
                float tone = gunit(ghash(plot ^ 0x11u));
                vec3 bed = tone < 0.4 ? vec3(0.16, 0.20, 0.09) : tone < 0.7 ? vec3(0.22, 0.235, 0.12) : tone < 0.88 ? vec3(0.25, 0.195, 0.13) : vec3(0.29, 0.27, 0.16);
                bed = mix(bed, uSoil, 0.25) * (0.9 + 0.2 * n);
                bed = mix(bed, vec3(0.08, 0.105, 0.05), (1.0 - smoothstep(1.5, 3.5 + 2.6 * px, gap)) * clamp(1.6 / max(px, 0.01), 0.0, 1.0) * 0.8);
                float kept = plots * smoothstep(0.0, 5.0, lane) * (gunit(ghash(plot ^ 0x5u)) < 0.86 ? 1.0 : 0.0);
                float fertile = smoothstep(0.15, 0.7, vFertile);
                ground = mix(ground, bed, kept);
                alpha = max(alpha, kept * 0.72 * mix(0.3, 1.0, fertile));
            }
            alpha *= left;
            alpha = max(alpha, roadCover * outer);
        }
    } else if (uFields == 0 || (!sown && roadCover <= 0.0)) {
        if (roadCover <= 0.0) discard;
        ground = earth;
        alpha = roadCover;
    } else {
        vec3 crop = mix(cropColour(gunit(ghash(id ^ 0x11u)), uEra), uSoil, 0.22);
        // Furrows or rows across the parcel, each its own way, and some unevenness of growth.
        float turn = gunit(ghash(id ^ 0x21u)) * kPi;
        float along = dot(q, vec2(cos(turn), sin(turn)));
        float rows = sin(along * 2.1) * (1.0 - smoothstep(0.3, 1.2, px / 1.5));
        float uneven = vnoise(vSite / 23.0 + float(id & 255u));
        crop *= (0.9 + 0.12 * rows) * (0.85 + 0.3 * uneven);
        // Hedges between the parcels, their own width near; from afar only the share of the pixel
        // they cover.
        float hw = max(1.1, px * 0.5);
        float hedge = (1.0 - smoothstep(hw, hw + max(0.5, px * 0.5), edge)) * clamp(1.6 / max(px, 0.01), 0.0, 1.0);
        ground = mix(crop, vec3(0.075, 0.10, 0.045), hedge);
        // Thin on poor or stony ground, where the crops give way to it in patches.
        float fertile = smoothstep(0.15, 0.7, vFertile + 0.10 * (uneven - 0.5) + 0.25 * (gunit(ghash(id ^ 0x31u)) - 0.5));
        float cover = parcelCover(id, centre, uSizes.w, fieldsM) * mix(0.40, 1.0, fertile) * smoothstep(0.02, 0.22, vFertile);
        alpha = sown ? mix(cover, min(cover * 1.35, 0.95), hedge) : 0.0;
        ground = mix(ground, earth, roadCover);
        alpha = max(alpha, roadCover);
    }
    alpha *= nearShare(dist) * (1.0 - vCloud) * smoothstep(-0.5, -0.1, vFertile);      // and nothing in the sea
    if (alpha <= 0.002) discard;
    vec3 col = farLit(ground, uUp, uUp);
    // Lamps along the lanes and roads at night, as a warm line from afar.
    float lamps = max(lampLine, roadCover * (1.0 - smoothstep(builtM * 0.8, builtM * 1.15, r)) * 0.6) * uNight;
    col += (uEra >= 4 ? vec3(0.55, 0.75, 1.0) : vec3(1.0, 0.55, 0.20)) * lamps * (uEra >= 3 ? 0.35 : uEra == 2 ? 0.12 : 0.05);
    oCol = vec4(farVeil(col, dist, -dot(normalize(vRel), uUp)), alpha);
})";

// The roads between neighbours: ribbons laid on the ground, at least about a pixel wide, that fade as
// they become much thinner than that.
const char* kRoadVs = R"(
layout(location=0) in vec4 aPos;      // km from the road's anchor, in the planet's own frame; w: side, -1 or 1
layout(location=1) in vec4 aAcross;   // unit vector across the road; w: half width (metres)
layout(location=2) in vec2 aAlong;    // metres from its start; 1 on dry ground, 0 in water
layout(location=3) in vec4 aDrawn0;   // metres by which the mesh of the ground passes over it, for eight
layout(location=4) in vec4 aDrawn1;   // levels of detail: that of the greatest distance first
uniform mat4 uViewProj;
uniform mat3 uSpin;
uniform vec3 uAnchor;                 // km from the camera
uniform vec3 uRoadUp, uRoadDir;       // the vertical at its anchor, in the system's frame and in the planet's
uniform float uPpr, uFarKm;
uniform vec2 uScreen;                 // pixels
uniform float uCoarsestKm;            // the first level is drawn beyond this, each of the next from half as far
float drawnOver(int level) { return level < 4 ? aDrawn0[max(level, 0)] : level < 8 ? aDrawn1[level - 4] : 0.0; }
// A fold of the ground a few pixels high in front of it does not hide it, at any distance; a hill does.
// So it is tested nearer than it is, by as much as puts it over such a fold, but never by much of the way.
vec3 overRises(vec3 rel, vec3 up, float moreKm) {
    float dist = max(length(rel), 1e-4), down = max(-dot(rel, up) / dist, 0.02);
    return rel * (1.0 - min(max(0.018, (0.004 + 0.0080 * dist + moreKm) / down) / dist, dist < 0.2 ? 0.45 : 0.15));
}
out vec3 vRel;
out vec2 vAt;                         // metres from the middle, along
out float vPx;
flat out float vHalf, vCloud;
out float vDry;
void main() {
    vec3 rel = uAnchor + uSpin * aPos.xyz, across = uSpin * aAcross.xyz;
    vHalf = aAcross.w;
    vDry = aAlong.y;
    vCloud = cloudCover(uRoadDir);
    vRel = rel;
    // It lies on the ground that is drawn at this distance, not on the real one. Where one level gives way
    // to the next, a chunk may still be of either: there the road is drawn clear of both.
    float level = log2(uCoarsestKm / max(length(rel), 1e-3)), change = floor(level + 0.5), past = level - change;
    float before = drawnOver(int(change)), after = drawnOver(int(change) + 1);
    rel += uRoadUp * (0.001 * mix(before, after, smoothstep(-0.3, 0.3, past)));
    vRel = rel;
    float lift = 0.001 * abs(before - after) * (1.0 - smoothstep(0.25, 0.45, abs(past)));
    vec4 middle = uViewProj * vec4(overRises(rel, uRoadUp, lift), 1.0);
    vec4 beside = uViewProj * vec4(overRises(rel + across * 0.001 * aAcross.w, uRoadUp, lift), 1.0);
    float px = length(rel) * 1000.0 / uPpr;                 // metres across it that a pixel spans
    vec4 ahead = uViewProj * vec4(overRises(rel + normalize(cross(across, uRoadUp)) * 0.002, uRoadUp, lift), 1.0);
    bool thin = middle.w > 1e-5 && beside.w > 1e-5 && ahead.w > 1e-5;
    vec2 side = vec2(0.0, 1.0);                             // across it on the screen
    if (thin) {
        vec2 on = (ahead.xy / ahead.w - middle.xy / middle.w) * 0.5 * uScreen;
        side = normalize(vec2(-on.y, on.x) + vec2(0.0, 1e-6));
        // Pixels to its edge.
        px = aAcross.w / max(abs(dot((beside.xy / beside.w - middle.xy / middle.w) * 0.5 * uScreen, side)), 1e-5);
        thin = px > 0.5 * aAcross.w;
    }
    px = min(px, 4000.0);
    float reach = max(aAcross.w + 1.2, 1.1 * px);
    if (thin) {
        // Widened on the screen and not on the ground: lying across the view at a low angle, no width
        // on the ground would keep it from breaking up into dashes.
        gl_Position = middle;
        gl_Position.xy += side * (aPos.w * reach / px) / (0.5 * uScreen) * middle.w;
    } else {
        vRel = rel + across * (aPos.w * reach * 0.001);
        gl_Position = uViewProj * vec4(overRises(vRel, uRoadUp, lift), 1.0);
    }
    vPx = px;
    vAt = vec2(aPos.w * reach, aAlong.x);
})";
const char* kRoadFs = R"(
in vec3 vRel;
in vec2 vAt;
in float vPx;
flat in float vHalf, vCloud;
in float vDry;
uniform vec3 uRoadUp;
uniform float uPpr, uFarKm;
uniform int uEra;
out vec4 oCol;
float vhash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(vhash(i), vhash(i + vec2(1, 0)), f.x), mix(vhash(i + vec2(0, 1)), vhash(i + vec2(1, 1)), f.x), f.y);
}
void main() {
    float dist = length(vRel), px = vPx, d = abs(vAt.x);
    float n = vnoise(vAt / vec2(1.7, 4.0));
    float wide = max(vHalf, px * 0.6);
    float alpha = 1.0 - smoothstep(wide - 0.35, wide + max(0.7, px * 0.5), d + (n - 0.5) * 0.9 * (1.0 - smoothstep(0.5, 2.0, px)));
    // Thinner than a pixel, it counts for what it covers, with the verges it is cleared by.
    alpha *= clamp(3.2 * vHalf / max(px, 0.01), 0.25, 1.0);
    vec3 ground = earthColour(uEra) * (0.88 + 0.24 * n);
    if (uEra <= 2) {
        // Two ruts, and grass between them.
        float close = 1.0 - smoothstep(0.15, 0.6, px);
        float rut = exp(-pow((d - 0.85) / 0.35, 2.0));
        ground = mix(ground, vec3(0.22, 0.24, 0.12), close * 0.5 * (1.0 - rut) * smoothstep(0.35, 0.7, n) * (1.0 - smoothstep(0.5, 0.9, d)));
        ground *= 1.0 - 0.22 * rut * close;
    }
    alpha *= smoothstep(0.3, 0.7, vDry) * (1.0 - smoothstep(uFarKm * 0.78, uFarKm, dist)) * (1.0 - vCloud);
    if (alpha <= 0.002) discard;
    oCol = vec4(farVeil(farLit(ground, uRoadUp, uRoadUp), dist, -dot(normalize(vRel), uRoadUp)), alpha);
})";

// Every settlement from too far for its houses: a patch of tinted ground on the planet, with its
// fields and the paler, mottled mass of its roofs, never smaller than a few pixels as long as it is
// near enough to matter, the more so the greater the place; and at night the pool of its lights.
const char* kFarVs = R"(
layout(location=0) in vec4 aPos;      // km from the planet's centre, in its own frame; w: radius of the fields (metres)
layout(location=1) in vec4 aSize;     // built radius, where the fields start, strength of its lights, its kind (5: the gate city)
layout(location=2) in uint aSeed;
uniform mat4 uViewProj;
uniform mat3 uSpin;
uniform vec3 uCentre;
uniform float uPpr, uFarKm, uGateFarKm;
out vec3 vRel;
out vec2 vSite;
flat out vec3 vUp;
flat out vec4 vSize;                  // built radius, fields radius, where they start, lights
flat out float vShare, vNight, vSeen, vGlow;      // vGlow: radius of the pool of its lights (metres)
flat out uint vSeed;
flat out float vGate;
flat out float vGreat;                // 0 for a village .. 1 for a city
void main() {
    vec3 up = normalize(aPos.xyz), centre = uCentre + uSpin * aPos.xyz;
    vUp = uSpin * up;
    float dist = length(centre), px = dist * 1000.0 / uPpr;
    int kind = int(aSize.w + 0.5);
    float far = kind == 5 ? uGateFarKm : uFarKm;
    float appears = smoothstep(far * 0.72, far * 0.92, dist);
    float sun = dot(vUp, uSunDir);
    vNight = 1.0 - smoothstep(-0.10, 0.06, sun);
    // Radii it keeps on the screen, in pixels, of its roofs and of its fields, and how far it is seen (km).
    const float kRoofsPx[6] = float[6](0.8, 1.6, 7.5, 18.0, 26.0, 18.0), kFieldsPx[6] = float[6](2.0, 4.0, 22.0, 50.0, 68.0, 0.0);
    const float kSeenKm[6] = float[6](260.0, 700.0, 1400.0, 2200.0, 3200.0, 3200.0);
    float seen = 1.0 - smoothstep(kSeenKm[kind] * 0.5, kSeenKm[kind], dist);
    // From so high that a whole continent is in view they would crowd it: smaller again.
    float own = mix(1.0, 0.45, smoothstep(500.0, 1800.0, dist));
    float built = max(aSize.x, kRoofsPx[kind] * own * px), fields = aPos.w > 0.0 ? max(aPos.w, kFieldsPx[kind] * own * px) : 0.0;
    vGreat = smoothstep(1.0, 3.0, float(kind));
    // Where it takes over from the gate city it looks as that does (site_common.h), from orbit as the others do.
    vGate = kind == 5 ? 1.0 - smoothstep(80.0, 260.0, dist) : 0.0;
    vShare = appears * (1.0 - cloudCover(up));
    vSeen = seen;
    // The lights of a hamlet are a spark, those of a city a pool with a wide halo, seen from much further.
    const float kGlowPx[6] = float[6](0.7, 1.1, 3.0, 7.0, 10.0, 9.0);
    vGlow = max(aSize.x * 0.75, kGlowPx[kind] * px);
    float lights = aSize.z * vNight * (1.0 - smoothstep(kSeenKm[kind], kSeenKm[kind] * 3.0, dist));
    float reach = max(max(fields * 1.5, built * 1.9) + 2.0 * px, lights > 0.0 ? 4.5 * vGlow : 0.0);
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0;
    vSite = corner * reach;
    // As settlementAxes() has them.
    vec3 east = normalize(cross(vec3(0, 1, 0), up)), north = cross(up, east);
    float r2 = dot(vSite, vSite);
    vRel = centre + uSpin * (east * vSite.x + north * vSite.y - up * (r2 * 0.5e-3 / length(aPos.xyz))) * 0.001;
    vSize = vec4(built, fields, aSize.y * built / aSize.x, lights);
    vSeed = aSeed;
    // Flat, while the land round the levelled ground is not: raised by more than its relief.
    gl_Position = uViewProj * vec4(overGround(vRel, vUp, 0.00007 * reach), 1.0);
    if (vShare <= 0.0 || dot(centre, vUp) > 0.0 || (seen <= 0.0 && lights <= 0.0)) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kFarFs = R"(
in vec3 vRel;
in vec2 vSite;
flat in vec3 vUp;
flat in vec4 vSize;
flat in float vShare, vNight, vSeen, vGlow;
flat in uint vSeed;
flat in float vGreat, vGate;
uniform int uEra, uFields, uRuins;
uniform float uPpr;
out vec4 oCol;                        // premultiplied
float vhash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(vhash(i), vhash(i + vec2(1, 0)), f.x), mix(vhash(i + vec2(0, 1)), vhash(i + vec2(1, 1)), f.x), f.y);
}
void main() {
    float dist = length(vRel), r = length(vSite);
    float sinDown = max(-dot(vRel, vUp) / dist, 0.05);
    float px = dist * 1000.0 / uPpr;
    float builtM = vSize.x, fieldsM = vSize.y, startM = vSize.z;
    vec2 shift = vec2(float(vSeed & 1023u), float((vSeed >> 10) & 1023u));
    float rough = vnoise(vSite / (builtM * 0.45) + shift);
    // No place is round: it reaches out along its roads, its fields where the land is good.
    float a1 = atan(vSite.y, vSite.x), own = float(vSeed >> 20) * 0.0061;
    float arms = 1.0 + 0.18 * sin(2.0 * a1 + own) + 0.12 * sin(3.0 * a1 + own * 2.3) + 0.10 * sin(5.0 * a1 + own * 4.1);
    float wide = 1.0 + 0.16 * sin(2.0 * a1 + own * 1.7) + 0.15 * sin(3.0 * a1 + own * 3.1);
    vec3 ground = vec3(0.0);
    float alpha = 0.0;
    if (uFields == 1 && fieldsM > 0.0) {
        // The parcels themselves while a pixel does not span several, then their mean.
        float mean = smoothstep(22.0, 60.0, px);
        // Darker and browner than the open country, round the paler roofs: that is what tells them both
        // from it. In lots of a few pixels, ploughed, ripe or green, and ragged at the edge.
        float lotM = max(px * mix(2.6, 6.0, vGreat), 210.0), bend = 0.006 * float(vSeed >> 22);
        vec2 lot = mat2(cos(bend), sin(bend), -sin(bend), cos(bend)) * vSite / lotM * vec2(1.0, 1.6) + shift;
        float tone = vhash(floor(lot + mix(0.35, 0.95, vGreat) * vec2(vnoise(lot * 0.8), vnoise(lot.yx * 0.8 + 9.0))));
        vec3 crop = tone < 0.4 ? vec3(0.115, 0.085, 0.050) : tone < 0.7 ? vec3(0.185, 0.145, 0.065) : vec3(0.070, 0.085, 0.034);
        // Round a town or a city the ring of its fields is a patchwork that shows: ripe gold, dark
        // green and turned earth side by side.
        vec3 rich = tone < 0.34 ? vec3(0.075, 0.052, 0.030) : tone < 0.68 ? vec3(0.36, 0.275, 0.095) : vec3(0.040, 0.075, 0.022);
        crop = mix(crop, rich, 0.70 * vGreat);
        if (uEra == 4) crop = mix(crop, vec3(0.075, 0.10, 0.040), 0.4);
        float ragged = vnoise(vSite / (fieldsM * 0.30) + shift.yx) - 0.5;
        float a = 0.88 * (1.0 - smoothstep(0.55, 1.05, r / (fieldsM * wide) + ragged * mix(0.6, 0.35, vGreat) + (tone - 0.5) * mix(0.35, 0.22, vGreat)));
        if (mean < 1.0) {
            float edge;
            vec2 centre, q;
            uint id = parcelAt(vSeed, vSite, edge, centre, q);
            bool sown = parcelSown(id, centre, startM, fieldsM);
            crop = mix(cropColour(gunit(ghash(id ^ 0x11u)), uEra) * 0.95, crop, mean);
            a = mix(sown ? parcelCover(id, centre, startM, fieldsM) : 0.0, a, mean);
        }
        ground = crop;
        alpha = a * vSeen;
    }
    // The roofs and the streets between them.
    float core = 1.0 - smoothstep(0.70, 1.15, r / (builtM * mix(1.0, arms, smoothstep(15.0, 60.0, px))) + (rough - 0.5) * 0.5);
    vec3 roofs = uEra == 1 ? vec3(0.46, 0.38, 0.24) : uEra == 2 ? vec3(0.58, 0.41, 0.30) : uEra == 3 ? vec3(0.56, 0.51, 0.45) : vec3(0.62, 0.64, 0.67);
    if (uRuins == 1) roofs *= 0.7;
    float speck = vnoise(vSite / 26.0 + shift);
    roofs *= mix(0.55 + 0.9 * speck, 1.0, smoothstep(15.0, 60.0, px));
    // From orbit the middle of a great place shines, its quarters of one tone each round it.
    float quarter = vhash(floor(vSite / max(px * 2.2, 60.0) + shift));
    roofs *= mix(1.0, (0.82 + 0.36 * quarter) * (1.20 + 0.55 * exp(-2.5 * r * r / (builtM * builtM))), vGreat * smoothstep(20.0, 70.0, px));
    core *= 0.92 * vSeen;
    ground = mix(ground, roofs, core / max(core + alpha * (1.0 - core), 1e-4));
    alpha = core + alpha * (1.0 - core);
    vec3 col = farVeil(farLit(ground, vUp, vUp), dist, sinDown);
    // The pool of light: a bright middle, its streets and quarters uneven, in the halo the air gives it.
    float at = r / (vGlow * mix(1.0, arms, 0.45 * (1.0 - smoothstep(0.8, 3.0, r / vGlow))));
    float pool = (exp(-at * at) * mix(0.5 + speck, 1.0, smoothstep(15.0, 60.0, px)) * (0.75 + 0.5 * rough) + 0.10 * exp(-at * 1.3) * (1.0 - smoothstep(3.2, 4.4, at))) * vSize.w;
    vec3 lamp = uEra == 1 ? vec3(1.0, 0.45, 0.15) : uEra == 2 ? vec3(1.0, 0.56, 0.23) : uEra == 3 ? vec3(1.0, 0.66, 0.34) : vec3(0.85, 0.90, 1.0);
    oCol = vec4((col * alpha + lamp * pool * mix(3.5, GATE_GLOW, vGate)) * vShare, alpha * vShare);
    if (max(oCol.a, max(oCol.r, oCol.g)) < 0.003) discard;
})";

// People too far to be drawn as figures: slim upright shapes in the colours of their clothes.
const char* kFolkVs = R"(
layout(location=0) in vec4 aAt;       // km from the camera; w: seed
uniform mat4 uViewProj;
uniform vec3 uFolkUp;
uniform float uPpr;
out vec3 vColour;
out vec3 vRel;
void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    float dist = length(aAt.xyz), px = dist * 1000.0 / uPpr;
    vec3 side = normalize(cross(aAt.xyz, uFolkUp));
    float half_ = max(0.24, 0.5 * px), tall = max(1.72, 1.3 * px);
    vRel = aAt.xyz + (side * ((corner.x * 2.0 - 1.0) * half_ * (corner.y > 0.5 ? 0.6 : 1.0)) + uFolkUp * (corner.y * tall)) * 0.001;
    float k = fract(aAt.w * 17.3);
    vec3 cloth = k < 0.3 ? vec3(0.30, 0.12, 0.08) : k < 0.55 ? vec3(0.12, 0.16, 0.26) : k < 0.8 ? vec3(0.34, 0.29, 0.21) : vec3(0.10, 0.10, 0.10);
    vColour = mix(cloth, vec3(0.42, 0.28, 0.20), step(0.5, corner.y) * 0.5);
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kFolkFs = R"(
in vec3 vColour, vRel;
uniform vec3 uFolkUp;
out vec4 oCol;
void main() { oCol = vec4(farVeil(farLit(vColour, normalize(uSunDir + uFolkUp), uFolkUp), length(vRel), 0.1), 1.0); })";

struct BlockVertex {
    float p[3], n[3];
};

void face(std::vector<BlockVertex>& out, const float a[3], const float b[3], const float c[3], const float d[3], const float n[3]) {
    for (const float* v : {a, b, c, a, c, d}) out.push_back({{v[0], v[1], v[2]}, {n[0], n[1], n[2]}});
}

std::vector<BlockVertex> boxMesh() {
    std::vector<BlockVertex> v;
    const float c[8][3] = {{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}, {-1, 1, -1}, {1, 1, -1}, {1, 1, 1}, {-1, 1, 1}};
    const float px[3] = {1, 0, 0}, nx[3] = {-1, 0, 0}, pz[3] = {0, 0, 1}, nz[3] = {0, 0, -1}, py[3] = {0, 1, 0};
    face(v, c[1], c[2], c[6], c[5], px);
    face(v, c[3], c[0], c[4], c[7], nx);
    face(v, c[2], c[3], c[7], c[6], pz);
    face(v, c[0], c[1], c[5], c[4], nz);
    face(v, c[4], c[5], c[6], c[7], py);
    return v;
}

// A gabled roof: its ridge along x at the top, its two slopes down to z = -1 and z = 1.
std::vector<BlockVertex> roofMesh() {
    std::vector<BlockVertex> v;
    const float a[3] = {-1, 0, -1}, b[3] = {1, 0, -1}, c[3] = {1, 0, 1}, d[3] = {-1, 0, 1}, r0[3] = {-1, 1, 0}, r1[3] = {1, 1, 0};
    const float s = 0.7071f;
    const float south[3] = {0, s, -s}, north[3] = {0, s, s}, east[3] = {1, 0, 0}, west[3] = {-1, 0, 0};
    face(v, a, b, r1, r0, south);
    face(v, c, d, r0, r1, north);
    for (const float* p : {b, c, r1}) v.push_back({{p[0], p[1], p[2]}, {east[0], east[1], east[2]}});
    for (const float* p : {d, a, r0}) v.push_back({{p[0], p[1], p[2]}, {west[0], west[1], west[2]}});
    return v;
}

// A vertex array of a mesh of BlockVertex with the instances of `instances`.
GLuint meshVao(GLuint mesh, GLuint instances) {
    GLuint vao = 0;
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, mesh);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(BlockVertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(BlockVertex), reinterpret_cast<const void*>(3 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, instances);
    for (GLuint a = 2; a <= 3; ++a) {
        glEnableVertexAttribArray(a);
        glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<const void*>(size_t(a - 2) * 4 * sizeof(float)));
        glVertexAttribDivisor(a, 1);
    }
    glBindVertexArray(0);
    return vao;
}

void attribute(GLuint index, GLint size, size_t stride, size_t offset, GLuint divisor = 0) {
    glEnableVertexAttribArray(index);
    glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, GLsizei(stride * sizeof(float)), reinterpret_cast<const void*>(offset * sizeof(float)));
    glVertexAttribDivisor(index, divisor);
}

// How many lights a settlement shows, by its kind.
int lightsOf(const Settlement& s) {
    if (s.gate) return int(std::clamp(s.radiusM * 0.25f, 60.0f, 900.0f));
    static const int kLights[5] = {9, 28, 110, 300, 600};
    return kLights[int(s.kind)];
}

}  // namespace

RoadRibbon roadRibbon(const RoadPath& path, const Terrain& land) {
    static_assert(kDrawnLevels == std::size(RoadVertex().drawnM));
    const double planetRadiusKm = land.radiusKm();
    const bool sea = land.hasSea();
    DrawnGround drawn(land);
    RoadRibbon out;
    const std::vector<RoadPoint>& p = path.points;
    if (p.size() < 2) return out;
    out.anchorKm = p[p.size() / 2].dir * (planetRadiusKm + p[p.size() / 2].heightKm);
    out.coarsestKm = drawn.coarsestKm(p[p.size() / 2].dir);
    out.vertices.reserve(p.size() * 2);
    double along = 0;
    for (size_t i = 0; i < p.size(); ++i) {
        const dvec3 way = p[std::min(i + 1, p.size() - 1)].dir - p[i > 0 ? i - 1 : 0].dir, across = normalize(cross(way, p[i].dir));
        const dvec3 at = p[i].dir * (planetRadiusKm + p[i].heightKm + 0.0003) - out.anchorKm;
        const double half = lerp(path.halfWidthA, path.halfWidthB, double(i) / double(p.size() - 1));
        if (i > 0) along += length(p[i].dir - p[i - 1].dir) * planetRadiusKm * 1000.0;
        RoadVertex v{float(at.x), float(at.y), float(at.z), 1, float(across.x), float(across.y), float(across.z), float(half),
                     float(std::fmod(along, 4096.0)), sea && p[i].heightKm < 0.001 ? 0.0f : 1.0f};
        double offsets[kDrawnLevels];
        drawn.offsets(p[i].dir, offsets);
        for (int k = 0; k < kDrawnLevels; ++k) v.drawnM[k] = float(offsets[k] * 1000.0);
        for (float side : {-1.0f, 1.0f}) {
            v.side = side;
            out.vertices.push_back(v);
        }
    }
    // Over a bridge the road leaves the ground: it goes from the height drawn on one bank to that on the other.
    for (size_t i = 1; i + 1 < p.size(); ++i) {
        if (!p[i].bridge) continue;
        size_t end = i;
        while (end + 1 < p.size() && p[end].bridge) ++end;
        for (size_t at = i; at < end; ++at)
            for (int k = 0; k < kDrawnLevels; ++k) {
                const double across = double(at - i + 1) / double(end - i + 1);
                const float off = float(lerp(double(out.vertices[2 * i - 2].drawnM[k]), double(out.vertices[2 * end].drawnM[k]), across));
                out.vertices[2 * at].drawnM[k] = out.vertices[2 * at + 1].drawnM[k] = off;
            }
        i = end;
    }
    return out;
}

void SettlementPlace::mapLanes(const std::vector<Lane>& lanes) {
    if (lanes.empty()) return;
    constexpr double kFarM = 48.0;
    double reach = 0;
    for (const Lane& l : lanes) reach = std::max({reach, std::hypot(double(l.ax), double(l.az)), std::hypot(double(l.bx), double(l.bz))});
    laneHalfM = float(std::min(reach + 20.0, double(builtM) * 1.05));
    const double cell = 2.0 * double(laneHalfM) / kLaneMapSize;
    laneMap.assign(size_t(kLaneMapSize) * kLaneMapSize, float(kFarM));
    for (const Lane& l : lanes) {
        const double grow = double(l.halfWidth) + kFarM;
        auto first = [&](float a, float b) { return std::max(0, int((double(std::min(a, b)) - grow + double(laneHalfM)) / cell)); };
        auto last = [&](float a, float b) { return std::min(kLaneMapSize - 1, int((double(std::max(a, b)) + grow + double(laneHalfM)) / cell)); };
        for (int j = first(l.az, l.bz); j <= last(l.az, l.bz); ++j)
            for (int i = first(l.ax, l.bx); i <= last(l.ax, l.bx); ++i) {
                float& t = laneMap[size_t(j) * kLaneMapSize + size_t(i)];
                t = std::min(t, float(laneDistance(l, (i + 0.5) * cell - double(laneHalfM), (j + 0.5) * cell - double(laneHalfM))));
            }
    }
}

SettlementRenderer::SettlementRenderer() {
    const std::string head = "#version 450 core\n", air = head + kFarAirGlsl;
    lightProgram_ = makeProgram("settlement lights", (air + kLightVs).c_str(), kLightFs);
    blockProgram_ = makeProgram("settlement blocks", (air + kOverGroundGlsl + kPlaceGlsl + kBlockVs).c_str(), (air + kDissolveGlsl + kBlockFs).c_str());
    patchProgram_ = makeProgram("settlement ground", (air + kOverGroundGlsl + kPlaceGlsl + kPatchVs).c_str(), (air + kPlaceGlsl + kGroundLayoutGlsl + kPatchFs).c_str());
    roadProgram_ = makeProgram("settlement roads", (air + kRoadVs).c_str(), (air + kGroundLayoutGlsl + kRoadFs).c_str());
    farProgram_ = makeProgram("settlement patches", (air + kOverGroundGlsl + kFarVs).c_str(), (air + "#define GATE_GLOW " + std::to_string(kGateGlow) + "\n" + kGroundLayoutGlsl + kFarFs).c_str());
    folkProgram_ = makeProgram("settlement folk", (air + kFolkVs).c_str(), (air + kFolkFs).c_str());
    noise_ = makeNoiseTexture3D();

    for (GLuint* vao : {&lightVao_, &farVao_, &folkVao_}) glGenVertexArrays(1, vao);
    for (GLuint* vbo : {&lightVbo_, &farVbo_, &folkVbo_, &boxVbo_, &roofVbo_}) glGenBuffers(1, vbo);
    glBindVertexArray(lightVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lightVbo_);
    attribute(0, 4, 7, 0);
    attribute(1, 3, 7, 4);
    glBindVertexArray(farVao_);
    glBindBuffer(GL_ARRAY_BUFFER, farVbo_);
    attribute(0, 4, 9, 0, 1);
    attribute(1, 4, 9, 4, 1);
    glEnableVertexAttribArray(2);
    glVertexAttribIPointer(2, 1, GL_UNSIGNED_INT, 9 * sizeof(float), reinterpret_cast<const void*>(8 * sizeof(float)));
    glVertexAttribDivisor(2, 1);
    glBindVertexArray(folkVao_);
    glBindBuffer(GL_ARRAY_BUFFER, folkVbo_);
    attribute(0, 4, 4, 0, 1);
    glBindVertexArray(0);

    const std::vector<BlockVertex> box = boxMesh(), roof = roofMesh();
    boxVertices_ = GLsizei(box.size());
    roofVertices_ = GLsizei(roof.size());
    glBindBuffer(GL_ARRAY_BUFFER, boxVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(box.size() * sizeof(BlockVertex)), box.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, roofVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(roof.size() * sizeof(BlockVertex)), roof.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

SettlementRenderer::~SettlementRenderer() {
    for (auto& [id, p] : places_) release(p);
    for (auto& [id, r] : roads_) release(r);
    for (GLuint b : {lightVbo_, farVbo_, folkVbo_, boxVbo_, roofVbo_}) glDeleteBuffers(1, &b);
    for (GLuint a : {lightVao_, farVao_, folkVao_}) glDeleteVertexArrays(1, &a);
    for (GLuint p : {lightProgram_, blockProgram_, patchProgram_, roadProgram_, farProgram_, folkProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
}

void SettlementRenderer::release(Place& p) {
    for (GLuint b : {p.instances, p.patchVbo, p.patchIbo}) glDeleteBuffers(1, &b);
    for (GLuint a : {p.blockVao, p.roofVao, p.patchVao}) glDeleteVertexArrays(1, &a);
    glDeleteTextures(1, &p.laneMap);
    p = {};
}

void SettlementRenderer::release(Road& r) {
    glDeleteBuffers(1, &r.vbo);
    glDeleteVertexArrays(1, &r.vao);
    r = {};
}

void SettlementRenderer::setPlanet(uint64_t key, const std::vector<Settlement>& list, double radiusKm, CivilizationEra era, SettlementState state) {
    planetKey_ = key;
    era_ = int(era);
    state_ = int(state);
    for (auto& [id, p] : places_) release(p);
    for (auto& [id, r] : roads_) release(r);
    places_.clear();
    roads_.clear();
    std::vector<float> data, patches;
    const bool dark = state == SettlementState::Ruins || state == SettlementState::Wild || era == CivilizationEra::None;
    // Fires and lamps in the older eras, sodium and white light in the later ones.
    const float colours[5][3] = {{1, 1, 1}, {1.0f, 0.50f, 0.18f}, {1.0f, 0.62f, 0.28f}, {1.0f, 0.70f, 0.40f}, {0.78f, 0.88f, 1.0f}};
    const float strength[5] = {0, 2.2f, 3.8f, 7.0f, 8.5f};
    const float pools[5] = {0, 0.14f, 0.34f, 0.70f, 0.85f};
    const float kinds[5] = {0.16f, 0.32f, 0.7f, 1.2f, 1.6f};
    const float* rgb = colours[int(era)];
    for (const Settlement& s : list) {
        const dvec3 centre = s.dir * (radiusKm + s.heightKm);
        // The gate city has no fields.
        const uint32_t seed = groundSeed(s.seed);
        float asFloat;
        std::memcpy(&asFloat, &seed, sizeof(asFloat));
        patches.insert(patches.end(), {float(centre.x), float(centre.y), float(centre.z), s.gate ? 0.0f : float(fieldsRadiusM(s.kind)),
                                       s.gate ? s.radiusM : float(builtGroundM(settlementRadiusM(s.kind, era))), float(fieldsStartM(s.kind)),
                                       dark ? 0.0f : pools[int(era)] * kinds[int(s.kind)], s.gate ? 5.0f : float(int(s.kind)), asFloat});
        if (dark) continue;
        Rng rng(hashCombine(s.seed, 0x4C494748ull));
        const dvec3 east = normalize(cross(std::fabs(s.dir.y) < 0.99 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), s.dir)), north = cross(s.dir, east);
        const int n = lightsOf(s);
        for (int i = 0; i < n; ++i) {
            // Thicker towards the middle.
            const double r = double(s.radiusM) * 0.9 * std::pow(rng.uniform(), 0.75), a = rng.range(0, 2 * kPi);
            const dvec3 dir = normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (r / (radiusKm * 1000.0)));
            const dvec3 p = dir * (radiusKm + s.heightKm + 0.004);
            const float b = strength[int(era)] * float(rng.range(0.5, 1.5));
            const float tint = float(rng.range(0.85, 1.1));
            data.insert(data.end(), {float(p.x), float(p.y), float(p.z), b, rgb[0] * tint, rgb[1], rgb[2] / tint});
        }
    }
    lightCount_ = GLsizei(data.size() / 7);
    glBindBuffer(GL_ARRAY_BUFFER, lightVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
    farCount_ = GLsizei(patches.size() / 9);
    glBindBuffer(GL_ARRAY_BUFFER, farVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(patches.size() * sizeof(float)), patches.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void SettlementRenderer::addPlace(int id, const SettlementPlace& s) {
    static_assert(sizeof(PatchVertex) == 4 * sizeof(float));
    Place& p = places_[id];
    release(p);
    std::vector<float> data;
    data.reserve(s.blocks.size() * 8);
    for (const SettlementBlock& b : s.blocks)
        data.insert(data.end(), {b.x, b.z, b.halfW, b.halfD, b.height, b.spire, float(b.seed % 4096) / 4096.0f + (b.model ? 1.0f : 0.0f), b.yaw});
    p.blocks = GLsizei(s.blocks.size());
    glGenBuffers(1, &p.instances);
    glBindBuffer(GL_ARRAY_BUFFER, p.instances);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
    p.blockVao = meshVao(boxVbo_, p.instances);
    p.roofVao = meshVao(roofVbo_, p.instances);

    glGenVertexArrays(1, &p.patchVao);
    glGenBuffers(1, &p.patchVbo);
    glGenBuffers(1, &p.patchIbo);
    glBindVertexArray(p.patchVao);
    glBindBuffer(GL_ARRAY_BUFFER, p.patchVbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(s.ground.size() * sizeof(PatchVertex)), s.ground.data(), GL_STATIC_DRAW);
    attribute(0, 3, 4, 0);
    attribute(1, 1, 4, 3);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, p.patchIbo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(s.groundIndices.size() * sizeof(uint32_t)), s.groundIndices.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
    p.indices = GLsizei(s.groundIndices.size());

    if (!s.laneMap.empty()) {
        glGenTextures(1, &p.laneMap);
        glBindTexture(GL_TEXTURE_2D, p.laneMap);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, SettlementPlace::kLaneMapSize, SettlementPlace::kLaneMapSize, 0, GL_RED, GL_FLOAT, s.laneMap.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        p.laneHalf = s.laneHalfM;
    }
    p.grid[0] = s.gridM;
    p.grid[1] = s.gridFromM;
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    const uint32_t layout[4] = {s.seed, 0, uint32_t(s.exitCount), uint32_t(s.joined)};
    const float sizes[4] = {s.builtM, float(fieldsRadiusM(s.kind)), float(roadHalfWidthM(s.kind)), float(fieldsStartM(s.kind))};
    std::copy(layout, layout + 4, p.layout);
    std::copy(sizes, sizes + 4, p.sizes);
    std::copy(s.exits, s.exits + kMaxExits, p.exits);
    std::copy(s.soil, s.soil + 3, p.soil);
    p.trackEnd = float(trackEndM(s.kind));
    p.reachKm = std::max(p.sizes[0], p.sizes[1]) * 0.001f + 0.1f;
}

void SettlementRenderer::addRoad(int id, const RoadRibbon& ribbon) {
    static_assert(sizeof(RoadVertex) == 18 * sizeof(float));
    Road& r = roads_[id];
    release(r);
    r.anchorKm = ribbon.anchorKm;
    r.coarsestKm = ribbon.coarsestKm;
    r.vertices = GLsizei(ribbon.vertices.size());
    glGenVertexArrays(1, &r.vao);
    glGenBuffers(1, &r.vbo);
    glBindVertexArray(r.vao);
    glBindBuffer(GL_ARRAY_BUFFER, r.vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(ribbon.vertices.size() * sizeof(RoadVertex)), ribbon.vertices.data(), GL_STATIC_DRAW);
    attribute(0, 4, 18, 0);
    attribute(1, 4, 18, 4);
    attribute(2, 2, 18, 8);
    attribute(3, 4, 18, 10);
    attribute(4, 4, 18, 14);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void SettlementRenderer::keep(const std::function<bool(int)>& place, const std::function<bool(int)>& road) {
    auto sift = [&](auto& from, const std::function<bool(int)>& wanted) {
        for (auto it = from.begin(); it != from.end();) {
            if (wanted(it->first)) {
                ++it;
                continue;
            }
            release(it->second);
            it = from.erase(it);
        }
    };
    sift(places_, place);
    sift(roads_, road);
}

void SettlementRenderer::setCommon(GLuint program, const SettlementView& view) const {
    glUseProgram(program);
    setMat4(program, "uViewProj", view.viewProj);
    const dvec3 cols[3] = {view.spin.rotate({1, 0, 0}), view.spin.rotate({0, 1, 0}), view.spin.rotate({0, 0, 1})};
    float spin[9];
    for (int c = 0; c < 3; ++c) spin[c * 3] = float(cols[c].x), spin[c * 3 + 1] = float(cols[c].y), spin[c * 3 + 2] = float(cols[c].z);
    glUniformMatrix3fv(glGetUniformLocation(program, "uSpin"), 1, GL_FALSE, spin);
    setVec3(program, "uCentre", view.centreKm);
    setVec3(program, "uSunDir", view.sunDir);
    glUniform3f(glGetUniformLocation(program, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
    glUniform3f(glGetUniformLocation(program, "uSky"), view.skyColor[0], view.skyColor[1], view.skyColor[2]);
    setFloat(program, "uAir", view.atmosphere ? 1.0 : 0.0);
    setFloat(program, "uAlt", std::max(length(view.centreKm) - view.planetRadiusKm, 0.0));
    setFloat(program, "uShell", view.planetRadiusKm * 0.014);
    setFloat(program, "uPpr", std::max(view.pixelsPerRadian, 1.0));
    setFloat(program, "uPlanetR", view.planetRadiusKm * 1000.0);
    setFloat(program, "uFarKm", view.farKm);
    setFloat(program, "uGateFarKm", view.gateFarKm);
    setInt(program, "uEra", era_);
    setInt(program, "uRuins", state_ == int(SettlementState::Ruins) ? 1 : 0);
    setInt(program, "uFields", fields_ ? 1 : 0);
    // The clouds the planet's renderer draws.
    Rng rng(view.cloudSeed);
    const float a = float(rng.uniform()), b = float(rng.uniform()), c = float(rng.uniform());
    glUniform3f(glGetUniformLocation(program, "uSeed"), a, b, c);
    setFloat(program, "uClock", view.time);
    setFloat(program, "uClouds", view.clouds ? 1.0 : 0.0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(program, "uNoise", 0);
}

void SettlementRenderer::draw(const SettlementView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);

    // What lies on the ground first, blended over the terrain: the far patches, the fields, the roads.
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    if (farCount_ > 0) {
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        setCommon(farProgram_, view);
        glBindVertexArray(farVao_);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, farCount_);
    }
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    // The places within reach of the camera, and where their uniforms go.
    std::vector<std::pair<const SettlementView::Place*, const Place*>> near;
    for (const SettlementView::Place& at : view.places) {
        const auto it = places_.find(at.id);
        if (it != places_.end() && length(at.originKm) - double(it->second.reachKm) < view.farKm) near.emplace_back(&at, &it->second);
    }
    struct Locations {
        GLint origin, east, up, north, dir, night, full, soil;
    };
    auto locate = [](GLuint program) {
        auto at = [&](const char* name) { return glGetUniformLocation(program, name); };
        return Locations{at("uOrigin"), at("uEast"), at("uUp"), at("uNorth"), at("uDir"), at("uNight"), at("uFull"), at("uSoil")};
    };
    const Quat unspin = view.spin.conjugate();
    auto put = [](GLint location, const dvec3& v) { glUniform3f(location, float(v.x), float(v.y), float(v.z)); };
    auto setPlace = [&](const Locations& l, const SettlementView::Place& at, const Place& p) {
        put(l.origin, at.originKm);
        put(l.east, at.east);
        put(l.up, at.up);
        put(l.north, at.north);
        put(l.dir, unspin.rotate(at.up));
        glUniform1f(l.night, float(1.0 - smoothstep(-0.10, 0.12, dot(at.up, view.sunDir))));
        glUniform1f(l.full, float(at.full));
        glUniform3fv(l.soil, 1, p.soil);
    };
    if (!near.empty()) {
        setCommon(patchProgram_, view);
        const Locations l = locate(patchProgram_);
        const GLint layout = glGetUniformLocation(patchProgram_, "uLayout"), sizes = glGetUniformLocation(patchProgram_, "uSizes");
        const GLint exits = glGetUniformLocation(patchProgram_, "uExits"), track = glGetUniformLocation(patchProgram_, "uTrackEnd");
        const GLint laneHalf = glGetUniformLocation(patchProgram_, "uLaneHalf"), grid = glGetUniformLocation(patchProgram_, "uGrid");
        setInt(patchProgram_, "uLaneMap", 1);
        glActiveTexture(GL_TEXTURE1);
        for (const auto& [at, p] : near) {
            setPlace(l, *at, *p);
            glUniform4uiv(layout, 1, p->layout);
            glUniform4fv(sizes, 1, p->sizes);
            glUniform4fv(exits, 1, p->exits);
            glUniform1f(track, p->trackEnd);
            glUniform1f(laneHalf, p->laneHalf);
            glUniform2fv(grid, 1, p->grid);
            glBindTexture(GL_TEXTURE_2D, p->laneMap);
            glBindVertexArray(p->patchVao);
            glDrawElements(GL_TRIANGLES, p->indices, GL_UNSIGNED_INT, nullptr);
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
    }
    if (!roads_.empty()) {
        setCommon(roadProgram_, view);
        GLint viewport[4];
        glGetIntegerv(GL_VIEWPORT, viewport);
        glUniform2f(glGetUniformLocation(roadProgram_, "uScreen"), float(viewport[2]), float(viewport[3]));
        const GLint anchor = glGetUniformLocation(roadProgram_, "uAnchor"), up = glGetUniformLocation(roadProgram_, "uRoadUp"),
                    dir = glGetUniformLocation(roadProgram_, "uRoadDir"), coarsest = glGetUniformLocation(roadProgram_, "uCoarsestKm");
        for (const auto& [id, r] : roads_) {
            put(anchor, view.centreKm + view.spin.rotate(r.anchorKm));
            put(up, view.spin.rotate(normalize(r.anchorKm)));
            put(dir, normalize(r.anchorKm));
            glUniform1f(coarsest, float(r.coarsestKm));
            glBindVertexArray(r.vao);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, r.vertices);
        }
    }
    if (!near.empty()) {
        setCommon(blockProgram_, view);
        const Locations l = locate(blockProgram_);
        const GLint sunSite = glGetUniformLocation(blockProgram_, "uSunSite");
        for (int part : {2, 0, 1}) {
            // The shadows darken the ground to what it is out of the sun, however many overlap.
            if (part == 2) {
                glBlendFunc(GL_ONE, GL_ONE);
                glBlendEquation(GL_MIN);
            } else if (part == 0) {
                glBlendEquation(GL_FUNC_ADD);
                glDisable(GL_BLEND);
                glDepthMask(GL_TRUE);
            }
            setInt(blockProgram_, "uPart", part);
            for (const auto& [at, p] : near) {
                if (at->full >= 1.0 || p->blocks == 0) continue;
                const dvec3 sun(dot(view.sunDir, at->east), dot(view.sunDir, at->up), dot(view.sunDir, at->north));
                // Beyond a dozen kilometres a shadow is less than a pixel.
                if (part == 2 && (sun.y < 0.06 || length(at->originKm) > 14.0)) continue;
                setPlace(l, *at, *p);
                put(sunSite, sun);
                glBindVertexArray(part == 1 ? p->roofVao : p->blockVao);
                glDrawArraysInstanced(GL_TRIANGLES, 0, part == 1 ? roofVertices_ : boxVertices_, p->blocks);
            }
        }
    }
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    if (!view.walkers.empty()) {
        static_assert(sizeof(FarWalker) == 4 * sizeof(float));
        setCommon(folkProgram_, view);
        setVec3(folkProgram_, "uFolkUp", view.walkersUp);
        glBindBuffer(GL_ARRAY_BUFFER, folkVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(view.walkers.size() * sizeof(FarWalker)), view.walkers.data(), GL_STREAM_DRAW);
        glBindVertexArray(folkVao_);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(view.walkers.size()));
    }

    if (lightCount_ > 0) {
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glEnable(GL_PROGRAM_POINT_SIZE);
        setCommon(lightProgram_, view);
        setVec3(lightProgram_, "uSunBody", unspin.rotate(view.sunDir));
        glBindVertexArray(lightVao_);
        glDrawArrays(GL_POINTS, 0, lightCount_);
        glDisable(GL_PROGRAM_POINT_SIZE);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    }
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_3D, 0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
