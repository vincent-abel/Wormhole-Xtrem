#include "render/settlement_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

#include "core/hash.h"
#include "planet/alien_parts.h"
#include "planet/drawn_ground.h"
#include "render/gl_util.h"
#include "render/ground_layout_glsl.h"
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
    // The sun warm and dim while low, gone a little below the horizon; the moon at night, cool.
    float sunUp = dot(up, uSunDir);
    float lowSun = smoothstep(-0.02, 0.30, sunUp);
    vec3 sun = uSunColor * mix(vec3(1.0, 0.45, 0.20), vec3(1.0), lowSun) * smoothstep(-0.055, 0.02, sunUp) * mix(0.40, 1.0, lowSun);
    ambient += (1.0 - smoothstep(-0.22, -0.02, sunUp)) * vec3(0.030, 0.045, 0.075) * (0.30 + 0.70 * max(dot(n, -uSunDir), 0.0));
    return albedo * (max(dot(n, uSunDir), 0.0) * sun + ambient);
}
// `sinDown`: sine of the angle the view makes with the ground.
vec3 farVeil(vec3 col, float distKm, float sinDown) {
    float path = min(distKm, uShell / max(sinDown, 0.05));
    float weight = max(exp(-uAlt * 3.0 / uShell), 0.012);
    return mix(col, uSky, (1.0 - exp(-path * weight * 0.10)) * min(uAir, 1.0));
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
// Another people's houses keep their outline instead (uOutline): the Oomri's domes, the Vessik's
// six-sided crystals and their spires, the Taluun's terraces of two steps, some of them round drums.
const char* kBlockVs = R"(
layout(location=0) in vec3 aPos;      // box: x, z in -1..1, y in 0..1; roof: the same, ridge at y = 1
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;      // x, z, half width, half depth (metres)
layout(location=3) in vec4 aInfo;     // height, height of a spire (0: an ordinary roof), seed (1 more: from a model), yaw
uniform int uPart;                    // 0 walls, 1 roofs, 2 shadows on the ground
uniform int uOutline;                 // 1: aPos is the angle round the house and the ring up it (shellMesh)
uniform int uEra;
uniform int uPeople;                  // 0 humans, else another people (planet/peoples.h)
uniform vec3 uSunSite;                // the sun in the place's axes
out vec3 vNormal, vRel, vLocalNormal;
out vec3 vLocal;                      // metres in the building: along x, height, along z
out float vRing;                      // which ring of an outline (9: not one)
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
        // The domes of the Oomri as low points, the terraces of the Taluun flat; the Vessik's are spires.
        if (uPeople == 1 && aInfo.y <= 0.0) roofH = min(hw, hd) * 0.9;
        if (uPeople == 3 && aInfo.y <= 0.0) roofH = 0.0;
        // The ridge runs along the longer side; a spire comes to a point.
        if (hd > hw) { p = vec3(p.z, p.y, p.x); n = vec3(n.z, n.y, n.x); }
        p.xz *= aInfo.y > 0.0 && p.y > 0.5 ? 0.0 : 1.1;
    }
    vec3 local = vec3(p.x * hw, uPart == 1 ? h + p.y * roofH : mix(uPart == 2 ? 0.0 : -3.0, h, p.y), p.z * hd);
    vRing = 9.0;
    if (uOutline == 1) {
        // The heights of its seven rings and how far out each is, of the outline's radius; up to three
        // shells a house (aPos.z), the others folded away.
        float a = aPos.x, spire = aInfo.y * mix(1.0, grow, 0.55), across = 1.0;
        int k = int(aPos.y + 0.5), shell = int(aPos.z + 0.5);
        float ys[7], rs[7];
        vec2 at = vec2(0.0), size = vec2(hw, hd);
        bool shown = shell == 0;
        float stacked = 0.0;     // the foot of a bulb grown on another is no ring of coral
        if (uPeople == 1 && spire <= 0.0) {
            // The Oomri's shells as they are grown near by (alien_parts.cpp), each swelling from a ring
            // of coral and closing in its cap round a small vent, in the same habits: a tall bulb with
            // smaller ones round it, a narrow conch with two at its foot, a wide low limpet, or a
            // bulb grown on a bulb.
            float habitPick = fract(aInfo.z * 5.73), side = fract(aInfo.z * 3.1) < 0.5 ? -1.0 : 1.0;
            float least = min(hw, hd);
            // Per shell: its centre and radius over the lot's half sizes, its foot and top (metres),
            // its taper and bulge, and how tall its cap is.
            vec3 place;
            float bottom = 0.0, top = h, taper = 0.58, bulge = 0.30, capShare = 1.0;
            if (habitPick < 0.42) {
                place = shell == 0 ? vec3(-0.18 * side, -0.25, 0.56) : shell == 1 ? vec3(0.55 * side, 0.45, 0.40) : vec3(-0.55 * side, 0.58, 0.34);
                if (shell > 0) top = min(h * 0.55, place.z * least * 2.0 + 1.5);
                shown = shell < 2 || fract(aInfo.z * 9.7) > 0.4;
            } else if (habitPick < 0.60) {
                place = shell == 0 ? vec3(0.1 * side, -0.15, 0.48) : shell == 1 ? vec3(0.62 * side, 0.50, 0.32) : vec3(-0.60 * side, 0.55, 0.28);
                if (shell == 0) { taper = 0.22; bulge = 0.12; capShare = 2.2; }
                else top = min(h * 0.35, place.z * least * 1.6 + 1.2);
                shown = true;     // the conch and the two at its foot, as it is grown near by
            } else if (habitPick < 0.80) {
                place = shell == 0 ? vec3(0.0, 0.0, 0.90) : vec3(0.70 * side, 0.70, 0.26);
                if (shell == 0) { top = min(h, 0.9 * least * 0.75 + 2.0); taper = 0.82; bulge = 0.10; capShare = 0.45; }
                else top = min(h * 0.4, place.z * least * 1.6 + 1.0);
                shown = shell == 0 || (shell == 1 && fract(aInfo.z * 9.7) > 0.5);
            } else {
                float low = h * mix(0.45, 0.58, fract(aInfo.z * 13.1));
                place = shell == 2 ? vec3(0.0) : vec3(0.15 * side, -0.25, shell == 0 ? 0.70 : 0.70 * 0.55);
                if (shell == 0) { top = low; capShare = 0.5; }
                else { bottom = low - 0.6; taper = 0.5; }
                shown = shell < 2;
            }
            at = place.xy * vec2(hw, hd);
            size = place.z * vec2(hw, hd);
            float fit = 1.0 / max(1.0, 0.5 * (1.0 + taper) * (1.0 + bulge));
            float capH = min(taper * fit * place.z * least * 1.15 * capShare, (top - bottom) * 0.6);
            float wallTop = top - capH, ring = bottom > 0.0 ? 0.0 : min(0.8, 0.1 * top);
            float foot = bottom > 0.0 ? bottom : -3.0;
            ys = float[7](foot, bottom + ring, bottom + ring + 0.05, mix(bottom + ring, wallTop, 0.45), wallTop, wallTop + 0.65 * capH, top);
            if (bottom > 0.0) stacked = 2.0;
            rs = float[7](bottom > 0.0 ? fit * 0.9 : 1.08, bottom > 0.0 ? fit * 0.9 : 1.08, fit,
                          mix(1.0, taper, 0.45) * (1.0 + bulge) * fit, taper * fit, taper * fit * 0.62, 0.0);
        } else if (uPeople == 1) {
            // The hive: bulbs stacked into a tall shell, crowned by its beacon.
            float top = h * 0.7 + min(hw, hd) * 0.8 + spire;
            ys = float[7](-3.0, 1.0, top * 0.4, top * 0.62, top * 0.8, top * 0.93, top);
            rs = float[7](1.12, 1.12, 1.04, 0.70, 0.62, 0.30, 0.0);
        } else if (uPeople == 2) {
            float point = max(spire, h * 0.3);
            ys = float[7](-3.0, h, h, h + 0.45 * point, h + 0.8 * point, h + point, h + point);
            rs = float[7](1.0, 1.0, 1.0, 0.5, 0.18, 0.0, 0.0);
            across = 0.8660 / cos(mod(a - 0.2618, 1.0472) - 0.5236);     // six corners
        } else {
            float terrace = h * mix(0.5, 0.68, fract(aInfo.z * 3.7));
            ys = float[7](-3.0, terrace, terrace, h, h + spire, h + spire, h + spire);
            rs = float[7](1.0, 1.0, 0.72, 0.72, 0.0, 0.0, 0.0);
            if (fract(aInfo.z * 7.9) >= 0.4) across = 1.0 / max(abs(cos(a)), abs(sin(a)));   // square, else a drum
        }
        local = shown ? vec3(at.x + cos(a) * across * rs[k] * size.x, ys[k], at.y + sin(a) * across * rs[k] * size.y) : vec3(0.0, -3.0, 0.0);
        if (uPart == 2) local.y = max(local.y, 0.0);
        vRing = max(float(k), stacked);
    }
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
    if ((uPart == 1 && (roofH <= 0.0 || uOutline == 1)) || vShare <= 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kBlockFs = R"(
in vec3 vNormal, vRel, vLocal, vLocalNormal;
in float vRing;
flat in float vSeed, vRoof, vHeight, vGrow, vMark, vShare;
uniform vec3 uUp, uSoil;
uniform int uPart, uEra, uRuins;
uniform int uPeople, uOutline;
uniform vec3 uPeopleWall, uPeopleRoof, uPeopleLight;
uniform float uNight, uFull;      // uFull: share of the place drawn in full by its own renderer
out vec4 oCol;
float hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
void main() {
    // The outline of another people's house is lit face by face, as the screen sees its facets.
    vec3 facet = cross(dFdx(vRel), dFdy(vRel)), localFacet = cross(dFdx(vLocal), dFdy(vLocal));
    float level = dissolveLevel();
    if (level < uFull || level > vShare) discard;
    float sinDown = -dot(normalize(vRel), uUp);
    if (uPart == 2) {
        // The ground out of the sun; kept where something darker is already there (GL_MIN).
        vec3 ground = mix(uSoil, vec3(0.30, 0.26, 0.18), 0.5);
        oCol = vec4(farVeil(farLit(ground, -uSunDir, uUp) + ground * uSunColor * 0.10 * max(dot(uUp, uSunDir), 0.0), length(vRel), sinDown), 1.0);
        return;
    }
    vec3 n = normalize(vNormal), localN = vLocalNormal;
    if (uOutline == 1) {
        n = normalize(facet);
        if (dot(n, vRel) > 0.0) n = -n;
        localN = localFacet;
    }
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
        // Their roofs as their own renderer has them: blue domes and glazing, gardens, plain slabs.
        roof = k2 < 0.45 ? mix(vec3(0.16, 0.34, 0.58), vec3(0.24, 0.46, 0.70), k) : k2 < 0.7 ? vec3(0.20, 0.30, 0.13) : mix(vec3(0.38, 0.41, 0.46), vec3(0.58, 0.61, 0.66), k);
        // Kilometres away its pale walls would wash into the sky; there they take a deeper blue of
        // their own, as the medieval town keeps its red at the same distance.
        wall *= mix(vec3(1.0), vec3(0.55, 0.62, 0.78), smoothstep(650.0, 950.0, length(vRel) * 1000.0));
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
    if (uPeople > 0) {
        // Another people's own colours.
        wall = uPeopleWall * (0.8 + 0.4 * k);
        roof = uPeopleRoof * (0.8 + 0.4 * k2);
        float k3 = fract(vSeed * 41.9);
        if (uPeople == 1) {
            // Oomri shells in warm pearlescent reef & sandy tints matching near domes (alien_parts.cpp).
            vec3 shells[6] = vec3[6](vec3(0.94, 0.86, 0.72), vec3(0.94, 0.66, 0.52), vec3(0.76, 0.80, 0.66), vec3(0.94, 0.76, 0.48), vec3(0.88, 0.66, 0.62), vec3(0.80, 0.78, 0.70));
            vec3 caps[5] = vec3[5](vec3(0.78, 0.44, 0.28), vec3(0.56, 0.66, 0.54), vec3(0.90, 0.70, 0.34), vec3(0.72, 0.50, 0.48), vec3(0.96, 0.92, 0.84));
            wall = mix(shells[int(k * 5.999)], uPeopleWall, 0.28) * 0.76;
            roof = mix(mix(caps[int(k2 * 4.999)], shells[int(k3 * 5.999)], 0.35), uPeopleRoof, 0.28) * 0.76;
        } else if (uPeople == 2) {
            // Vessik crystals in their four tints (alien_parts.cpp), dark as the near ones read.
            vec3 crystals[4] = vec3[4](vec3(0.58, 0.46, 0.98), vec3(0.42, 0.58, 1.0), vec3(0.86, 0.50, 0.90), vec3(0.40, 0.86, 0.92));
            wall = crystals[int(k * 3.999)] * 0.34 * (0.85 + 0.3 * k3);
            roof = wall * 1.25;
        } else if (uPeople == 3) {
            // Taluun roofs as their finish has them (alien_glsl.h: tiles in bands, lime wash, blue glaze,
            // turf, fired tiles, paint), with the gardens and cloths they carry, seen from above as their mean.
            int finish = int(fract(vSeed * 5.31) * 6.0);
            float pick = fract(vSeed * 11.3);
            vec3 paint = pick < 0.34 ? vec3(0.84, 0.46, 0.48) : pick < 0.67 ? vec3(0.90, 0.66, 0.24) : vec3(0.40, 0.58, 0.76);
            vec3 tops[6] = vec3[6](vec3(0.64, 0.42, 0.27), vec3(0.84, 0.81, 0.74), vec3(0.44, 0.56, 0.66), vec3(0.24, 0.35, 0.11), vec3(0.55, 0.24, 0.13), paint);
            roof = mix(tops[finish], vec3(0.30, 0.42, 0.18), 0.15 + 0.2 * k3);
            wall = mix(uPeopleWall, vec3(0.70, 0.50, 0.32), k) * (0.85 + 0.3 * k3);
        }
    }
    roof *= 0.8 + 0.45 * fract(vSeed * 29.3);
    // The Oomri's ring of coral round the foot of each bulb, and the vent that crowns its cap.
    bool coral = uOutline == 1 && uPeople == 1 && vRing < 2.0;
    bool vent = uOutline == 1 && uPeople == 1 && vRing > 5.2 && vMark < 0.5;
    // The tower that marks the place from afar: stone up to its point.
    if (vMark > 0.5 && uEra < 4 && uPeople == 0) { wall = vec3(0.24, 0.215, 0.18); roof = vec3(0.21, 0.195, 0.175); }
    if (uRuins == 1) { wall *= 0.62; roof *= 0.55; }
    bool top = uOutline == 1 ? dot(n, uUp) > 0.6 || (uPeople == 2 && vLocal.y > vHeight + 0.5) : vRoof > 0.5 || n.y > 0.5 || dot(n, uUp) > 0.7;
    if (coral) { wall = vec3(0.62, 0.46, 0.40) * 0.55; roof = wall; }
    if (vent) roof = vec3(0.66, 1.0, 0.52) * 0.45;
    // Rows of windows on the walls, a share of them lit at night; from afar, where a pane is less
    // than a pixel, their mean glow.
    float glow = 0.0;
    if (!top && !coral && uRuins == 0 && (uEra >= 2 || uPeople > 0)) {
        float along = abs(localN.x) > abs(localN.z) ? vLocal.z : vLocal.x;
        vec2 cell = vec2(floor(along / 3.6), floor(vLocal.y / 3.4));
        vec2 f = vec2(fract(along / 3.6), fract(vLocal.y / 3.4));
        float pane = step(0.3, f.x) * step(f.x, 0.7) * step(0.35, f.y) * step(f.y, 0.75) * step(1.0, vLocal.y);
        if (uEra == 4 && uPeople == 0) pane = step(0.30, f.y) * step(f.y, 0.80) * step(1.0, vLocal.y);     // bands of glass round them
        float share = uEra == 2 ? 0.26 : 0.45;
        float fine = pane * step(hash(cell + vSeed * 13.0), share);
        float tiny = smoothstep(0.4, 1.5, fwidth(along) / 3.6);
        if (uEra == 4 && uPeople == 0) wall = mix(wall, vec3(0.16, 0.30, 0.46), mix(pane, 0.5, tiny) * 0.85);   // its bands of blue glass
        else wall *= 1.0 - 0.35 * pane * (1.0 - tiny);
        glow = mix(fine, 0.16 * share * 1.8, tiny) * uNight;
        if (uEra == 4 && uPeople == 0) glow *= 0.12;    // a band holds more of the wall than a window, and its rooms are dimmer
    }
    if (vent && uRuins == 0) glow = max(glow, 0.5 * uNight);
    // The walls darker at their foot, where the ground keeps the light off.
    float foot = top ? 1.0 : mix(0.65, 1.0, smoothstep(0.0, 3.0, vLocal.y));
    vec3 albedo = (top ? roof : wall) * foot;
    // The light of the sky and what the ground throws back, as their own renderer has it (site_common.h),
    // so that walls in the shade keep their own colour (and Oomri domes keep their warm pearlescent bounce).
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2)) * uAir, upward = 0.5 + 0.5 * dot(n, uUp);
    float skyTint = uPeople == 1 ? 0.20 : 0.45;
    vec3 bounceCol = uPeople == 1 ? vec3(0.16, 0.135, 0.10) : vec3(0.10, 0.09, 0.08);
    vec3 ambient = mix(vec3(grey), uSky * uAir, skyTint) * (0.22 + 0.30 * upward) + bounceCol * grey * (1.0 - upward);
    // No sun on the walls once it is under the horizon, as near by.
    vec3 col = albedo * (max(dot(n, uSunDir), 0.0) * uSunColor * smoothstep(-0.05, 0.03, dot(uUp, uSunDir)) + ambient + 0.02);
    vec3 lamp = uPeople > 0 ? uPeopleLight : uEra == 4 ? vec3(0.75, 0.88, 1.0) : vec3(1.0, 0.62, 0.28);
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
uniform int uPeople;
uniform vec3 uPeopleLight;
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
    } else if (uFields == 0 || (!sown && roadCover <= 0.0 && px < 2.0)) {
        if (roadCover <= 0.0) discard;
        ground = earth;
        alpha = roadCover;
    } else {
        // From where a parcel is only a few pixels wide, the patchwork that they make.
        float afar = smoothstep(2.0, 6.0, px), afarCover = 0.0;
        vec3 afarCrop = vec3(0.0);
        if (afar > 0.0) parcelsFromAfar(seed, vSite, px, uSizes.w, fieldsM, uEra, afarCrop, afarCover);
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
        if (afar > 0.0) {
            fertile = smoothstep(0.15, 0.7, vFertile);
            afarCover *= mix(0.40, 1.0, fertile) * smoothstep(0.02, 0.22, vFertile);
            float both = mix(alpha, afarCover, afar);
            ground = mix(ground * alpha, mix(afarCrop, uSoil, 0.15) * 0.96 * afarCover, afar) / max(both, 1e-4);
            alpha = both;
        }
        ground = mix(ground, earth, roadCover);
        alpha = max(alpha, roadCover);
    }
    alpha *= nearShare(dist) * (1.0 - vCloud) * smoothstep(-0.5, -0.1, vFertile);      // and nothing in the sea
    if (alpha <= 0.002) discard;
    vec3 col = farLit(ground, uUp, uUp);
    // Lamps along the lanes and roads at night, as a warm line from afar.
    float lamps = max(lampLine, roadCover * (1.0 - smoothstep(builtM * 0.8, builtM * 1.15, r)) * 0.6) * uNight;
    // Another people's streets are lit with their own lights.
    vec3 lampCol = uPeople > 0 ? uPeopleLight : uEra >= 4 ? vec3(0.55, 0.75, 1.0) : vec3(1.0, 0.55, 0.20);
    // As bright as the ground's own lamps or pools along them near by: the Oomri's small pools light
    // little of a lane, the Taluun's broad lanterns most of it.
    col += lampCol * lamps * (uPeople == 1 ? 0.04 : uPeople == 2 ? 0.07 : uPeople == 3 ? 0.14 : uEra >= 3 ? 0.35 : uEra == 2 ? 0.22 : 0.05);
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
// A fold of the ground a pixel high in front of it does not hide it, at any distance; a hill does,
// up to its crest. So it is tested nearer than it is, by as much as puts it over such a fold, but never by
// much of the way: what lies far behind a crest is not seen through it.
vec3 overRises(vec3 rel, vec3 up, float moreKm) {
    float dist = max(length(rel), 1e-4), down = max(-dot(rel, up) / dist, 0.02);
    return rel * (1.0 - min(max(0.018, (0.002 + 0.0013 * dist + moreKm) / down) / dist, dist < 0.2 ? 0.45 : 0.03));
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
layout(location=3) in vec2 aLobes;    // of the outline of the gate city
uniform mat4 uViewProj;
uniform mat3 uSpin;
uniform vec3 uCentre;
uniform float uPpr, uFarKm, uGateFarKm;
out vec3 vRel;
out vec2 vSite;
flat out vec3 vUp;
flat out vec4 vSize;                  // built radius, fields radius, where they start, lights
flat out vec2 vTrue;                  // how much smaller than drawn its roofs and its fields are
flat out float vShare, vNight, vSeen, vGlow;      // vGlow: radius of the pool of its lights (metres)
flat out uint vSeed;
flat out float vGate;
flat out vec3 vOutline;               // the same, and 1 for the gate city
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
    vOutline = vec3(aLobes, kind == 5 ? 1.0 : 0.0);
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
    vSize = vec4(built, fields, aSize.y, lights);
    vTrue = vec2(aSize.x / built, fields > 0.0 ? aPos.w / fields : 1.0);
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
flat in vec2 vTrue;
flat in vec3 vOutline;
uniform int uEra, uFields, uRuins;
uniform int uPeople;
uniform vec3 uPeopleWall, uPeopleRoof, uPeopleLight;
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
    // The gate city keeps the outline it has from nearer (generateSite).
    if (vOutline.z > 0.5) arms = 0.94 * (0.78 + 0.14 * sin(3.0 * a1 + vOutline.x) + 0.08 * sin(5.0 * a1 + vOutline.y));
    vec3 ground = vec3(0.0);
    float alpha = 0.0;
    if (uFields == 1 && fieldsM > 0.0) {
        // Its own parcels, as they lie round it, as large as the place is drawn; they start where its roofs
        // end. Round a town or a city the patchwork shows more than the open country would let it.
        vec3 crop;
        float a;
        parcelsFromAfar(vSeed, vSite * vTrue.y, px * vTrue.y, startM, fieldsM * vTrue.y, uEra, crop, a);
        float grey = dot(crop, vec3(0.3, 0.6, 0.1));
        crop = mix(crop, mix(vec3(grey), crop, 1.35) * 0.74, smoothstep(25.0, 60.0, dist));
        if (uEra == 4) crop = mix(crop, vec3(0.075, 0.10, 0.040), 0.25);
        a = min(a * mix(1.5, 1.3, vGreat), 0.95);
        ground = crop;
        alpha = a * vSeen;
    }
    // The roofs and the streets between them.
    float core = 1.0 - smoothstep(0.70, 1.15, r / (builtM * mix(1.0, arms, max(smoothstep(15.0, 60.0, px), vOutline.z))) + (rough - 0.5) * 0.5);
    vec3 roofs = uEra == 1 ? vec3(0.46, 0.38, 0.24) : uEra == 2 ? vec3(0.58, 0.41, 0.30) : uEra == 3 ? vec3(0.56, 0.51, 0.45) : vec3(0.62, 0.64, 0.67);
    // Not far from where the houses themselves are seen, the deeper tone that these have together.
    vec3 houses = uEra == 1 ? vec3(0.30, 0.24, 0.14) : uEra == 2 ? vec3(0.27, 0.165, 0.12) : uEra == 3 ? vec3(0.25, 0.225, 0.205) : vec3(0.295, 0.305, 0.325);
    if (uPeople > 0) {
        roofs = mix(uPeopleRoof, uPeopleWall, 0.5) * 1.1;
        houses = mix(uPeopleRoof, uPeopleWall, 0.5) * 0.6;
    }
    roofs = mix(houses, roofs, smoothstep(35.0, 120.0, dist));
    if (uRuins == 1) roofs *= 0.7;
    float speck = vnoise(vSite / 26.0 + shift);
    roofs *= mix(0.55 + 0.9 * speck, 1.0, smoothstep(15.0, 60.0, px));
    // From orbit the middle of a great place shines, its quarters of one tone each round it.
    float quarter = smoothstep(0.2, 0.8, vnoise(vSite / (builtM * 0.22) + shift.yx));
    roofs *= mix(1.0, (0.82 + 0.36 * quarter) * (1.20 + 0.55 * exp(-2.5 * r * r / (builtM * builtM))), vGreat * smoothstep(20.0, 70.0, px));
    core *= 0.92 * vSeen;
    ground = mix(ground, roofs, core / max(core + alpha * (1.0 - core), 1e-4));
    alpha = core + alpha * (1.0 - core);
    vec3 col = farVeil(farLit(ground, vUp, vUp), dist, sinDown);
    // The pool of light: a bright middle, its streets and quarters uneven, in the halo the air gives it.
    float at = r / (vGlow * mix(1.0, arms, 0.45 * (1.0 - smoothstep(0.8, 3.0, r / vGlow))));
    float pool = (exp(-at * at) * mix(0.5 + speck, 1.0, smoothstep(15.0, 60.0, px)) * (0.75 + 0.5 * rough) + 0.10 * exp(-at * 1.3) * (1.0 - smoothstep(3.2, 4.4, at))) * vSize.w;
    vec3 lamp = uEra == 1 ? vec3(1.0, 0.45, 0.15) : uEra == 2 ? vec3(1.0, 0.56, 0.23) : uEra == 3 ? vec3(1.0, 0.66, 0.34) : vec3(0.85, 0.90, 1.0);
    if (uPeople > 0) lamp = uPeopleLight;
    oCol = vec4((col * alpha + lamp * pool * mix(3.5, GATE_GLOW, vGate)) * vShare, alpha * vShare);
    if (max(oCol.a, max(oCol.r, oCol.g)) < 0.003) discard;
})";

// The glow another people's towns give the night sky over them: their light scattered by the air
// above them, a soft dome in the colour of the people (PeopleLook::glow) that thins out with the
// height and spreads wider than the town, brighter where clouds hang over it to throw it back, seen
// from outside the town over its roofs and against the sky, out to where the air hides it. A quad
// over the town, turned to the camera, only bounds it: each pixel adds up the light of the air along
// its own ray through the dome, stopping at the ground.
const char* kGlowVs = R"(
layout(location=0) in vec4 aPos;      // as kFarVs
layout(location=1) in vec4 aSize;
uniform mat4 uViewProj;
uniform mat3 uSpin;
uniform vec3 uCentre;
uniform float uGlowGain;
out vec3 vRel;
flat out vec3 vTown, vUp;             // the middle of the town on the ground (km from the camera), its up
flat out vec3 vScale;                 // how wide the dome is, how fast it thins with the height, its bound (km)
flat out float vStrength, vCloud;
void main() {
    vec3 up = normalize(aPos.xyz), centre = uCentre + uSpin * aPos.xyz;
    vUp = uSpin * up;
    vTown = centre;
    float dist = length(centre);
    int kind = int(aSize.w + 0.5);
    float night = 1.0 - smoothstep(-0.10, 0.06, dot(vUp, uSunDir));
    float built = aSize.x * 0.001, wide = built * 1.8 + 0.5, thin = wide * 0.28 + 0.15, bound = wide * 2.8;
    vScale = vec3(wide, thin, bound);
    // Not from within the town, where its own lights are seen; fainter as the air between thickens.
    float strength = aSize.z * night * uAir * uGlowGain * smoothstep(built * 2.0 + 2.0, built * 4.0 + 7.0, dist) * (1.0 - smoothstep(70.0, 180.0, dist)) * (1.0 - cloudCover(up));
    if (kind < 2) strength = 0.0;
    // How much cloud hangs over it, seen from under the clouds (cloudCover() counts it only from above them).
    vec3 q = up * 2.3 + uSeed + vec3(uClock * 0.0006, 0.0, 0.0);
    float f = cloudNoise(q) * 0.6 + cloudNoise(q * 2.7 + 0.4) * 0.3 + cloudNoise(q * 7.9 + 0.8) * 0.15;
    vCloud = uClouds * smoothstep(0.0, 0.13, f) * (1.0 - smoothstep(3.0, 8.0, uAlt));
    // Round the middle of the dome, as wide as the sphere that bounds it, standing across the view.
    vec3 middle = centre + vUp * (thin * 0.8);
    vec3 side = normalize(cross(vUp, middle)), rise = normalize(cross(middle, side));
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0;
    vRel = middle + (side * corner.x + rise * corner.y) * bound * 1.3;
    gl_Position = uViewProj * vec4(vRel, 1.0);
    vStrength = strength;
    if (strength <= 0.0) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
})";
const char* kGlowFs = R"(
in vec3 vRel;
flat in vec3 vTown, vUp, vScale;
flat in float vStrength, vCloud;
uniform vec3 uGlowRgb;
out vec4 oCol;
void main() {
    float wide = vScale.x, thin = vScale.y, bound = vScale.z;
    vec3 d = normalize(vRel), s = vTown + vUp * (thin * 0.8);
    // Where the ray goes through the sphere that bounds the dome, and no further than the ground.
    float b = dot(d, s), disc = b * b - dot(s, s) + bound * bound;
    if (disc <= 0.0) discard;
    float t0 = max(b - sqrt(disc), 0.0), t1 = b + sqrt(disc), down = dot(d, vUp);
    if (down < 0.0) t1 = min(t1, dot(vTown, vUp) / down);
    if (t1 <= t0) discard;
    // The light of the air along it: the denser and the nearer the town, the more; under a cloud, the
    // light it throws back from its base, two kilometres up, over a wider round.
    const int kSteps = 12;
    float dt = (t1 - t0) / float(kSteps), sum = 0.0;
    for (int i = 0; i < kSteps; ++i) {
        vec3 q = d * (t0 + (float(i) + 0.5) * dt) - vTown;
        float h = dot(q, vUp), r2 = dot(q, q) - h * h;
        float air = exp(-r2 / (wide * wide) - max(h, 0.0) / thin) * smoothstep(-0.02, 0.04, h);
        float deck = (h - 2.0) / 0.35;
        air += vCloud * 1.6 * exp(-r2 / (2.4 * wide * wide) - deck * deck);
        sum += air;
    }
    // Over the width of the dome, 1 through its foot.
    float g = sum * dt / (wide * 1.77);
    oCol = vec4(uGlowRgb * (1.0 - exp(-g)) * vStrength * 0.36, 0.0);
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

// The outline of another people's house: twelve sides round it, from 15 degrees on by 30 (so that the
// same vertices make a round, a square and a hexagon), between seven rings up it, three times over for
// the Oomri's clusters of bulbs. Each vertex holds its angle, its ring and its shell; the block shader
// gives them their shape.
std::vector<BlockVertex> shellMesh() {
    std::vector<BlockVertex> v;
    constexpr int kSides = 12, kRings = 7, kShells = 3;
    for (int shell = 0; shell < kShells; ++shell)
        for (int ring = 0; ring + 1 < kRings; ++ring)
            for (int side = 0; side < kSides; ++side) {
                const float a0 = float(kPi / 12.0 + side * kPi / 6.0), a1 = float(kPi / 12.0 + (side + 1) * kPi / 6.0);
                const float lo = float(ring), hi = float(ring + 1);
                for (const auto& [a, r] : {std::pair{a0, lo}, std::pair{a1, lo}, std::pair{a1, hi}, std::pair{a0, lo}, std::pair{a1, hi}, std::pair{a0, hi}})
                    v.push_back({{a, r, float(shell)}, {0.0f, 1.0f, 0.0f}});
            }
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

constexpr size_t kFarFloats = 11;      // of one settlement in the buffer of the far patches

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
    glowProgram_ = makeProgram("settlement sky glow", (air + kGlowVs).c_str(), (air + kGlowFs).c_str());
    noise_ = makeNoiseTexture3D();

    for (GLuint* vao : {&lightVao_, &farVao_, &folkVao_}) glGenVertexArrays(1, vao);
    for (GLuint* vbo : {&lightVbo_, &farVbo_, &folkVbo_, &boxVbo_, &roofVbo_, &shellVbo_}) glGenBuffers(1, vbo);
    glBindVertexArray(lightVao_);
    glBindBuffer(GL_ARRAY_BUFFER, lightVbo_);
    attribute(0, 4, 7, 0);
    attribute(1, 3, 7, 4);
    glBindVertexArray(farVao_);
    glBindBuffer(GL_ARRAY_BUFFER, farVbo_);
    attribute(0, 4, kFarFloats, 0, 1);
    attribute(1, 4, kFarFloats, 4, 1);
    attribute(3, 2, kFarFloats, 9, 1);
    glEnableVertexAttribArray(2);
    glVertexAttribIPointer(2, 1, GL_UNSIGNED_INT, kFarFloats * sizeof(float), reinterpret_cast<const void*>(8 * sizeof(float)));
    glVertexAttribDivisor(2, 1);
    glBindVertexArray(folkVao_);
    glBindBuffer(GL_ARRAY_BUFFER, folkVbo_);
    attribute(0, 4, 4, 0, 1);
    glBindVertexArray(0);

    const std::vector<BlockVertex> box = boxMesh(), roof = roofMesh(), shell = shellMesh();
    boxVertices_ = GLsizei(box.size());
    roofVertices_ = GLsizei(roof.size());
    shellVertices_ = GLsizei(shell.size());
    glBindBuffer(GL_ARRAY_BUFFER, shellVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(shell.size() * sizeof(BlockVertex)), shell.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, boxVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(box.size() * sizeof(BlockVertex)), box.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, roofVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(roof.size() * sizeof(BlockVertex)), roof.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

SettlementRenderer::~SettlementRenderer() {
    for (auto& [id, p] : places_) release(p);
    for (auto& [id, r] : roads_) release(r);
    for (GLuint b : {lightVbo_, farVbo_, folkVbo_, boxVbo_, roofVbo_, shellVbo_}) glDeleteBuffers(1, &b);
    for (GLuint a : {lightVao_, farVao_, folkVao_}) glDeleteVertexArrays(1, &a);
    for (GLuint p : {lightProgram_, blockProgram_, patchProgram_, roadProgram_, farProgram_, folkProgram_, glowProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
}

void SettlementRenderer::release(Place& p) {
    for (GLuint b : {p.instances, p.patchVbo, p.patchIbo, p.lightVbo}) glDeleteBuffers(1, &b);
    for (GLuint a : {p.blockVao, p.roofVao, p.shellVao, p.patchVao, p.lightVao}) glDeleteVertexArrays(1, &a);
    glDeleteTextures(1, &p.laneMap);
    p = {};
}

void SettlementRenderer::release(Road& r) {
    glDeleteBuffers(1, &r.vbo);
    glDeleteVertexArrays(1, &r.vao);
    r = {};
}

void SettlementRenderer::setPlanet(uint64_t key, const std::vector<Settlement>& list, double radiusKm, CivilizationEra era, SettlementState state, People people) {
    planetKey_ = key;
    era_ = int(era);
    state_ = int(state);
    people_ = people;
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
    const float* rgb = alienPeople(people) ? peopleLook(people).light : colours[int(era)];
    radiusKm_ = radiusKm;
    anchors_.assign(list.size(), Anchor{});
    for (const Settlement& s : list) {
        Anchor& anchor = anchors_[size_t(&s - list.data())];
        anchor.dir = s.dir;
        anchor.heightKm = s.heightKm;
        anchor.first = GLint(data.size() / 7);
        const dvec3 centre = s.dir * (radiusKm + s.heightKm);
        // The gate city has no fields.
        const uint32_t seed = groundSeed(s.seed);
        float asFloat;
        std::memcpy(&asFloat, &seed, sizeof(asFloat));
        double lobeA = 0, lobeB = 0;
        if (s.gate) cityLobes(s.seed, lobeA, lobeB);
        patches.insert(patches.end(), {float(centre.x), float(centre.y), float(centre.z), s.gate ? 0.0f : float(fieldsRadiusM(s.kind)),
                                       s.gate ? s.radiusM : float(builtGroundM(settlementRadiusM(s.kind, era))), float(fieldsStartM(s.kind)),
                                       dark ? 0.0f : (alienPeople(people) ? std::max(pools[int(era)], 0.45f) : pools[int(era)]) * kinds[int(s.kind)], s.gate ? 5.0f : float(int(s.kind)), asFloat, float(lobeA), float(lobeB)});
        if (dark) continue;
        Rng rng(hashCombine(s.seed, 0x4C494748ull));
        const dvec3 east = normalize(cross(std::fabs(s.dir.y) < 0.99 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), s.dir)), north = cross(s.dir, east);
        const int n = lightsOf(s);
        for (int i = 0; i < n; ++i) {
            // Thicker towards the middle.
            const double r = double(s.radiusM) * 0.9 * std::pow(rng.uniform(), 0.75), a = rng.range(0, 2 * kPi);
            const dvec3 dir = normalize(s.dir + (east * std::cos(a) + north * std::sin(a)) * (r / (radiusKm * 1000.0)));
            const dvec3 p = dir * (radiusKm + s.heightKm + 0.004);
            const float b = (alienPeople(people) ? std::max(strength[int(era)], 4.5f) : strength[int(era)]) * float(rng.range(0.5, 1.5));
            const float tint = float(rng.range(0.85, 1.1));
            data.insert(data.end(), {float(p.x), float(p.y), float(p.z), b, rgb[0] * tint, rgb[1], rgb[2] / tint});
        }
        anchor.count = GLsizei(n);
        anchor.brightness = alienPeople(people) ? std::max(strength[int(era)], 4.5f) : strength[int(era)];
    }
    lightCount_ = GLsizei(data.size() / 7);
    glBindBuffer(GL_ARRAY_BUFFER, lightVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);
    farCount_ = GLsizei(patches.size() / kFarFloats);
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
    p.shellVao = meshVao(shellVbo_, p.instances);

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

    // Its own lights in place of its scattered points: as many as twice those, at most, gathered where
    // they stand (alienGlows) and giving out as much light together, in the planet's frame as those are.
    if (!s.lights.empty() && id >= 0 && size_t(id) < anchors_.size() && anchors_[size_t(id)].count > 0) {
        const Anchor& a = anchors_[size_t(id)];
        const std::vector<float> points = lightPoints(a, s.lights, size_t(std::max(2 * a.count, 24)));
        const GLsizei count = GLsizei(points.size() / 7);
        glGenVertexArrays(1, &p.lightVao);
        glGenBuffers(1, &p.lightVbo);
        glBindVertexArray(p.lightVao);
        glBindBuffer(GL_ARRAY_BUFFER, p.lightVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(points.size() * sizeof(float)), points.data(), GL_STATIC_DRAW);
        attribute(0, 4, 7, 0);
        attribute(1, 3, 7, 4);
        glBindVertexArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        p.lights = count;
    }
}

std::vector<float> SettlementRenderer::lightPoints(const Anchor& a, const std::vector<SettlementPlace::Light>& lights, size_t most) const {
    std::vector<AlienLight> raw(lights.size());
    for (size_t k = 0; k < lights.size(); ++k) {
        raw[k] = AlienLight{};
        raw[k].x = lights[k].x, raw[k].z = lights[k].z;
        std::copy(lights[k].rgb, lights[k].rgb + 3, raw[k].rgb);
    }
    dvec3 east, north;
    settlementAxes(a.dir, east, north);
    const float total = a.brightness * float(a.count);
    std::vector<float> points;
    for (const AlienGlow& g : alienGlows(raw, most)) {
        const dvec3 dir = normalize(a.dir + (east * double(g.x) + north * double(g.z)) / (radiusKm_ * 1000.0));
        const dvec3 at = dir * (radiusKm_ + a.heightKm + 0.004);
        points.insert(points.end(), {float(at.x), float(at.y), float(at.z), total * g.share, g.rgb[0], g.rgb[1], g.rgb[2]});
    }
    return points;
}

void SettlementRenderer::setFarLights(int id, const std::vector<SettlementPlace::Light>& lights) {
    if (id < 0 || size_t(id) >= anchors_.size() || lights.empty()) return;
    const Anchor& a = anchors_[size_t(id)];
    if (a.count <= 0) return;
    // Those it does not need give no light (the shader leaves out a point of no brightness).
    std::vector<float> points = lightPoints(a, lights, size_t(a.count));
    points.resize(size_t(a.count) * 7, 0.0f);
    glBindBuffer(GL_ARRAY_BUFFER, lightVbo_);
    glBufferSubData(GL_ARRAY_BUFFER, GLintptr(size_t(a.first) * 7 * sizeof(float)), GLsizeiptr(points.size() * sizeof(float)), points.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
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
    const PeopleLook& look = peopleLook(people_);
    setInt(program, "uPeople", int(people_));
    glUniform3f(glGetUniformLocation(program, "uPeopleWall"), look.wall[0], look.wall[1], look.wall[2]);
    glUniform3f(glGetUniformLocation(program, "uPeopleRoof"), look.roof[0], look.roof[1], look.roof[2]);
    glUniform3f(glGetUniformLocation(program, "uPeopleLight"), look.light[0], look.light[1], look.light[2]);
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
            // Another people's houses are their outline alone, which has its roof.
            const bool shell = alienPeople(people_);
            if (shell && part == 1) continue;
            setInt(blockProgram_, "uPart", part);
            setInt(blockProgram_, "uOutline", shell ? 1 : 0);
            for (const auto& [at, p] : near) {
                if (at->full >= 1.0 || p->blocks == 0) continue;
                const dvec3 sun(dot(view.sunDir, at->east), dot(view.sunDir, at->up), dot(view.sunDir, at->north));
                // Beyond a dozen kilometres a shadow is less than a pixel.
                if (part == 2 && (sun.y < 0.06 || length(at->originKm) > 14.0)) continue;
                setPlace(l, *at, *p);
                put(sunSite, sun);
                glBindVertexArray(shell ? p->shellVao : part == 1 ? p->roofVao : p->blockVao);
                // Only the Oomri's houses have more than one shell.
                const GLsizei shellCount = people_ == People::Oomri ? shellVertices_ : shellVertices_ / 3;
                glDrawArraysInstanced(GL_TRIANGLES, 0, shell ? shellCount : part == 1 ? roofVertices_ : boxVertices_, p->blocks);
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
        // The scattered points of every settlement but those seen by their own lights.
        std::vector<GLint> firsts;
        std::vector<GLsizei> counts;
        GLint from = 0;
        for (size_t i = 0; i < anchors_.size(); ++i) {
            const auto it = places_.find(int(i));
            if (it == places_.end() || it->second.lights == 0) continue;
            if (anchors_[i].first > from) {
                firsts.push_back(from);
                counts.push_back(anchors_[i].first - from);
            }
            from = anchors_[i].first + anchors_[i].count;
        }
        if (lightCount_ > from) {
            firsts.push_back(from);
            counts.push_back(lightCount_ - from);
        }
        glBindVertexArray(lightVao_);
        if (!firsts.empty()) glMultiDrawArrays(GL_POINTS, firsts.data(), counts.data(), GLsizei(firsts.size()));
        for (const auto& [id, p] : places_)
            if (p.lights > 0) {
                glBindVertexArray(p.lightVao);
                glDrawArrays(GL_POINTS, 0, p.lights);
            }
        glDisable(GL_PROGRAM_POINT_SIZE);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    }
    if (farCount_ > 0 && alienPeople(people_) && state_ != int(SettlementState::Ruins) && state_ != int(SettlementState::Wild) && era_ != int(CivilizationEra::None)) {
        // The glow of their towns in the night sky.
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        setCommon(glowProgram_, view);
        const PeopleLook& look = peopleLook(people_);
        // As bright to the eye for every people: the green of the Oomri is seen more easily than the
        // violet of the Vessik, and the Taluun's lanterns light their streets the most.
        const float luma = 0.2126f * look.glow[0] + 0.7152f * look.glow[1] + 0.0722f * look.glow[2];
        const float gain[kPeopleCount] = {1.0f, 1.0f, 1.35f, 0.9f};
        glUniform3f(glGetUniformLocation(glowProgram_, "uGlowRgb"), look.glow[0] / luma * 0.7f, look.glow[1] / luma * 0.7f, look.glow[2] / luma * 0.7f);
        setFloat(glowProgram_, "uGlowGain", gain[int(people_)]);
        glBindVertexArray(farVao_);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, farCount_);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
    }
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_3D, 0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
