#include "render/site_renderer.h"

#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <string>

#include "core/hash.h"
#include "render/gl_util.h"

namespace wx {

namespace {

constexpr double kPeopleRangeM = 280.0;
constexpr double kGatePavingM = 34.0;      // radius of the paved circle round a gate that has no city
constexpr int kCraftCount = 110;

// Every program places a point given in the site's metres the same way.
const char* kPlacement = R"(
uniform mat4 uViewProj;
uniform mat3 uAxes;        // columns: east, up, north
uniform vec3 uOrigin;      // km, relative to the camera
vec3 placed(vec3 metres) { return uOrigin + uAxes * (metres * 0.001); }
)";
const char* kLighting = R"(
uniform vec3 uSunDir, uSunColor, uSky, uAxesUp;
uniform float uNight;      // 0 by day .. 1 at night
uniform float uTime;
uniform sampler3D uNoise;
// Sunlight, the light of the sky (stronger on what faces up) and a little warm light thrown back by
// the ground, so that walls in the shade keep their own colour.
vec3 lit(vec3 albedo, vec3 n) {
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    float upward = 0.5 + 0.5 * dot(n, uAxesUp);
    vec3 ambient = mix(vec3(grey), uSky, 0.45) * (0.22 + 0.30 * upward) + vec3(0.10, 0.09, 0.08) * grey * (1.0 - upward);
    return albedo * (max(dot(n, uSunDir), 0.0) * uSunColor + ambient + 0.02);
}
// Noise stretched to use the whole range from 0 to 1.
float rich(vec3 p) { return clamp((texture(uNoise, p).r - 0.5) * 2.6 + 0.5, 0.0, 1.0); }
vec3 haze(vec3 col, float distKm) { return mix(col, uSky * (1.0 - uNight), 1.0 - exp(-distKm / 14.0)); }
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
// 1 inside a line of the given half width around d = 0, with an edge one pixel wide.
float line(float d, float halfWidth) {
    float w = fwidth(d) + 1e-5;
    return 1.0 - smoothstep(halfWidth, halfWidth + w, abs(d));
}
// 1 where a pattern of that size is still larger than a pixel, 0 where it would only shimmer.
float visible(float size, float coord) { return 1.0 - smoothstep(0.25, 0.7, fwidth(coord) / size); }
)";

// The ground of the site: the stone circle of the gate and, in a city, the plaza, the avenue, the
// streets with their markings, the pavements and the courts and lawns of the lots. It is a disc laid
// just over the levelled terrain, following the planet's curve.
const char* kGroundVs = R"(
layout(location=0) in vec2 aPolar;   // radius 0..1, angle
uniform float uRadius, uPlanetR;
out vec3 vRel; out vec2 vSite;
void main() {
    float r = aPolar.x * uRadius;
    vSite = r * vec2(cos(aPolar.y), sin(aPolar.y));
    vRel = placed(vec3(vSite.x, 0.05 - r * r / (2.0 * uPlanetR), vSite.y));
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kGroundFs = R"(
in vec3 vRel; in vec2 vSite;
uniform float uCity, uRadius, uOpen;
uniform vec2 uLobes;
uniform vec3 uLawn;
uniform vec3 uUp;
uniform vec4 uShip;        // where the ship stands (x, z) and the way it points (x, z)
uniform float uShipShadow;
out vec4 oCol;
const float kPlaza = 96.0, kBlock = 64.0;
// Rings of stone slabs round the gate.
vec3 slabs(float r, float angle, float grain) {
    float ring = r / 3.0, ri = floor(ring);
    float count = max(6.0, floor(ri * 6.2832 * 3.0 / 3.3));
    float around = (angle / 6.2832 + 0.5) * count + 0.37 * ri;
    float af = fract(around);
    float edge = min(min(fract(ring), 1.0 - fract(ring)) * 3.0, min(af, 1.0 - af) * 6.2832 * max(r, 1.0) / count);
    float tone = hash(vec2(ri, floor(around)));
    vec3 stone = mix(vec3(0.40, 0.39, 0.38), vec3(0.56, 0.54, 0.50), tone) * (0.62 + 0.75 * grain);
    // A worn edge round every slab, then the joint itself.
    stone *= 1.0 - 0.18 * (1.0 - smoothstep(0.0, 0.22, edge)) * visible(3.0, r);
    return stone * (1.0 - 0.6 * line(edge, 0.03) * visible(3.0, r));
}
void main() {
    float r = length(vSite), angle = atan(vSite.y, vSite.x);
    float coarse = texture(uNoise, vec3(vSite * 0.013, 0.31)).r;
    // Grain at three sizes, the finest only near the eye, and stains several metres wide.
    float near = 1.0 - smoothstep(0.02, 0.09, length(vRel));
    float grain = rich(vec3(vSite * 0.21, 0.71)) * 0.45 + rich(vec3(vSite * 1.3, 0.13)) * 0.30 + mix(0.125, rich(vec3(vSite * 7.0, 0.47)) * 0.25, near);
    grain *= 0.75 + 0.5 * rich(vec3(vSite * 0.047, 0.55));
    vec3 col, glow = vec3(0.0);
    float alpha = 1.0;
    if (uCity < 0.5 || r < kPlaza) {
        col = slabs(r, angle, grain);
        // Inlaid rings, seven rays for the seven locks, and the walk from the console to the steps.
        float inlay = max(max(line(r - 11.5, 0.30), line(r - 30.0, 0.22)), line(r - 60.0, 0.22) * uCity);
        float ray = line(sin((angle - 1.5708) * 3.5) * r * 0.2857, 0.16) * step(11.5, r) * step(r, 30.0);
        col = mix(col, vec3(0.16, 0.17, 0.20), max(inlay, ray) * 0.9);
        float walk = step(abs(vSite.x), 1.7) * step(vSite.y, -9.0) * step(-30.0, vSite.y);
        col = mix(col, col * 1.25 + 0.03, walk);
        col = mix(col, vec3(0.62, 0.50, 0.28), line(abs(vSite.x) - 1.7, 0.07) * step(vSite.y, -9.0) * step(-30.0, vSite.y));
        // The inner ring lights up with the gate.
        glow += vec3(0.25, 0.60, 1.0) * line(r - 11.5, 0.12) * (0.25 + 2.2 * uOpen) * (0.8 + 0.2 * sin(uTime * 4.0 - angle * 7.0));
        if (uCity < 0.5) alpha = 1.0 - smoothstep(0.72, 0.98, r / uRadius + (coarse - 0.5) * 0.25 + (grain - 0.5) * 0.12);
        else col = mix(col, vec3(0.16, 0.17, 0.20), line(r - 94.5, 0.6));
    } else {
        vec2 g = vSite / kBlock;
        vec2 lot = floor(g + 0.5);
        vec2 d = abs(fract(g) - 0.5) * kBlock;          // distance to the two nearest street centre lines
        float across = min(d.x, d.y), other = max(d.x, d.y);
        float along = d.y < d.x ? vSite.x : vSite.y;
        bool avenue = abs(vSite.x) < 40.0 && vSite.y < 0.0 && vSite.y > -420.0;
        if (avenue) {
            // The avenue that leads to the gate: large slabs, a dark band along its axis, lamps on both sides.
            vec2 f = fract(vSite / 4.0);
            float edge = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * 4.0;
            col = mix(vec3(0.44, 0.43, 0.41), vec3(0.55, 0.53, 0.50), hash(floor(vSite / 4.0))) * (0.8 + 0.4 * grain);
            col *= 1.0 - 0.5 * line(edge, 0.04) * visible(4.0, vSite.x);
            col = mix(col, vec3(0.16, 0.17, 0.20), max(line(abs(vSite.x) - 1.7, 0.25), line(abs(vSite.x) - 38.5, 0.5)));
            vec2 lamp = vec2(abs(vSite.x) - 14.0, (fract(vSite.y / 16.0) - 0.5) * 16.0);
            glow += vec3(1.0, 0.78, 0.50) * exp(-dot(lamp, lamp) / 14.0) * uNight * 1.1;
            col = mix(col, vec3(0.9, 0.85, 0.7), (1.0 - smoothstep(0.25, 0.4, length(lamp))) * 0.8);
        } else if (across < 6.5) {
            // Roadway: worn asphalt, a dashed centre line, solid edge lines, zebra crossings at the corners.
            col = vec3(0.085, 0.087, 0.095) * (0.75 + 0.5 * grain) * (0.8 + 0.4 * coarse);
            col = mix(col, col * 1.6, smoothstep(0.55, 0.75, texture(uNoise, vec3(vSite * 0.045, 0.9)).r));     // patches
            float crossing = step(other, 6.5);
            float marks = line(across, 0.10) * step(0.45, fract(along / 6.0)) + line(across - 5.9, 0.08);
            float zebra = step(7.6, other) * step(other, 10.8) * step(across, 5.4) * step(0.5, fract(across / 1.1));
            col = mix(col, vec3(0.72, 0.72, 0.68) * (0.7 + 0.4 * grain), clamp(marks * (1.0 - crossing) * step(11.5, other) + zebra, 0.0, 1.0) * visible(0.5, across));
        } else if (across < 10.0) {
            // Pavement: small slabs behind a kerb.
            vec2 f = fract(vSite / 1.6);
            float edge = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * 1.6;
            col = vec3(0.50, 0.49, 0.47) * (0.8 + 0.35 * grain) * (0.9 + 0.2 * hash(floor(vSite / 1.6)));
            col *= 1.0 - 0.4 * line(edge, 0.03) * visible(1.6, vSite.x);
            col = mix(col, vec3(0.62, 0.61, 0.58), line(across - 6.7, 0.2));
            // Street lamps every 32 m light a pool on the ground at night.
            vec2 lamp = vec2(across - 8.0, (fract(along / 32.0) - 0.5) * 32.0);
            glow += vec3(1.0, 0.78, 0.50) * exp(-dot(lamp, lamp) / 18.0) * uNight;
        } else {
            // Lots: a paved court or a lawn round the building; an empty lot is a small park.
            float kind = hash(lot * 1.37 + 5.0);
            vec2 f = fract(vSite / 0.9 + vec2(0.5 * floor(vSite.y / 0.9), 0.0));
            float edge = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * 0.9;
            vec3 court = mix(vec3(0.47, 0.44, 0.40), vec3(0.56, 0.50, 0.44), hash(lot)) * (0.8 + 0.4 * grain);
            court *= 1.0 - 0.35 * line(edge, 0.025) * visible(0.9, vSite.x);
            vec3 lawn = uLawn * (0.65 + 0.7 * grain) * (0.75 + 0.5 * coarse);
            col = kind < 0.45 ? lawn : court;
            // A path crosses the lawns.
            vec2 local = vSite - lot * kBlock;
            if (kind < 0.45) col = mix(col, court, max(line(local.x + local.y, 1.2), line(local.x - local.y, 1.2)));
        }
        // The edge of the city breaks up into the open ground.
        float rim = uRadius * (0.78 + 0.14 * sin(3.0 * angle + uLobes.x) + 0.08 * sin(5.0 * angle + uLobes.y));
        alpha = 1.0 - smoothstep(rim - 6.0, rim + 34.0, r + (coarse - 0.5) * 30.0);
    }
    // The ship throws a soft shadow when it is on the ground or close above it.
    vec2 fromShip = vSite - uShip.xy;
    vec2 inShip = vec2(dot(fromShip, vec2(uShip.w, -uShip.z)), dot(fromShip, uShip.zw)) / vec2(6.5, 14.5);
    float shade = uShipShadow * (1.0 - smoothstep(0.55, 1.15, length(inShip)));
    col = lit(col, uUp) * (1.0 - 0.72 * shade) + glow * (0.4 + 0.6 * col * 3.0);
    oCol = vec4(haze(col, length(vRel)), alpha);
})";

const char* kBuildingVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;    // x, z, half width, half depth
layout(location=3) in vec4 aInfo;   // height, style, seed, top (1 on the highest tier of a building)
out vec3 vRel; out vec3 vNormal; out vec2 vFace; out vec4 vInfo; out float vRoof; out vec2 vTop; out vec2 vHalf;
void main() {
    vec3 local = vec3(aBox.x + aPos.x * aBox.z, mix(-4.0, aInfo.x, aPos.y), aBox.y + aPos.z * aBox.w);
    vRel = placed(local);
    vNormal = uAxes * aNormal;
    vFace = vec2(abs(aNormal.x) > 0.5 ? local.z : local.x, local.y);
    vInfo = aInfo;
    vRoof = aNormal.y;
    vTop = aPos.xz * aBox.zw;
    vHalf = aBox.zw;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kBuildingFs = R"(
in vec3 vRel; in vec3 vNormal; in vec2 vFace; in vec4 vInfo; in float vRoof; in vec2 vTop; in vec2 vHalf;
out vec4 oCol;
void main() {
    const vec3 walls[4] = vec3[4](vec3(0.56, 0.55, 0.53), vec3(0.66, 0.50, 0.38), vec3(0.30, 0.35, 0.42), vec3(0.80, 0.80, 0.78));
    int style = int(vInfo.y + 0.5);
    float seed = vInfo.z;
    vec3 wall = walls[style] * (0.85 + 0.3 * fract(seed * 7.31));
    vec3 n = normalize(vNormal);
    vec3 view = normalize(vRel);
    vec3 col, glow = vec3(0.0);
    if (vRoof > 0.5) {
        // Roof: gravel inside a parapet, machinery here and there, a landing circle on some towers.
        float grain = rich(vec3(vTop * 0.31, seed));
        vec3 roof = vec3(0.21, 0.21, 0.22) * (0.75 + 0.5 * grain);
        vec2 inset = vHalf - abs(vTop);
        float parapet = step(min(inset.x, inset.y), 0.7);
        roof = mix(roof, wall * 0.75, parapet);
        vec2 cell = floor(vTop / 4.0), f = fract(vTop / 4.0);
        float unit = step(0.72, hash(cell + seed * 31.0)) * step(0.18, f.x) * step(f.x, 0.82) * step(0.22, f.y) * step(f.y, 0.78) * (1.0 - parapet);
        roof = mix(roof, vec3(0.42, 0.43, 0.45) * (0.8 + 0.4 * hash(cell)), unit);
        roof *= 1.0 - 0.5 * unit * step(0.5, fract(f.x * 9.0));                       // louvres
        float pad = step(0.55, fract(seed * 3.7)) * step(11.0, min(vHalf.x, vHalf.y)) * vInfo.w;
        float ring = length(vTop);
        roof = mix(roof, vec3(0.24, 0.26, 0.24), pad * step(ring, 9.0));
        roof = mix(roof, vec3(0.85, 0.82, 0.55), pad * max(line(ring - 8.2, 0.25), max(line(abs(vTop.x) - 2.2, 0.3) * step(abs(vTop.y), 3.2),
                                                                                      line(vTop.y, 0.3) * step(abs(vTop.x), 2.2))));
        col = lit(roof, n);
        // Red warning lights blink on the corners of the highest roofs.
        float corner = 1.0 - smoothstep(0.5, 1.1, length(inset));
        glow += vec3(1.0, 0.06, 0.03) * corner * vInfo.w * step(60.0, vInfo.x) * (0.25 + 2.5 * step(0.55, fract(uTime * 0.7 + seed * 5.0)));
    } else {
        // Floors of windows. A glass tower is all glass between thin frames; the others have windows
        // set in a textured wall, with a taller, lit ground floor.
        bool tower = style == 2;
        vec2 size = tower ? vec2(2.2, 3.4) : (style == 3 ? vec2(4.2, 3.6) : vec2(3.4, 3.6));
        vec2 cell = vFace / size;
        vec2 f = fract(cell), id = floor(cell);
        bool ground = vFace.y < size.y;
        float h1 = hash(id + seed * 13.7), h2 = hash(id * 1.7 + seed * 5.1);
        float window = tower ? step(0.05, f.x) * step(f.x, 0.95) * step(0.10, f.y)
                             : (style == 3 ? step(0.06, f.x) * step(f.x, 0.94) * step(0.34, f.y) * step(f.y, 0.86)
                                           : step(0.17, f.x) * step(f.x, 0.83) * step(0.22, f.y) * step(f.y, 0.80));
        if (ground) window = step(0.08, f.x) * step(f.x, 0.92) * step(0.10, f.y) * step(f.y, 0.78);
        window *= step(0.3, vFace.y);
        // Wall: grain, streaks running down from the sills, a line at every floor, courses of brick on the warm ones.
        float grain = rich(vec3(vFace * 0.23, seed * 9.0)) * 0.6 + rich(vec3(vFace * 1.9, seed * 3.0)) * 0.4;
        float streak = rich(vec3(vFace.x * 0.9, vFace.y * 0.05, seed * 5.0));
        vec3 w = wall * (0.74 + 0.5 * grain) * (0.82 + 0.3 * streak);
        w *= 1.0 - 0.30 * line(f.y * size.y - 0.08, 0.07) * visible(size.y, vFace.y);
        if (style == 1) {
            vec2 b = vec2(vFace.x / 0.5 + 0.5 * floor(vFace.y / 0.25), vFace.y / 0.25);
            float joint = min(min(fract(b.x), 1.0 - fract(b.x)) * 0.5, min(fract(b.y), 1.0 - fract(b.y)) * 0.25);
            float see = visible(0.25, vFace.y);
            w *= mix(1.0, (0.85 + 0.3 * hash(floor(b))) * (1.0 - 0.4 * line(joint, 0.012)), see);
        }
        if (style == 0) w *= 1.0 - 0.18 * step(0.5, fract(cell.x * 0.5)) * visible(size.x, vFace.x);      // pilasters
        if (ground && !tower) {
            // Shop fronts: an awning over each pane, in the colour of the shop.
            vec3 awning = 0.25 + 0.6 * vec3(hash(id + 3.0 + seed), hash(id + 7.0 + seed), hash(id + 11.0 + seed));
            w = mix(w, awning * (0.8 + 0.2 * step(0.5, fract(vFace.x * 2.0))), step(0.78, f.y) * step(f.y, 0.94) * step(0.04, f.x) * step(f.x, 0.96));
        }
        // Glass mirrors the sky, darker towards the ground; blinds are drawn behind part of the windows.
        vec3 mirror = mix(vec3(dot(uSky, vec3(0.3, 0.5, 0.2))), uSky, 0.55) * (1.0 - uNight) * mix(0.16, 0.60, clamp(reflect(view, n).y * 1.5 + 0.5, 0.0, 1.0)) + vec3(0.02, 0.03, 0.045);
        float blind = step(0.55, h2) * step(1.0 - (0.25 + 0.5 * h1), f.y) * (tower ? 0.0 : 1.0);
        vec3 pane = mix(mirror, vec3(0.62, 0.60, 0.54) * (0.4 + 0.6 * (1.0 - uNight)), blind * 0.8);
        float fresnel = pow(1.0 - max(dot(-view, n), 0.0), 4.0);
        float glint = pow(max(dot(reflect(view, n), uSunDir), 0.0), 60.0);
        vec3 glassLit = lit(pane, n) + pane * (0.35 + 0.6 * fresnel) + uSunColor * glint * 1.2;
        if (tower) glassLit *= 0.85 + 0.25 * hash(id * 0.37 + seed);                  // panes of slightly different tint
        col = mix(lit(w, n), glassLit, window);
        // Lights: some windows are lit by day, most at night; they go on and off as people come and go,
        // and a few flicker with the blue of a screen.
        float slot = floor(uTime / 11.0 + h1 * 11.0);
        float chance = hash(id + seed * 13.7 + slot * 0.61);
        float on = window * step(1.0 - 0.05 - 0.55 * uNight - (ground && !tower ? 0.5 : 0.0), chance);
        vec3 lamp = h2 > 0.85 ? vec3(0.55, 0.70, 1.0) * (0.75 + 0.25 * sin(uTime * 11.0 + h1 * 60.0)) : mix(vec3(1.0, 0.78, 0.50), vec3(1.0, 0.93, 0.80), h2);
        glow += lamp * on * (0.45 + 1.7 * uNight) * (0.6 + 0.4 * h1);
    }
    oCol = vec4(haze(col + glow, length(vRel)), 1.0);
})";

const char* kPropVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec3 aCol; layout(location=3) in float aGlow;
out vec3 vRel; out vec3 vNormal; out vec3 vCol; out float vGlow; out vec3 vLocal;
void main() {
    vRel = placed(aPos);
    vLocal = aPos;
    vNormal = uAxes * aNormal;
    vCol = aCol;
    vGlow = aGlow;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kPropFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vCol; in float vGlow; in vec3 vLocal;
uniform int uLocks;
uniform int uDialled[7];
uniform float uOpen, uDial, uLockFlash;
out vec4 oCol;
void main() {
    vec3 n = normalize(vNormal);
    int kind = int(vGlow + 0.5);
    // Angle round the ring, from the top going clockwise as seen from the south: 0..1.
    vec2 ringAt = vLocal.xy - vec2(0.0, 5.9);
    float turn = fract((1.5708 - atan(ringAt.y, ringAt.x)) / 6.2832);
    // Stone and metal: grain at two sizes; the steps are laid in slabs, the ring is cast in segments.
    float grain = rich(vLocal * 0.19) * 0.6 + rich(vLocal * 1.7) * 0.4;
    vec3 albedo = vCol * (0.70 + 0.6 * grain);
    if (kind == 0 && vLocal.y < 1.25 && length(vLocal.xz) < 9.2) {
        float around = atan(vLocal.z, vLocal.x) / 6.2832 * 28.0;
        float joint = min(fract(around), 1.0 - fract(around)) * 6.2832 * length(vLocal.xz) / 28.0;
        albedo *= (0.88 + 0.24 * hash(vec2(floor(around), floor(vLocal.y * 2.5)))) * (1.0 - 0.45 * line(joint, 0.025) * step(0.5, n.y + 0.5));
    }
    if (kind == 0 && vLocal.y > 1.3 && abs(vLocal.z) < 0.6) {
        float seg = fract(turn * 36.0);
        albedo *= 1.0 - 0.55 * line(min(seg, 1.0 - seg) * 0.77, 0.03);
        albedo *= 0.9 + 0.2 * texture(uNoise, vec3(turn * 40.0, length(ringAt) * 2.0, 0.4)).r;
    }
    vec3 col = lit(albedo, n);
    col += uSunColor * pow(max(dot(reflect(normalize(vRel), n), uSunDir), 0.0), 30.0) * 0.30;
    // The open gate lights what stands near it, with the flicker of water.
    vec3 toGate = vec3(0.0, 5.9, 0.0) - vLocal;
    float reach = 1.0 / (1.0 + dot(toGate, toGate) / 40.0);
    col += albedo * vec3(0.25, 0.55, 1.0) * uOpen * reach * 1.6 * (0.8 + 0.2 * sin(uTime * 7.0 + vLocal.x * 2.0));
    if (kind >= 1 && kind <= 7) {
        // Lock lamps: lit ones breathe, the one that has just locked flashes.
        bool on = kind <= uLocks;
        float flash = kind == uLocks ? uLockFlash : 0.0;
        col += on ? vec3(3.0, 1.1, 0.25) * (0.85 + 0.15 * sin(uTime * 6.0 + float(kind))) + vec3(4.0, 3.0, 2.0) * flash : vec3(0.10, 0.04, 0.02);
    }
    if (kind == 8) {
        // Console: a grid of keys under a line of light that sweeps across.
        vec2 key = vec2(vLocal.x / 0.2, (vLocal.z + 16.45) / 0.142);
        float cap = step(0.14, fract(key.x)) * step(0.14, fract(key.y));
        float sweep = exp(-pow(fract(uTime * 0.35) * 1.6 - 0.3 - (vLocal.x + 0.6) / 1.2, 2.0) * 60.0);
        col += vec3(0.20, 0.80, 1.0) * (0.25 + 0.75 * cap) * (0.7 + 0.25 * hash(floor(key)) + 1.5 * sweep);
    }
    if (kind == 9) {
        // Inner track: while the gate dials, lights chase each other round it; open, it glows steadily.
        float chase = pow(0.5 + 0.5 * sin(turn * 6.2832 * 5.0 - uTime * 7.0), 8.0);
        col += vec3(0.30, 0.65, 1.0) * (0.12 + 1.6 * uOpen + 2.4 * uDial * chase);
    }
    if (kind == 10) {
        // Signs cut in the ring: the ones of the address burn amber, the others glimmer, and all of
        // them shimmer in turn while the gate is open.
        int sign = int(floor(turn * 36.0));
        bool dialled = false;
        for (int i = 0; i < 7; ++i) dialled = dialled || uDialled[i] == sign;
        vec3 idle = vec3(0.35, 0.60, 0.80) * (0.10 + 0.9 * uOpen * (0.55 + 0.45 * sin(turn * 6.2832 * 3.0 - uTime * 2.5)));
        col = dialled ? vec3(3.2, 1.3, 0.30) * (0.8 + 0.2 * sin(uTime * 5.0 + float(sign))) : albedo * 0.3 + idle;
    }
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

const char* kSurfaceVs = R"(
layout(location=0) in vec3 aPos;
out vec3 vRel; out vec2 vDisc;
void main() {
    vRel = placed(aPos);
    vDisc = aPos.xy - vec2(0.0, 5.9);
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kSurfaceFs = R"(
in vec3 vRel; in vec2 vDisc;
uniform float uOpen;
out vec4 oCol;
void main() {
    float r = length(vDisc) / 3.95;
    if (r > 1.0) discard;
    // A standing sheet of light that ripples like water. While it forms it turns on itself, the
    // turn slowing down as the sheet settles; a bright front runs from the centre to the rim.
    float forming = 1.0 - smoothstep(0.0, 1.0, uOpen);
    float twist = forming * 5.0 * (1.0 - r);
    vec2 p = vec2(vDisc.x * cos(twist) - vDisc.y * sin(twist), vDisc.x * sin(twist) + vDisc.y * cos(twist));
    float a = atan(p.y, p.x);
    float n1 = texture(uNoise, vec3(p * 0.22, uTime * 0.11)).r;
    float n2 = texture(uNoise, vec3(p * 0.61 + 3.0, uTime * 0.23)).r;
    float ripple = sin(r * 26.0 - uTime * 3.2 + n1 * 9.0 + sin(a * 3.0) * 0.6) * 0.5 + 0.5;
    // Every few seconds a slow ring spreads out from the middle.
    float swell = exp(-pow((r - fract(uTime * 0.22)) * 9.0, 2.0)) * (1.0 - fract(uTime * 0.22));
    vec3 col = mix(vec3(0.05, 0.25, 0.75), vec3(0.55, 0.85, 1.0), n1 * 0.6 + n2 * 0.4);
    col += vec3(0.8, 0.95, 1.0) * (pow(ripple, 6.0) * 0.45 + swell * 0.5);
    col *= 1.4 + 1.2 * smoothstep(0.75, 1.0, r);          // brighter along the rim
    float front = exp(-pow((r - uOpen * 1.15) * 9.0, 2.0)) * forming;
    col += vec3(1.6, 1.9, 2.2) * (front * 2.5 + forming * (1.0 - r) * 1.5);
    // Opening: the sheet spreads from the centre.
    float spread = smoothstep(r - 0.15, r, uOpen * 1.15);
    oCol = vec4(col * 1.6, spread * (0.88 + 0.12 * n2));
})";

const char* kPeopleVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in float aPart;
layout(location=3) in vec4 aWho;     // x, z, heading, stride phase
layout(location=4) in vec3 aShirt;
layout(location=5) in vec4 aLook;    // height factor, skin tone 0..1, hair tone 0..1, trousers tone 0..1
out vec3 vRel; out vec3 vNormal; out vec3 vCol; out vec3 vBody; out float vShadow;
// Turns a point and its normal about the left-right axis through height `pivot`; a positive angle
// carries what hangs below the pivot towards the back.
void swing(inout vec3 p, inout vec3 n, float pivot, float angle) {
    float c = cos(angle), s = sin(angle);
    p.y -= pivot;
    p = vec3(p.x, pivot + p.y * c - p.z * s, p.y * s + p.z * c);
    n = vec3(n.x, n.y * c - n.z * s, n.y * s + n.z * c);
}
void main() {
    int part = int(aPart + 0.5);
    vec3 p = aPos, n = aNormal;
    float phase = aWho.w;
    float stride = sin(phase) * 0.52;
    // Thigh and shin of each leg: the knee bends while the leg comes forward.
    bool left = part == 2 || part == 6 || part == 9, right = part == 3 || part == 7 || part == 10;
    if (part == 6 || part == 9) swing(p, n, 0.47, 0.95 * max(0.0, -cos(phase)));
    if (part == 7 || part == 10) swing(p, n, 0.47, 0.95 * max(0.0, cos(phase)));
    if (left) swing(p, n, 0.88, stride);
    if (right) swing(p, n, 0.88, -stride);
    // Arms swing against the legs, the forearm a little bent.
    if (part == 4 || part == 11) swing(p, n, 1.40, -stride * 0.8);
    if (part == 5 || part == 12) swing(p, n, 1.40, stride * 0.8);
    p.y += abs(cos(phase)) * 0.035;                         // a slight bob with each step
    p.x += sin(phase) * 0.015;                              // and a sway from foot to foot
    vBody = p;
    vShadow = part == 15 ? 1.0 : 0.0;
    p *= aLook.x;
    float c = cos(aWho.z), s = sin(aWho.z);
    vec3 local = vec3(aWho.x + p.x * c + p.z * s, p.y, aWho.y - p.x * s + p.z * c);
    vRel = placed(local);
    vNormal = uAxes * vec3(n.x * c + n.z * s, n.y, -n.x * s + n.z * c);
    vec3 skin = mix(vec3(0.36, 0.23, 0.16), vec3(0.86, 0.66, 0.54), aLook.y);
    vec3 hair = mix(vec3(0.05, 0.04, 0.03), vec3(0.62, 0.45, 0.22), aLook.z * aLook.z);
    vec3 trousers = mix(vec3(0.08, 0.09, 0.13), vec3(0.42, 0.38, 0.30), aLook.w);
    vCol = part == 0 || part == 4 || part == 5 ? aShirt
         : part == 1 || part == 11 || part == 12 || part == 13 ? skin
         : part == 8 ? hair
         : part == 9 || part == 10 ? vec3(0.06, 0.05, 0.05) : trousers;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kPeopleFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vCol; in vec3 vBody; in float vShadow;
out vec4 oCol;
void main() {
    if (vShadow > 0.5) {
        // The shadow at the walker's feet: a dark patch, darkest in the middle.
        oCol = vec4(0.0, 0.0, 0.0, 0.42 * (1.0 - uNight) * (1.0 - smoothstep(0.25, 0.42, length(vBody.xz))));
        return;
    }
    // Cloth: a weave too fine to see from far, and a belt.
    vec3 albedo = vCol * (0.85 + 0.3 * texture(uNoise, vBody * 6.0).r);
    albedo *= 1.0 - 0.5 * step(abs(vBody.y - 0.90), 0.025);
    oCol = vec4(haze(lit(albedo, normalize(vNormal)), length(vRel)), 1.0);
})";

// Aircars over the streets.
const char* kCraftVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in float aPart;
layout(location=3) in vec4 aWhere;   // x, height, z, heading
layout(location=4) in vec3 aPaint;
out vec3 vRel; out vec3 vNormal; out vec3 vCol; out float vPart;
void main() {
    float c = cos(aWhere.w), s = sin(aWhere.w);
    vec3 local = vec3(aWhere.x + aPos.x * c + aPos.z * s, aWhere.y + aPos.y, aWhere.z - aPos.x * s + aPos.z * c);
    vRel = placed(local);
    vNormal = uAxes * vec3(aNormal.x * c + aNormal.z * s, aNormal.y, -aNormal.x * s + aNormal.z * c);
    vCol = aPaint;
    vPart = aPart;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kCraftFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vCol; in float vPart;
out vec4 oCol;
void main() {
    int part = int(vPart + 0.5);
    vec3 n = normalize(vNormal);
    vec3 col = lit(part == 1 ? vec3(0.04, 0.07, 0.10) : vCol, n);
    col += uSunColor * pow(max(dot(reflect(normalize(vRel), n), uSunDir), 0.0), 40.0) * (part == 1 ? 1.2 : 0.4);
    if (part == 2) col = vec3(1.0, 0.95, 0.8) * (1.2 + 1.5 * uNight);              // headlights
    if (part == 3) col = vec3(1.0, 0.08, 0.04) * (1.0 + 1.5 * uNight);             // tail lights
    if (part == 4) col = vec3(0.3, 0.7, 1.0) * (1.2 + 0.4 * sin(uTime * 30.0));    // lifters under the hull
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

struct PropVertex {
    float px, py, pz, nx, ny, nz, r, g, b, glow;
};
struct Tone {
    float r, g, b;
};
constexpr Tone kStone{0.50f, 0.49f, 0.47f}, kStoneDark{0.34f, 0.33f, 0.32f}, kRing{0.36f, 0.38f, 0.42f}, kRingLight{0.52f, 0.54f, 0.58f},
    kTrack{0.10f, 0.14f, 0.20f}, kLamp{0.22f, 0.10f, 0.05f}, kPanel{0.05f, 0.12f, 0.16f}, kPlate{0.20f, 0.21f, 0.24f}, kSign{0.55f, 0.60f, 0.66f};

struct PropBuilder {
    std::vector<PropVertex> verts;
    void tri(dvec3 a, dvec3 b, dvec3 c, Tone t, const dvec3& inside, float glow = 0) {
        dvec3 n = normalize(cross(b - a, c - a));
        if (dot(n, (a + b + c) / 3.0 - inside) < 0) n = -n;
        for (const dvec3& p : {a, b, c}) verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), t.r, t.g, t.b, glow});
    }
    void quad(dvec3 a, dvec3 b, dvec3 c, dvec3 d, Tone t, const dvec3& inside, float glow = 0) {
        tri(a, b, c, t, inside, glow);
        tri(a, c, d, t, inside, glow);
    }
    void box(const dvec3& lo, const dvec3& hi, Tone t, float glow = 0) {
        const dvec3 c = (lo + hi) * 0.5;
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        for (const auto& f : faces) quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]], t, c, glow);
    }
    // A box given by its centre and three half axes, which need not follow x, y and z.
    void block(const dvec3& centre, const dvec3& u, const dvec3& v, const dvec3& w, Tone t, float glow = 0) {
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = centre + u * (i & 1 ? 1.0 : -1.0) + v * (i & 2 ? 1.0 : -1.0) + w * (i & 4 ? 1.0 : -1.0);
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        for (const auto& f : faces) quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]], t, centre, glow);
    }
    void drum(double radius, double y0, double y1, Tone side, Tone top) {
        const int seg = 48;
        const dvec3 inside(0, 0.5 * (y0 + y1), 0);
        for (int i = 0; i < seg; ++i) {
            double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
            dvec3 p0(radius * std::cos(a0), 0, radius * std::sin(a0)), p1(radius * std::cos(a1), 0, radius * std::sin(a1));
            quad(p0 + dvec3(0, y0, 0), p1 + dvec3(0, y0, 0), p1 + dvec3(0, y1, 0), p0 + dvec3(0, y1, 0), side, inside);
            tri(dvec3(0, y1, 0), p0 + dvec3(0, y1, 0), p1 + dvec3(0, y1, 0), top, inside);
        }
    }
};

std::vector<PropVertex> buildGate() {
    PropBuilder b;
    // Three round steps.
    b.drum(9.0, -1.0, 0.4, kStoneDark, kStone);
    b.drum(7.5, 0.4, 0.8, kStoneDark, kStone);
    b.drum(6.0, 0.8, 1.2, kStoneDark, kStone);
    // The ring: a torus standing in the east-up plane, in 36 segments of two tones, with a darker
    // track on its inner side that lights up when the gate is open.
    const dvec3 centre(0, kGateCentreHeightM, 0);
    const int around = 72, across = 14;
    const double minor = 0.55;
    auto ring = [&](int i, int j) {
        double a = 2 * kPi * i / around, c = 2 * kPi * j / across;
        double r = kGateRadiusM + minor * std::cos(c);
        return centre + dvec3(r * std::cos(a), r * std::sin(a), minor * 0.75 * std::sin(c));
    };
    for (int i = 0; i < around; ++i) {
        const dvec3 core = centre + dvec3(kGateRadiusM * std::cos(2 * kPi * (i + 0.5) / around), kGateRadiusM * std::sin(2 * kPi * (i + 0.5) / around), 0);
        for (int j = 0; j < across; ++j) {
            const bool inner = std::cos(2 * kPi * (j + 0.5) / across) < -0.55;
            const Tone tone = inner ? kTrack : ((i / 2) % 2 ? kRing : kRingLight);
            b.quad(ring(i, j), ring(i + 1, j), ring(i + 1, j + 1), ring(i, j + 1), tone, core, inner ? 9.0f : 0.0f);
        }
    }
    // The 36 signs of the addresses, each cut in a plate on both faces of the ring, in the order of
    // their numbers from the top going round.
    for (int k = 0; k < kGateSymbols; ++k) {
        double a = kPi / 2 - 2 * kPi * (k + 0.5) / kGateSymbols;
        const dvec3 out(std::cos(a), std::sin(a), 0), along(std::sin(a), -std::cos(a), 0);
        const dvec3 at = centre + out * kGateRadiusM;
        for (double face : {-1.0, 1.0}) {
            const dvec3 depth(0, 0, face);
            b.block(at + depth * 0.36, along * 0.29, out * 0.29, depth * 0.085, kPlate);
            auto point = [&](int index) { return at + depth * 0.452 + along * ((index % 3 - 1) * 0.19 * face) + out * ((1 - index / 3) * 0.19); };
            for (const GlyphStroke& stroke : gateGlyph(k)) {
                const dvec3 from = point(stroke.from), to = point(stroke.to);
                const dvec3 side = normalize(cross(to - from, depth)) * 0.028;
                b.quad(from - side, from + side, to + side, to - side, kSign, at, 10.0f);
            }
        }
    }
    // Seven lock lamps around the ring, numbered from the top going round.
    for (int k = 0; k < kGateLength; ++k) {
        double a = kPi / 2 - 2 * kPi * k / kGateLength;
        dvec3 out(std::cos(a), std::sin(a), 0), along(-std::sin(a), std::cos(a), 0);
        dvec3 at = centre + out * (kGateRadiusM + 0.55);
        const dvec3 depth(0, 0, 0.62);
        dvec3 p[8];
        for (int i = 0; i < 8; ++i)
            p[i] = at + along * (i & 1 ? 0.42 : -0.42) + out * (i & 2 ? 0.34 : -0.20) + depth * (i & 4 ? 1.0 : -1.0);
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        for (const auto& f : faces) b.quad(p[f[0]], p[f[1]], p[f[2]], p[f[3]], kLamp, at, float(k + 1));
    }
    // The dialling console: a pedestal with a slanted, glowing panel facing whoever looks at the gate.
    const double z = -kConsoleDistanceM;
    b.box({-0.45, 0.0, z - 0.30}, {0.45, 0.95, z + 0.30}, kStoneDark);
    b.quad({-0.60, 0.95, z - 0.45}, {0.60, 0.95, z - 0.45}, {0.60, 1.25, z + 0.40}, {-0.60, 1.25, z + 0.40}, kPanel, {0, 0.5, z}, 8.0f);
    b.quad({-0.60, 0.95, z - 0.45}, {0.60, 0.95, z - 0.45}, {0.60, 0.90, z + 0.40}, {-0.60, 0.90, z + 0.40}, kStoneDark, {0, 1.6, z});
    return b.verts;
}

struct FigureVertex {
    float px, py, pz, nx, ny, nz, part;
};
// A walker, standing, facing +z: limbs are eight-sided and tapered, the head is a small sphere.
std::vector<FigureVertex> buildFigure() {
    std::vector<FigureVertex> verts;
    auto push = [&](const dvec3& p, const dvec3& n, float part) {
        verts.push_back({float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), part});
    };
    // A tapered limb between two ellipses, closed at both ends.
    auto limb = [&](double x, double z, double y0, double rx0, double rz0, double y1, double rx1, double rz1, float part) {
        const int sides = 8;
        auto at = [&](int i, bool top) {
            double a = 2 * kPi * i / sides;
            return dvec3(x + (top ? rx1 : rx0) * std::cos(a), top ? y1 : y0, z + (top ? rz1 : rz0) * std::sin(a));
        };
        auto normal = [&](int i) { double a = 2 * kPi * i / sides; return normalize(dvec3(std::cos(a) / std::max(rx0, 1e-3), 0, std::sin(a) / std::max(rz0, 1e-3))); };
        for (int i = 0; i < sides; ++i) {
            push(at(i, false), normal(i), part); push(at(i + 1, false), normal(i + 1), part); push(at(i + 1, true), normal(i + 1), part);
            push(at(i, false), normal(i), part); push(at(i + 1, true), normal(i + 1), part); push(at(i, true), normal(i), part);
            push(dvec3(x, y1, z), {0, 1, 0}, part); push(at(i, true), {0, 1, 0}, part); push(at(i + 1, true), {0, 1, 0}, part);
            push(dvec3(x, y0, z), {0, -1, 0}, part); push(at(i, false), {0, -1, 0}, part); push(at(i + 1, false), {0, -1, 0}, part);
        }
    };
    // Part of an ellipsoid, from latitude lat0 to lat1 (radians).
    auto ball = [&](const dvec3& c, const dvec3& r, double lat0, double lat1, float part) {
        const int rings = 5, sides = 10;
        auto at = [&](int i, int j, dvec3& n) {
            double lat = lat0 + (lat1 - lat0) * i / rings, lon = 2 * kPi * j / sides;
            n = dvec3(std::cos(lat) * std::cos(lon), std::sin(lat), std::cos(lat) * std::sin(lon));
            return c + dvec3(r.x * n.x, r.y * n.y, r.z * n.z);
        };
        for (int i = 0; i < rings; ++i)
            for (int j = 0; j < sides; ++j) {
                dvec3 n00, n01, n11, n10;
                dvec3 p00 = at(i, j, n00), p01 = at(i, j + 1, n01), p11 = at(i + 1, j + 1, n11), p10 = at(i + 1, j, n10);
                push(p00, n00, part); push(p01, n01, part); push(p11, n11, part);
                push(p00, n00, part); push(p11, n11, part); push(p10, n10, part);
            }
    };
    auto box = [&](dvec3 lo, dvec3 hi, float part) {
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        const dvec3 normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
        for (int f = 0; f < 6; ++f)
            for (int i : {0, 1, 2, 0, 2, 3}) push(p[faces[f][i]], normals[f], part);
    };
    limb(0, 0, 0.86, 0.165, 0.105, 1.18, 0.17, 0.11, 14);          // hips, in the colour of the trousers
    limb(0, 0, 1.00, 0.17, 0.11, 1.44, 0.215, 0.125, 0);           // torso
    limb(0, 0, 1.44, 0.05, 0.05, 1.53, 0.048, 0.048, 13);          // neck
    ball({0, 1.635, 0.005}, {0.105, 0.125, 0.115}, -kPi / 2, kPi / 2, 1);     // head
    ball({0, 1.650, -0.012}, {0.113, 0.128, 0.122}, 0.15, kPi / 2, 8);        // hair
    for (int side = 0; side < 2; ++side) {
        const double sx = side == 0 ? -1.0 : 1.0;
        limb(sx * 0.092, 0, 0.47, 0.066, 0.070, 0.90, 0.085, 0.090, float(2 + side));       // thigh
        limb(sx * 0.092, 0, 0.07, 0.046, 0.050, 0.47, 0.062, 0.068, float(6 + side));       // shin
        box({sx * 0.092 - 0.05, 0.0, -0.07}, {sx * 0.092 + 0.05, 0.075, 0.17}, float(9 + side));   // foot
        limb(sx * 0.262, 0, 0.86, 0.036, 0.040, 1.42, 0.050, 0.055, float(4 + side));       // arm
        ball({sx * 0.262, 0.82, 0.0}, {0.04, 0.055, 0.045}, -kPi / 2, kPi / 2, float(11 + side));   // hand
    }
    // The shadow on the ground, drawn first so the feet cover it.
    std::vector<FigureVertex> shadow;
    for (int i = 0; i < 12; ++i) {
        double a0 = 2 * kPi * i / 12, a1 = 2 * kPi * (i + 1) / 12;
        shadow.push_back({0, 0.02f, 0, 0, 1, 0, 15});
        shadow.push_back({float(0.42 * std::cos(a0)), 0.02f, float(0.42 * std::sin(a0)), 0, 1, 0, 15});
        shadow.push_back({float(0.42 * std::cos(a1)), 0.02f, float(0.42 * std::sin(a1)), 0, 1, 0, 15});
    }
    shadow.insert(shadow.end(), verts.begin(), verts.end());
    return shadow;
}

struct CraftVertex {
    float px, py, pz, nx, ny, nz, part;
};
// A small aircar, nose towards +z: a body, a glass cabin, lights at both ends and two lifters under it.
std::vector<CraftVertex> buildCraft() {
    std::vector<CraftVertex> verts;
    auto box = [&](dvec3 lo, dvec3 hi, float part) {
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        const dvec3 normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
        for (int f = 0; f < 6; ++f)
            for (int i : {0, 1, 2, 0, 2, 3}) {
                const dvec3& q = p[faces[f][i]];
                verts.push_back({float(q.x), float(q.y), float(q.z), float(normals[f].x), float(normals[f].y), float(normals[f].z), part});
            }
    };
    box({-1.0, 0.0, -2.4}, {1.0, 0.7, 2.4}, 0);
    box({-0.8, 0.7, -1.2}, {0.8, 1.25, 1.0}, 1);
    box({-0.9, 0.2, 2.4}, {0.9, 0.5, 2.48}, 2);
    box({-0.9, 0.2, -2.48}, {0.9, 0.5, -2.4}, 3);
    box({-0.8, -0.12, 0.9}, {0.8, 0.0, 1.7}, 4);
    box({-0.8, -0.12, -1.7}, {0.8, 0.0, -0.9}, 4);
    return verts;
}

GLuint program(const char* name, const char* vs, const char* fs) {
    const std::string v = std::string("#version 450 core\n") + kPlacement + vs;
    const std::string f = std::string("#version 450 core\n") + kLighting + fs;
    return makeProgram(name, v.c_str(), f.c_str());
}

// A vertex array for a mesh of {position, normal, part} drawn many times, each time with `perInstance`
// floats of its own, split into the attributes after the mesh's three.
template <typename Vertex>
void instancedMesh(const std::vector<Vertex>& mesh, GLuint& vao, GLuint& meshVbo, GLuint& instanceVbo, std::initializer_list<int> sizes) {
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &meshVbo);
    glGenBuffers(1, &instanceVbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, meshVbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.size() * sizeof(Vertex)), mesh.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(6 * sizeof(float)));
    int total = 0;
    for (int size : sizes) total += size;
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo);
    int offset = 0;
    GLuint location = 3;
    for (int size : sizes) {
        glEnableVertexAttribArray(location);
        glVertexAttribPointer(location, size, GL_FLOAT, GL_FALSE, GLsizei(total * sizeof(float)), reinterpret_cast<void*>(offset * sizeof(float)));
        glVertexAttribDivisor(location, 1);
        offset += size;
        ++location;
    }
}

}  // namespace

SiteRenderer::SiteRenderer() {
    groundProgram_ = program("site ground", kGroundVs, kGroundFs);
    buildingProgram_ = program("buildings", kBuildingVs, kBuildingFs);
    propProgram_ = program("gate", kPropVs, kPropFs);
    surfaceProgram_ = program("gate surface", kSurfaceVs, kSurfaceFs);
    peopleProgram_ = program("people", kPeopleVs, kPeopleFs);
    craftProgram_ = program("aircars", kCraftVs, kCraftFs);
    noise_ = makeNoiseTexture3D();

    // The ground: a disc in rings that get wider away from the gate.
    {
        std::vector<float> disc;
        const int rings = 72, around = 144;
        auto radius = [&](int i) { return float(std::pow(double(i) / rings, 1.7)); };
        for (int i = 0; i < rings; ++i)
            for (int j = 0; j < around; ++j) {
                const float a0 = float(2 * kPi * j / around), a1 = float(2 * kPi * (j + 1) / around);
                disc.insert(disc.end(), {radius(i), a0, radius(i + 1), a0, radius(i + 1), a1, radius(i), a0, radius(i + 1), a1, radius(i), a1});
            }
        groundCount_ = GLsizei(disc.size() / 2);
        glGenVertexArrays(1, &groundVao_);
        glGenBuffers(1, &groundVbo_);
        glBindVertexArray(groundVao_);
        glBindBuffer(GL_ARRAY_BUFFER, groundVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(disc.size() * sizeof(float)), disc.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);
    }

    // Unit box for the buildings: x and z in -1..1, y in 0..1.
    std::vector<float> cube;
    {
        dvec3 p[8];
        for (int i = 0; i < 8; ++i) p[i] = {i & 1 ? 1.0 : -1.0, i & 2 ? 1.0 : 0.0, i & 4 ? 1.0 : -1.0};
        const int faces[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
        const dvec3 normals[6] = {{0, 0, -1}, {0, 0, 1}, {0, -1, 0}, {0, 1, 0}, {-1, 0, 0}, {1, 0, 0}};
        for (int f = 0; f < 6; ++f)
            for (int i : {0, 1, 2, 0, 2, 3}) {
                const dvec3& q = p[faces[f][i]];
                cube.insert(cube.end(), {float(q.x), float(q.y), float(q.z), float(normals[f].x), float(normals[f].y), float(normals[f].z)});
            }
    }
    glGenVertexArrays(1, &cubeVao_);
    glGenBuffers(1, &cubeVbo_);
    glGenBuffers(1, &buildingVbo_);
    glBindVertexArray(cubeVao_);
    glBindBuffer(GL_ARRAY_BUFFER, cubeVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(cube.size() * sizeof(float)), cube.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
    glBindBuffer(GL_ARRAY_BUFFER, buildingVbo_);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), nullptr);
    glVertexAttribDivisor(2, 1);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(4 * sizeof(float)));
    glVertexAttribDivisor(3, 1);

    std::vector<PropVertex> gate = buildGate();
    propCount_ = GLsizei(gate.size());
    glGenVertexArrays(1, &propVao_);
    glGenBuffers(1, &propVbo_);
    glBindVertexArray(propVao_);
    glBindBuffer(GL_ARRAY_BUFFER, propVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(gate.size() * sizeof(PropVertex)), gate.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, px)));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, nx)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, r)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, glow)));

    // The surface of the open gate: a disc filling the ring.
    std::vector<float> disc;
    const int seg = 48;
    for (int i = 0; i < seg; ++i) {
        double a0 = 2 * kPi * i / seg, a1 = 2 * kPi * (i + 1) / seg;
        disc.insert(disc.end(), {0.0f, float(kGateCentreHeightM), 0.0f, float(3.95 * std::cos(a0)), float(kGateCentreHeightM + 3.95 * std::sin(a0)), 0.0f,
                                 float(3.95 * std::cos(a1)), float(kGateCentreHeightM + 3.95 * std::sin(a1)), 0.0f});
    }
    surfaceCount_ = GLsizei(disc.size() / 3);
    glGenVertexArrays(1, &surfaceVao_);
    glGenBuffers(1, &surfaceVbo_);
    glBindVertexArray(surfaceVao_);
    glBindBuffer(GL_ARRAY_BUFFER, surfaceVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(disc.size() * sizeof(float)), disc.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

    const std::vector<FigureVertex> figure = buildFigure();
    figureCount_ = GLsizei(figure.size());
    instancedMesh(figure, figureVao_, figureVbo_, peopleVbo_, {4, 3, 4});
    const std::vector<CraftVertex> craft = buildCraft();
    craftCount_ = GLsizei(craft.size());
    instancedMesh(craft, craftVao_, craftVbo_, craftInstanceVbo_, {4, 3});
    glBindVertexArray(0);
}

SiteRenderer::~SiteRenderer() {
    for (GLuint b : {groundVbo_, cubeVbo_, buildingVbo_, propVbo_, surfaceVbo_, figureVbo_, peopleVbo_, craftVbo_, craftInstanceVbo_}) glDeleteBuffers(1, &b);
    for (GLuint v : {groundVao_, cubeVao_, propVao_, surfaceVao_, figureVao_, craftVao_}) glDeleteVertexArrays(1, &v);
    for (GLuint p : {groundProgram_, buildingProgram_, propProgram_, surfaceProgram_, peopleProgram_, craftProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
}

void SiteRenderer::setSite(const Site& site) {
    site_ = site;
    // A tall building is drawn as two or three boxes, each narrower than the one below, and the
    // tallest carry a mast.
    std::vector<float> data;
    data.reserve(site_.buildings.size() * 16);
    boxCount_ = 0;
    auto add = [&](const Building& b, float scale, float height, bool top) {
        data.insert(data.end(), {b.x, b.z, b.halfW * scale, b.halfD * scale, height, float(b.style), float(b.seed % 4096) / 4096.0f, top ? 1.0f : 0.0f});
        ++boxCount_;
    };
    for (const Building& b : site_.buildings) {
        if (b.height < 62.0f) {
            add(b, 1.0f, b.height, true);
        } else if (b.height < 125.0f) {
            add(b, 1.0f, b.height * 0.64f, false);
            add(b, 0.72f, b.height, true);
        } else {
            add(b, 1.0f, b.height * 0.55f, false);
            add(b, 0.74f, b.height * 0.88f, false);
            add(b, 0.50f, b.height * 1.10f, true);
            data.insert(data.end(), {b.x, b.z, 0.5f, 0.5f, b.height * 1.32f, 0.0f, 0.5f, 0.0f});
            ++boxCount_;
        }
    }
    glBindBuffer(GL_ARRAY_BUFFER, buildingVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
}

void SiteRenderer::setCommon(GLuint prog, const SiteView& view) const {
    glUseProgram(prog);
    setMat4(prog, "uViewProj", view.viewProj);
    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z), float(view.up.x),    float(view.up.y),
                           float(view.up.z),   float(view.north.x), float(view.north.y), float(view.north.z)};
    glUniformMatrix3fv(glGetUniformLocation(prog, "uAxes"), 1, GL_FALSE, axes);
    setVec3(prog, "uOrigin", view.originKm);
    setVec3(prog, "uSunDir", view.sunDir);
    glUniform3f(glGetUniformLocation(prog, "uSunColor"), view.sunColor[0], view.sunColor[1], view.sunColor[2]);
    glUniform3f(glGetUniformLocation(prog, "uSky"), view.skyColor[0], view.skyColor[1], view.skyColor[2]);
    setVec3(prog, "uAxesUp", view.up);
    setFloat(prog, "uNight", 1.0 - smoothstep(-0.10, 0.18, dot(view.up, view.sunDir)));
    setFloat(prog, "uTime", std::fmod(view.time, 3600.0));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(prog, "uNoise", 0);
}

void SiteRenderer::draw(const SiteView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);

    // The ground first, blended into the terrain at its edge and without writing depth: everything
    // else stands on it.
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    setCommon(groundProgram_, view);
    setFloat(groundProgram_, "uCity", site_.city ? 1.0 : 0.0);
    setFloat(groundProgram_, "uRadius", site_.city ? kCityRadiusM : kGatePavingM);
    setFloat(groundProgram_, "uPlanetR", view.planetRadiusM);
    setFloat(groundProgram_, "uOpen", view.gateOpen);
    glUniform2f(glGetUniformLocation(groundProgram_, "uLobes"), site_.lobeA, site_.lobeB);
    glUniform3f(glGetUniformLocation(groundProgram_, "uLawn"), view.lawn[0], view.lawn[1], view.lawn[2]);
    setVec3(groundProgram_, "uUp", view.up);
    glUniform4f(glGetUniformLocation(groundProgram_, "uShip"), float(view.shipM.x), float(view.shipM.z), float(view.shipDir.x), float(view.shipDir.z));
    setFloat(groundProgram_, "uShipShadow", view.shipShadow);
    glBindVertexArray(groundVao_);
    glDrawArrays(GL_TRIANGLES, 0, groundCount_);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);

    if (boxCount_ > 0) {
        setCommon(buildingProgram_, view);
        glBindVertexArray(cubeVao_);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, boxCount_);
    }

    setCommon(propProgram_, view);
    setInt(propProgram_, "uLocks", view.locks);
    setFloat(propProgram_, "uOpen", view.gateOpen);
    setFloat(propProgram_, "uDial", view.dial);
    setFloat(propProgram_, "uLockFlash", view.lockFlash);
    glUniform1iv(glGetUniformLocation(propProgram_, "uDialled"), kGateLength, view.dialled);
    glBindVertexArray(propVao_);
    glDrawArrays(GL_TRIANGLES, 0, propCount_);

    // People near the camera.
    std::vector<float> people;
    for (const Walker& w : site_.walkers) {
        float x, z, heading;
        walkerPosition(w, view.time, x, z, heading);
        if (std::hypot(double(x) - view.cameraM.x, double(z) - view.cameraM.z) > kPeopleRangeM) continue;
        Rng rng(w.seed);
        const double stride = double(w.phase) + view.time * double(w.speed) * 4.2;
        const float shirt[3] = {float(rng.range(0.12, 0.85)), float(rng.range(0.12, 0.85)), float(rng.range(0.12, 0.85))};
        people.insert(people.end(), {x, z, heading, float(std::fmod(stride, 2 * kPi)), shirt[0], shirt[1], shirt[2], float(rng.range(0.90, 1.08)),
                                     float(rng.uniform()), float(rng.uniform()), float(rng.uniform())});
    }
    if (!people.empty()) {
        setCommon(peopleProgram_, view);
        glBindBuffer(GL_ARRAY_BUFFER, peopleVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(people.size() * sizeof(float)), people.data(), GL_STREAM_DRAW);
        glBindVertexArray(figureVao_);
        // The first 36 vertices are the shadow: blended, and not written to the depth buffer.
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, GLsizei(people.size() / 11));
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        glDrawArraysInstanced(GL_TRIANGLES, 36, figureCount_ - 36, GLsizei(people.size() / 11));
    }

    // Aircars fly along the streets, above the roofs of the low buildings, each lane at its own height.
    if (site_.city) {
        std::vector<float> craft;
        const double span = 0.74 * kCityRadiusM;
        for (int i = 0; i < kCraftCount; ++i) {
            Rng rng(hashCombine(site_.seed, uint64_t(i), 0x41495243ull));
            const double street = (rng.rangeInt(-11, 10) + 0.5) * 64.0;
            const bool alongX = rng.uniform() < 0.5;
            const double way = rng.uniform() < 0.5 ? -1.0 : 1.0;
            const double height = 30.0 + 13.0 * rng.rangeInt(0, 6) + (alongX ? 6.0 : 0.0);
            const double speed = rng.range(16.0, 38.0);
            const double along = way * (-span + std::fmod(rng.range(0.0, 2.0 * span) + view.time * speed, 2.0 * span));
            const double side = street + way * (alongX ? -2.6 : 2.6);
            const double x = alongX ? along : side, z = alongX ? side : along;
            const float paint[3] = {float(rng.range(0.15, 0.9)), float(rng.range(0.15, 0.9)), float(rng.range(0.15, 0.9))};
            if (std::hypot(x, z) > span || (std::fabs(x) < 14.0 && std::fabs(z) < 14.0)) continue;
            const double heading = alongX ? (way > 0 ? kPi / 2 : -kPi / 2) : (way > 0 ? 0.0 : kPi);
            craft.insert(craft.end(), {float(x), float(height), float(z), float(heading), paint[0], paint[1], paint[2]});
        }
        if (!craft.empty()) {
            setCommon(craftProgram_, view);
            glBindBuffer(GL_ARRAY_BUFFER, craftInstanceVbo_);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(craft.size() * sizeof(float)), craft.data(), GL_STREAM_DRAW);
            glBindVertexArray(craftVao_);
            glDrawArraysInstanced(GL_TRIANGLES, 0, craftCount_, GLsizei(craft.size() / 7));
        }
    }

    if (view.gateOpen > 0.001) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        setCommon(surfaceProgram_, view);
        setFloat(surfaceProgram_, "uOpen", view.gateOpen);
        glBindVertexArray(surfaceVao_);
        glDrawArrays(GL_TRIANGLES, 0, surfaceCount_);
        glDisable(GL_BLEND);
    }
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
