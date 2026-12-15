#include "render/site_renderer.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <string>
#include <thread>

#include "core/frame_trace.h"
#include "core/hash.h"
#include "planet/alien_parts.h"
#include "planet/city_parts.h"
#include "planet/collision.h"
#include "render/alien_glsl.h"
#include "render/ground_layout_glsl.h"
#include "render/ground_textures.h"
#include "render/pbr_glsl.h"

namespace wx {

namespace {

constexpr double kGatePavingM = 34.0;
constexpr int kCityMapSize = 2048;
constexpr int kLaneMapSize = 1024;
constexpr double kFineLoftsWithinM = 1600.0;   // sculpted parts further from the gate have only their coarse mesh
constexpr GLsizei kFloatsPerInstance = 16;
constexpr double kCityLevelM = 3850.0;         // the ground of a gate city is level a little further than this (Terrain)

const char* kGroundVs = R"(
layout(location=0) in vec2 aPolar;   // radius 0..1, angle
uniform float uDisc, uPlanetR;
out vec3 vRel; out vec2 vSite;
void main() {
    float r = aPolar.x * uDisc;
    vSite = r * vec2(cos(aPolar.y), sin(aPolar.y));
    vRel = placed(vec3(vSite.x, 0.05 - r * r / (2.0 * uPlanetR), vSite.y));
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kSiteMaterialGlsl = R"(
uniform mat3 uAxesF;
uniform int uEra;    // 0=None, 1=Prehistoric, 2=Medieval, 3=Industrial, 4=SciFi
uniform int uState;  // 0=Wild, 1=Ruins, 2=Outpost, 3=Metropolis

// Lifts linear albedo texture contrast cleanly while preserving micro-surface detail
vec3 balancedTex(vec3 texRgb, vec3 tint) {
    float lum = clamp(dot(texRgb, vec3(0.30, 0.59, 0.11)), 0.04, 1.0);
    vec3 detail = mix(vec3(0.90), clamp(texRgb / max(lum, 0.12) * 0.78, 0.0, 1.25), 0.42) * (0.76 + 0.28 * lum);
    return detail * tint;
}
// The colour of a built material under a tint: photographed ones keep their contrast.
vec3 builtAlbedo(float layer, vec4 c, vec3 tint) { return builtPhoto(layer) ? builtPhotoAlbedo(layer, c.rgb, tint) : balancedTex(c.rgb, tint); }
vec3 skyAbove() { return mix(vec3(dot(uSky, vec3(0.3, 0.5, 0.2))), uSky, 0.5) * 0.46 + 0.006; }
vec3 skyBelow() { return vec3(0.24, 0.22, 0.19) * (dot(uSky, vec3(0.3, 0.5, 0.2)) * 0.85 + 0.012); }
vec3 siteLight(vec3 albedo, float metal, float rough, vec3 n, vec3 toEye, float ao, float sun) {
    return pbrLight(albedo, metal, rough, n, toEye, uSunSite, uSunColor * sun)
         + pbrAmbient(albedo, metal, rough, n, toEye, ao, vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow());
}
)";

const char* kGroundFs = R"(
in vec3 vRel; in vec2 vSite;
uniform float uCity, uRadius, uOpen;
uniform float uGate;      // 1: the city round a gate, with its plaza and avenue; 0: a settlement
uniform float uBlock;     // metres between street centres
uniform vec2 uLobes;
uniform vec3 uLawn;
uniform vec4 uShip;
uniform float uShipShadow;
// The lanes of a village or of a town's old core: distance to the nearest one's edge (negative on
// it), over a square of 2 uLaneHalf metres; uLaneHalf is 0 when there are none. uOrganic: the radius
// of the core they serve.
uniform sampler2D uLaneMap;
uniform float uLaneHalf, uOrganic;
// Another people's ground (planet/peoples.h) has no human lamps: near, the pools of its own lights
// (alienLights), the nearest of which are given here; from afar, the lines of light of the streets in
// its own colour.
uniform int uPeople;
uniform vec3 uPeopleLight;
// The lights that reach each cell of uLightCellM metres over a square of 2 uLightCellHalf round the
// centre (alienLightGrid): two texels of four indices a cell, 65535 after the last; and the lights,
// one a column: x, z, height of its glow, seed over its colour. uLightCells 0: none.
uniform usampler2D uLightCells;
uniform sampler2D uLightData;
uniform float uLightCellM, uLightCellHalf;
uniform int uLightCellCount;
float gFar = 1.0;            // 0 near the camera .. 1 where the near pools have given way to the map of them
// From afar the pools of another people's lights are read from the map of all of them (uLightMap), so
// that they stay where the lights are; the human patterns of lamps are left out. Without a map, the
// lines of light of the streets in its own colour.
vec3 lampTint(vec3 human) { return uPeople == 0 ? human : uLightMapHalf > 0.0 ? vec3(0.0) : uPeopleLight * gFar; }
// What a pixel covers of the ground round its centre, as the covariance of a Gaussian (xx, xy, yy) in
// square metres: a pool no larger than that is drawn as its own Gaussian pool (alienPool) blurred by
// it, which keeps its light and neither shimmers nor blurs more than the pixel.
vec3 gPixel = vec3(0.0);
vec3 peopleLights(vec2 p) {
    vec3 sum = vec3(0.0);
    if (uLightCellCount <= 0) return sum;
    float pixelSd = sqrt(max(gPixel.x, gPixel.z));
    ivec2 cell = ivec2(floor((p + uLightCellHalf) / uLightCellM));
    if (any(lessThan(cell, ivec2(0))) || any(greaterThanEqual(cell, ivec2(uLightCellCount)))) return sum;
    uvec4 first = texelFetch(uLightCells, ivec2(cell.x * 2, cell.y), 0), second = texelFetch(uLightCells, ivec2(cell.x * 2 + 1, cell.y), 0);
    for (int i = 0; i < 8; ++i) {
        uint index = i < 4 ? first[i] : second[i - 4];
        if (index == 65535u) break;
        vec4 at = texelFetch(uLightData, ivec2(int(index), 0), 0);
        vec3 rgb = texelFetch(uLightData, ivec2(int(index), 1), 0).rgb;
        vec2 d = p - at.xy;
        float seed = at.w, r2 = dot(d, d);
        if (r2 > 400.0 + 16.0 * (gPixel.x + gPixel.z)) continue;
        float pool;
        if (uPeople == 1) {
            // Oomri pods: a soft round pool, mottled as light through a membrane, breathing slowly.
            float breathe = 0.85 + 0.15 * sin(uTime * 1.3 + seed * 31.0);
            float mottle = 0.4 + 1.2 * rich(vec3(p * 0.35, seed * 7.0));
            pool = exp(-r2 / (0.24 * at.z * at.z + 0.5)) * breathe * mottle * 0.7;     // alienPool: kept small
        } else if (uPeople == 2) {
            // Vessik crystals: a crisp six-sided pool, the rays of the facets running out of it.
            float a = seed * 6.2831;
            vec2 q = abs(mat2(cos(a), -sin(a), sin(a), cos(a)) * d);
            float hex = max(q.x * 0.8660 + q.y * 0.5, q.y);
            float r = sqrt(r2), ang = atan(d.y, d.x) + a;
            float rays = pow(abs(cos(3.0 * ang)), 24.0) * exp(-r / (at.z * 1.3));
            pool = (1.0 - smoothstep(at.z * 0.85, at.z * 0.85 + 0.2, hex)) * 0.28 + exp(-r2 / (at.z * at.z * 0.45)) * 0.8 + rays * 0.55;
        } else {
            // Taluun lanterns: a warm pool that sways with its lantern, cut by the pattern of its shade.
            vec2 sway = 0.10 * at.z * vec2(sin(uTime * 0.9 + seed * 7.0), cos(uTime * 0.7 + seed * 5.0));
            vec2 e = d - sway;
            float slats = 0.72 + 0.28 * smoothstep(0.35, 0.65, abs(fract(atan(e.y, e.x) * 1.2732 + seed) - 0.5) * 2.0);
            pool = exp(-dot(e, e) / (1.1 * at.z * at.z + 1.0)) * slats * (0.92 + 0.08 * sin(uTime * 7.0 + seed * 40.0)) * 0.95;
        }
        // alienPool: the spread and the peak of the same pool as a Gaussian, blurred by the pixel.
        float s2 = uPeople == 1 ? 0.24 * at.z * at.z + 0.5 : uPeople == 2 ? 0.55 * at.z * at.z : 1.1 * at.z * at.z + 1.0;
        float peak = uPeople == 1 ? 0.6 : uPeople == 2 ? 0.9 : 0.82;
        float blur = smoothstep(0.15, 0.6, pixelSd / sqrt(0.5 * s2));
        if (blur > 0.0) {
            float v = 0.5 * s2, a = v + gPixel.x, b = gPixel.y, c = v + gPixel.z, det = max(a * c - b * b, 1e-6);
            float q = (c * d.x * d.x - 2.0 * b * d.x * d.y + a * d.y * d.y) / det;
            // Its pattern kept as coarse as the pixel lets it be seen, about 1 on average, so that it
            // neither shimmers nor gives the pool more light: the mottling of a pod in larger patches,
            // the slats of a lantern's shade only where they are pixels apart, a crystal's rays wider.
            float r = sqrt(r2), apart = r / max(pixelSd, 1e-3), ang = atan(d.y, d.x), shape = 1.0, rays = 0.0;
            if (uPeople == 1) {
                float scale = min(0.35, 0.22 / max(pixelSd, 1e-3));
                shape = mix(1.0, 0.4 + 1.2 * rich(vec3(p * scale, seed * 7.0)), smoothstep(0.03, 0.12, scale));
            } else if (uPeople == 2) {
                // As sharp as they can be at that distance from the light, and as bright in all.
                float n = clamp(0.12 * apart * apart, 1.0, 24.0);
                rays = 0.55 * pow(abs(cos(3.0 * (ang + seed * 6.2831))), n) * sqrt(n / 24.0) * exp(-r / (at.z * 1.3));
                shape = 0.85;
            } else {
                float slat = 0.5 + 0.5 * cos(8.0 * (ang + 0.7854 * seed));
                shape = 1.0 + 0.45 * (slat - 0.5) * smoothstep(2.5, 6.0, apart);
            }
            pool = mix(pool, peak * v / sqrt(det) * exp(-0.5 * q) * shape + rays, blur);
        }
        sum += rgb * pool;
    }
    return sum;
}
out vec4 oCol;
const float kPlaza = 96.0;
float laneDist(vec2 p) {
    if (uLaneHalf <= 0.0) return 99.0;
    vec2 uv = p / (2.0 * uLaneHalf) + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 99.0;
    return texture(uLaneMap, uv).r;
}
// Where the old core of a town ends in a direction (organicEdgeM).
float organicEdge(float a) {
    return uOrganic * (1.0 + 0.16 * sin(2.0 * a + uLobes.y) + 0.11 * sin(3.0 * a + uLobes.x) + 0.07 * sin(7.0 * a + uLobes.x * 1.7));
}
// The gate city ends in the country round it: its blocks thin out, and between and beyond the last of
// them lie the fields that feed it. uOutskirtsM: how far from its centre these go (0: none).
uniform float uOutskirtsM;
uniform uint uFieldSeed;
float cityRim(float a) { return uRadius * (0.78 + 0.14 * sin(3.0 * a + uLobes.x) + 0.08 * sin(5.0 * a + uLobes.y)); }
// Colour and cover of the fields there: fewer and fewer further out, in patches.
vec4 cityFields(vec2 p, float r, float rim, float px) {
    float within = r / uRadius, patches = texture(uNoise, vec3(p * 0.00085, 0.17)).r;
    float reach = rim + (uOutskirtsM - rim) * clamp(0.20 + 2.4 * (patches - 0.28), 0.12, 1.0);
    float left = (1.0 - smoothstep(rim - 0.25 * (uRadius - rim) - 120.0, reach, r)) * (1.0 - smoothstep(uOutskirtsM - 260.0, uOutskirtsM - 10.0, r));
    if (left <= 0.0) return vec4(0.0);
    vec3 crop;
    float cover;
    parcelsFromAfar(uFieldSeed, p, max(px, 0.02), 1.0, uOutskirtsM * 1.6, uEra, crop, cover);
    vec4 grass = builtColour(8.0, p / 6.0);
    crop *= mix(0.55 + 1.6 * dot(grass.rgb, vec3(0.33)), 1.0, smoothstep(0.5, 3.0, px));
    // Near by the grass, the plants and the trees of the country show through them.
    return vec4(crop, cover * left * mix(0.45, 1.0, smoothstep(0.4, 4.0, px)));
}
// How much of a lane covers a point, its edge frayed.
float laneCover(vec2 p, float fray) { return 1.0 - smoothstep(-0.5, 0.9, laneDist(p) + fray); }
void main() {
    float r = length(vSite), angle = atan(vSite.y, vSite.x);
    float dist = length(vRel) * 1000.0;
    cityGround = 1.0;
    gFar = smoothstep(90.0, 170.0, dist);
    footprintM = max(length(dFdx(vSite)), length(dFdy(vSite)));
    // Another people's pools are drawn one by one, blurred by the pixel, as long as a pixel is narrower
    // than a texel of the map of all of them, which takes over where it is as sharp as the pixels: no
    // seam between the two.
    if (uPeople > 0 && uLightCellCount > 0 && uLightMapHalf > 0.0) {
        vec2 fx = dFdx(vSite), fy = dFdy(vSite);
        gPixel = vec3(fx.x * fx.x + fy.x * fy.x, fx.x * fx.y + fy.x * fy.y, fx.y * fx.y + fy.y * fy.y) / 6.0;
        gFar = smoothstep(0.8, 1.4, min(length(fx), length(fy)) / uLightMapTexel);
    }
    float coarse = texture(uNoise, vec3(vSite * 0.013, 0.31)).r;
    float stain = rich(vec3(vSite * 0.047, 0.55)) * 0.6 + rich(vec3(vSite * 0.21, 0.71)) * 0.4;
    bool ruins = (uState == 1);
    float nightLit = ruins ? 0.0 : uNight;
    vec3 albedo = vec3(0.3), glow = vec3(0.0);
    vec2 bump = vec2(0.0);
    float rough = 0.8, metal = 0.0, alpha = 1.0, hollow = 0.0;

    if (uOutskirtsM > 0.0 && r > cityRim(angle) + 60.0) {
        vec4 fields = cityFields(vSite, r, cityRim(angle), length(vRel) * uPixelM);
        if (fields.a <= 0.002) discard;
        albedo = fields.rgb;
        alpha = fields.a;
        openCountry = 1.0;
        rough = 0.95;
    } else if (uCity < 0.5 || uEra == 1) {
        // Prehistoric village ground or wild gate clearing: beaten earth trail & grassy clearings.
        vec2 uv = vSite / 3.0;
        float wet = smoothstep(0.45, 0.70, stain);
        vec4 dirtTex = mix(builtColour(21.0, uv), builtColour(22.0, uv), wet);
        vec4 grassTex = builtColour(8.0, vSite / 6.0);
        vec4 stone = builtColour(uCity < 0.5 ? 3.0 : 23.0, vSite / 3.0);
        if (uCity < 0.5) {
            float ring = r / 3.0, ri = floor(ring);
            float count = max(6.0, floor(ri * 6.2832 * 3.0 / 3.3));
            float af = fract((angle / 6.2832 + 0.5) * count + 0.37 * ri);
            float edge = min(min(fract(ring), 1.0 - fract(ring)) * 3.0, min(af, 1.0 - af) * 6.2832 * max(r, 1.0) / count);
            vec2 slab = vec2(ri, floor((angle / 6.2832 + 0.5) * count + 0.37 * ri));
            vec2 slabUv = vSite / 3.0 + slab * 0.37;
            stone = builtColour(3.0, slabUv);
            albedo = (builtPhoto(3.0) ? builtPhotoAlbedo(3.0, stone.rgb, vec3(0.82, 0.79, 0.74)) : stone.rgb * 1.45)
                   * (0.80 + 0.40 * hash(slab)) * (0.78 + 0.44 * stain);
            bump = builtBump(3.0, slabUv);
            rough = builtRough(3.0, stone, 0.55);
            hollow = (1.0 - smoothstep(0.012, 0.03, edge)) * visible(0.06, r);
            alpha = 1.0 - smoothstep(0.72, 0.98, r / uRadius + (coarse - 0.5) * 0.25 + (stain - 0.5) * 0.12);
        } else {
            // Winding earth paths radiating from central gate clearing into grassy village glades
            float southPath = smoothstep(5.5, 1.8, abs(vSite.x + 2.8 * sin(vSite.y * 0.045))) * step(vSite.y, 8.0) * uGate;
            float spoke = abs(sin(angle * 3.0 + 0.6 * sin(r * 0.035)));
            float dirtMask = clamp(max(1.0 - smoothstep(18.0, 48.0, r), max(southPath, 1.0 - smoothstep(0.10, 0.34, spoke))) * (0.75 + 0.35 * stain), 0.0, 1.0);
            float laneHere = 0.0;
            if (uLaneHalf > 0.0) {
                // A settlement's own paths, where its huts stand, and trodden yards round the middle.
                laneHere = laneCover(vSite, (coarse - 0.5) * 1.6);
                dirtMask = clamp(max(laneHere, (1.0 - smoothstep(4.0, 16.0, r)) * 0.8) * (0.8 + 0.3 * stain), 0.0, 1.0);
            }
            vec3 earth = builtAlbedo(21.0, dirtTex, vec3(0.58, 0.43, 0.28)) * (0.72 + 0.48 * stain);
            vec3 meadow = uLawn * grassTex.rgb * 2.1 * (0.72 + 0.50 * stain);
            albedo = mix(meadow, earth, dirtMask);
            bump = mix(builtBump(8.0, vSite / 5.5) * 1.4, mix(builtBump(21.0, uv), builtBump(22.0, uv), wet) * 1.1, dirtMask);
            rough = 0.92;
            // Inner ancient flagstones directly under gate steps
            float apron = (1.0 - smoothstep(10.5, 19.0, r + (stain - 0.5) * 3.0)) * uGate;
            albedo = mix(albedo, builtAlbedo(23.0, stone, vec3(0.62, 0.58, 0.50)), apron);
            bump = mix(bump, builtBump(23.0, vSite / 3.0), apron);
            float rim = uRadius * (0.78 + 0.14 * sin(3.0 * angle + uLobes.x) + 0.08 * sin(5.0 * angle + uLobes.y));
            alpha = 1.0 - smoothstep(rim - 12.0, rim + 36.0, r + (coarse - 0.5) * 32.0);
            // The paths go on out of the village, until the fields take them over.
            alpha = max(alpha, laneHere * (1.0 - smoothstep(uRadius * 1.12, uRadius * 1.3, r)));
            // Warm bonfire/torch glow pools near clearing edge
            glow += lampTint(vec3(1.0, 0.48, 0.14)) * exp(-pow((r - 24.0) / 7.5, 2.0)) * max(0.0, sin(angle * 4.0)) * nightLit * 0.55;
        }
    } else if (uGate > 0.5 && r < kPlaza) {
        if (uEra == 2 || uEra == 3) {
            // Medieval sandstone cobbles / Industrial granite cobbles across outer plaza
            float cobL = (uEra == 2) ? 12.0 : 13.0;
            vec2 uv = vSite / 2.0;
            vec4 cob = builtColour(cobL, uv);
            vec3 cTint = (uEra == 2) ? vec3(0.76, 0.68, 0.54) : vec3(0.44, 0.45, 0.47);
            albedo = builtAlbedo(cobL, cob, cTint) * (0.78 + 0.42 * stain);
            bump = builtBump(cobL, uv) * 1.4;
            rough = builtRough(cobL, cob, (uEra == 2) ? 0.76 : 0.54);
            // Inner stone circle right around the gate
            float innerMask = 1.0 - smoothstep(13.0, 15.5, r);
            if (innerMask > 0.01) {
                vec4 st = builtColour(11.0, vSite / 3.0);
                albedo = mix(albedo, builtAlbedo(11.0, st, vec3(0.84, 0.78, 0.68)), innerMask);
                bump = mix(bump, builtBump(11.0, vSite / 3.0), innerMask);
                rough = mix(rough, 0.52, innerMask);
            }
            float walk = step(abs(vSite.x), 1.8) * step(vSite.y, -9.0) * step(-32.0, vSite.y);
            albedo = mix(albedo, albedo * 1.18, walk);
            float inlay = max(line(r - 11.5, 0.30), line(r - 94.5, 0.6));
            albedo = mix(albedo, vec3(0.10, 0.10, 0.11), inlay * 0.85);
            glow += vec3(0.25, 0.60, 1.0) * line(r - 11.5, 0.12)
                  * (ruins ? uOpen * 2.2 : (0.24 + 2.2 * uOpen)) * (0.8 + 0.2 * sin(uTime * 4.0 - angle * 7.0));
        } else {
            // Sci-Fi cut granite plaza: slabs in running bond, crossed by a lattice of darker granite
            // bands on the diagonals, each diamond of the lattice laid in its own tone.
            vec2 cellSize = vec2(2.4, 1.2);
            float rowI = floor(vSite.y / cellSize.y);
            vec2 q = vec2(vSite.x / cellSize.x + 0.5 * mod(rowI, 2.0), vSite.y / cellSize.y);
            vec2 slab = floor(q);
            vec2 fq = fract(q);
            float edge = min(min(fq.x, 1.0 - fq.x) * cellSize.x, min(fq.y, 1.0 - fq.y) * cellSize.y);
            vec2 diag = vec2(vSite.x + vSite.y, vSite.x - vSite.y) / 18.0;
            vec2 dd = abs(fract(diag) - 0.5) * 18.0 / 1.41421;    // metres to the nearest band of each family
            float band = 1.0 - smoothstep(0.30, 0.38, min(dd.x, dd.y));
            float diamond = hash(floor(diag + 0.5) + 0.3);
            float tone = hash(slab) * 0.6 + diamond * 0.4;
            vec2 uv = vSite / 3.0 + slab * 0.37;
            vec4 stone = builtColour(3.0, uv);

            albedo = builtAlbedo(3.0, stone, vec3(1.16, 1.18, 1.24)) * (0.80 + 0.30 * tone) * (0.84 + 0.30 * stain);
            albedo = mix(albedo, builtAlbedo(3.0, stone, vec3(0.50, 0.52, 0.56)) * (0.85 + 0.2 * stain), band * visible(0.4, r) * step(14.0, r));
            bump = builtBump(3.0, uv) + (vec2(hash(slab + 1.3), hash(slab + 2.7)) - 0.5) * 0.05;
            rough = mix(builtRough(3.0, stone, 0.36), 0.30, band);
            float joint = 1.0 - smoothstep(0.012, 0.03, edge);
            hollow = joint * visible(0.06, r);
            albedo *= 1.0 - 0.16 * (1.0 - smoothstep(0.0, 0.25, edge)) * visible(3.0, r);

            float inlay = max(max(line(r - 11.5, 0.30), line(r - 30.0, 0.22)), line(r - 60.0, 0.22));
            float ray = line(sin((angle - 1.5708) * 3.5) * r * 0.2857, 0.16) * step(11.5, r) * step(r, 30.0);
            float dark = max(inlay, ray);
            vec4 granite = builtColour(11.0, vSite / 3.0);
            vec3 border = builtPhoto(11.0) ? builtPhotoAlbedo(11.0, granite.rgb, vec3(0.20, 0.24, 0.30)) : vec3(0.18, 0.26, 0.36) * (0.7 + 0.5 * tone);
            albedo = mix(albedo, border, dark * 0.90);
            bump = mix(bump, builtBump(11.0, vSite / 3.0), dark);
            rough = mix(rough, 0.22, dark);
            float walk = step(abs(vSite.x), 1.8) * step(vSite.y, -9.0) * step(-32.0, vSite.y);
            albedo = mix(albedo, albedo * 1.16, walk);
            float trim = line(abs(vSite.x) - 1.8, 0.08) * step(vSite.y, -9.0) * step(-32.0, vSite.y);
            albedo = mix(albedo, vec3(0.32, 0.78, 0.92), trim);
            glow += vec3(0.25, 0.68, 1.0) * line(r - 11.5, 0.12)
                  * (ruins ? uOpen * 2.2 : (0.28 + 2.2 * uOpen)) * (0.8 + 0.2 * sin(uTime * 4.0 - angle * 7.0));
            if (!ruins) glow += vec3(0.16, 0.74, 0.96) * line(r - 94.5, 0.18) * (0.35 + 0.8 * uNight);
            albedo = mix(albedo, vec3(0.06, 0.07, 0.09), line(r - 94.5, 0.6));
        }
    } else {
        vec2 g = vSite / uBlock;
        vec2 lot = floor(g + 0.5);
        // Distances to the street measured as in blocks of 64 m: smaller blocks have narrower streets.
        vec2 d = abs(fract(g) - 0.5) * 64.0;
        float across = min(d.x, d.y), other = max(d.x, d.y);
        float along = d.y < d.x ? vSite.x : vSite.y;
        bool avenue = uGate > 0.5 && abs(vSite.x) < 40.0 && vSite.y < 0.0 && vSite.y > -min(420.0, uRadius * 0.55);

        // The ground of the core and that of the blocks run into each other in patches.
        bool core = uLaneHalf > 0.0 && r < organicEdge(angle) + (stain - 0.5) * 60.0 + (coarse - 0.5) * 30.0;
        bool grown = uLaneHalf > 0.0 && uOrganic > uRadius;     // it grew along its lanes to the last house
        // The streets laid out round an old core are paved by degrees: next to it their yards are still
        // grass and trodden earth, and their own paving is worn.
        float newer = uLaneHalf > 0.0 ? smoothstep(0.0, 230.0, r - organicEdge(angle) + (coarse - 0.5) * 90.0) : 1.0;
        if (uBlock < 40.0 || core) {
            // A village, or the old core of a town: grass and gardens between the houses, crossed by
            // its winding lanes, beaten earth in the older eras, cobbles or paving in the later ones,
            // with a trodden yard here and there.
            vec2 uv = vSite / 6.0;
            vec4 grass = builtColour(8.0, uv) * 0.6 + builtColour(8.0, uv.yx * 0.23 + 0.4) * 0.4;
            albedo = uLawn * grass.rgb * (uLaneHalf > 0.0 ? 1.45 : 2.15) * (0.75 + 0.5 * stain);
            bump = builtBump(8.0, uv) * 1.5;
            rough = 0.9;
            float earth;
            if (uLaneHalf > 0.0) {
                float yard = (1.0 - smoothstep(0.0, 6.0, laneDist(vSite) - 3.0 + (stain - 0.5) * 8.0)) * smoothstep(0.45, 0.6, stain) * 0.7;
                // Between the close houses of a town hardly any grass is left.
                if (uBlock >= 40.0) yard = max(yard, (1.0 - smoothstep(10.0, 26.0, laneDist(vSite) + (stain - 0.5) * 14.0)) * 0.85);
                earth = max(laneCover(vSite, (coarse - 0.5) * 1.2), yard);
            } else {
                vec2 bend = vSite + 4.0 * vec2(sin(vSite.y * 0.07 + lot.x), sin(vSite.x * 0.06 + lot.y));
                vec2 w = abs(fract(bend / uBlock) - 0.5) * uBlock;
                float lane = min(w.x, w.y);
                float yard = (1.0 - smoothstep(4.0, 9.0, length(vSite - lot * uBlock) + (stain - 0.5) * 6.0)) * step(0.55, hash(lot * 2.1 + 3.0));
                earth = max(1.0 - smoothstep(1.2, 2.6, lane + (coarse - 0.5) * 1.5), yard * 0.8);
            }
            vec4 dirt = builtColour(22.0, vSite / 3.0);
            vec3 soil = uEra == 1 ? vec3(0.46, 0.36, 0.24) : uEra == 4 ? vec3(0.62, 0.62, 0.60) : vec3(0.55, 0.45, 0.32);
            vec3 laneCol = builtAlbedo(22.0, dirt, soil) * (0.8 + 0.4 * stain);
            vec2 laneBump = builtBump(22.0, vSite / 3.0);
            if (uLaneHalf > 0.0 && uEra >= 2 && laneDist(vSite) < 0.0 && uBlock >= 40.0) {
                // The lanes of a town are paved.
                float layer = uEra == 2 ? 12.0 : uEra == 3 ? 13.0 : 5.0;
                vec4 cob = builtColour(layer, vSite / 2.0);
                laneCol = builtAlbedo(layer, cob, uEra == 2 ? vec3(0.76, 0.70, 0.60) : uEra == 3 ? vec3(0.46, 0.46, 0.48) : vec3(1.08, 1.10, 1.14)) * (0.8 + 0.35 * stain);
                laneBump = builtBump(layer, vSite / 2.0) * 1.3;
            }
            albedo = mix(albedo, laneCol, earth);
            bump = mix(bump, laneBump, earth);
            // Lamps along the lanes of the later eras, a fire here and there in the older ones.
            float edge = laneDist(vSite);
            vec2 post = fract(vSite / 14.0) - 0.5;
            float lamp = exp(-dot(post, post) * 14.0) * exp(-pow(edge / 3.5, 2.0)) * step(0.45, hash(floor(vSite / 14.0)));
            lamp += 0.07 * exp(-max(edge, 0.0) / 9.0);
            glow += lampTint(uEra >= 3 ? vec3(1.0, 0.72, 0.40) : vec3(1.0, 0.55, 0.20)) * lamp * nightLit * (uEra == 1 ? 0.8 : 1.5);
        } else if (avenue) {
            vec2 cell = floor(vSite / 4.0), f = fract(vSite / 4.0);
            float edge = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * 4.0;
            float aveL = uEra == 2 ? 12.0 : uEra == 3 ? 13.0 : 3.0;
            vec2 uv = uEra == 4 ? vSite / 3.0 + cell * 0.41 : vSite / 2.0;
            vec4 stone = builtColour(aveL, uv);
            vec3 aveTint = uEra == 2 ? vec3(0.84, 0.76, 0.64) : uEra == 3 ? vec3(0.58, 0.56, 0.55) : vec3(1.14, 1.17, 1.22);
            albedo = builtAlbedo(aveL, stone, aveTint) * (0.86 + 0.30 * hash(cell)) * (0.82 + 0.36 * stain);
            bump = builtBump(aveL, uv);
            rough = builtRough(aveL, stone, uEra == 4 ? 0.36 : 0.56);
            hollow = (1.0 - smoothstep(0.012, 0.03, edge)) * visible(0.06, vSite.x);
            if (uEra == 4 && abs(abs(vSite.x) - 18.0) < 2.4 && !ruins) {
                // Reflective architectural water canals flanking the Sci-Fi boulevard
                albedo = vec3(0.08, 0.24, 0.36);
                rough = 0.06;
                metal = 0.65;
                bump = vec2(sin(vSite.y * 0.8 + uTime * 2.1), cos(vSite.x * 1.4 - uTime * 1.6)) * 0.025;
                glow += vec3(0.12, 0.56, 0.82) * 0.22 * (0.5 + 0.5 * uNight);
            } else {
                float dark = max(line(abs(vSite.x) - 1.7, 0.25), line(abs(vSite.x) - 38.5, 0.5));
                albedo = mix(albedo, vec3(0.08, 0.09, 0.11), dark);
                if (uEra == 3) {
                    // Twin tram iron rails along central industrial boulevard
                    float rail = line(abs(abs(vSite.x) - 4.2) - 0.75, 0.07);
                    albedo = mix(albedo, vec3(0.52, 0.54, 0.56), rail);
                    metal = mix(metal, 0.85, rail);
                    rough = mix(rough, 0.28, rail);
                }
            }
            vec2 lamp = vec2(abs(vSite.x) - 14.0, (fract(vSite.y / 16.0) - 0.5) * 16.0);
            vec3 lampCol = uEra == 4 ? vec3(0.45, 0.85, 1.0) : vec3(1.0, 0.70, 0.38);
            glow += lampTint(lampCol) * exp(-dot(lamp, lamp) / 14.0) * nightLit * (uEra == 2 ? 0.65 : 1.05);
        } else if (across < 6.5) {
            if (uEra == 2) {
                // Medieval cobblestone street
                vec2 cobUv = vSite / 2.0;
                vec4 st = builtColour(12.0, cobUv);
                albedo = builtAlbedo(12.0, st, vec3(0.76, 0.70, 0.60)) * (0.76 + 0.44 * stain);
                bump = builtBump(12.0, cobUv) * 1.4;
                rough = builtRough(12.0, st, 0.78);
                float ruts = exp(-pow((across - 2.2) / 0.8, 2.0));
                albedo = mix(albedo, vec3(0.32, 0.27, 0.20), ruts * 0.42);
            } else if (uEra == 3) {
                // Industrial wet granite & iron tramway tracks
                vec2 cobUv = vSite / 2.0;
                vec4 st = builtColour(13.0, cobUv);
                albedo = builtAlbedo(13.0, st, vec3(0.44, 0.44, 0.46)) * (0.74 + 0.45 * stain);
                bump = builtBump(13.0, cobUv) * 1.2;
                rough = builtRough(13.0, st, 0.52) - 0.16 * stain;
                float rail = line(abs(across) - 0.85, 0.07);
                albedo = mix(albedo, vec3(0.58, 0.60, 0.64), rail);
                metal = mix(metal, 0.90, rail);
                rough = mix(rough, 0.22, rail);
            } else {
                // Sci-Fi clean composite boulevard with crisp lane markings
                vec2 uv = vSite / 4.0;
                vec4 tar = builtColour(4.0, uv);
                float wear = rich(vec3(vSite * 0.045, 0.9));
                albedo = (builtPhoto(4.0) ? builtPhotoAlbedo(4.0, tar.rgb, vec3(0.24)) : tar.rgb) * (ruins ? 0.68 : 1.10) * (0.78 + 0.40 * stain);
                float lanes = exp(-pow((across - 3.2) / 1.1, 2.0));
                albedo *= 1.0 + 0.20 * lanes;
                bump = builtBump(4.0, uv);
                rough = builtRough(4.0, tar, 0.74) - 0.20 * lanes;
                float crossing = step(other, 6.5);
                float marks = line(across, 0.10) * step(0.45, fract(along / 6.0)) + line(across - 5.9, 0.08);
                float zebra = step(7.6, other) * step(other, 10.8) * step(across, 5.4) * step(0.5, fract(across / 1.1));
                float paint = clamp(marks * (1.0 - crossing) * step(11.5, other) + zebra, 0.0, 1.0) * visible(0.5, across);
                if (ruins) paint *= 0.25;
                albedo = mix(albedo, vec3(0.76, 0.80, 0.84), paint * 0.88);
            }
        } else if (across < 10.0) {
            if (uEra == 2) {
                // Packed medieval verge & timber-edged footpath
                vec4 dirt = builtColour(22.0, vSite / 3.0);
                albedo = mix(builtAlbedo(22.0, dirt, vec3(0.55, 0.45, 0.32)), uLawn * 1.4, 0.35 * smoothstep(7.2, 9.8, across));
                bump = builtBump(22.0, vSite / 3.0);
                rough = 0.90;
                vec2 torch = vec2(across - 7.8, (fract(along / 28.0) - 0.5) * 28.0);
                glow += lampTint(vec3(1.0, 0.62, 0.26)) * exp(-dot(torch, torch) / 14.0) * nightLit * 0.70;
            } else {
                vec2 uv = vSite / 2.4;
                vec4 pave = builtColour(uEra == 3 ? 2.0 : 5.0, uv);
                vec3 pTint = uEra == 3 ? mix(vec3(0.46, 0.41, 0.36), vec3(0.68, 0.56, 0.50), uGate) : vec3(1.12, 1.14, 1.18);
                albedo = builtAlbedo(uEra == 3 ? 2.0 : 5.0, pave, pTint) * (0.82 + 0.36 * stain);
                bump = builtBump(uEra == 3 ? 2.0 : 5.0, uv);
                rough = uEra == 4 ? 0.62 : 0.78;
                float kerb = line(across - 6.7, 0.2) * (uGate > 0.5 ? 1.0 : visible(0.5, across));
                albedo = mix(albedo, vec3(0.84, 0.86, 0.90), kerb * (uEra == 4 ? 0.8 : 0.4));
                vec2 lamp = vec2(across - 8.0, (fract(along / 32.0) - 0.5) * 32.0);
                vec3 lCol = uEra == 4 ? vec3(0.45, 0.85, 1.0) : vec3(1.0, 0.68, 0.34);
                glow += lampTint(lCol) * exp(-dot(lamp, lamp) / 18.0) * nightLit * 0.95;
            }
        } else {
            float kind = hash(lot * 1.37 + 5.0);
            vec2 local = vSite - lot * uBlock;
            float path = max(line(local.x + local.y, 1.2), line(local.x - local.y, 1.2));
            float green = uEra == 2 ? 0.65 : uEra == 3 ? mix(0.42, 0.20, uGate) : 0.48;
            if (uOutskirtsM > 0.0) green = mix(green, 0.92, smoothstep(0.55, 0.95, r / cityRim(angle)));      // gardens in the outskirts
            bool lawn = (kind < mix(0.85, green, newer)) && path < 0.5;
            if (lawn) {
                vec2 uv = vSite / 6.0;
                vec4 grass = builtColour(8.0, uv) * 0.6 + builtColour(8.0, uv.yx * 0.23 + 0.4) * 0.4;
                albedo = uLawn * grass.rgb * 2.15 * (0.75 + 0.5 * stain);
                bump = builtBump(8.0, uv) * 1.5;
                rough = 0.9;
            } else {
                vec2 uv = vSite.yx / 3.3 + lot * 0.13;
                float layer = uEra == 2 ? 23.0 : (uEra == 3 ? 7.0 : 5.0);
                vec4 pave = builtColour(layer, uv);
                vec3 yardTint = uEra == 2 ? vec3(0.72, 0.64, 0.52)
                              : uEra == 3 ? vec3(0.48, 0.44, 0.42)
                                          : vec3(1.12, 1.14, 1.18);
                albedo = builtAlbedo(layer, pave, yardTint) * (0.82 + 0.36 * stain);
                bump = builtBump(layer, uv);
                rough = 0.78;
            }
        }

        if (uLaneHalf > 0.0 && !core && uBlock >= 40.0) {
            // The roads out of a town's old core cross its newer quarters.
            float road = laneCover(vSite, 0.0);
            float layer = uEra <= 2 ? 22.0 : uEra == 3 ? 13.0 : 4.0;
            vec4 st = builtColour(layer, vSite / 2.5);
            vec3 tint = uEra <= 2 ? vec3(0.55, 0.45, 0.32) : uEra == 3 ? vec3(0.44, 0.44, 0.46) : vec3(0.30);
            albedo = mix(albedo, builtAlbedo(layer, st, tint) * (0.8 + 0.35 * stain), road);
            bump = mix(bump, builtBump(layer, vSite / 2.5), road);
            rough = mix(rough, 0.85, road);
            vec4 dirt = builtColour(22.0, vSite / 3.0);
            vec3 soil = builtAlbedo(22.0, dirt, uEra == 4 ? vec3(0.62, 0.62, 0.60) : vec3(0.50, 0.42, 0.31)) * (0.8 + 0.4 * stain);
            float worn = across < 10.0 ? mix(0.6, 0.12, newer) : mix(0.9, 0.35, newer) * smoothstep(0.36, 0.62, stain + 0.25 * (1.0 - newer));
            worn *= 1.0 - road;
            albedo = mix(albedo, soil, worn);
            bump = mix(bump, builtBump(22.0, vSite / 3.0), worn);
            rough = mix(rough, 0.9, worn);
            metal *= 1.0 - worn;
        }
        // Where its lanes and its lots are narrower than a pixel, their pictures average to one colour
        // and the ground between the houses reads as a single wash: there the ground keeps the pattern
        // of its blocks and lanes as a mass, trodden earth along the lanes and gardens and yards
        // between them, in the measure of the far ground of site_common.h, so that the gaps part the
        // houses as they do near by.
        float farPix = smoothstep(6.0, 14.0, footprintM);
        if (farPix > 0.0) {
            float pitch = max(uBlock, 20.0);
            vec2 cell = vSite / pitch;
            vec2 edge = abs(fract(cell) - 0.5) * pitch;
            float lane = 1.0 - smoothstep(3.0, 8.0, min(edge.x, edge.y));
            lane *= visible(0.16, cell.x) * visible(0.16, cell.y);
            // The lots between the lanes, as long as a lot is still wider than a pixel; from a kilometre
            // and more the wards of the town read instead, at the scale that is still wider than one.
            float lot = step(0.42, hash(floor(cell) + 0.5)) * visible(0.30, cell.x) * visible(0.30, cell.y);
            vec3 mass = mix(vec3(0.42, 0.34, 0.24), uLawn * 1.8 * (0.8 + 0.4 * stain), lot);
            mass = mix(mass, vec3(0.56, 0.52, 0.44) * (0.85 + 0.3 * stain), lane);
            float ward = rich(vec3(vSite / 260.0, 0.77)) * 0.65
                       + rich(vec3(vSite / 90.0, 0.41)) * 0.35 * visible(0.30, vSite.x / 90.0) * visible(0.30, vSite.y / 90.0);
            mass = mix(mass, mix(uGroundAfar * vec3(0.85, 0.95, 0.75), uLawn * 1.6 * (0.8 + 0.4 * stain), smoothstep(0.35, 0.75, ward)), 0.55);
            albedo = mix(albedo, mass, farPix);
        }
        if (ruins) {
            float moss = smoothstep(0.46, 0.74, stain);
            vec4 grass = builtColour(8.0, vSite / 5.5);
            albedo = mix(albedo * 0.66, uLawn * grass.rgb * 1.65, moss * 0.72);
            glow = vec3(0.0);
        }

        float rim = uRadius * (0.78 + 0.14 * sin(3.0 * angle + uLobes.x) + 0.08 * sin(5.0 * angle + uLobes.y));
        alpha = 1.0 - smoothstep(rim - 6.0, rim + 34.0, r + (coarse - 0.5) * 30.0);
        if (uOutskirtsM > 0.0 && uCityMap > 0.5) {
            // In the outskirts only the blocks that are built, with the streets that lead to them.
            float px = length(vRel) * uPixelM, lod = max(3.6, log2(max(px, 1.0) / 3.8) + 1.0);
            float roofs = max(cityHeightAt(vSite, lod), 0.8 * cityHeightAt(vSite, lod + 1.0)) + (stain - 0.5) * 0.5;
            float lived = smoothstep(0.25, 1.3, roofs);
            alpha *= mix(1.0, lived, smoothstep(0.58, 0.80, r / rim));
            vec4 fields = cityFields(vSite, r, rim, px);
            float both = alpha + fields.a * (1.0 - alpha);
            albedo = mix(fields.rgb, albedo, alpha / max(both, 1e-4));
            openCountry = 1.0 - alpha / max(both, 1e-4);
            bump *= alpha;
            metal *= alpha;
            glow *= alpha;
            alpha = both;
            if (alpha <= 0.002) discard;
        }
        // The grass away from the lanes takes the colour of the country round it.
        if (uLaneHalf > 0.0 && uBlock < 40.0) alpha *= 1.0 - 0.6 * smoothstep(3.0, 11.0, laneDist(vSite));
        if (grown) {
            // No edge of its own: trodden ground along the lanes, thinning out as they do.
            float beside = 1.0 - smoothstep(6.0, 30.0, laneDist(vSite) + (coarse - 0.5) * 14.0);
            float middle = 1.0 - smoothstep(0.35, 0.8, r / uRadius + (coarse - 0.5) * 0.2);
            alpha = max(middle, beside * (1.0 - smoothstep(0.75, 1.05, r / uRadius + (stain - 0.5) * 0.2)));
        }
        if (uLaneHalf > 0.0 && alpha < 1.0) {
            // Beyond the houses only the roads, until the fields take them over.
            float road = laneCover(vSite, (coarse - 0.5) * 1.2) * (1.0 - smoothstep(uRadius * 1.12, uRadius * 1.3, r));
            vec4 dirt = builtColour(22.0, vSite / 3.0);
            vec3 soil = uEra == 1 ? vec3(0.46, 0.36, 0.24) : uEra == 4 ? vec3(0.62, 0.62, 0.60) : vec3(0.55, 0.45, 0.32);
            albedo = mix(albedo, builtAlbedo(22.0, dirt, soil) * (0.8 + 0.4 * stain), road * (1.0 - alpha));
            bump = mix(bump, builtBump(22.0, vSite / 3.0), road * (1.0 - alpha));
            alpha = max(alpha, road);
        }
    }

    if (uPeople > 0 && !ruins) {
        vec3 pools = gFar < 1.0 ? peopleLights(vSite) * (1.0 - gFar) : vec3(0.0);
        if (gFar > 0.0) pools += lightMapAt(vSite, -1.0) * gFar;
        glow += pools * nightLit * (1.0 - openCountry);
    }
    albedo *= 1.0 - 0.6 * hollow;
    bump *= 1.0 - smoothstep(30.0, 220.0, dist);
    vec3 n = normalize(vec3(bump.x * 1.4, 1.0, bump.y * 1.4));
    vec3 toEye = normalize(-vRel * uAxesF);
    vec3 p = vec3(vSite.x, 0.05, vSite.y);
    vec2 fromShip = vSite - uShip.xy;
    vec2 inShip = vec2(dot(fromShip, vec2(uShip.w, -uShip.z)), dot(fromShip, uShip.zw)) / vec2(10.5, 24.0);
    float shade = uShipShadow * (1.0 - smoothstep(0.5, 1.1, length(inShip)));
    float sun = cityShadow(p) * (1.0 - 0.85 * shade);
    float ao = cityOcclusion(p) * (1.0 - 0.45 * shade) * (1.0 - 0.5 * hollow);
    if (uCityMap > 0.5 && dist > 600.0) {
        // Kilometres away the streets and yards between the houses are narrower than the houses are
        // high and lie in their shade: darker the closer the roofs round them, so that the houses stand
        // apart from each other instead of melting into one pale floor. Smooth, from the coarse map of
        // the roofs, so that it does not shimmer.
        float around = max(cityHeightAt(vSite, 1.5), 0.85 * cityHeightAt(vSite, 3.0));
        ao *= 1.0 - 0.55 * smoothstep(0.2, 4.0, around) * smoothstep(600.0, 2200.0, dist) * (1.0 - openCountry);
    }
    vec3 col = siteLight(albedo, metal, rough, n, toEye, ao, sun) + glow * (0.4 + 0.6 * albedo * 3.0);
    // The ground comes in first over that of the far blocks, which goes once it is there.
    oCol = vec4(haze(col, length(vRel)), alpha * smoothstep(0.0, 0.5, 1.0 - uDissolve));
})";

const char* kBuildingVs = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;   // cx, cz, halfW, halfD
layout(location=3) in vec4 aSpan;  // bottom, top, cosYaw, sinYaw
layout(location=4) in vec4 aInfo;  // style, seed, kind, roofFlag
layout(location=5) in vec4 aTint;  // r, g, b, cylFlag
layout(location=6) in vec2 aRound; // sculpted parts: metres round the outline, its length
uniform int uLoft;                 // 1: aPos is in metres in the part's frame, not a unit primitive

out vec3 vRel;
out vec3 vLocal;
out vec3 vN;
out vec3 vLocalN;
out vec3 vUnitPos;
out vec2 vFace;
out vec2 vTop;
flat out vec4 vInfo;
flat out vec4 vSpan;
flat out vec4 vHalf; // x=halfW, y=halfD, z=cosYaw, w=sinYaw
flat out vec4 vTint;
flat out float vLen;

void main() {
    if (uLoft == 1) {
        float c = aSpan.z, s = aSpan.w;
        vec3 local = vec3(aBox.x + aPos.x * c - aPos.z * s, aPos.y, aBox.y + aPos.x * s + aPos.z * c);
        vRel = placed(local);
        vLocal = local;
        vLocalN = aNormal;
        vN = normalize(vec3(aNormal.x * c - aNormal.z * s, aNormal.y, aNormal.x * s + aNormal.z * c));
        vUnitPos = vec3(0.0);
        vFace = vec2(aRound.x - 0.5 * aRound.y, aPos.y);
        vLen = max(aRound.y, 2.0);
        vTop = aPos.xz;
        vHalf = vec4(aBox.zw, c, s);
        vInfo = aInfo;
        vSpan = aSpan;
        vTint = vec4(aTint.rgb, 1.0);
        gl_Position = uViewProj * vec4(vRel, 1.0);
        return;
    }
    float lx = aPos.x * aBox.z;
    float lz = aPos.z * aBox.w;
    float ly = mix(aSpan.x, aSpan.y, aPos.y);
    float spanH = max(0.05, aSpan.y - aSpan.x);
    float c = aSpan.z, s = aSpan.w;
    vec3 local = vec3(aBox.x + lx * c - lz * s, ly, aBox.y + lx * s + lz * c);
    vRel = placed(local);
    vLocal = local;

    vec3 nScaled = vec3(aNormal.x / max(aBox.z, 0.05), aNormal.y / spanH, aNormal.z / max(aBox.w, 0.05));
    vec3 localN = normalize(nScaled);
    vN = normalize(vec3(localN.x * c - localN.z * s, localN.y, localN.x * s + localN.z * c));
    vLocalN = localN;
    vUnitPos = aPos;

    bool alongZ = abs(localN.x) > abs(localN.z);
    vFace = vec2(alongZ ? lz : lx, ly);
    vLen = (aTint.w > 0.5) ? max(2.0, 6.2831853 * 0.5 * (aBox.z + aBox.w))
                           : 2.0 * (alongZ ? aBox.w : aBox.z);
    vTop = vec2(lx, lz);
    vHalf = vec4(aBox.zw, c, s);
    vInfo = aInfo;
    vSpan = aSpan;
    vTint = aTint;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";

const char* kBuildingFs = R"(
in vec3 vRel;
in vec3 vLocal;
in vec3 vN;
in vec3 vLocalN;
in vec3 vUnitPos;
in vec2 vFace;
in vec2 vTop;
flat in vec4 vInfo;
flat in vec4 vSpan;
flat in vec4 vHalf;
flat in vec4 vTint;
flat in float vLen;
out vec4 oCol;

uniform vec3 uLawn;

vec3 mirrored(vec3 d, float seed) {
    vec3 sky = pbrSky(d, vec3(0.0, 1.0, 0.0), uSky * (0.55 + 0.45 * smoothstep(0.0, 0.6, d.y)) + 0.006, skyBelow() * 1.5, 0.05);
    float az = atan(d.z, d.x) * 9.0 + seed * 40.0;
    float roofs = 0.05 + 0.34 * hash(vec2(floor(az), 3.0)) * hash(vec2(floor(az * 0.37), 7.0));
    float town = (1.0 - smoothstep(roofs - 0.02, roofs + 0.02, d.y)) * smoothstep(-0.02, 0.02, d.y);
    vec3 facade = skyBelow() * 1.6 + uSky * 0.12;
    return mix(sky, facade, town * 0.85);
}

void main() {
    dissolve();
    int style = int(vInfo.x + 0.5);
    float seed = vInfo.y;
    int kind = int(vInfo.z + 0.5);
    float roofFlag = vInfo.w;
    float topY = vSpan.y;
    float botY = vSpan.x;
    float cYaw = vHalf.z, sYaw = vHalf.w;

    bool ruins = (uState == 1);
    float nightLit = ruins ? 0.0 : uNight;

    vec3 N = normalize(vN);
    vec3 V = normalize(vRel * uAxesF);
    vec3 toEye = -V;
    float dist = length(vRel) * 1000.0;
    float fade = 1.0 - smoothstep(60.0, 420.0, dist);
    vec3 albedo = vec3(0.45), n = N, glow = vec3(0.0);
    float metal = 0.0, rough = 0.7, ao = 1.0, sunShare = 1.0;
    vec3 p = vLocal + N * 2.2;
    bool done = false;
    vec3 col = vec3(0.0);
    // Far off, where its bays are a pixel or less, a facade takes the mean of its walls and its glass.
    float facadeSmear = 0.0;
    vec3 facadeMean = vec3(0.0);
    float stain = rich(vec3(vFace.x * 0.9, vFace.y * 0.05, seed * 5.0)) * 0.6 + rich(vec3(vFace * 0.11, seed * 9.0)) * 0.4;

    if (alienSurface(kind, style, seed, N, toEye, nightLit, stain, fade, albedo, n, metal, rough, ao, glow)) {
        // A building of another people, in its own materials (alien_glsl.h).
    } else if (kind == 7) {
        // Water in a granite channel: ripples that run along it, the sky mirrored, the sun glinting.
        vec2 w = vLocal.xz;
        float ripple = sin(dot(w, vec2(0.21, 0.93)) * 3.1 - uTime * 2.4) * 0.5 + 0.3 * sin(dot(w, vec2(-0.8, 0.6)) * 4.7 + uTime * 1.7);
        vec3 wn = normalize(vec3(0.05 * sin(w.y * 2.3 + uTime * 1.9), 1.0, 0.05 * cos(w.x * 2.9 - uTime * 1.4) + 0.03 * ripple));
        if (N.y < 0.5) wn = N;
        float fres = 0.04 + 0.96 * pow(1.0 - max(dot(toEye, wn), 0.0), 5.0);
        vec3 refl = mirrored(reflect(V, wn), seed);
        vec3 deep = vec3(0.03, 0.12, 0.16) * (0.4 + dot(uSky, vec3(0.33)));
        col = mix(deep, refl, clamp(fres + 0.25, 0.0, 1.0));
        col += pbrLight(vec3(0.0), 0.0, 0.03, wn, toEye, uSunSite, uSunColor * cityShadow(p));
        col += vec3(0.10, 0.45, 0.65) * 0.15 * uNight * float(!ruins);
        done = true;
    } else if (kind == 8) {
        // The glowing head of a lamp: dim by day, bright at night.
        albedo = vTint.rgb * 0.8;
        glow = vTint.rgb * (ruins ? 0.0 : (0.35 + 2.6 * uNight));
        rough = 0.3;
    } else if (kind == 6) {
        // Organic foliage cluster (courtyard or sky-garden trees)
        float leafN = texture(uNoise, vLocal * 0.38).r;
        albedo = mix(uLawn * 0.72, uLawn * 1.32, leafN) * vTint.rgb;
        if (ruins) albedo *= vec3(0.75, 0.80, 0.62);
        n = normalize(N + vec3(leafN - 0.5, 0.25, 0.5 - leafN) * 0.35);
        float wrap = clamp((dot(n, uSunSite) + 0.45) / 1.45, 0.0, 1.0);
        col = albedo * (uSunColor * cityShadow(p) * wrap * 1.15)
            + pbrAmbient(albedo, 0.0, 0.85, n, toEye, cityOcclusion(p), vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow());
        done = true;
    } else if (kind == 5) {
        // Curved glass dome / skylight / skybridge glazing
        float fres = 0.10 + 0.90 * pow(1.0 - max(dot(toEye, N), 0.0), 3.8);
        vec3 refl = mirrored(reflect(V, N), seed);
        vec3 tintG = vTint.rgb * mix(vec3(0.14, 0.34, 0.48), vec3(0.26, 0.52, 0.66), fres);
        float glowRoom = nightLit * (0.45 + 0.55 * sin(vLocal.x * 0.9 + vLocal.z * 0.7 + vLocal.y * 0.5));
        col = mix(tintG * (0.35 + 0.65 * max(dot(N, uSunSite), 0.0)), refl, fres);
        col += vec3(0.65, 0.88, 1.0) * glowRoom * 0.38;
        col += pbrLight(vec3(0.0), 0.0, 0.05, N, toEye, uSunSite, uSunColor * cityShadow(p));
        done = true;
    } else if (kind == 4) {
        // Sloped roofs, cones, thatch, terracotta tiles, slate, verdigris copper domes, solar roofs
        vec2 uv = (abs(vLocalN.y) > 0.85 ? vTop : vFace) / 2.2 + seed * 5.0;
        float roofL = uEra == 1 ? 20.0 : (uEra == 4 ? 6.0 : (uEra == 2 ? 18.0 : 19.0));
        vec4 cTex = builtColour(roofL, uv);
        vec2 bTex = builtBump(roofL, uv) * fade;
        vec3 upRef = abs(N.y) > 0.92 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
        vec3 T = normalize(cross(upRef, N));
        n = normalize(N + (T * bTex.x + cross(N, T) * bTex.y) * 0.8);
        if (uEra == 1) {
            // Reeds/straw thatch rows
            float straw = sin(vLocal.y * 18.0 + texture(uNoise, vLocal * 1.4).r * 4.0) * 0.10;
            albedo = builtPhoto(roofL) ? builtPhotoAlbedo(roofL, cTex.rgb, vTint.rgb) * (0.85 + 0.35 * stain)
                                       : balancedTex(cTex.rgb, vTint.rgb) * (0.85 + 0.35 * stain + straw);
            rough = 0.92;
        } else if (uEra == 2 || uEra == 3) {
            // Roof shingles / terracotta ridge tiles / verdigris patina
            float courses = abs(fract(vLocal.y * 2.8) - 0.5);
            albedo = builtPhoto(roofL) ? builtPhotoAlbedo(roofL, cTex.rgb, vTint.rgb) * (0.82 + 0.32 * stain)
                                       : balancedTex(cTex.rgb, vTint.rgb) * (0.82 + 0.22 * courses) * (0.82 + 0.32 * stain);
            metal = (uEra == 3 && vTint.g > vTint.r * 1.2) ? 0.45 : 0.05;
            rough = (uEra == 3 && vTint.g > vTint.r * 1.2) ? 0.52 : 0.72;
        } else {
            // Sleek architectural roof panels / solar cells
            float seam = step(0.06, fract(vLocal.x * 0.6)) * step(0.06, fract(vLocal.z * 0.6));
            seam = mix(0.88, seam, visible(1.67, vLocal.x) * visible(1.67, vLocal.z));     // their mean, where they would shimmer
            albedo = builtAlbedo(roofL, cTex, vTint.rgb) * (0.75 + 0.25 * seam);
            metal = 0.55; rough = 0.32;
        }
    } else if (kind == 3) {
        // Beacons, spires, warning lights, prehistoric campfires & industrial furnace stacks
        if (uEra == 1) {
            float flicker = 0.80 + 0.20 * sin(uTime * 9.0 + vLocal.x + seed * 30.0);
            albedo = vTint.rgb;
            glow = vTint.rgb * mix(1.4, 2.8, uNight) * flicker;
        } else if (uEra == 4) {
            albedo = vec3(0.75, 0.82, 0.90); metal = 0.9; rough = 0.25;
            float tip = step(topY - 2.2, vLocal.y);
            glow = vTint.rgb * tip * (ruins ? 0.0 : (0.7 + 1.8 * (0.5 + 0.5 * sin(uTime * 3.0 + seed * 12.0))));
        } else {
            albedo = vec3(0.18, 0.16, 0.16); metal = 0.85; rough = 0.45;
            if (!ruins && uEra == 3) {
                float rim = step(topY - 1.5, vLocal.y);
                glow = vec3(1.0, 0.38, 0.08) * rim * (0.5 + 0.7 * uNight);
            }
        }
    } else if (kind == 2) {
        // Metallic machinery, iron beams, dark steel, copper/titanium trim
        float metalL = uEra == 3 ? (fract(seed * 7.3) < 0.5 ? 24.0 : 25.0) : 6.0;
        vec2 uv = vFace / 2.4 + seed * 3.0;
        vec4 c = builtColour(metalL, uv);
        float slat = builtPhoto(metalL) ? 1.0 : mix(0.5, fract(vFace.y / 0.14), visible(0.14, vFace.y));
        albedo = builtAlbedo(metalL, c, vTint.rgb) * (0.85 + 0.25 * slat);
        metal = 0.82; rough = 0.36;
    } else if (kind == 1) {
        // Plinths, cornices, arches, stone piers, parapets, monoliths
        vec2 uv = (abs(vLocalN.y) > 0.7 ? vTop : vFace) / 3.8 + seed * 3.0;
        float plinthL = uEra == 4 ? 1.0 : (uEra == 1 ? 3.0 : 23.0);
        vec4 c = builtColour(plinthL, uv);
        vec2 b = builtBump(plinthL, uv) * fade;
        vec3 upRef = abs(N.y) > 0.92 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
        vec3 T = normalize(cross(upRef, N));
        n = normalize(N + T * b.x + cross(N, T) * b.y);
        albedo = builtAlbedo(plinthL, c, vTint.rgb) * (0.82 + 0.34 * stain);
        if (uEra == 4) albedo = min(albedo * 1.32, vec3(0.92));   // the white ceramic of the towers
        rough = builtRough(plinthL, c, (uEra == 4) ? 0.40 : 0.78);
        ao = builtPhoto(plinthL) ? 1.0 : 0.78 + 0.22 * c.a;
    } else if (N.y > 0.72) {
        // Flat top face: Sci-Fi clean terrace/helipad vs stone cap
        vec2 inset = vHalf.xy - abs(vTop);
        float border = min(inset.x, inset.y);
        vec4 gravel = builtColour(7.0, vTop / 3.0 + seed * 7.0);
        vec3 roofTint = (uEra == 4) ? vTint.rgb * 0.92 : vec3(0.56, 0.54, 0.50);
        albedo = builtAlbedo(7.0, gravel, roofTint) * (0.80 + 0.35 * stain);
        vec2 b = builtBump(7.0, vTop / 3.0 + seed * 7.0) * fade;
        n = normalize(vec3(b.x, 1.0, b.y));
        rough = 0.82;
        ao = 0.58 + 0.42 * smoothstep(0.0, 2.5, border);
        if (uEra == 4 && !ruins) {
            float pad = step(0.84, fract(seed * 3.7)) * step(11.0, min(vHalf.x, vHalf.y)) * roofFlag;
            float ring = length(vTop);
            albedo = mix(albedo, vec3(0.16, 0.19, 0.24), pad * step(ring, 9.0));
            float paint = pad * max(line(ring - 8.2, 0.25), max(line(abs(vTop.x) - 2.2, 0.3) * step(abs(vTop.y), 3.2), line(vTop.y, 0.3) * step(abs(vTop.x), 2.2)));
            albedo = mix(albedo, vec3(0.32, 0.86, 0.96), paint);
        }
        p = vLocal + vec3(0.0, 0.4, 0.0);
    } else if (N.y < -0.72) {
        albedo = vTint.rgb * 0.55;
        rough = 0.8;
    } else {
        // Main walls & era-specific facades with recessed window parallax where appropriate
        vec3 Tlocal = abs(vLocalN.x) > abs(vLocalN.z) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        vec3 T = (vTint.w > 0.5)
            ? normalize(cross(vec3(0.0, 1.0, 0.0), N))
            : normalize(vec3(Tlocal.x * cYaw - Tlocal.z * sYaw, 0.0, Tlocal.x * sYaw + Tlocal.z * cYaw));

        if (uEra == 1) {
            // Prehistoric mud daub / timber & wattle walls — NO glass windows
            float daubL = fract(seed * 5.7) < 0.35 ? 17.0 : 15.0;
            vec2 uv = vFace / (daubL > 16.0 ? 2.0 : 3.0) + seed * 5.0;
            vec4 c = builtColour(daubL, uv);
            vec2 b = builtBump(daubL, uv) * fade;
            n = normalize(N + T * b.x + vec3(0.0, b.y, 0.0));
            float weave = sin(vFace.y * 9.0 + rich(vec3(vFace.x * 2.0, vFace.y, seed)) * 3.0) * 0.08;
            albedo = builtPhoto(daubL) ? builtAlbedo(daubL, c, vTint.rgb) * (0.82 + 0.32 * stain)
                                       : balancedTex(c.rgb, vTint.rgb) * (0.82 + 0.32 * stain + weave);
            rough = 0.92;
        } else {
            // Bay geometry calibrated by Era & Style
            float bayW = 3.6, floorH = 3.6, depth = 0.36, layer = 1.0, tile = 4.8;
            if (uEra == 2) {
                bayW = (style <= 1) ? 2.4 : 3.4;
                floorH = (style <= 1) ? 3.2 : 4.2;
                depth = 0.28;
                layer = (style <= 1) ? 14.0 : 23.0;
                tile = 3.0;
            } else if (uEra == 3) {
                bayW = (style <= 1) ? 2.8 : 4.0;
                floorH = 3.5;
                depth = 0.34;
                layer = (style <= 1) ? (fract(seed * 3.1) < 0.5 ? 2.0 : 10.0) : 23.0;
                tile = (style <= 1) ? 2.56 : 3.0;
            } else {
                bayW = (style == 1) ? 1.8 : ((style == 3) ? 1.6 : (style == 0 ? 3.0 : (style == 4 ? 6.0 : 3.4)));
                floorH = (style == 1) ? 3.5 : (style == 4 ? 4.2 : 3.6);
                depth = (style == 1) ? 0.14 : (style == 0 ? 0.10 : (style == 4 ? 0.22 : 0.34));
                layer = (style == 1 || style == 3) ? 6.0 : (fract(seed * 4.3) < 0.5 ? 1.0 : 9.0);
                tile = 4.8;
            }

            float bays = max(1.0, floor(vLen / bayW + 0.5));
            float bw = vLen / bays;
            vec2 curFace = vFace;
            if (vTint.w > 0.5 && length(vUnitPos.xz) > 0.15) {
                float uCirc = atan(vUnitPos.x, vUnitPos.z) / 6.2831853 + 0.5;
                curFace.x = (uCirc - 0.5) * vLen;
            }
            vec2 q = vec2(curFace.x + vLen * 0.5, curFace.y);
            vec2 cell = vec2(floor(q.x / bw), floor(q.y / floorH));
            vec2 f = vec2(q.x - cell.x * bw, q.y - cell.y * floorH);
            bool street = cell.y < 0.5;

            vec2 lo, hi;
            if (uEra == 2) {
                lo = (style <= 1) ? vec2(bw * 0.5 - 0.52, 1.05) : vec2(bw * 0.5 - 0.34, 0.90);
                hi = (style <= 1) ? vec2(bw * 0.5 + 0.52, 2.35) : vec2(bw * 0.5 + 0.34, 3.10);
            } else if (uEra == 3) {
                lo = vec2(0.45, 0.85);
                hi = vec2(bw - 0.45, 2.85);
            } else if (style == 1) {
                lo = vec2(0.05, 0.05);
                hi = vec2(bw - 0.05, floorH - 0.05);
            } else if (style == 3) {
                // Tall narrow panes between slim stone mullions.
                lo = vec2(0.10, 0.45);
                hi = vec2(bw - 0.10, floorH - 0.15);
            } else if (style == 0) {
                // Curtain wall: glass from bay to bay, a white spandrel band at each floor.
                lo = vec2(0.04, 0.78);
                hi = vec2(bw - 0.04, floorH - 0.22);
            } else if (style == 4) {
                // Podium: long ribbon windows between deep bands.
                lo = vec2(0.03, 0.95);
                hi = vec2(bw - 0.03, floorH - 0.55);
            } else {
                lo = vec2(0.42, 0.85);
                hi = vec2(bw - 0.42, 2.95);
            }
            if (street && style != 1 && style != 0 && style != 4 && uEra >= 3) {
                lo = vec2(0.35, 0.30);
                hi = vec2(bw - 0.35, 2.90);
            }

            bool solid = q.y < 0.0 || (cell.y + 1.0) * floorH > topY - 0.5 || cell.y * floorH < botY - 0.01;
            // A pixel that spans most of a bay would be a window here and the wall between there, and
            // they would swap from frame to frame as the camera moves.
            facadeSmear = smoothstep(0.3, 0.8, max(fwidth(q.x) / bw, fwidth(q.y) / floorH));
            // Each room draws its lights from its own cell and the side of the building it is on. On a
            // lofted wall the tangent turns from pixel to pixel, so it is left out there: fed to the hash
            // it scattered the lights of one window into salt and pepper.
            vec2 wallKey = vTint.w > 0.5 ? vec2(0.0) : vec2(T.x, T.z);
            float h1 = hash(cell + seed * 13.7 + wallKey.x * 3.0);
            float h2 = hash(cell * 1.7 + seed * 5.1 + wallKey.y * 2.0);
            float vt = dot(V, T), vb = V.y, vn = max(-dot(V, N), 1e-3);
            bool opening = !solid && f.x > lo.x && f.x < hi.x && f.y > lo.y && f.y < hi.y;

            vec2 at = f;
            float deep = 0.0;
            bool glass = false, side = false;
            vec3 wallN = N;
            if (opening) {
                float tGlass = depth / vn;
                vec2 g = f + vec2(vt, vb) * tGlass;
                if (g.x > lo.x && g.x < hi.x && g.y > lo.y && g.y < hi.y) {
                    glass = true; at = g; deep = depth;
                } else {
                    float tx = vt > 0.0 ? (hi.x - f.x) / vt : (vt < 0.0 ? (lo.x - f.x) / vt : 1e9);
                    float ty = vb > 0.0 ? (hi.y - f.y) / vb : (vb < 0.0 ? (lo.y - f.y) / vb : 1e9);
                    float t = min(tx, ty);
                    at = f + vec2(vt, vb) * t;
                    deep = vn * t;
                    wallN = tx < ty ? -sign(vt) * T : vec3(0.0, -sign(vb), 0.0);
                    side = true;
                }
            }

            float sn = dot(uSunSite, N);
            if (deep > 0.0 && sn > 0.0) {
                vec2 e = at + vec2(dot(uSunSite, T), uSunSite.y) * (deep / sn);
                float m = min(min(e.x - lo.x, hi.x - e.x), min(e.y - lo.y, hi.y - e.y));
                sunShare = smoothstep(-0.04, 0.04, m);
            }

            if (glass && !ruins) {
                vec2 size = hi - lo, w = at - lo;
                float farSmooth = smoothstep(55.0, 220.0, dist);
                float panes = (uEra == 4 && style == 1) ? 1.0 : max(1.0, floor(size.x / 1.2));
                float px = fract(w.x / size.x * panes) * size.x / panes;
                float frame = min(min(px, size.x / panes - px), min(w.y, size.y - w.y));
                bool framed = frame < 0.045 * (1.0 - 0.7 * farSmooth);
                bool spandrel = (uEra == 4 && style == 1 && f.y < 0.92);
                if (framed || spandrel) {
                    albedo = spandrel ? vTint.rgb * 0.92 : (uEra == 4 ? vec3(0.72, 0.76, 0.80) : vec3(0.42, 0.48, 0.54));
                    metal = spandrel ? 0.15 : 0.78;
                    rough = spandrel ? 0.28 : 0.34;
                    n = N;
                } else {
                    float roomD = 4.5;
                    vec3 o = vec3(at.x, at.y, 0.0), d = vec3(vt, vb, vn);
                    float tx = d.x > 0.0 ? (bw - o.x) / d.x : (d.x < 0.0 ? -o.x / d.x : 1e9);
                    float ty = d.y > 0.0 ? (floorH - 0.25 - o.y) / d.y : (d.y < 0.0 ? (0.05 - o.y) / d.y : 1e9);
                    float tz = roomD / d.z;
                    float t = min(tx, min(ty, tz));
                    vec3 hit = o + d * t;
                    vec3 inside = (ty <= tx && ty <= tz && d.y > 0.0) ? vec3(0.86) : vec3(0.62, 0.64, 0.68);
                    float chance = hash(cell + seed * 13.7 + floor(uTime / 14.0 + h1 * 11.0) * 0.61);
                    float on = step(1.0 - 0.10 - (uEra == 2 ? 0.35 : 0.48) * nightLit, chance);
                    // Every room its own light: warm or cool, bright or dim, blinds half drawn in some.
                    float h3 = hash(cell * 2.3 + seed * 3.1 + wallKey.x * 1.7);
                    vec3 lamp = uEra == 4
                        ? (h2 > 0.72 ? vec3(0.45, 0.85, 1.0) : (h2 > 0.30 ? vec3(1.0, 0.90, 0.74) : vec3(1.0, 0.74, 0.46)))
                        : (h2 > 0.65 ? vec3(1.0, 0.72, 0.36) : vec3(1.0, 0.58, 0.24));
                    lamp *= 0.45 + 1.25 * h3 * h3;
                    if (h3 > 0.62 && at.y > mix(hi.y, lo.y, fract(h3 * 7.0) * 0.7)) lamp *= 0.25;
                    float daylight = (0.20 + 0.55 * exp(-hit.z * 0.55)) * (1.0 - uNight) * (0.5 + 0.5 * dot(uSky, vec3(0.33)));
                    vec3 seen = inside * (daylight + lamp * on * 0.85);
                    vec2 pane = cell * 7.0 + floor(w.x / size.x * panes);
                    float jAmt = 0.025 * (1.0 - farSmooth);
                    vec3 gn = normalize(N + T * (hash(pane + seed) - 0.5) * jAmt + vec3(0.0, 1.0, 0.0) * (hash(pane + seed + 4.7) - 0.5) * jAmt);
                    float fres = 0.14 + 0.86 * pow(1.0 - max(dot(toEye, gn), 0.0), 3.6);
                    // Coated glass of the scifi towers mirrors more of the sky.
                    if (uEra == 4) fres = mix(0.38, 1.0, fres);
                    vec3 gTint = (uEra == 4) ? vec3(0.36, 0.68, 0.90) : vec3(0.65, 0.62, 0.58);
                    vec3 reflGlass = mirrored(reflect(V, gn), seed);
                    if (uEra == 4) reflGlass *= vec3(0.62, 0.84, 1.08);
                    vec3 nearGlass = mix(seen * gTint, reflGlass, fres);
                    vec3 distGlass = mix(vec3(0.10, 0.21, 0.30) * (0.6 + 0.4 * max(dot(N, uSunSite), 0.0)) + lamp * on * 0.28, reflGlass, clamp(fres + 0.25, 0.0, 1.0) * (1.0 - 0.7 * smoothstep(650.0, 950.0, dist)));
                    col = mix(nearGlass, distGlass, farSmooth * 0.72);
                    col += pbrLight(vec3(0.0), 0.0, 0.04, gn, toEye, uSunSite, uSunColor * cityShadow(p) * sunShare);
                    done = true;
                }
            } else {
                vec2 uv = (side ? (abs(wallN.y) > 0.5 ? vec2(q.x, deep) : vec2(deep, q.y)) : q) / tile + seed * 7.0;
                vec4 c = builtColour(layer, uv);
                vec2 b = builtBump(layer, uv) * fade;
                vec3 tangent = abs(wallN.y) > 0.5 ? T : (side ? N : T);
                n = normalize(wallN + tangent * b.x + (abs(wallN.y) > 0.5 ? N : vec3(0.0, 1.0, 0.0)) * b.y);
                albedo = builtAlbedo(layer, c, vTint.rgb) * (0.78 + 0.36 * stain);
                // Kilometres away its bright walls take the pale sky over the whole face; there they take
                // a deeper blue of their own, as the medieval town keeps its red at the same distance.
                if (uEra == 4 && style != 3) albedo = min(albedo * mix(vec3(1.28), vec3(0.58, 0.64, 0.78), smoothstep(650.0, 950.0, dist)), vec3(0.92));
                if (glass && ruins) albedo = vec3(0.08, 0.09, 0.09);

                // Medieval half-timber dark oak beams
                if (uEra == 2 && style <= 1 && !side) {
                    float post = step(min(f.x, bw - f.x), 0.13);
                    float beam = step(min(f.y, floorH - f.y), 0.14);
                    float diag = (style == 0) ? line(abs(f.x - bw * 0.5) / max(bw, 0.1) - f.y / floorH * 0.5, 0.045) : 0.0;
                    float wood = clamp(max(max(post, beam), diag), 0.0, 1.0);
                    vec4 oak = builtColour(16.0, (post > 0.5 ? f.yx : f) / 2.0 + seed * 3.0);
                    vec3 beamCol = builtPhoto(16.0) ? builtPhotoAlbedo(16.0, oak.rgb, vec3(0.30, 0.20, 0.13)) : vec3(0.24, 0.16, 0.10);
                    albedo = mix(albedo, beamCol, wood * 0.92);
                    rough = mix(0.75, 0.88, wood);
                }

                // Industrial brick stone belt courses & Sci-Fi clean panel joints
                if (uEra == 3 && !solid && !side && f.y > hi.y && f.y < hi.y + 0.22) {
                    albedo = mix(albedo, vec3(0.76, 0.72, 0.64), 0.85);
                }
                if (uEra == 4 && style != 1 && !side) {
                    albedo *= 1.0 - 0.10 * (step(abs(f.x - bw), 0.06) + step(f.x, 0.06));
                }

                // Shop signs & night storefront warmth (Industrial / SciFi street level)
                if (!ruins && street && uEra >= 3 && style != 1 && f.y > 3.0 && f.y < 3.48) {
                    vec3 signCol = (uEra == 4)
                        ? mix(vec3(0.22, 0.84, 1.0), vec3(0.95, 0.72, 0.32), step(0.65, hash(cell + seed)))
                        : vec3(0.88, 0.58, 0.24);
                    float letters = step(0.35, rich(vec3(q.x * 2.2, 0.5, seed + cell.x))) * step(abs(f.y - 3.24), 0.12) * step(abs(f.x - bw * 0.5), bw * 0.32);
                    albedo = mix(vec3(0.18, 0.20, 0.24), signCol, letters);
                    glow = signCol * (0.2 + 1.15 * nightLit) * (0.35 + 0.65 * letters);
                }
                metal = (uEra == 4 && (style == 1 || style == 3)) ? 0.58 : 0.04;
                rough = builtRough(layer, c, (uEra == 4) ? 0.42 : 0.78);
                ao = (builtPhoto(layer) ? 1.0 : 0.74 + 0.26 * c.a) * (1.0 - 0.50 * clamp(deep / max(depth, 0.01), 0.0, 1.0) * (side ? 1.0 : 0.0));
            }
            if (q.y < 0.9 && q.y > 0.0) albedo *= 0.78 + 0.22 * smoothstep(0.0, 0.9, q.y);
            if (facadeSmear > 0.0) {
                // The mean: the plain wall, lit as a whole, and the glass of its share of the bay as seen from afar.
                vec4 c = builtColour(layer, q / tile + seed * 7.0);
                // Of another people, the mean of its shells and their tints, not of a built material: its
                // far domes would take the cool mean of the built walls and lose their own colours.
                vec3 wallAlbedo = uPeople > 0 ? albedo : builtAlbedo(layer, c, vTint.rgb) * (0.78 + 0.36 * stain);
                if (uEra == 4 && style != 3) wallAlbedo = min(wallAlbedo * mix(vec3(1.28), vec3(0.58, 0.64, 0.78), smoothstep(650.0, 950.0, dist)), vec3(0.92));
                float wallMetal = (uEra == 4 && (style == 1 || style == 3)) ? 0.58 : 0.04;
                float occluded = cityOcclusion(vLocal + N * 6.0);
                // Kilometres away the lower floors between the towers lie in their shade, which keeps the
                // far quarters apart instead of one pale wall.
                occluded *= mix(0.78 + 0.22 * smoothstep(0.0, 25.0, vLocal.y), occluded * (0.55 + 0.45 * smoothstep(0.0, 45.0, vLocal.y)), smoothstep(650.0, 950.0, dist));
                vec3 wall = siteLight(wallAlbedo, wallMetal, builtRough(layer, c, (uEra == 4) ? 0.42 : 0.78), N, toEye, 0.85 * occluded, cityShadow(p));
                float share = solid ? 0.0 : clamp((hi.x - lo.x) * (hi.y - lo.y) / (bw * floorH), 0.0, 1.0);
                if (!ruins && share > 0.0 && uPeople == 0) {
                    float fres = 0.14 + 0.86 * pow(1.0 - max(dot(toEye, N), 0.0), 3.6);
                    if (uEra == 4) fres = mix(0.38, 1.0, fres);
                    vec3 refl = mirrored(reflect(V, N), seed);
                    if (uEra == 4) refl *= vec3(0.62, 0.84, 1.08);
                    vec3 lamps = (uEra == 4 ? vec3(0.92, 0.88, 0.80) : vec3(1.0, 0.66, 0.32)) * 0.75 * (0.10 + (uEra == 2 ? 0.35 : 0.48) * nightLit);
                    // Kilometres away the coated panes would mirror the pale sky over whole faces and
                    // wash the far quarters out: there they mirror less, and the sunlit faces stand out.
                    float farPanes = smoothstep(650.0, 950.0, dist);
                    vec3 pane = mix(vec3(0.10, 0.21, 0.30) * (0.6 + 0.4 * max(dot(N, uSunSite), 0.0)) + lamps * 0.28, refl, clamp(fres + 0.25, 0.0, 1.0) * (1.0 - 0.7 * farPanes));
                    wall = mix(wall, pane, share);
                } else if (ruins && share > 0.0) {
                    wall = mix(wall, siteLight(vec3(0.08, 0.09, 0.09), 0.04, 0.8, N, toEye, occluded, cityShadow(p)), share);
                }
                facadeMean = wall;
            }
        }
        ao *= cityOcclusion(vLocal + N * 6.0) * (0.78 + 0.22 * smoothstep(0.0, 25.0, vLocal.y));
    }

    if (!done) {
        if (ruins) {
            float moss = smoothstep(0.45, 0.76, stain) * (1.0 - smoothstep(1.0, 16.0, vLocal.y));
            float l = dot(albedo, vec3(0.30, 0.59, 0.11));
            albedo = mix(mix(vec3(l), albedo, 0.45) * 0.68, uLawn * 0.78, moss * 0.65);
            glow = vec3(0.0);
        }
        col = siteLight(albedo, metal, rough, n, toEye, ao, cityShadow(p) * sunShare) + glow;
    }
    if (facadeSmear > 0.0) col = mix(col, facadeMean + glow * 0.5, facadeSmear);
    oCol = vec4(haze(airAfar(col, length(vRel)), length(vRel)), 1.0);
})";

void bindInstanceAttribsAtOffset(GLuint instanceVbo, GLsizei baseInstance) {
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo);
    const size_t baseBytes = size_t(baseInstance) * kFloatsPerInstance * sizeof(float);
    for (GLuint i = 0; i < 4; ++i) {
        glEnableVertexAttribArray(2 + i);
        glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, kFloatsPerInstance * sizeof(float),
                              reinterpret_cast<const void*>(baseBytes + size_t(i) * 4 * sizeof(float)));
        glVertexAttribDivisor(2 + i, 1);
    }
}

}  // namespace

SiteRenderer::SiteRenderer(const std::string& assetsDirectory, const std::shared_ptr<ModelGpu>& models, bool withGate, bool withCrowd) {
    if (withCrowd) crowd_ = std::make_unique<CrowdRenderer>(assetsDirectory);
    if (withGate) gate_ = std::make_unique<GateRenderer>();
    if (models) models_ = std::make_unique<ModelRenderer>(models);
    const std::string groundFs = std::string(kPbrGlsl) + kBuiltMaterialGlsl + kSiteMaterialGlsl + kGroundLayoutGlsl + kGroundFs;
    std::string buildingFs = std::string(kPbrGlsl) + kBuiltMaterialGlsl + kSiteMaterialGlsl + kBuildingFs;
    buildingFs.insert(buildingFs.rfind("void main()"), kAlienSurfaceGlsl);
    groundProgram_ = siteProgram("site ground", kGroundVs, groundFs.c_str());
    buildingProgram_ = siteProgram("buildings", kBuildingVs, buildingFs.c_str());
    noise_ = makeNoiseTexture3D();
    meshes_.init();

    {
        std::vector<float> disc;
        const int rings = 72, around = 144;
        auto radius = [&](int i) { return float(std::pow(double(i) / rings, 1.7)); };
        for (int i = 0; i < rings; ++i)
            for (int j = 0; j < around; ++j) {
                const float a0 = float(2 * kPi * j / around), a1 = float(2 * kPi * (j + 1) / around);
                disc.insert(disc.end(), {radius(i), a0, radius(i + 1), a0, radius(i + 1), a1,
                                         radius(i), a0, radius(i + 1), a1, radius(i), a1});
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

    glGenVertexArrays(kArchShapeCount, shapeVaos_.data());
    glGenBuffers(1, &buildingVbo_);
    for (int s = 0; s < kArchShapeCount; ++s) {
        glBindVertexArray(shapeVaos_[size_t(s)]);
        meshes_.attachVertexBuffer(static_cast<ArchShape>(s));
        bindInstanceAttribsAtOffset(buildingVbo_, 0);
    }
    glGenVertexArrays(1, &loftVao_);
    glGenBuffers(1, &loftVbo_);
    glGenBuffers(1, &loftIbo_);
    glGenBuffers(1, &loftInstances_);
    glGenBuffers(1, &loftCommands_);
    glBindVertexArray(loftVao_);
    glBindBuffer(GL_ARRAY_BUFFER, loftVbo_);
    const GLsizei stride = sizeof(LoftVertex);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(6);
    glVertexAttribPointer(6, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(6 * sizeof(float)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, loftIbo_);
    bindInstanceAttribsAtOffset(loftInstances_, 0);
    glBindVertexArray(0);
}

SiteRenderer::~SiteRenderer() {
    for (GLuint b : {groundVbo_, buildingVbo_, loftVbo_, loftIbo_, loftInstances_, loftCommands_}) glDeleteBuffers(1, &b);
    glDeleteVertexArrays(1, &groundVao_);
    glDeleteVertexArrays(1, &loftVao_);
    glDeleteVertexArrays(kArchShapeCount, shapeVaos_.data());
    meshes_.destroy();
    for (GLuint p : {groundProgram_, buildingProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
    if (cityHeight_) glDeleteTextures(1, &cityHeight_);
    if (laneMap_) glDeleteTextures(1, &laneMap_);
    if (lightMap_) glDeleteTextures(1, &lightMap_);
    for (GLuint t : {lightCells_, lightData_})
        if (t) glDeleteTextures(1, &t);
}

std::shared_ptr<SiteMesh> SiteRenderer::prepare(const Site& site, const model::SiteDressing& dressing) {
    auto mesh = std::make_shared<SiteMesh>();
    SiteMesh& m = *mesh;
    m.site = site;
    m.dressing = dressing;
    WX_TRACE("site-mesh");

    std::vector<float>& heights = m.heights;
    heights.assign(size_t(kCityMapSize) * kCityMapSize, 0.0f);
    auto shade = [&](float x, float z, float hw, float hd, float top) {
        const double scale = kCityMapSize / (2.0 * kCityMapHalfM);
        const int x0 = std::max(0, int(std::ceil((x - hw + kCityMapHalfM) * scale - 0.5)));
        const int x1 = std::min(kCityMapSize - 1, int(std::floor((x + hw + kCityMapHalfM) * scale - 0.5)));
        const int z0 = std::max(0, int(std::ceil((z - hd + kCityMapHalfM) * scale - 0.5)));
        const int z1 = std::min(kCityMapSize - 1, int(std::floor((z + hd + kCityMapHalfM) * scale - 0.5)));
        for (int j = z0; j <= z1; ++j)
            for (int i = x0; i <= x1; ++i)
                heights[size_t(j) * kCityMapSize + size_t(i)] =
                    std::max(heights[size_t(j) * kCityMapSize + size_t(i)], top);
    };

    const std::vector<ArchPart> parts = cityParts(site, &dressing);
    m.lights = alienLights(site);
    m.lightMap = alienLightMap(site.people, m.lights);
    m.lightGrid = alienLightGrid(site.people, m.lights);
    // The meshes of the sculpted parts, each at both levels of detail, are made on all cores, then
    // joined in the order of the parts.
    struct LoftMesh {
        std::vector<LoftVertex> verts[2];
        std::vector<uint32_t> indices[2];
    };
    std::vector<size_t> loftParts;
    for (size_t i = 0; i < parts.size(); ++i)
        if (parts[i].loft.kind != LoftKind::None) loftParts.push_back(i);
    std::vector<LoftMesh> loftMeshes(loftParts.size());
    {
        std::atomic<size_t> next{0};
        auto work = [&] {
            for (size_t k = next++; k < loftParts.size(); k = next++) {
                const ArchPart& p = parts[loftParts[k]];
                // In the outskirts of a large city only the coarse mesh: there are thousands of them.
                const int finest = std::hypot(p.x, p.z) > kFineLoftsWithinM ? 1 : 0;
                for (int lod = finest; lod < 2; ++lod) buildLoftMesh(p.loft, p.halfW, p.halfD, p.bottom, p.top, lod, loftMeshes[k].verts[lod], loftMeshes[k].indices[lod]);
            }
        };
        std::vector<std::thread> workers;
        const size_t threads = std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), loftParts.size());
        for (size_t t = 1; t < threads; ++t) workers.emplace_back(work);
        work();
        for (std::thread& w : workers) w.join();
    }
    size_t loftMesh = 0;
    for (const ArchPart& p : parts) {
        const float c = std::cos(p.yaw), s = std::sin(p.yaw);
        const bool loft = p.loft.kind != LoftKind::None;
        if (loft) {
            SiteLoftDraw d{};
            d.x = p.x;
            d.z = p.z;
            d.radius = std::max(p.halfW, p.halfD) + p.loft.out;
            d.bottom = p.bottom;
            d.top = p.top;
            LoftMesh& lm = loftMeshes[loftMesh++];
            for (int lod = 0; lod < 2; ++lod) {
                if (lm.indices[lod].empty() && lod == 0) continue;   // the coarse one stands in for it, below
                d.firstIndex[lod] = GLuint(m.loftIndices.size());
                d.baseVertex[lod] = GLint(m.loftVerts.size());
                m.loftIndices.insert(m.loftIndices.end(), lm.indices[lod].begin(), lm.indices[lod].end());
                m.loftVerts.insert(m.loftVerts.end(), lm.verts[lod].begin(), lm.verts[lod].end());
                d.count[lod] = GLuint(lm.indices[lod].size());
            }
            if (lm.indices[0].empty()) {
                d.firstIndex[0] = d.firstIndex[1];
                d.baseVertex[0] = d.baseVertex[1];
                d.count[0] = d.count[1];
            }
            lm = {};
            m.lofts.push_back(d);
        }
        std::vector<float>& into = loft ? m.loftInstances : m.buckets[size_t(p.shape)];
        into.insert(into.end(), {
            p.x, p.z, p.halfW, p.halfD,
            p.bottom, p.top, c, s,
            p.style, p.seed, float(p.kind), p.roof ? 1.0f : 0.0f,
            p.r, p.g, p.b, p.round ? 1.0f : 0.0f,
        });
        ++m.boxCount;
        if (p.shades) {
            // The footprint of a turned part, as the box round it.
            const float ex = std::fabs(c) * p.halfW + std::fabs(s) * p.halfD, ez = std::fabs(s) * p.halfW + std::fabs(c) * p.halfD;
            shade(p.x, p.z, ex, ez, p.top);
        }
    }

    // The buildings drawn from models: their solid boxes shade the city as the parts do.
    for (const model::DressedBuilding& d : dressing.dressed) {
        m.instances.push_back(model::instanceOf(d));
        for (const model::Box& b : d.solids) {
            const float c = std::fabs(std::cos(b.yaw)), s = std::fabs(std::sin(b.yaw));
            shade(b.cx, b.cz, c * b.halfW + s * b.halfD, s * b.halfW + c * b.halfD, b.top);
        }
    }
    m.hasHeights = !site.buildings.empty() || !dressing.empty();
    if (!m.hasHeights) heights.clear();

    // The lanes of a village or of a town's old core: a map of the distance to the nearest one's edge.
    if (!site.lanes.empty()) {
        double reach = 0;
        for (const Lane& l : site.lanes) reach = std::max({reach, std::hypot(double(l.ax), double(l.az)), std::hypot(double(l.bx), double(l.bz))});
        m.laneHalfM = float(reach + 20.0);
        const double cell = 2.0 * double(m.laneHalfM) / kLaneMapSize, far = 40.0;
        m.laneMap.assign(size_t(kLaneMapSize) * kLaneMapSize, float(far));
        for (const Lane& l : site.lanes) {
            const double grow = double(l.halfWidth) + far;
            const int i0 = std::max(0, int((std::min(l.ax, l.bx) - grow + m.laneHalfM) / cell)), i1 = std::min(kLaneMapSize - 1, int((std::max(l.ax, l.bx) + grow + m.laneHalfM) / cell));
            const int j0 = std::max(0, int((std::min(l.az, l.bz) - grow + m.laneHalfM) / cell)), j1 = std::min(kLaneMapSize - 1, int((std::max(l.az, l.bz) + grow + m.laneHalfM) / cell));
            for (int j = j0; j <= j1; ++j)
                for (int i = i0; i <= i1; ++i) {
                    float& t = m.laneMap[size_t(j) * kLaneMapSize + size_t(i)];
                    t = std::min(t, float(laneDistance(l, (i + 0.5) * cell - m.laneHalfM, (j + 0.5) * cell - m.laneHalfM)));
                }
        }
    }
    return mesh;
}

void SiteRenderer::setSite(const Site& site, const model::SiteDressing& dressing) { setSite(*prepare(site, dressing)); }

void SiteRenderer::setSite(const SiteMesh& m) {
    site_ = m.site;
    if (crowd_) {
        WX_TRACE("site-crowd-set");
        crowd_->setSite(m.site, m.dressing);
    }
    WX_TRACE("site-upload");
    lofts_ = m.lofts;
    lights_ = m.lights;
    boxCount_ = GLsizei(m.boxCount);
    if (models_) models_->setInstances(m.instances);

    // Pack all non-empty ArchShape buckets into one contiguous instance VBO
    std::vector<float> flat;
    GLsizei runningOffset = 0;
    for (int s = 0; s < kArchShapeCount; ++s) {
        shapeOffsets_[size_t(s)] = runningOffset;
        const GLsizei cnt = GLsizei(m.buckets[size_t(s)].size() / kFloatsPerInstance);
        shapeCounts_[size_t(s)] = cnt;
        runningOffset += cnt;
        flat.insert(flat.end(), m.buckets[size_t(s)].begin(), m.buckets[size_t(s)].end());
    }
    glBindBuffer(GL_ARRAY_BUFFER, buildingVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(flat.size() * sizeof(float)), flat.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, loftInstances_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(m.loftInstances.size() * sizeof(float)), m.loftInstances.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, loftVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(m.loftVerts.size() * sizeof(LoftVertex)), m.loftVerts.data(), GL_STATIC_DRAW);
    glBindVertexArray(loftVao_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, loftIbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(m.loftIndices.size() * sizeof(uint32_t)), m.loftIndices.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);

    if (cityHeight_) glDeleteTextures(1, &cityHeight_);
    cityHeight_ = 0;
    if (m.hasHeights) {
        glGenTextures(1, &cityHeight_);
        glBindTexture(GL_TEXTURE_2D, cityHeight_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, kCityMapSize, kCityMapSize, 0, GL_RED, GL_FLOAT, m.heights.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (lightMap_) glDeleteTextures(1, &lightMap_);
    lightMap_ = 0;
    lightMapHalfM_ = m.lightMap.halfM;
    lightMapSize_ = m.lightMap.size;
    if (m.lightMap.size > 0) {
        glGenTextures(1, &lightMap_);
        glBindTexture(GL_TEXTURE_2D, lightMap_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R11F_G11F_B10F, m.lightMap.size, m.lightMap.size, 0, GL_RGB, GL_FLOAT, m.lightMap.rgb.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    for (GLuint t : {lightCells_, lightData_})
        if (t) glDeleteTextures(1, &t);
    lightCells_ = lightData_ = 0;
    lightCellCount_ = m.lightGrid.cells;
    lightCellM_ = m.lightGrid.cellM;
    lightCellHalfM_ = m.lightGrid.halfM;
    if (lightCellCount_ > 0) {
        auto nearest = [] {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        };
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glGenTextures(1, &lightCells_);
        glBindTexture(GL_TEXTURE_2D, lightCells_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16UI, lightCellCount_ * 2, lightCellCount_, 0, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, m.lightGrid.index.data());
        nearest();
        std::vector<float> data(m.lights.size() * 8);
        const size_t n = m.lights.size();
        for (size_t i = 0; i < n; ++i) {
            const AlienLight& l = m.lights[i];
            const float at[4] = {l.x, l.z, l.height, l.seed}, rgb[4] = {l.rgb[0], l.rgb[1], l.rgb[2], 0.0f};
            std::copy(at, at + 4, &data[i * 4]);
            std::copy(rgb, rgb + 4, &data[(n + i) * 4]);
        }
        glGenTextures(1, &lightData_);
        glBindTexture(GL_TEXTURE_2D, lightData_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, GLsizei(n), 2, 0, GL_RGBA, GL_FLOAT, data.data());
        nearest();
        glBindTexture(GL_TEXTURE_2D, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    }
    cityTopM_ = 1.0f;
    for (float h : m.heights) cityTopM_ = std::max(cityTopM_, h);
    laneHalfM_ = m.laneHalfM;
    if (!m.laneMap.empty()) {
        if (!laneMap_) glGenTextures(1, &laneMap_);
        glBindTexture(GL_TEXTURE_2D, laneMap_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, kLaneMapSize, kLaneMapSize, 0, GL_RED, GL_FLOAT, m.laneMap.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
}

void SiteRenderer::use(GLuint prog, const SiteView& view) const {
    setSiteCommon(prog, view, noise_);
    setInt(prog, "uEra", int(site_.era));
    setInt(prog, "uState", int(site_.state));
    setInt(prog, "uPeople", int(site_.people));
    glUniform3fv(glGetUniformLocation(prog, "uPeopleLight"), 1, peopleLook(site_.people).light);
    const GroundTextures& built = builtTextures();
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, built.albedo);
    setInt(prog, "uAlbedo", 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, built.normal);
    setInt(prog, "uNormalMap", 2);
    setBuiltMaterialUniforms(prog);
    glActiveTexture(GL_TEXTURE0);
    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z),
                           float(view.up.x),   float(view.up.y),   float(view.up.z),
                           float(view.north.x), float(view.north.y), float(view.north.z)};
    glUniformMatrix3fv(glGetUniformLocation(prog, "uAxesF"), 1, GL_FALSE, axes);
}

void SiteRenderer::draw(const SiteView& given, CrowdRenderer* people) {
    SiteView view = given;
    CrowdRenderer* crowd = people ? people : crowd_.get();
    view.cityHeightTex = cityHeight_;
    view.cityTopM = cityTopM_;
    view.lightMapTex = site_.state == SettlementState::Ruins ? 0 : lightMap_;
    view.lightMapHalfM = lightMapHalfM_;
    view.lightMapSize = lightMapSize_;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);

    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    use(groundProgram_, view);
    setFloat(groundProgram_, "uCity", site_.city ? 1.0 : 0.0);
    setFloat(groundProgram_, "uGate", site_.gate ? 1.0 : 0.0);
    setFloat(groundProgram_, "uBlock", site_.block);
    setFloat(groundProgram_, "uRadius", site_.city ? double(site_.cityRadius) : kGatePavingM);
    // The gate city on green ground has its fields round it, as far as its ground is level.
    const bool fields = site_.gate && site_.city && site_.era >= CivilizationEra::Medieval && site_.state != SettlementState::Ruins && view.lawn[1] > view.lawn[0] * 1.2f;
    const double outskirtsM = fields ? std::min(double(site_.cityRadius) * 1.45, kCityLevelM) : 0.0;
    setFloat(groundProgram_, "uOutskirtsM", outskirtsM);
    glUniform1ui(glGetUniformLocation(groundProgram_, "uFieldSeed"), groundSeed(site_.seed));
    setFloat(groundProgram_, "uDisc", !site_.city ? kGatePavingM : fields ? outskirtsM : double(site_.cityRadius) * (site_.lanes.empty() ? 1.0 : 1.32));
    setFloat(groundProgram_, "uPlanetR", view.planetRadiusM);
    setFloat(groundProgram_, "uOpen", view.gateOpen);
    glUniform2f(glGetUniformLocation(groundProgram_, "uLobes"), site_.lobeA, site_.lobeB);
    // On a snow world the town's planted lots are trodden under the snow of the country: a grey of
    // beaten snow and earth, darker than the white field round it (site_common.h, siteSnowLawn).
    const double troddenSnow = siteSnowLawn(view.lawn) * 0.85;
    const dvec3 trodden = dvec3(view.lawn[0], view.lawn[1], view.lawn[2]) * (1.0 - troddenSnow) + dvec3(0.30, 0.29, 0.28) * troddenSnow;
    glUniform3f(glGetUniformLocation(groundProgram_, "uLawn"), float(trodden.x), float(trodden.y), float(trodden.z));
    glUniform4f(glGetUniformLocation(groundProgram_, "uShip"), float(view.shipM.x), float(view.shipM.z),
                float(view.shipDir.x), float(view.shipDir.z));
    setFloat(groundProgram_, "uShipShadow", view.shipShadow);
    glActiveTexture(GL_TEXTURE12);
    glBindTexture(GL_TEXTURE_2D, laneMap_);
    setInt(groundProgram_, "uLaneMap", 12);
    glActiveTexture(GL_TEXTURE0);
    setFloat(groundProgram_, "uLaneHalf", laneMap_ && !site_.lanes.empty() ? double(laneHalfM_) : 0.0);
    setFloat(groundProgram_, "uOrganic", site_.lanes.empty() ? 0.0 : double(site_.organicRadius));
    {
        // The grid of another people's lights, by which the ground finds the pools near each point.
        const bool lit = lightCells_ && site_.state != SettlementState::Ruins;
        glActiveTexture(GL_TEXTURE14);
        glBindTexture(GL_TEXTURE_2D, lit ? lightCells_ : 0);
        setInt(groundProgram_, "uLightCells", 14);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, lit ? lightData_ : 0);
        setInt(groundProgram_, "uLightData", 3);
        glActiveTexture(GL_TEXTURE0);
        setInt(groundProgram_, "uLightCellCount", lit ? lightCellCount_ : 0);
        setFloat(groundProgram_, "uLightCellM", lightCellM_);
        setFloat(groundProgram_, "uLightCellHalf", lightCellHalfM_);
    }
    glBindVertexArray(groundVao_);
    glDrawArrays(GL_TRIANGLES, 0, sunShadowState().drawing ? 0 : groundCount_);   // the ground casts no shadow
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);

    if (boxCount_ > 0) {
        use(buildingProgram_, view);
        setInt(buildingProgram_, "uLoft", 0);
        glUniform3f(glGetUniformLocation(buildingProgram_, "uLawn"), view.lawn[0], view.lawn[1], view.lawn[2]);
        for (int s = 0; s < kArchShapeCount; ++s) {
            if (shapeCounts_[size_t(s)] == 0) continue;
            glBindVertexArray(shapeVaos_[size_t(s)]);
            bindInstanceAttribsAtOffset(buildingVbo_, shapeOffsets_[size_t(s)]);
            glDrawArraysInstanced(GL_TRIANGLES, 0, meshes_.vertexCount(static_cast<ArchShape>(s)),
                                  shapeCounts_[size_t(s)]);
        }
        if (!lofts_.empty()) {
            // Full detail within a few hundred metres of the camera, the coarse mesh beyond and in
            // the map of the sun's shadows.
            struct Command {
                GLuint count, instances, firstIndex;
                GLint baseVertex;
                GLuint baseInstance;
            };
            std::vector<Command> commands(lofts_.size());
            const bool shadow = sunShadowState().drawing;
            const double cx = view.cameraM.x, cy = view.cameraM.y, cz = view.cameraM.z;
            for (size_t i = 0; i < lofts_.size(); ++i) {
                const SiteLoftDraw& d = lofts_[i];
                const double dy = cy < d.bottom ? d.bottom - cy : (cy > d.top ? cy - d.top : 0.0);
                const double flat = std::max(0.0, std::hypot(cx - d.x, cz - d.z) - d.radius);
                const int lod = (!shadow && flat * flat + dy * dy < 380.0 * 380.0) ? 0 : 1;
                commands[i] = {d.count[lod], 1, d.firstIndex[lod], d.baseVertex[lod], GLuint(i)};
            }
            setInt(buildingProgram_, "uLoft", 1);
            glBindVertexArray(loftVao_);
            glBindBuffer(GL_DRAW_INDIRECT_BUFFER, loftCommands_);
            glBufferData(GL_DRAW_INDIRECT_BUFFER, GLsizeiptr(commands.size() * sizeof(Command)), commands.data(), GL_STREAM_DRAW);
            glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT, nullptr, GLsizei(commands.size()), 0);
            glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
            setInt(buildingProgram_, "uLoft", 0);
        }
    }

    if (models_) {
        WX_TRACE("site-models");
        models_->draw(view);
    }
    {
        WX_TRACE("site-gate");
        if (gate_ && site_.gate) gate_->draw(view);
    }
    {
        WX_TRACE("site-crowd");
        if (crowd) crowd->draw(view);
    }
    {
        WX_TRACE("site-surface");
        if (gate_ && site_.gate) gate_->drawSurface(view);
    }
    if (models_) models_->drawBlended(view);
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
