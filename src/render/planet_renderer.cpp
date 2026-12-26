#include "render/planet_renderer.h"

#include "render/pbr_glsl.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <string>
#include <unordered_map>

#include "core/frame_trace.h"
#include "core/hash.h"
#include "galaxy/spin.h"
#include "planet/drawn_ground.h"
#include "render/gl_util.h"
#include "render/shadow_map.h"
#include "render/starfield.h"

namespace wx {

namespace {

constexpr size_t kMaxPendingChunks = 48;
constexpr size_t kMaxUploadsPerFrame = 24;
constexpr double kUploadBudgetMs = 2.0;       // chunk uploads stop for the frame past this time
constexpr size_t kPoolSize = 1024;            // spare chunk buffers kept; past it a few are freed a frame
constexpr size_t kChunkCacheSize = 3000;
constexpr double kSplitFactor = kChunkSplitFactor;
constexpr double kTerrainRelief = 14.0;     // km: bound of the terrain height above or below the radius

// Atmosphere maths shared by the sky and the terrain shaders. The camera sits at distance uCamR from
// the planet centre; a view ray is described by mu, the cosine of its angle with the local vertical.
// uCAtm = uCamR^2 - Ratm^2 and uCGround = uCamR^2 - Rground^2 are computed in double precision on the
// CPU, and the roots are written in their cancellation-free form, so this stays exact at ground level.
const char* kAtmosphereGlsl = R"(
uniform vec3 uPlanetUp;      // unit vector from the planet centre to the camera
uniform vec3 uSunDir;
uniform vec3 uAtmColor;
uniform vec3 uSunTint;       // the colour of the star, for the halo round it
uniform float uCamR, uCAtm, uCGround, uAlt, uPlanetR, uShell, uAtmStrength;
// Returns the distances at which a ray enters and leaves the atmosphere shell, or x > y if it misses.
vec2 shellRange(float mu) {
    float b = uCamR * mu;
    float disc = b * b - uCAtm;
    if (disc < 0.0) return vec2(1.0, 0.0);
    float s = sqrt(disc);
    if (uCAtm > 0.0) {                     // camera above the atmosphere
        if (b > 0.0) return vec2(1.0, 0.0);
        return vec2(uCAtm / (s - b), s - b);
    }
    return vec2(0.0, b > 0.0 ? -uCAtm / (b + s) : s - b);
}
// Density weight of a ray: thin air when it only grazes the upper atmosphere.
float airWeight(float mu) {
    float h = uAlt;
    if (mu < 0.0) h = max(uCamR * sqrt(max(1.0 - mu * mu, 0.0)) - uPlanetR, 0.0);
    return exp(-min(h, uAlt) * 3.0 / uShell);
}
// The sky in the direction of `ray`, seen from the ground: pale and light at the horizon, deep at
// the zenith, a halo round the sun, a warm band low in the sky while the sun is at or below the
// horizon, and at night a faint cool light of its own. Seen from orbit, `point` gives the local
// vertical and its warm limb at the terminator.
vec3 skyRayColor(vec3 point, vec3 ray) {
    float sunUp = dot(uPlanetUp, uSunDir);              // sun height at the camera
    float up = dot(ray, uPlanetUp);                     // 1 at the zenith, 0 at the horizon
    float sun = dot(ray, uSunDir);                      // the sun's height in that direction
    float day = smoothstep(-0.10, 0.35, sunUp);
    float tw = smoothstep(-0.45, -0.12, sunUp) * (1.0 - smoothstep(0.02, 0.28, sunUp));
    float night = 1.0 - smoothstep(-0.35, -0.10, sunUp);
    // The air is thicker towards the horizon: the sky there is pale and light, the zenith deep.
    float thick = exp(-max(up, 0.0) * 2.2);
    vec3 zenith = uAtmColor * 0.35;
    vec3 horizon = mix(uAtmColor, vec3(0.60, 0.74, 0.95), 0.30);
    vec3 groundCol = mix(zenith, horizon, thick) * day;
    // The dusk: what light is left of the sun is warm, low in the sky, and most of it towards where
    // the sun went down; the whole sky keeps a little of it, violet above the warm band, so that the
    // dusk lasts instead of falling to black the moment the sun is under.
    vec3 flatSun = uSunDir - uPlanetUp * sunUp;
    float fs = length(flatSun);
    vec3 fd = ray - uPlanetUp * up;
    float fl = length(fd);
    float hc = fs > 1e-4 && fl > 1e-4 ? dot(fd / fl, flatSun / fs) : 1.0;
    groundCol += vec3(1.0, 0.40, 0.13) * tw * exp(-max(up, 0.0) * 3.5) * (0.18 + 0.82 * max(hc, 0.0)) * 0.90;
    groundCol += vec3(0.13, 0.09, 0.22) * tw * (0.30 + 0.70 * smoothstep(0.0, 0.5, up)) * 0.45;
    // The halo round the sun: wide and tight, brightest while the sun is up.
    float s = max(sun, 0.0);
    groundCol += uSunTint * (pow(s, 6.0) * 0.12 + pow(s, 80.0) * 1.6) * (0.30 + 0.70 * day);
    // Night: a faint cool light of its own, a little brighter towards the horizon.
    groundCol += vec3(0.018, 0.028, 0.050) * night * (0.6 + 0.4 * thick);

    // From orbit: each point on the limb takes the sun's height there, with physical Rayleigh blue
    // limb scattering on the day side, a smooth warm amber-coral terminator band, and Mie forward
    // scatter when looking towards the sun along the grazing limb.
    float ptSun = dot(normalize(point), uSunDir);
    float ptDay = smoothstep(-0.26, 0.28, ptSun);
    float ptTerm = smoothstep(-0.24, -0.02, ptSun) * (1.0 - smoothstep(0.04, 0.34, ptSun));
    vec3 rayleighDay = mix(uAtmColor, vec3(0.55, 0.78, 1.0), 0.28);
    vec3 spaceCol = mix(vec3(1.0, 0.48, 0.22), rayleighDay, smoothstep(-0.04, 0.38, ptSun)) * ptDay;
    spaceCol += vec3(1.0, 0.44, 0.16) * ptTerm * 0.45;
    float mie = pow(max(dot(ray, uSunDir), 0.0), 6.0);
    spaceCol += uSunTint * mie * (0.28 * ptDay + 0.35 * ptTerm);
    spaceCol += mix(vec3(0.015, 0.028, 0.058), uAtmColor * 0.09, 0.45) * (1.0 - smoothstep(-0.38, -0.08, ptSun));

    float fromSpace = smoothstep(uShell * 0.4, uShell * 1.6, uAlt);
    return mix(groundCol, spaceCol, fromSpace);
}
vec3 skyColor(vec3 point) { return skyRayColor(point, normalize(point)); }
// The mean of the sky over the hemisphere round a point, for the light it throws on the ground.
vec3 skyMean(vec3 point) {
    float sunUp = dot(normalize(point), uSunDir);
    float day = smoothstep(-0.10, 0.35, sunUp);
    float tw = smoothstep(-0.45, -0.12, sunUp) * (1.0 - smoothstep(0.02, 0.28, sunUp));
    float night = 1.0 - smoothstep(-0.35, -0.10, sunUp);
    vec3 col = mix(uAtmColor * 0.45, mix(uAtmColor, vec3(0.60, 0.74, 0.95), 0.42), 0.55) * day;
    col += vec3(1.0, 0.40, 0.13) * tw * 0.30;
    col += vec3(0.018, 0.028, 0.050) * night;
    return col;
}
)";

// Number of sizes of relief the terrain shader can add below what the mesh holds, doubling from 2 m.
constexpr int kDetailOctaves = 24;
constexpr double kDetailBaseKm = 0.002;

const char* kTerrainVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec4 aCol; layout(location=3) in vec2 aHeight; layout(location=4) in float aParentSlope; layout(location=5) in vec3 aCover; layout(location=6) in float aWater;
uniform mat4 uViewProj;
uniform vec3 uOffset;
uniform float uMorph;        // 1 / the distance at which the chunk's parent would be drawn in its place
out vec3 vRel; out vec3 vLocal; out vec3 vNormal; out vec4 vCol; out float vHeight, vSlope, vWater; out vec3 vCover;
void main() {
    vRel = aPos + uOffset;
    vLocal = aPos;
    vNormal = aNormal;
    vCol = aCol;
    vCover = aCover;
    vWater = aWater;
    // The heights of the colours go from the parent's, where the chunk has just replaced it, to its own
    // where it splits in turn; so they meet those of the neighbours of another level along the border.
    float own = clamp(2.0 - 2.0 * length(vRel) * uMorph, 0.0, 1.0);
    vHeight = mix(aHeight.y, aHeight.x, own);
    vSlope = mix(aParentSlope, aCol.a, own);
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kTerrainFsHead = R"(#version 450 core
in vec3 vRel; in vec3 vLocal; in vec3 vNormal; in vec4 vCol; in float vHeight, vSlope, vWater; in vec3 vCover;
uniform vec3 uSunColor;
uniform vec3 uMoonDir;
uniform float uEmissive;
uniform sampler3D uNoise;
// Ground materials: colour (with height in alpha) and normal maps, one layer per material.
uniform sampler2DArray uGroundAlbedo, uGroundNormal;
uniform ivec4 uLayers;       // texture layer of each of the planet's four materials
// Detail textures: the noise texture is repeated at three sizes over the ground. uTile* is the position
// of the chunk's centre inside one repetition, so the pattern continues exactly from chunk to chunk.
uniform vec3 uTile0, uTile1, uTile2, uSeed;
uniform float uTime, uClouds;
uniform int uGiant;
uniform mat3 uSpin;          // from the planet's own frame, in which all of this is worked out, to the system's
uniform vec3 uAxis;          // the planet's north pole
// The planet's rings, whose shadow falls on it: inner and outer radius in km (0: no rings), and their
// profile, colour and optical depth from the inner edge to the outer one.
uniform float uRingInner, uRingOuter;
uniform sampler1D uRingProfile;
// The layers of the surface that follow its height and latitude (Terrain::SurfaceLayers).
uniform int uSea, uMottledSea, uShoreMaterial, uRockColored;
uniform vec3 uShallow, uDeep, uShore, uRock, uSnow, uTint;
uniform float uDeepKm, uSeaIce, uShoreKm, uPolarSnow;
uniform vec3 uRockSlope;     // steepness where the rock starts and is full, and its share there
uniform vec2 uRockHeight, uFlats;
uniform float uStrata;
uniform vec3 uSnowLine;      // snow line at the equator, its fall towards the poles, width
// The relief smaller than the mesh holds: sizes of 2 m, 4 m, 8 m... of the noise, each placed like
// uTile*, with a height growing with their size as the planet's own small relief does.
uniform vec3 uDetailTile[24];
uniform float uDetailKm;     // height of the features one kilometre across
uniform float uMeshSpacing;  // distance between the mesh's vertices, per km of distance to the camera
uniform float uPixelSize;    // size of a pixel, per km of distance
out vec4 oCol;
const vec3 kTileKm = vec3(0.016, 0.45, 14.0);
float noise(vec3 p) { return texture(uNoise, p).r - 0.5; }
// A material projected along the three axes and blended by how much the ground faces each of them.
// Stochastic hash-offset tile bombing (textureGrad across 2x2 cell weights) completely eliminates
// repeating checkerboard/grid patterns on wide flat riverbanks, plains, and deserts at every distance.
vec2 tileHash2(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}
const mat2 kTileMixRot = mat2(0.7986355, -0.6018150, 0.6018150, 0.7986355);
const mat2 kTileMixInv = mat2(0.7986355, 0.6018150, -0.6018150, 0.7986355);
vec4 sampleNoTileAlbedo(vec2 uv, float layer) {
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    vec2 i = floor(uv), f = fract(uv);
    vec2 u = f * f * (3.0 - 2.0 * f);
    vec4 a = textureGrad(uGroundAlbedo, vec3(uv + tileHash2(i + vec2(0.0, 0.0)), layer), dx, dy);
    vec4 b = textureGrad(uGroundAlbedo, vec3(uv + tileHash2(i + vec2(1.0, 0.0)), layer), dx, dy);
    vec4 c = textureGrad(uGroundAlbedo, vec3(uv + tileHash2(i + vec2(0.0, 1.0)), layer), dx, dy);
    vec4 d = textureGrad(uGroundAlbedo, vec3(uv + tileHash2(i + vec2(1.0, 1.0)), layer), dx, dy);
    vec4 base = mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
    // Blend with a rotated irrational-scale tap so individual tile blotches never repeat in a grid.
    vec2 uv2 = kTileMixRot * uv * 1.61803 + vec2(0.37, 0.71);
    vec4 rotTap = textureGrad(uGroundAlbedo, vec3(uv2, layer), kTileMixRot * dx * 1.61803, kTileMixRot * dy * 1.61803);
    return mix(base, rotTap, 0.45);
}
vec2 sampleNoTileNormal(vec2 uv, float layer) {
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    vec2 i = floor(uv), f = fract(uv);
    vec2 u = f * f * (3.0 - 2.0 * f);
    vec2 a = textureGrad(uGroundNormal, vec3(uv + tileHash2(i + vec2(0.0, 0.0)), layer), dx, dy).xy;
    vec2 b = textureGrad(uGroundNormal, vec3(uv + tileHash2(i + vec2(1.0, 0.0)), layer), dx, dy).xy;
    vec2 c = textureGrad(uGroundNormal, vec3(uv + tileHash2(i + vec2(0.0, 1.0)), layer), dx, dy).xy;
    vec2 d = textureGrad(uGroundNormal, vec3(uv + tileHash2(i + vec2(1.0, 1.0)), layer), dx, dy).xy;
    vec2 base = mix(mix(a, b, u.x), mix(c, d, u.x), u.y) * 2.0 - 1.0;
    vec2 uv2 = kTileMixRot * uv * 1.61803 + vec2(0.37, 0.71);
    vec2 rotTap = kTileMixInv * (textureGrad(uGroundNormal, vec3(uv2, layer), kTileMixRot * dx * 1.61803, kTileMixRot * dy * 1.61803).xy * 2.0 - 1.0);
    return mix(base, rotTap, 0.45);
}
vec4 groundColor(vec3 p, vec3 w, float layer) {
    return sampleNoTileAlbedo(p.yz, layer) * w.x
         + sampleNoTileAlbedo(p.xz, layer) * w.y
         + sampleNoTileAlbedo(p.xy, layer) * w.z;
}
vec3 groundBump(vec3 p, vec3 w, float layer) {
    vec2 tx = sampleNoTileNormal(p.yz, layer);
    vec2 ty = sampleNoTileNormal(p.xz, layer);
    vec2 tz = sampleNoTileNormal(p.xy, layer);
    return w.x * vec3(0.0, tx.x, tx.y) + w.y * vec3(ty.x, 0.0, ty.y) + w.z * vec3(tz.x, tz.y, 0.0);
}
)";
const char* kTerrainFsBody = R"(
const float kDetailBaseKm = 0.002;
// Relief finer than the heights of the vertices hold (features down to about four times their spacing):
// the sizes from there down to the pixel. Each size is fixed on the ground and fades in and out with the
// distance only, so nothing moves or jumps when the mesh around it is refined. One read of the noise
// holds three octaves, so the sizes go by fours; the mipmaps fade the finest ones under a pixel.
float heightDetail(float dist) {
    float top = 4.0 * dist * uMeshSpacing, pixel = dist * uPixelSize;
    int first = (int(floor(log2(top / kDetailBaseKm))) - 6) & ~1;
    float sum = 0.0;
    for (int i = 0; i < 10; i += 2) {
        int o = clamp(first + i, 0, 23);
        float size = kDetailBaseKm * exp2(float(o));
        float w = (1.0 - smoothstep(-2.0, 2.0, log2(size / top))) * smoothstep(0.0, 2.0, log2(size / pixel));
        if (first + i != o) w = 0.0;
        float n = noise(vLocal * (0.25 / size) + uDetailTile[o]) * 1.4;
        sum += n * w * uDetailKm * pow(size, 0.69);
    }
    return sum;
}
// The faces of bare rock, broken at sizes too small for the mesh: from a pixel or two to some fifteen of
// them, whatever the distance, by the slope of the noise plus geological strata ledges and vertical crag
// fractures so steep coastal cliffs and mountain walls look crisply sculpted rather than low-poly.
vec3 brokenRock(vec3 n, float dist, float share, vec3 dir, float h, float fw) {
    float level = clamp(log2(64.0 * dist * uPixelSize / (4.0 * kDetailBaseKm)), 0.0, 22.0), mixed = smoothstep(0.6, 1.0, fract(level));
    vec3 tilt = vec3(0.0);
    for (int i = 0; i < (mixed > 0.0 ? 2 : 1); ++i) {
        int o = int(level) + i;
        vec3 p = vLocal * (0.25 / (kDetailBaseKm * exp2(float(o)))) + uDetailTile[o];
        const vec2 e = vec2(1.25 / 64.0, 0.0);
        float lod = max(level - float(o), 0.0), here = textureLod(uNoise, p, lod).r;
        vec3 beside = vec3(textureLod(uNoise, p + e.xyy, lod).r, textureLod(uNoise, p + e.yxy, lod).r, textureLod(uNoise, p + e.yyx, lod).r);
        tilt += (i == 0 ? 1.0 - mixed : mixed) * (beside - here) / e.x;
    }
    // Fine stratified rock ledges along local elevation (tilted slightly by macro noise) + fractured crags.
    float strataFade = 1.0 - smoothstep(0.0025, 0.016, fw);
    if (strataFade > 0.001) {
        vec3 pStrat = vLocal / 0.045 + uTile0 * (kTileKm.x / 0.045);
        float warp = noise(pStrat * 0.45 + uSeed) * 2.4 + noise(pStrat * 1.3 + uSeed.yzx) * 0.8;
        float phase1 = h * 92.0 + warp;
        float phase2 = h * 245.0 + warp * 2.1;
        // Sharp stepped rock shelves: derivative pushes normal upward/downward along dir at ledge lips.
        float ledge = cos(phase1) * 0.65 + cos(phase2) * 0.35 * (1.0 - smoothstep(0.0008, 0.005, fw));
        vec3 upTan = dir - n * dot(dir, n);
        float upLen = length(upTan);
        if (upLen > 1e-4) tilt -= (upTan / upLen) * (ledge * 0.58 * strataFade);
    }
    tilt -= n * dot(tilt, n);
    return normalize(n - tilt * 0.32 * share);
}
// The thickness of the clouds over a point (q: its direction, scaled and drifting with the wind).
float cloudField(vec3 q) { return noise(q) * 0.6 + noise(q * 2.7 + 0.4) * 0.3 + noise(q * 7.9 + 0.8) * 0.15 + noise(q * 23.0) * 0.07; }
// Domain-warped swirling weather fronts and wispy filaments for orbital clouds and cast shadows.
float cloudFieldWarped(vec3 q) {
    vec3 w = vec3(noise(q * 1.35 + vec3(0.11, 0.47, 0.83)),
                  noise(q * 1.35 + vec3(0.61, 0.19, 0.37)),
                  noise(q * 1.35 + vec3(0.29, 0.71, 0.53)));
    vec3 qw = q + w * 0.32;
    return cloudField(qw) + noise(qw * 52.0 + 0.21) * 0.035;
}
// How much of a pixel, whose heights spread over `fw`, lies above a ramp from lo to hi.
float above(float h, float lo, float hi, float fw) { return smoothstep(lo - fw * 0.5, hi + fw * 0.5, h); }
// Share of the sunlight that reaches a point (km from the planet centre) through the rings.
float ringShadow(vec3 p) {
    if (uRingOuter <= 0.0) return 1.0;
    float sn = dot(uSunDir, uAxis), pn = dot(p, uAxis);
    float r = length(p - uSunDir * (pn / sn));            // where the ray towards the sun crosses the ring plane
    float u = (r - uRingInner) / (uRingOuter - uRingInner);
    // Sampled before any branch, so that the mipmap follows how fast the shadow changes on screen.
    float tau = texture(uRingProfile, clamp(u, 0.0, 1.0), 1.0).a;
    if (pn * sn >= 0.0 || abs(sn) < 1e-4 || u <= 0.0 || u >= 1.0) return 1.0;
    return exp(-tau / abs(sn));
}
// Light of the sky, which keeps the shadows from going black: cool from above and warm from the ground
// below, the same look as the sites' own light (render/site_common.h skyAbove / skyBelow).
vec3 ambientLight(vec3 point, vec3 n, vec3 dir) {
    vec3 ambient = vec3(0.015);
    if (uAtmStrength > 0.0 && uGiant == 0) {
        vec3 sky = skyMean(point);
        vec3 above = sky * 0.62 + 0.008;
        vec3 below = vec3(0.34, 0.24, 0.15) * (dot(sky, vec3(0.3, 0.5, 0.2)) * 1.05 + 0.02);
        float open = 0.65 + 0.35 * max(dot(n, dir), 0.0);
        ambient += mix(below, above, 0.5 + 0.5 * dot(n, normalize(point))) * uAtmStrength * 0.30 * open;
    }
    // Night: the moon opposite the sun, cool, so that the shapes stay readable and not near black.
    float night = 1.0 - smoothstep(-0.22, -0.02, dot(normalize(point), uSunDir));
    ambient += night * vec3(0.030, 0.045, 0.075) * (0.30 + 0.70 * max(dot(n, -uSunDir), 0.0));
    return ambient;
}
// The ground: its colour and materials, then the sun with the sheen each ground has (dull for grass and
// dust, brighter for snow and wet sand). aboveW is the height over the water with the wander of the
// waterline on it: the sand holds the water a little above it, and glistens while it is wet.
vec3 shadeLand(vec3 n, float dist, vec3 view, vec3 point, vec3 dir, float h, float above0, float aboveW, float inland, float fw, float lat, float fine, float blotch, vec3 sunColor) {
    float slope = vSlope;
    vec3 albedo = vCol.rgb;
    vec3 p0 = vLocal / kTileKm.x + uTile0, p1 = vLocal / kTileKm.y + uTile1, p2 = vLocal / kTileKm.z + uTile2;
    // Multi-octave domain-warped world-space noise for organic, variable-width shorelines and riverbanks.
    // Along rivers, bank width varies from grass/moss right to the water's edge up to wide gravel/sand bars.
    vec3 bankWarp = vec3(noise(p1 * 1.15 + uSeed),
                         noise(p1 * 1.15 + uSeed.yzx + 0.31),
                         noise(p1 * 1.15 + uSeed.zxy + 0.67));
    vec3 bp = p1 + bankWarp * 0.42;
    float bankMacro = noise(bp * 0.95 + uSeed.yzx) * 0.55 + noise(bp * 2.35 + uSeed.zxy) * 0.30 + noise(bp * 5.8 + uSeed) * 0.15;
    float bankFine  = noise(p0 * 0.55 + bankWarp * 0.25) * 0.65 + noise(p0 * 1.65 + uSeed) * 0.35;
    float riverBar  = smoothstep(-0.20, 0.32, bankMacro + 0.28 * bankFine);
    float riverShoreKm = mix(0.00018, 0.0046, riverBar * riverBar) * (0.75 + 0.50 * clamp(bankFine + 0.5, 0.0, 1.0));
    float coastShoreKm = uShoreKm * 0.45 * clamp(0.95 + 0.95 * bankMacro + 0.35 * bankFine, 0.30, 1.65);
    float shoreKm = mix(coastShoreKm, riverShoreKm, inland);
    float shoreAbove = above0 + bankFine * mix(coastShoreKm * 0.24, 0.0009, inland);
    float shore = uShoreKm > 0.0 ? (1.0 - above(shoreAbove, 0.0, shoreKm, max(fw, shoreKm * 0.28))) * min(max(shoreKm, 0.0012) / fw, 1.0) : 0.0;
    // Steep coastal headlands expose bare rock down to the water; gentle coasts hold smooth sandy beaches.
    shore *= mix(1.0 - smoothstep(0.12, 0.28, slope), 1.0, inland);
    float rockSteep = smoothstep(uRockSlope.x, uRockSlope.y, slope);
    float rockHigh = uRockHeight.y > 0.0 ? above(h, uRockHeight.x, uRockHeight.y, fw) : 0.0;
    // The snow line falls towards the poles, and lower still on the slopes that face them, where the
    // sun hardly reaches; it is ragged, the snow lingering in some hollows and gone from some spurs.
    // The snow slides off what is too steep for it to hold, and the rock shows through there in streaks.
    vec3 pole = uAxis * (dot(dir, uAxis) >= 0.0 ? 1.0 : -1.0);
    float shaded = dot(n - dir * dot(n, dir), pole);
    float ragged = noise(dir * 1900.0 + uSeed.zxy) + 0.5 * noise(dir * 7300.0 + uSeed);
    float line = uSnowLine.x - lat * lat * uSnowLine.y + fine * 0.3 - shaded * 1.6 + ragged * 0.6;
    float steepSnow = smoothstep(0.32, 0.58, slope + 0.12 * ragged);
    float snow = uSnowLine.z > 0.0 ? above(h, line, line + uSnowLine.z, fw) * (1.0 - steepSnow) : 0.0;
    float latFw = max(fwidth(lat), 1e-5);
    snow = max(snow, above(lat + fine * 0.03, uPolarSnow - 0.004, uPolarSnow + 0.004, latFw));
    // Riverbanks mix natural muted river-gravel, damp earth, and warm sand bars rather than uniform beach sand.
    vec3 riverBankCol = mix(vec3(0.34, 0.31, 0.25), uShore * 0.82, smoothstep(-0.10, 0.35, bankMacro + 0.30 * bankFine));
    vec3 shoreCol = mix(uShore, mix(riverBankCol, uShore * (0.6 + 0.4 * uEmissive), uEmissive), inland);
    albedo = mix(albedo, shoreCol * uTint, shore);
    if (uRockColored == 1) albedo = mix(albedo, uRock * uTint, max(rockSteep, rockHigh));
    albedo = mix(albedo, uSnow * uTint, snow);
    // The secondary ground where the region is dry, the rock where it is bare (Terrain::Cover).
    float flats = max(uFlats.y > 0.0 ? smoothstep(uFlats.x, uFlats.y, blotch + 0.5) : 0.0, smoothstep(0.2, 0.7, vCover.x + 0.3 * fine));
    float rock = max(max(rockSteep * uRockSlope.z, rockHigh), smoothstep(0.25, 0.75, vCover.y + 0.3 * fine)) * (1.0 - snow);
    // The band the water leaves on the sand/rock: dark, and smooth enough to glisten in the sun and sky.
    // Its width is measured along the ground with organic wave-wash variation so a flat beach looks natural.
    float slopeL = max(fwidth(aboveW) / max(length(fwidth(vLocal)), 1e-9), 0.025);
    float washDist = max(aboveW, 0.0) / slopeL;
    float wetWave = 0.0045 + 0.0022 * noise(vLocal / 0.018 + vec3(uTime * 0.008, 0.0, uTime * 0.005));
    float wet = (1.0 - smoothstep(0.0004, wetWave, washDist)) * (1.0 - snow) * (1.0 - rock * 0.55);
    if (aboveW < 0.0) wet = (1.0 - snow) * (1.0 - rock * 0.45);
    albedo = mix(albedo, albedo * 0.46 + vec3(0.005), wet);
    float shoreAlt = uShoreMaterial == 1 ? shore * mix(1.0, 0.38 + 0.62 * riverBar, inland) : 0.0;
    float alt = max(shoreAlt, flats) * (1.0 - snow) * (1.0 - rock);
    vec4 mat = vec4(max(1.0 - snow - rock - alt, 0.0), rock, alt, snow);

    // The two materials with the largest share here are textured at two sizes (8 m and 56 m per
    // repetition), the finer one near the camera; where they meet, the higher one wins.
    int first = 0, second = 1;
    if (mat[1] > mat[0]) { first = 1; second = 0; }
    for (int i = 2; i < 4; ++i) {
        if (mat[i] > mat[first]) { second = first; first = i; }
        else if (mat[i] > mat[second]) second = i;
    }
    float layerA = float(uLayers[first]), layerB = float(uLayers[second]);
    vec3 w = pow(abs(n), vec3(4.0));
    w /= w.x + w.y + w.z;
    float far = smoothstep(0.012, 0.09, dist);
    vec3 fineP = p0 * 2.0, midP = p1 * 8.0;
    vec4 a = mix(groundColor(fineP, w, layerA), groundColor(midP, w, layerA), far);
    vec4 b = mix(groundColor(fineP, w, layerB), groundColor(midP, w, layerB), far);
    float share = mat[second] / max(mat[first] + mat[second], 1e-4);
    float blend = clamp((share - 0.5) * 3.0 + (b.a - a.a) * 1.2 + 0.5, 0.0, 1.0) * smoothstep(0.0, 0.02, mat[second]);
    vec4 ground = mix(a, b, blend);
    vec3 bump = mix(mix(groundBump(fineP, w, layerA), groundBump(midP, w, layerA), far),
                    mix(groundBump(fineP, w, layerB), groundBump(midP, w, layerB), far), blend);
    // Larger features than the textures hold: patches, and the planet-wide markings seen from orbit.
    float mid = noise(p1) + noise(p1.zxy * 3.0 + 0.57);
    float coarse = noise(p2) + noise(p2.yzx * 2.0 + 0.13);
    float macro = noise(dir * 6.0 + uSeed) + 0.6 * noise(dir * 19.0 + uSeed.yzx) + 0.4 * noise(dir * 61.0 + uSeed.zxy);
    // Smoothly soften repeating tile albedo contrast at mid/far range so procedural macro noise dominates.
    vec3 tileRgb = mix(ground.rgb, vec3(0.5), smoothstep(0.08, 0.75, dist) * 0.62);
    albedo *= tileRgb * 2.0 * clamp(1.0 + 0.40 * mid + 0.45 * coarse + 0.55 * macro, 0.4, 1.7);
    if (uStrata > 0.0) {
        // Layered geological rock strata & crevice shading in cliffs, mesas, and coastal headlands.
        float bands = sin(h * 47.0 + 2.0 * coarse) * 0.45 + sin(h * 113.0 + 3.0 * coarse) * 0.35 + sin(h * 290.0 + 4.0 * mid) * 0.20;
        float strataMask = smoothstep(0.12, 0.36, slope) * (1.0 - smoothstep(0.006, 0.018, fw));
        albedo *= 1.0 + uStrata * bands * strataMask;
        // Darken narrow geological bedding crevices so steep rocky cliffs have crisp relief even at night.
        float crevice = smoothstep(0.55, 0.96, abs(sin(h * 92.0 + 2.4 * mid + 1.5 * coarse)));
        albedo *= 1.0 - 0.22 * (1.0 - crevice) * rock * strataMask;
    }
    // Smooth coastal beach & sandbank normals so gentle sand slopes look organically sculpted rather than
    // faceted, with subtle wind-rippled sand micro-normals fading out in the wet wave-wash zone.
    float sandSmooth = shore * (1.0 - rock) * (1.0 - snow) * (1.0 - smoothstep(0.16, 0.44, slope));
    if (sandSmooth > 0.001) {
        n = normalize(mix(n, dir, sandSmooth * 0.42));
        float rippleFade = (1.0 - smoothstep(0.015, 0.14, dist)) * (1.0 - wet) * (1.0 - inland * 0.65);
        if (rippleFade > 0.001) {
            vec3 rAxis = normalize(cross(dir, abs(dir.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
            vec3 rOrtho = cross(dir, rAxis);
            float rPhase = dot(vLocal, rAxis) * 3200.0 + noise(p0 * 1.4 + uSeed) * 6.5 + noise(p0 * 3.8 + uSeed.yzx) * 2.2;
            float rGrad = cos(rPhase) * 0.09 * rippleFade * sandSmooth;
            n = normalize(n + rAxis * rGrad + rOrtho * (sin(rPhase * 0.5) * 0.025 * rippleFade * sandSmooth));
        }
    }
    n = normalize(n + (bump - n * dot(bump, n)) * (1.0 - smoothstep(0.8, 4.5, dist)));
    // Roughness of the six grounds: grass, rock, sand, snow, regolith, basalt; the hollows are duller.
    const float kRough[6] = float[6](0.92, 0.74, 0.68, 0.50, 0.88, 0.58);
    float rough = clamp(mix(kRough[uLayers[first]], kRough[uLayers[second]], blend) + 0.25 * (0.5 - ground.a), 0.3, 1.0);
    rough = mix(rough, 0.14, wet);
    vec3 lit = pbrLight(albedo, 0.0, rough, n, -view, uSunDir, sunColor) + albedo * ambientLight(point, n, dir);
    float wetFres = 0.04 + 0.96 * pow(1.0 - clamp(dot(n, -view), 0.0, 1.0), 5.0);
    lit += skyRayColor(point, reflect(view, n)) * wet * wetFres * 0.35 * (1.0 - uEmissive);
    if (uEmissive > 0.0) {
        // Molten rock in the craters and flows of the volcanoes, under a broken, cooling crust.
        // The plates of crust are a few hundred metres wide from far off, some tens close by.
        float close = 1.0 - smoothstep(1.0, 5.0, dist);
        float wide = abs(noise(p2 * 5.0) + 0.5 * noise(p2 * 13.0)), small = abs(noise(p1 * 2.0) + 0.5 * noise(p1 * 5.0));
        float crust = smoothstep(0.02, 0.16, mix(wide, small, close));
        float molten = smoothstep(0.15, 0.5, vCover.x + 0.25 * coarse), hot = 1.0 - 0.8 * crust;
        vec3 glow = mix(uDeep * 0.22, mix(uDeep, uShallow, hot * hot), hot) * (0.5 + 1.1 * hot);
        lit = mix(lit, glow * uEmissive, molten);
        // Its light on the ground beside it.
        lit += albedo * uDeep * (2.5 * uEmissive * smoothstep(0.0, 0.2, vCover.x) * (1.0 - molten));
    }
    return lit;
}
// The lamps by the water at night (WaterLight): where they are, relative to the camera, a line of light
// running on to uLampTo, the light of their reflections, and the pieces of a bridge (three vectors each
// in uDeck: middle, half along, half across) that hide each from the water under them: uLampDecks[i]
// of them from uLampDeck[i], -1 for none.
uniform int uLamps;
uniform vec3 uLampAt[32], uLampTo[32], uLampRgb[32];
uniform int uLampDeck[32], uLampDecks[32];
uniform vec3 uDeck[192];
// Whether the way from the water at p up to the lamp at l passes under the deck: 0 where it does.
float pastDeck(int k, vec3 p, vec3 l) {
    vec3 c = uDeck[k * 3], u = uDeck[k * 3 + 1], v = uDeck[k * 3 + 2];
    vec3 n = normalize(cross(u, v));
    float along = dot(l - p, n);
    if (abs(along) < 1e-9) return 1.0;
    float t = dot(c - p, n) / along;
    if (t <= 0.0 || t >= 1.0) return 1.0;
    vec3 q = p + (l - p) * t - c;
    float x = abs(dot(q, u)) / dot(u, u), y = abs(dot(q, v)) / dot(v, v);
    return smoothstep(0.92, 1.0, max(x, y));
}
// Each mirrored in the water as a streak drawn out towards the eye, broken up by the ripples that lean
// the right way to send its light there; ripples smaller than a pixel only widen and dim it. A line of
// light is mirrored by its point nearest to the ray the still water would send back, so its streaks
// run together into one band.
vec3 lampsOnWater(vec3 n, vec3 view, vec3 up, float unseen) {
    vec3 fwd = view - up * dot(view, up);
    fwd /= max(length(fwd), 1e-5);
    vec3 side = cross(up, fwd);
    vec3 back = reflect(view, up);
    float fres = 0.05 + 0.95 * pow(1.0 - clamp(dot(n, -view), 0.0, 1.0), 5.0);
    float sharp = mix(0.03, 0.06, unseen), spread = 0.09;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < uLamps; ++i) {
        vec3 lamp = uLampAt[i], run = uLampTo[i] - lamp;
        float len2 = dot(run, run);
        if (len2 > 1e-12) {
            // The nearest points of the line and of the ray vRel + back * s.
            vec3 w = lamp - vRel;
            float b = dot(run, back), d = dot(run, w), e = dot(back, w);
            float den = len2 - b * b;
            float t = den > 1e-12 * len2 ? (b * e - d) / den : 0.0;
            lamp += run * clamp(t, 0.0, 1.0);
        }
        float shown = 1.0;
        for (int k = uLampDeck[i]; k >= 0 && k < uLampDeck[i] + uLampDecks[i] && shown > 0.0; ++k) shown *= pastDeck(k, vRel, lamp);
        if (shown <= 0.0) continue;
        vec3 h = normalize(normalize(lamp - vRel) - view);
        // How far the ripple here, and the water as a whole, would have to lean to mirror the lamp to the eye.
        vec3 tilt = h - n * dot(h, n), lean = h - up * dot(h, up);
        // From a few hundred metres on, the streaks of lamps a few tens of metres apart would run into one
        // band: the ripples there spread the light along the line of sight far more than across it.
        float apart = mix(1.0, 0.3, smoothstep(0.25, 0.9, length(lamp)));
        float a = dot(tilt, fwd) / (3.0 * sharp), c = dot(tilt, side) / (sharp * apart);
        float b2 = dot(lean, fwd) / (2.5 * spread), d2 = dot(lean, side) / (0.4 * spread * apart);
        sum += uLampRgb[i] * shown * (exp(-a * a - c * c) * (1.0 - 0.5 * unseen) + 0.18 * exp(-b2 * b2 - d2 * d2)) * (0.5 + 0.5 / apart);
    }
    return sum * fres;
}
// The sea, lakes, and rivers: multi-octave pixel-filtered animated waves & river flow, Beer-Lambert
// depth absorption into the submerged bed, physically-based Schlick Fresnel sky/horizon reflection,
// crisp GGX sun & moonlight sparkle paths, and animated lacy shoreline foam.
vec3 shadeSea(float dist, vec3 view, vec3 point, vec3 dir, float h, float above0, float aboveW, float inland, float fw, float lat, float fine, float blotch, vec3 sunColor, vec3 bedCol, float hasBed) {
    vec3 p0 = vLocal / kTileKm.x + uTile0, p1 = vLocal / kTileKm.y + uTile1;
    vec3 span = fwidth(vLocal);
    float pxKm = max(max(span.x, span.y), span.z);
    float unseen = smoothstep(0.002, 0.012, pxKm);

    // Per-octave footprint filtering so capillary wavelets, ripples, chop, swells, and wind-streaks
    // stay alive from 2 m to 10 km without pixel aliasing or turning into a flat slab at mid-altitude.
    float wCap   = 1.0 - smoothstep(0.00025, 0.0012, pxKm);
    float wFine  = 1.0 - smoothstep(0.0008, 0.0038, pxKm);
    float wMid   = 1.0 - smoothstep(0.0040, 0.0220, pxKm);
    float wSwell = 1.0 - smoothstep(0.0160, 0.0850, pxKm);
    float wMacro = 1.0 - smoothstep(0.0650, 0.3800, pxKm);

    // Gentle river/current drift direction tangent to the planet surface for flowing rivers & lakes.
    vec3 flowRef = cross(dir, abs(dir.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0));
    flowRef /= max(length(flowRef), 1e-5);
    vec3 flowSide = cross(dir, flowRef);
    float eddy = noise(p1 * 3.5 + uSeed) * 1.4;
    vec3 flowDir = normalize(flowRef * cos(eddy) + flowSide * sin(eddy));
    vec3 drift0 = mix(vec3(uTime * 0.065, uTime * 0.022, uTime * 0.048), flowDir * (uTime * 0.14), inland);
    vec3 drift1 = mix(vec3(-uTime * 0.042, uTime * 0.015, uTime * 0.055), flowDir * (uTime * 0.09) + flowSide * (uTime * 0.03), inland);

    // Octave 0a: crisp close-up capillary wavelets (~1.5-2.5 m).
    vec3 waveCap = vec3(noise(p0 * 8.5 + drift0 * 2.4),
                        noise(p0.yzx * 11.3 - drift1 * 2.7),
                        noise(p0.zxy * 14.1 + drift0.yzx * 3.0));
    // Octave 0b: fine ripples (~3-6 m).
    vec3 waveFine = vec3(noise(p0 * 3.2 + drift0 * 1.6),
                         noise(p0.yzx * 4.7 - drift1 * 1.8),
                         noise(p0.zxy * 6.3 + drift0.yzx * 2.1));
    // Octave 1: medium wind chop (~12-24 m).
    vec3 waveMid = vec3(noise(p0 * 1.15 + drift0),
                        noise(p0.yzx * 1.85 - drift1),
                        noise(p0.zxy * 2.45 + drift0.yzx));
    // Octave 2: rolling ocean/river swells (~40-100 m) + three directional Gerstner-like trains.
    vec3 waveSwell = vec3(noise(p1 * 4.5 + drift0 * 0.35),
                          noise(p1.yzx * 6.2 - drift1 * 0.30),
                          noise(p1.zxy * 8.4 + drift0.yzx * 0.25));
    const vec3 kDir[3] = vec3[3](vec3(0.86, 0.0, 0.51), vec3(-0.42, 0.0, 0.91), vec3(0.24, 0.0, -0.97));
    const float kWaveKm[3] = float[3](0.042, 0.019, 0.0085);
    const float kTilt[3] = float[3](0.042, 0.030, 0.022);
    vec3 swell = vec3(0.0);
    for (int i = 0; i < 3; ++i) {
        vec3 k = kDir[i] - dir * dot(kDir[i], dir);
        k /= max(length(k), 1e-5);
        float rate = 6.2831853 * 0.0045 / kWaveKm[i];
        float octW = i == 0 ? wSwell : (i == 1 ? wMid : wFine);
        swell += k * cos(dot(vLocal, k) * (6.2831853 / kWaveKm[i]) + uTime * rate) * kTilt[i] * octW;
    }
    // Octave 3: broad wind-streaks & macro ripples (~180-450 m) so distant river bends & seas still shimmer.
    vec3 waveMacro = vec3(noise(p1 * 1.4 + drift0 * 0.14),
                          noise(p1.yzx * 2.1 - drift1 * 0.12),
                          noise(p1.zxy * 2.8 + drift0.yzx * 0.10));

    float dn = max(-aboveW, 0.0);
    float calmShore = smoothstep(0.0, 0.0004, dn);
    float ampScale = mix(1.0, 0.78, inland) * (0.35 + 0.65 * calmShore);
    vec3 waveVec = waveCap * (0.14 * wCap) + waveFine * (0.18 * wFine) + waveMid * (0.26 * wMid)
                 + waveSwell * (0.20 * wSwell) + waveMacro * (0.13 * wMacro);
    vec3 waveTan = (waveVec - dir * dot(waveVec, dir) + swell) * ampScale;
    vec3 n = normalize(dir + waveTan);

    // Beer-Lambert depth absorption: red absorbs fastest (~2 m), green medium (~8 m), blue deepest (~18 m).
    // Noise-modulated depth keeps shallow turquoise contours organic instead of tracing mesh triangles.
    float dnN = dn * (1.0 + 0.40 * noise(p0 * 1.3 + vec3(uTime * 0.004, 0.0, uTime * 0.002)));
    float depthM = dnN * 1000.0;
    vec3 sigma = mix(vec3(0.42, 0.13, 0.055), vec3(0.72, 0.30, 0.20), inland);
    vec3 transmittance = exp(-sigma * depthM);
    float depth = uMottledSea == 1 ? clamp((fine + 0.5) * 0.8 + (blotch + 0.5) * 0.4, 0.0, 1.0)
                                   : 1.0 - exp(-dnN / mix(min(uDeepKm, 0.055), 0.006, inland));

    // In-scattered water body color: luminous turquoise in shallows transitioning to deep navy/teal.
    vec3 shallowCol = mix(uShallow, uShallow * vec3(0.76, 0.88, 0.78), inland * (1.0 - uEmissive));
    vec3 deepCol = mix(uDeep, uDeep * vec3(0.68, 0.82, 0.88), inland * (1.0 - uEmissive));
    vec3 albedo = mix(shallowCol, deepCol, mix(depth, sqrt(depth), inland));
    if (uMottledSea == 1) {
        // Plates of dark crust drift on the lava, with the glow between them.
        vec3 flow = vec3(uTime * 0.002, 0.0, uTime * 0.0015);
        float plates = abs(noise(p1 * 1.5 + flow) + 0.5 * noise(p1 * 4.0 - flow)) + 0.35 * abs(noise(p0 * 0.5 + flow));
        albedo = mix(albedo, vec3(0.10, 0.025, 0.012), 0.85 * smoothstep(0.03, 0.16, plates));
    }
    float latFw = max(fwidth(lat), 1e-5);
    float ice = above(lat + fine * 0.03, uSeaIce - 0.004, uSeaIce + 0.004, latFw);
    if (uSnowLine.z > 0.0) ice = max(ice, inland * smoothstep(-0.1, 0.1, h - (uSnowLine.x - lat * lat * uSnowLine.y)));
    albedo = mix(albedo, vec3(0.85, 0.90, 0.95), ice);

    // Direct + ambient illumination of the water volume, plus subtle turquoise subsurface wave-crest glow.
    float ndl = max(dot(n, uSunDir), 0.0);
    vec3 amb = ambientLight(point, n, dir);
    vec3 waterBody = albedo * ndl * sunColor + albedo * amb;
    float sss = pow(clamp(dot(view, uSunDir), 0.0, 1.0), 3.0) * max(0.0, dot(dir, uSunDir) + 0.2);
    waterBody += shallowCol * sunColor * (0.12 * sss * (1.0 - depth * 0.6)) * (1.0 - uEmissive) * (1.0 - ice);

    // Beer-Lambert soft shoreline blending: translucent shallows reveal the darkened wet seabed/riverbed.
    if (hasBed > 0.5 && uMottledSea != 1 && ice < 0.99) {
        vec3 submergedBed = bedCol * mix(vec3(0.82, 0.90, 0.94), vec3(0.75, 0.86, 0.84), inland);
        waterBody = mix(waterBody, mix(waterBody, submergedBed, transmittance), 1.0 - ice);
    }

    // Physically-based Schlick Fresnel (F0 = 0.02 for water) with wave-perturbed reflection direction.
    vec3 nRefl = normalize(mix(dir, n, 0.68));
    float ndv = clamp(dot(nRefl, -view), 0.0, 1.0);
    float fresnel = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
    vec3 reflDir = reflect(view, nRefl);
    reflDir = normalize(reflDir + dir * max(-dot(reflDir, dir) + 0.025, 0.0));
    vec3 skyRefl = skyRayColor(point, reflDir);
    float sunUp = dot(dir, uSunDir);
    float night = 1.0 - smoothstep(-0.20, 0.05, sunUp);
    // Keep night reflections deep midnight indigo (no powdery linear-HDR wash!).
    float reflShare = clamp(fresnel * mix(0.65, 0.96, min(uAtmStrength, 1.0)), 0.0, 0.95) * (1.0 - uEmissive) * (1.0 - ice);
    float waterMirror = clamp(reflShare + 0.07 * (1.0 - ndv) * min(uAtmStrength, 1.0) * (1.0 - uEmissive) * (1.0 - ice), 0.0, 0.96);
    vec3 col = waterBody * (1.0 - waterMirror * 0.85) + skyRefl * waterMirror;

    // Effective microfacet roughness widens gently as fine ripples sub-pixelate (anti-aliased sparkle).
    float waterRough = mix(0.036, 0.13, smoothstep(0.001, 0.04, pxKm));
    float aTight = max(waterRough * waterRough, 0.0014);
    float aBroad = mix(0.055, 0.13, unseen);
    float nv = max(dot(n, -view), 0.002);
    float liquid = (1.0 - uEmissive) * (1.0 - ice);

    // Crisp GGX Sun specular sparkle path (dual-lobe: tight dancing glints + softer sun-path sheen).
    if (dot(sunColor, vec3(1.0)) > 1e-4 && liquid > 0.001) {
        float nl = max(dot(n, uSunDir), 0.0);
        if (nl > 0.0) {
            vec3 hSun = normalize(uSunDir - view);
            float nh = max(dot(n, hSun), 0.0);
            float vh = max(dot(-view, hSun), 0.0);
            float fSun = 0.02 + 0.98 * pow(1.0 - vh, 5.0);
            float specTight = min(pbrD(nh, aTight) * pbrV(nv, nl, aTight) * kPbrPi, 20.0);
            float specBroad = min(pbrD(nh, aBroad) * pbrV(nv, nl, aBroad) * kPbrPi, 4.0);
            col += sunColor * fSun * (specTight * 0.72 + specBroad * 0.24) * nl * liquid;
        }
    }

    // Crisp silvery-blue Moonlight GGX specular sparkle path for night oceans & lakes (--scene sea / --scene lake).
    if (night > 0.005 && liquid > 0.001) {
        vec3 moonDir = normalize(uMoonDir);
        float moonUp = dot(dir, moonDir);
        float moonVis = smoothstep(-0.04, 0.12, moonUp);
        float nlM = max(dot(n, moonDir), 0.0);
        if (moonVis > 0.001 && nlM > 0.0) {
            vec3 hMoon = normalize(moonDir - view);
            float nhM = max(dot(n, hMoon), 0.0);
            float vhM = max(dot(-view, hMoon), 0.0);
            float fMoon = 0.04 + 0.96 * pow(1.0 - vhM, 5.0);
            float mTight = min(pbrD(nhM, aTight * 1.1) * pbrV(nv, nlM, aTight * 1.1) * kPbrPi, 22.0);
            float mBroad = min(pbrD(nhM, 0.042) * pbrV(nv, nlM, 0.042) * kPbrPi, 3.0);
            vec3 moonCol = vec3(0.62, 0.78, 1.00) * (night * moonVis);
            col += moonCol * fMoon * (mTight * 1.05 + mBroad * 0.35) * nlM * liquid;
        }
        // Crisp wave-crest starlight/moonlight sparkle path along the night sky reflection column.
        vec3 starL = normalize(view - dir * dot(view, dir) + dir * 0.30);
        float nlS = max(dot(n, starL), 0.0);
        if (nlS > 0.0) {
            vec3 hStar = normalize(starL - view);
            float nhS = max(dot(n, hStar), 0.0);
            float vhS = max(dot(-view, hStar), 0.0);
            float fStar = 0.04 + 0.96 * pow(1.0 - vhS, 5.0);
            float sTight = min(pbrD(nhS, aTight * 1.25) * pbrV(nv, nlS, aTight * 1.25) * kPbrPi, 14.0);
            // Attenuate extreme grazing horizon so the distant coastline stays dark while mid/near waves sparkle.
            float horizAtten = smoothstep(0.015, 0.11, ndv);
            col += vec3(0.32, 0.44, 0.68) * night * fStar * sTight * 0.42 * nlS * horizAtten * liquid;
        }
    }

    // Animated lacy shoreline foam along the wandering waterline (visible from foot up to ~500 m flight).
    if (uMottledSea != 1 && ice < 1.0) {
        float c = clamp(1.0 - vSlope, 0.05, 1.0);
        float slope = max(sqrt(max(1.0 - c * c, 0.0)) / c, 0.04);
        float hd = dn / slope;
        float foamFade = 1.0 - smoothstep(0.012, 0.055, pxKm);
        float swashPhase = uTime * 1.15 - hd * 1600.0 + noise(p1 * 3.0) * 5.0;
        float swash = 0.52 + 0.48 * sin(swashPhase);
        float lace = noise(p0 * 4.5 + vec3(uTime * 0.09, 0.0, uTime * 0.05))
                   + 0.5 * noise(p0 * 11.0 - vec3(uTime * 0.07, 0.0, uTime * 0.11));
        float edge = 1.0 - smoothstep(0.0002, 0.0018, hd + 0.0006 * lace);
        edge *= smoothstep(-0.18, 0.32, lace);
        float surfBand = smoothstep(0.0006, 0.0022, hd) * (1.0 - smoothstep(0.0022, 0.0052, hd))
                       * smoothstep(0.05, 0.42, lace) * (0.35 + 0.65 * swash);
        float foam = clamp((edge * (0.55 + 0.45 * swash) * 0.85 + surfBand * 0.35) * foamFade * (1.0 - ice), 0.0, 1.0);
        vec3 foamLight = sunColor * 0.82 * max(dot(n, uSunDir), 0.0) + amb * 1.15 + skyMean(point) * 0.22;
        foamLight += vec3(0.022, 0.032, 0.052) * night;
        col = mix(col, foamLight, foam * 0.78);
    }
    if (uLamps > 0) col += lampsOnWater(n, view, dir, unseen) * liquid;
    col += albedo * uEmissive * (1.3 + 1.2 * noise(p1 + vec3(uTime * 0.01)));
    return col;
}
void main() {
    vec3 n = normalize(vNormal);
    float dist = length(vRel);
    vec3 view = vRel / dist;
    vec3 point = uPlanetUp * uCamR + vRel;          // relative to the planet centre
    vec3 dir = normalize(point);

    // The sun: warm and dim while it is low in the sky, and gone a little below the horizon, where
    // the light of the sky takes over. This is what makes the evening and the morning.
    float sunUp = dot(dir, uSunDir);
    float lowSun = smoothstep(-0.02, 0.30, sunUp);
    vec3 sunTinted = uSunColor * mix(vec3(1.0, 0.45, 0.20), vec3(1.0), lowSun) * smoothstep(-0.055, 0.02, sunUp) * mix(0.40, 1.0, lowSun);
    // Near the camera, the shadows of what stands on the ground (buildings, trees, the ship).
    float sunFade;
    float sunShare = sunShadowAt(uSpin * (vRel + vNormal * 0.0002), sunFade);
    vec3 sunColor = sunTinted * (sunShare < 0.0 ? 1.0 : mix(sunShare, 1.0, sunFade)) * ringShadow(point);
    // The clouds, a layer some kilometres up, and their soft drifting shadows on sunlit terrain:
    // domain-warped macro weather fronts from orbit plus drifting cumulus puffs near the ground,
    // modulating direct sunlight while preserving crisp sky ambient illumination.
    vec3 cloudQ = dir * 2.3 + uSeed + vec3(uTime * 0.0006, 0.0, 0.0);
    if (uClouds > 0.0 && uGiant == 0 && sunUp > 0.01) {
        vec3 toCloud = (uSunDir - dir * sunUp) * (10.0 / (uPlanetR * max(sunUp, 0.14)));
        vec3 qShadow = (dir + toCloud) * 2.3 + uSeed + vec3(uTime * 0.0006, 0.0, 0.0);
        float cMacro = cloudFieldWarped(qShadow);
        float nearDetail = exp(-dist / 65.0);
        float cPuffs = (noise(qShadow * 61.0 + 0.3 + vec3(uTime * 0.004, 0.0, uTime * 0.0015)) * 0.55
                      + noise(qShadow * 190.0 - vec3(uTime * 0.008, 0.0, -uTime * 0.003)) * 0.30
                      + noise(qShadow * 520.0 + vec3(uTime * 0.016, 0.0, uTime * 0.006)) * 0.15) * nearDetail;
        float cDensity = max(cMacro, cPuffs * 0.88 - 0.015);
        float penumbra = mix(0.14, 0.075, smoothstep(0.08, 0.55, sunUp));
        float shade = smoothstep(0.025, 0.025 + penumbra, cDensity) * uClouds * smoothstep(0.01, 0.15, sunUp);
        sunColor *= 1.0 - 0.68 * shade;
    }
    vec3 col;
    if (uGiant == 1) {
        // Gas & ice giants: high-contrast zonal atmospheric belts, domain-warped Kelvin-Helmholtz
        // shear eddies, anticyclonic storm ovals, Minnaert limb darkening, and crisp ring shadows.
        float north = dot(dir, uAxis);
        vec3 zPos = vec3(dir.x, north * 5.2, dir.z);
        float shear1 = noise(zPos * 1.8 + uSeed) + 0.50 * noise(zPos * 4.3 + uSeed.zxy) + 0.25 * noise(zPos * 9.5 + uSeed.yzx);
        vec3 curlPos = vec3(dir.x + shear1 * 0.14, north * 9.2 + shear1 * 0.30, dir.z - shear1 * 0.14);
        float eddy = noise(curlPos * 3.1 + uSeed.yzx) * 0.58 + noise(curlPos * 8.2 + uSeed.zxy) * 0.28 + noise(curlPos * 19.0 + uSeed) * 0.14;
        float yBand = north + shear1 * 0.048 + eddy * 0.022;

        float b1 = sin(yBand * 19.5 + uSeed.x * 6.283);
        float b2 = sin(yBand * 44.0 + uSeed.y * 6.283 + eddy * 2.4);
        float b3 = sin(yBand * 96.0 + uSeed.z * 6.283 + eddy * 4.0);
        float beltMix = smoothstep(0.10, 0.90, clamp(0.50 + 0.36 * b1 + 0.24 * b2 + 0.14 * b3, 0.0, 1.0));
        float slateBand = smoothstep(0.15, 0.72, sin(yBand * 13.0 + uSeed.z * 4.5) * 0.5 + 0.5) * smoothstep(0.18, 0.65, abs(north));
        float polar = smoothstep(0.68, 0.96, abs(north));

        // Warm ochre/amber/cream/slate palette for GasGiant, deep sapphire/cerulean/cyan for IceGiant.
        float isWarm = smoothstep(-0.08, 0.08, vCol.r - vCol.b);
        vec3 warmDark  = vec3(0.28, 0.14, 0.07);
        vec3 warmOchre = vec3(0.58, 0.36, 0.18);
        vec3 warmCream = vec3(0.84, 0.76, 0.60);
        vec3 warmSlate = vec3(0.34, 0.33, 0.37);
        vec3 warmCol = mix(mix(warmDark, warmOchre, smoothstep(0.0, 0.52, beltMix)), warmCream, smoothstep(0.45, 1.0, beltMix));
        warmCol = mix(warmCol, warmSlate, slateBand * 0.42);
        warmCol = mix(warmCol, vec3(0.24, 0.22, 0.24), polar * 0.52);

        vec3 coolDark  = vec3(0.11, 0.22, 0.48);
        vec3 coolMid   = vec3(0.24, 0.48, 0.72);
        vec3 coolLight = vec3(0.58, 0.80, 0.90);
        vec3 coolCol = mix(mix(coolDark, coolMid, smoothstep(0.0, 0.55, beltMix)), coolLight, smoothstep(0.50, 1.0, beltMix));
        coolCol = mix(coolCol, vec3(0.14, 0.26, 0.44), polar * 0.45);

        vec3 bandCol = mix(coolCol, warmCol, isWarm);
        // Fine turbulent cloud wisps & storm-belt edge highlights.
        bandCol *= clamp(0.84 + 0.34 * eddy + 0.14 * b3, 0.62, 1.24);

        // Two deterministic anticyclonic storm ovals at mid-latitudes with swirling internal rings.
        for (int s = 0; s < 2; ++s) {
            float sLat = (s == 0 ? -0.28 : 0.36) + (s == 0 ? uSeed.x - 0.5 : uSeed.y - 0.5) * 0.14;
            float sLon = (s == 0 ? uSeed.y * 6.283 : uSeed.z * 6.283 + 2.4);
            float sRad = s == 0 ? 0.115 : 0.072;
            float cosLat = sqrt(max(1.0 - sLat * sLat, 0.04));
            vec3 sDir = vec3(cosLat * cos(sLon), sLat, cosLat * sin(sLon));
            vec3 sEast = normalize(cross(uAxis, sDir));
            vec3 sNorth = cross(sDir, sEast);
            vec3 dVec = dir - sDir;
            float dLon = dot(dVec, sEast), dLat = dot(dVec, sNorth);
            float front = dot(dir, sDir);
            if (front > 0.75) {
                float rOval = length(vec2(dLon * 0.56, dLat * 1.18)) / sRad;
                if (rOval < 1.15) {
                    float angle = atan(dLat, dLon) + (1.0 - smoothstep(0.0, 1.0, rOval)) * 3.8;
                    float swirl = 0.5 + 0.5 * sin(rOval * 16.0 - angle * 2.0 + eddy * 4.0);
                    float core = 1.0 - smoothstep(0.0, 0.92, rOval);
                    float rim  = smoothstep(0.55, 0.85, rOval) * (1.0 - smoothstep(0.85, 1.12, rOval));
                    vec3 stormCore = isWarm > 0.5 ? (s == 0 ? vec3(0.68, 0.25, 0.12) : vec3(0.86, 0.80, 0.68))
                                                  : vec3(0.72, 0.90, 0.96);
                    vec3 stormRim  = isWarm > 0.5 ? vec3(0.86, 0.78, 0.64) : vec3(0.45, 0.72, 0.88);
                    bandCol = mix(bandCol, mix(stormCore * 0.78, stormCore * 1.15, swirl), core * 0.82);
                    bandCol = mix(bandCol, stormRim, rim * 0.45);
                }
            }
        }

        // Preserve each planet's unique seed tint while maintaining strong band contrast.
        vec3 albedo = mix(bandCol, bandCol * (0.60 + 0.85 * vCol.rgb), 0.30);
        float ndl = max(dot(n, uSunDir), 0.0);
        float ndv = max(dot(dir, -view), 0.05);
        // Minnaert limb darkening gives gas giants real spherical atmospheric depth instead of flat matte paint.
        float minnaert = pow(ndl, 0.86) * pow(ndv, 0.28);
        // Crisp ring shadow with subtle upper-deck atmospheric in-scattering.
        vec3 giantSun = mix(sunTinted * 0.18, sunColor, 0.86);
        col = albedo * minnaert * giantSun + albedo * ambientLight(point, n, dir);
    } else {
        // The height here, read between the vertices with the relief they are too far apart to hold;
        // where it crosses the sea level within the pixel, the sea and the shore share it.
        // By a lake or a river, whose valley is level, that relief is slight.
        float inland = uSea == 1 ? smoothstep(0.002, 0.01, vWater) : 0.0;
        float detail = heightDetail(dist) * mix(1.0, mix(0.03, 1.0, smoothstep(0.03, 0.3, abs(vHeight - vWater))), inland);
        float h = vHeight + detail * smoothstep(-0.002, 0.001, vHeight - vWater);
        float above0 = h - vWater;                      // the height over the water: the sea, a lake, a river
        // The waterline wanders over the sand by the small relief of the shore, and breathes with the
        // water: the line where water meets sand is never straight, and it is not the mesh's one.
        float wf = 1.0 - smoothstep(0.002, 0.007, abs(above0));
        float aboveW = above0 + (noise(vLocal / 0.0016 + vec3(uTime * 0.010, 0.0, uTime * 0.006))
                               + 0.4 * noise(vLocal / 0.0006 - vec3(uTime * 0.008, 0.0, uTime * 0.012))) * 0.0002 * wf;
        float fw = max(fwidth(h), 1e-6);
        float lat = abs(dot(dir, uAxis));
        float fine = noise(dir * 75.0 + uSeed.yzx), blotch = noise(dir * 2.25 + uSeed);
        float sea = uSea == 1 ? 1.0 - smoothstep(-fw * 0.5, fw * 0.5, aboveW) : 0.0;
        // From afar the relief is drawn a little steeper than it is, so that the ranges, their lit and
        // their shaded sides, and the valleys between them read from orbit as they would by eye.
        float relief = 1.0 + 1.4 * smoothstep(4.0, 80.0, dist) + 1.6 * smoothstep(800.0, 6000.0, dist);
        float up = dot(n, dir);
        // A pixel holds the whole cliff of a mesa with its shadow: the ground that falls away from the sun
        // there is darkened by it, the other side lit.
        vec3 downhill = n - dir * up, sunward = uSunDir - dir * dot(uSunDir, dir);
        float cliffs = vCover.z * smoothstep(60.0, 700.0, dist);
        if (cliffs > 0.0) {
            float lit = dot(downhill / max(length(downhill), 1e-5), sunward) * smoothstep(0.0, 0.0006, length(downhill));
            sunColor *= 1.0 + cliffs * (lit > 0.0 ? 0.15 : 0.6) * lit;
        }
        n = normalize(dir * up + (n - dir * up) * relief);
        float rocky = smoothstep(0.6 * uRockSlope.x, uRockSlope.y, vSlope) * (1.0 - smoothstep(40.0, 120.0, dist));
        if (rocky > 0.0 && above0 > 0.0) n = brokenRock(n, dist, rocky, dir, h, fw);
        col = vec3(0.0);
        float needBed = (sea < 1.0 || (uSea == 1 && aboveW > -0.020 && dist < 8.0)) ? 1.0 : 0.0;
        vec3 landCol = needBed > 0.5 ? shadeLand(n, dist, view, point, dir, h, above0, aboveW, inland, fw, lat, fine, blotch, sunColor) : vec3(0.0);
        if (sea < 1.0) col = landCol;
        if (sea > 0.0) col = mix(col, shadeSea(dist, view, point, dir, h, above0, aboveW, inland, fw, lat, fine, blotch, sunColor, landCol, needBed), sea);
    }
    if (uClouds > 0.0) {
        // Orbital clouds with swirling weather fronts, sunlit top self-shading, and warm terminator glow.
        float cBase = cloudFieldWarped(cloudQ);
        float cover = smoothstep(0.025, 0.14, cBase) * uClouds * smoothstep(5.0, 30.0, uAlt);
        if (cover > 0.002) {
            vec3 sunTan = uSunDir - dir * sunUp;
            float sunTanLen = length(sunTan);
            vec3 sunStep = sunTanLen > 1e-4 ? (sunTan / sunTanLen) * 0.028 : vec3(0.0);
            float cTowardSun = cloudFieldWarped(cloudQ + sunStep);
            float slopeLit = clamp((cBase - cTowardSun) * 6.5, -0.45, 0.65);
            float thick = smoothstep(0.03, 0.24, cBase);
            float cDay = smoothstep(-0.08, 0.30, sunUp);
            float cTerm = smoothstep(-0.18, 0.02, sunUp) * (1.0 - smoothstep(0.06, 0.34, sunUp));
            vec3 cLitCol = mix(vec3(0.76, 0.82, 0.90), vec3(1.0, 0.99, 0.97), clamp(0.55 + slopeLit, 0.0, 1.0));
            cLitCol *= mix(1.0, 0.86, thick * (1.0 - clamp(slopeLit + 0.5, 0.0, 1.0)));
            vec3 cloudRgb = cLitCol * (max(sunUp, 0.0) * 1.08 * uSunColor + uAtmColor * 0.14 * cDay);
            cloudRgb += vec3(1.0, 0.50, 0.24) * cTerm * (0.42 + 0.45 * clamp(slopeLit + 0.4, 0.0, 1.0)) * uSunColor;
            // Subtle cool night-side silhouette instead of flat muddy gray.
            cloudRgb += vec3(0.012, 0.018, 0.030) * (1.0 - cDay);
            col = mix(col, cloudRgb, cover * 0.94);
        }
    }
    if (uAtmStrength > 0.0) {
        float fromSpace = smoothstep(uShell * 0.5, uShell * 2.2, uAlt);
        if (uGiant == 0) {
            vec2 range = shellRange(dot(view, uPlanetUp));
            float path = max(min(range.y, dist) - range.x, 0.0);
            float weight = max(exp(-uAlt * 3.0 / uShell), 0.012);
            // Most of the haze lies in the first kilometres of air: the heights stand out of it.
            float ground = max(length(point) - uPlanetR, 0.0);
            weight *= 0.45 + 0.55 * exp(-ground / 1.5);
            // Per kilometre of air near the ground: enough that a range three kilometres off takes a
            // quarter of the sky's colour and one at ten takes most of it, so the depth reads.
            float fog = 1.0 - exp(-path * weight * uAtmStrength * 0.10);
            col = mix(col, skyRayColor(point, view), fog);
        }

        // From orbit: physical Rayleigh/Mie limb scattering across both terrestrial worlds and gas giants.
        // Gas giants restrict limb scattering cleanly to grazing angles so sunlit cloud belts stay crisp.
        if (fromSpace > 0.001) {
            float ndv = clamp(dot(dir, -view), 0.0, 1.0);
            float limb = pow(1.0 - ndv, uGiant == 1 ? 4.2 : 3.0);
            float limbSoft = uGiant == 1 ? pow(1.0 - ndv, 2.5) * 0.16 : pow(1.0 - ndv, 1.5);
            float dayL = smoothstep(-0.22, 0.32, sunUp);
            float termL = smoothstep(-0.20, 0.0, sunUp) * (1.0 - smoothstep(0.05, 0.32, sunUp));
            float nightL = 1.0 - smoothstep(-0.35, -0.06, sunUp);
            vec3 rayleighCol = mix(uAtmColor, vec3(0.48, 0.74, 1.0), uGiant == 1 ? 0.18 : 0.35);
            float rimGain = uGiant == 1 ? 0.46 : 1.0;
            vec3 rimCol = rayleighCol * dayL * (0.58 * limb + 0.14 * limbSoft) * rimGain
                        + vec3(1.0, 0.48, 0.20) * termL * (0.48 * limb + 0.10 * limbSoft) * rimGain
                        + uAtmColor * nightL * (0.09 * limb) * rimGain;
            float mie = pow(max(dot(view, uSunDir), 0.0), 5.0) * (dayL + termL);
            rimCol += uSunColor * mie * limb * (uGiant == 1 ? 0.18 : 0.25);
            col = col * (1.0 - limb * (uGiant == 1 ? 0.14 : 0.22) * fromSpace * uAtmStrength) + rimCol * fromSpace * uAtmStrength;
        }
    }
    oCol = vec4(col, 1.0);
})";

const char* kSkyVs = R"(#version 450 core
out vec2 vNdc;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    vNdc = p;
    gl_Position = vec4(p, 0.0, 1.0);
})";
const char* kSkyFsHead = R"(#version 450 core
in vec2 vNdc;
uniform vec3 uRight, uUp, uFwd;
uniform vec2 uTan;
uniform sampler3D uNoise;
uniform vec3 uSeed, uSunColor;
uniform float uTime, uClouds;
out vec4 oCol;
const float kCloudAlt = 6.0;     // km: height of the cloud layer seen from the ground
float noise(vec3 p) { return texture(uNoise, p).r - 0.5; }
)";
const char* kSkyFsBody = R"(
void main() {
    vec3 dir = normalize(uRight * (vNdc.x * uTan.x) + uUp * (vNdc.y * uTan.y) + uFwd);
    float mu = dot(dir, uPlanetUp);
    vec2 range = shellRange(mu);
    if (range.x >= range.y) discard;
    float b = uCamR * mu;
    float discG = b * b - uCGround;
    if (b < 0.0 && discG >= 0.0) range.y = min(range.y, uCGround / (sqrt(discG) - b));
    float path = max(range.y - range.x, 0.0);
    float alpha = 1.0 - exp(-path * airWeight(mu) * uAtmStrength * 3.0 / uShell);
    vec3 point = uPlanetUp * uCamR + dir * (range.x + range.y) * 0.5;
    vec3 col = skyRayColor(point, dir);
    float lit = max(max(col.r, col.g), col.b);
    // The air is there at night as well: its own faint light shows, and the stars keep their share.
    float nightFloor = mix(0.45, 0.0, smoothstep(uShell * 0.4, uShell * 1.6, uAlt));
    alpha *= mix(nightFloor, 1.0, smoothstep(0.0, 0.2, lit));
    if (uClouds > 0.0 && uAlt < kCloudAlt && mu > -0.02) {
        // Clouds, seen from under their layer: the same field the terrain shows from above, with finer
        // detail, drifting with the wind. Thick parts are grey underneath; all of it fades into the haze
        // towards the horizon.
        float rc = uPlanetR + kCloudAlt;
        float c = (uCamR - rc) * (uCamR + rc);
        float t = -c / (b + sqrt(max(b * b - c, 0.0)));
        vec3 at = normalize(uPlanetUp * uCamR + dir * t);
        vec3 q = at * 2.3 + uSeed + vec3(uTime * 0.0006, 0.0, 0.0);
        float fine = exp(-t / 45.0);
        float d = noise(q) * 0.6 + noise(q * 2.7 + 0.4) * 0.3 + noise(q * 7.9 + 0.8) * 0.15 + noise(q * 23.0) * 0.07
                + (noise(q * 90.0 + uTime * 0.004) * 0.06 + noise(q * 350.0 - uTime * 0.012) * 0.035 + noise(q * 1300.0 + uTime * 0.03) * 0.015) * fine;
        // From the ground the small clouds count as much as the large ones: there are always a few.
        float puffs = (noise(q * 61.0 + 0.3) * 0.5 + noise(q * 190.0 - uTime * 0.008) * 0.3 + noise(q * 610.0 + uTime * 0.02) * 0.2) * fine;
        d = max(d, puffs * 0.9 - 0.02);
        float cover = smoothstep(0.02, 0.11, d);
        float belly = mix(1.0, 0.50, smoothstep(0.08, 0.32, d));
        float sun = max(dot(at, uSunDir), 0.0);
        vec3 cloud = belly * (pow(sun, 0.6) * uSunColor + skyColor(at) * 0.30);
        float amount = cover * 0.92 * exp(-t / 110.0) * (1.0 - smoothstep(kCloudAlt * 0.55, kCloudAlt, uAlt)) * uClouds * smoothstep(-0.02, 0.03, mu);
        col = mix(col, cloud, amount);
        alpha = max(alpha, amount * smoothstep(-0.2, 0.1, dot(at, uSunDir)));
    }
    oCol = vec4(col, alpha);
})";

// Volumetric Polar Auroras (Aurora Borealis & Australis): sinuous vertical plasma curtains standing
// along magnetic field lines in the upper atmosphere, visible both as glowing polar ovals from low
// orbit and as shimmering curtains arching across the starry night sky from the ground.
const char* kAuroraFs = R"(#version 450 core
in vec2 vNdc;
uniform vec3 uRight, uUp, uFwd;
uniform vec2 uTan;
uniform vec3 uPlanetUp, uSunDir, uMagAxis, uSeed;
uniform float uCamR, uPlanetR, uRBase, uRTop, uCBase, uCTop, uCPlanet;
uniform float uNearKm, uTime, uAuroraStrength, uClouds, uAlt;
uniform sampler3D uNoise;
out vec4 oCol;

float noise(vec3 p) { return texture(uNoise, p).r - 0.5; }
// Spatial-only interleaved gradient noise for banding-free raymarching with zero temporal flicker.
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

void main() {
    vec3 dir = normalize(uRight * (vNdc.x * uTan.x) + uUp * (vNdc.y * uTan.y) + uFwd);
    float mu = dot(dir, uPlanetUp);
    float b = uCamR * mu;
    float discTop = b * b - uCTop;
    float discBase = b * b - uCBase;
    float discPlanet = b * b - uCPlanet;

    float t0, t1;
    if (uCTop > 0.0) {
        if (b >= 0.0 || discTop <= 0.0) discard;
        float sTop = sqrt(discTop);
        t0 = uCTop / (sTop - b);
        t1 = sTop - b;
        if (discPlanet >= 0.0) {
            float tPlanet = uCPlanet / (sqrt(discPlanet) - b);
            t1 = min(t1, tPlanet);
        }
    } else if (uCBase < 0.0) {
        if (b < 0.0 && discPlanet >= 0.0) discard;
        float sBase = sqrt(max(discBase, 0.0));
        float sTop = sqrt(max(discTop, 0.0));
        t0 = b > 0.0 ? -uCBase / (b + sBase) : sBase - b;
        t1 = b > 0.0 ? -uCTop / (b + sTop) : sTop - b;
    } else {
        t0 = 0.0;
        float sTop = sqrt(max(discTop, 0.0));
        t1 = b > 0.0 ? -uCTop / (b + sTop) : sTop - b;
        if (b < 0.0 && discPlanet >= 0.0) {
            float tPlanet = uCPlanet / (sqrt(discPlanet) - b);
            t1 = min(t1, tPlanet);
        }
    }
    if (t1 <= t0) discard;

    // Limit extreme horizon path lengths so grazing rays remain crisp and fast.
    float shellThick = uRTop - uRBase;
    float maxSpan = shellThick * 12.0;
    t1 = min(t1, t0 + maxSpan);

    // Smooth atmospheric limb fade near the outer sphere boundary so curtains NEVER hard-clip at the limb.
    float limbSoft = uCTop > 0.0 ? smoothstep(0.0, shellThick * 0.45, sqrt(max(discTop, 0.0))) : 1.0;

    const int kSteps = 64;
    float dt = (t1 - t0) / float(kSteps);
    float jitter = ign(gl_FragCoord.xy);
    vec3 camRel = uPlanetUp * uCamR;

    // Orthonormal magnetic dipole frame so ribbons flow naturally around the magnetic oval.
    vec3 magRef = abs(uMagAxis.x) < 0.9 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, 1.0);
    vec3 magX = normalize(cross(uMagAxis, magRef));
    vec3 magZ = cross(uMagAxis, magX);

    // Gentle, continuous drift speeds for smooth hypnotic motion across back-to-back frames.
    vec3 drift1 = vec3(uTime * 0.009, -uTime * 0.003, uTime * 0.006);
    vec3 drift2 = vec3(-uTime * 0.013, uTime * 0.005, uTime * 0.009);
    vec3 driftRays = vec3(uTime * 0.020, 0.0, -uTime * 0.016);

    vec3 accum = vec3(0.0);
    float densitySum = 0.0;
    float normStep = dt / max(shellThick, 1e-4);

    for (int i = 0; i < kSteps; ++i) {
        float t = t0 + (float(i) + jitter) * dt;
        vec3 p = camRel + dir * t;
        float r = length(p);
        if (r < uRBase || r > uRTop) continue;

        float h = (r - uRBase) / shellThick;
        vec3 u = p / r;

        // Visible on night side and deep twilight; fades cleanly into daylight.
        float sunUp = dot(u, uSunDir);
        float nightMask = 1.0 - smoothstep(-0.18, 0.04, sunUp);
        if (nightMask <= 0.001) continue;

        // Magnetic latitude and seamless azimuthal direction around the magnetic pole.
        float signedLat = dot(u, uMagAxis);
        float magLat = abs(signedLat);
        if (magLat < 0.72) continue;
        float hemi = signedLat >= 0.0 ? 1.0 : -1.0;
        vec2 eq = vec2(dot(u, magX), dot(u, magZ));
        vec2 eqDir = eq / max(length(eq), 1e-4);

        // Sweeping, braiding folded auroral curtains (organic S-curves & pleats, not rigid parallel rings).
        vec3 qOval = vec3(eqDir * 1.85, hemi * 0.7) + uSeed;
        float fold1 = noise(qOval * 0.95 + drift1) * 0.068 + noise(qOval * 2.4 - drift2) * 0.026
                    + noise(qOval * 5.8 + drift1 * 1.3) * 0.008;
        float fold2 = noise(qOval * 1.35 + vec3(0.41, 0.73, 0.19) - drift1 * 0.8) * 0.062
                    + noise(qOval * 3.1 + drift2) * 0.022 + noise(qOval * 6.9 - drift2 * 1.2) * 0.007;
        float fold3 = noise(qOval * 1.75 + vec3(0.77, 0.23, 0.61) + drift2 * 0.7) * 0.052
                    + noise(qOval * 4.2 - drift1) * 0.016;

        float d1 = abs(magLat - (0.912 + fold1));
        float rib1 = exp(-d1 * d1 / (0.0028 * 0.0028)) * 0.85 + exp(-d1 * d1 / (0.0072 * 0.0072)) * 0.45;
        float d2 = abs(magLat - (0.876 + fold2));
        float rib2 = (exp(-d2 * d2 / (0.0025 * 0.0025)) * 0.80 + exp(-d2 * d2 / (0.0066 * 0.0066)) * 0.42) * 0.90;
        float d3 = abs(magLat - (0.842 + fold3));
        float rib3 = (exp(-d3 * d3 / (0.0034 * 0.0034)) * 0.65 + exp(-d3 * d3 / (0.0085 * 0.0085)) * 0.35) * 0.68;

        // Azimuthal curtain swells & natural dark breaks along the magnetic oval.
        float arc1 = smoothstep(-0.12, 0.26, noise(vec3(eqDir * 2.2, hemi * 0.5) + uSeed + drift1 * 1.1));
        float arc2 = smoothstep(-0.08, 0.28, noise(vec3(eqDir * 3.1, hemi * 1.3) + uSeed.yzx - drift2));
        float arc3 = smoothstep(-0.04, 0.32, noise(vec3(eqDir * 2.7, hemi * 2.1) + uSeed.zxy + drift1));
        float curtain = rib1 * (0.14 + 0.86 * arc1) + rib2 * (0.12 + 0.88 * arc2) + rib3 * arc3;
        if (curtain <= 0.002) continue;

        // Crisp, high-contrast vertical magnetic-field-line striations (strictly angular, NO radial blur).
        vec3 rayCoord = vec3(eqDir * 38.0, magLat * 14.0) + uSeed;
        float rayA = noise(rayCoord + driftRays);
        float rayB = noise(vec3(eqDir * 86.0, magLat * 26.0) + uSeed.yzx - driftRays * 1.35);
        float rayC = noise(vec3(eqDir * 172.0, magLat * 44.0) + uSeed.zxy + driftRays * 1.8);
        float rayMix = clamp((rayA * 0.48 + rayB * 0.34 + rayC * 0.18) + 0.5, 0.0, 1.0);
        float rays = 0.10 + 0.90 * pow(smoothstep(0.18, 0.84, rayMix), 1.90);
        curtain *= rays;

        // Vertical altitude profile: sharp luminous 557.7nm lower edge rising into tall, silky
        // vertically-striated curtains that taper smoothly to zero before uRTop (zero limb clipping).
        float vert = smoothstep(0.0, 0.050, h) * exp(-h * 1.72) * pow(max(1.0 - h, 0.0), 1.48);
        vert *= 0.92 + 0.08 * sin(h * 10.0 - uTime * 0.80 + fold2 * 28.0);

        float d = curtain * vert * nightMask;
        if (d <= 0.0004) continue;

        // Authentic altitude emission spectrum:
        // Crisp 557.7nm emerald-green lower curtain -> silky cyan-teal -> faint 630.0nm crimson-violet upper plumes.
        vec3 cEmerald = vec3(0.12, 1.00, 0.46);
        vec3 cTeal    = vec3(0.06, 0.84, 0.78);
        vec3 cViolet  = vec3(0.42, 0.16, 0.64);
        vec3 cCrimson = vec3(0.60, 0.12, 0.30);
        vec3 colH = mix(cEmerald, cTeal, smoothstep(0.22, 0.50, h));
        colH = mix(colH, cViolet, smoothstep(0.48, 0.76, h));
        colH = mix(colH, cCrimson, smoothstep(0.72, 0.94, h));
        // Keep upper crimson-violet plumes delicate and translucent (never over-bright neon magenta).
        float upperAtten = mix(1.0, 0.46, smoothstep(0.40, 0.78, h));
        colH *= upperAtten;

        float w = d * normStep;
        accum += colH * w;
        densitySum += w;
    }

    if (densitySum <= 1e-5) discard;

    // Softly compress grazing limb accumulation so curtains stay crisp and translucent, never flat white.
    float softScale = (1.0 - exp(-densitySum * 1.95)) / max(densitySum, 1e-5);
    vec3 col = accum * softScale * uAuroraStrength * 2.85 * limbSoft;

    // Ground view: slightly subtler to preserve the Milky Way, and softly dimmed behind thick clouds.
    float fromSpace = smoothstep(uPlanetR * 0.025, uPlanetR * 0.12, uAlt);
    col *= mix(0.68, 1.05, fromSpace);
    if (uClouds > 0.0 && uAlt < 6.0 && mu > 0.0) {
        float rc = uPlanetR + 6.0;
        float c = (uCamR - rc) * (uCamR + rc);
        float tc = -c / (b + sqrt(max(b * b - c, 0.0)));
        vec3 at = normalize(camRel + dir * tc);
        vec3 qc = at * 2.3 + uSeed + vec3(uTime * 0.0006, 0.0, 0.0);
        float cd = noise(qc) * 0.6 + noise(qc * 2.7 + 0.4) * 0.3 + noise(qc * 7.9 + 0.8) * 0.15;
        float cover = smoothstep(0.02, 0.12, cd) * uClouds * exp(-tc / 95.0);
        col *= 1.0 - 0.65 * cover;
    }

    float tDepth = max(t0, 0.001);
    gl_FragDepth = uNearKm / max(tDepth * dot(dir, uFwd), uNearKm);
    oCol = vec4(col, 1.0);
})";

// The smoke of a volcano: a sheet that faces the camera, standing on the floor of the crater, on which a
// column of billows rises, spreads and leans with the wind. Lengths are in km, in the planet's own frame.
const char* kPlumeVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uFoot, uUpward, uAside;   // the crater's floor from the camera, the vertical there, the way across
uniform float uHeight, uHalf;
out vec2 vAt;                          // across -1 to 1, up 0 to 1
void main() {
    vAt = vec2(float(gl_VertexID & 1) * 2.0 - 1.0, float(gl_VertexID >> 1));
    gl_Position = uViewProj * vec4(uFoot + uAside * (vAt.x * uHalf) + uUpward * (vAt.y * uHeight), 1.0);
})";
const char* kPlumeFs = R"(#version 450 core
in vec2 vAt;
uniform float uHeight, uHalf, uCrater, uLean, uTime, uSeedAt, uDay, uHaze;
uniform vec3 uSunColor, uAir;
uniform sampler3D uNoise;
out vec4 oCol;
float noise(vec3 p) { return texture(uNoise, p).r - 0.5; }
void main() {
    float t = vAt.y, x = vAt.x * uHalf - uLean * t * t;
    float wide = uCrater * (1.0 + 6.0 * pow(t, 0.8));
    // The billows grow and slow down as they rise.
    vec3 q = vec3(x / wide * 0.22, pow(t, 0.6) * 1.5 - uTime * 0.012, uSeedAt + uTime * 0.003);
    float billows = noise(q) + 0.5 * noise(q * 2.3 + 0.3) + 0.25 * noise(q * 5.1 + 0.7) + 0.12 * noise(q * 11.0);
    float body = 1.0 - abs(x) / wide + billows * 1.5;
    float alpha = smoothstep(0.1, 0.75, body) * (1.0 - smoothstep(0.45, 1.0, t + billows * 0.3)) * smoothstep(0.0, 0.02, t);
    alpha *= smoothstep(1.0, 0.85, abs(vAt.x));
    if (alpha < 0.004) discard;
    vec3 ash = mix(vec3(0.16, 0.14, 0.13), vec3(0.34, 0.30, 0.28), clamp(0.5 + billows * 1.4 + 0.25 * x / wide, 0.0, 1.0));
    vec3 col = ash * (uSunColor * uDay + 0.04);
    // Lit from below by the crater.
    col += vec3(1.0, 0.28, 0.05) * exp(-t * 14.0) * (0.5 + 1.2 * clamp(billows + 0.4, 0.0, 1.0));
    col = mix(col, uAir, uHaze);
    oCol = vec4(col, alpha * 0.9);
})";

// The star of the system, drawn at its true size on the whole screen: each pixel's ray is tested against
// the sphere, so its edge stays a clean circle from a few pixels across to a wall that fills the view.
// Lengths are in radii of the star: the cells, the spots and the corona are sized by the star and grow
// with it as the ship comes near.
const char* kStarFs = R"(#version 450 core
in vec2 vNdc;
uniform vec3 uRight, uUp, uFwd;
uniform vec2 uTan;
uniform vec3 uCam;         // the camera seen from the star's centre, in radii of the star
uniform float uNearRadii;  // the near plane, in radii of the star
uniform float uPixel;      // radians across one pixel
uniform vec3 uColor;       // the colour of the star's light
uniform float uSurface;    // brightness of the middle of the disc
uniform float uDetail;     // 0: a blinding point, even and white. 1: a disc that shows its surface and its corona
uniform int uPass;         // 0: the surface. 1: the corona round it
uniform sampler3D uNoise;
uniform float uTime;
out vec4 oCol;
// One size of boiling cells. `grain` is the width of a pixel on the surface, in radii: the level of the
// texture is chosen from it, the screen derivatives being meaningless across the edge of the disc.
float cells(vec3 p, float freq, float grain, vec3 drift) {
    return textureLod(uNoise, p * freq + drift, log2(max(grain * freq * 64.0, 1.0))).r;
}
void main() {
    vec3 dir = normalize(uRight * (vNdc.x * uTan.x) + uUp * (vNdc.y * uTan.y) + uFwd);
    float camR = length(uCam);
    float along = -dot(uCam, dir);                // distance to the point of the ray nearest the centre
    float miss = length(cross(uCam, dir));        // how far from the centre the ray passes
    float pixel = uPixel * max(along, 0.0);       // width of a pixel there
    float cover = along > 0.0 ? clamp((1.0 - miss) / max(pixel, 1e-6) + 0.5, 0.0, 1.0) : 0.0;
    if (uPass == 0) {
        if (cover <= 0.0) discard;
        float t = along - sqrt(max(1.0 - miss * miss, 0.0));
        vec3 p = normalize(uCam + dir * t);
        float mu = max(dot(p, -dir), 0.0);
        float grain = uPixel * t / max(mu, 0.08);
        float time = uTime * 0.012;
        // Convection: from the great cells a twentieth of the star across down to the grains that only
        // show from close by, each size drifting its own way.
        float coarse = cells(p, 2.0, grain, vec3(time, 0.0, 0.0)) * 0.42 + cells(p, 7.0, grain, vec3(0.0, -time * 2.5, 0.0)) * 0.33
                     + cells(p, 26.0, grain, vec3(0.0, 0.0, time * 6.0)) * 0.25;
        float fine = cells(p, 95.0, grain, vec3(time * 14.0, 0.0, 0.0)) * 0.45 + cells(p, 340.0, grain, vec3(0.0, time * 40.0, 0.0)) * 0.35
                   + cells(p, 1300.0, grain, vec3(0.0, 0.0, -time * 90.0)) * 0.20;
        float boil = clamp((coarse * 0.55 + fine * 0.45 - 0.5) * 3.4 + 0.5, 0.0, 1.0);
        // From close by, the granulation itself: bright grains about a thousand kilometres across (a
        // seven-hundredth of the Sun's radius; the noise's features are a quarter of its period) parted
        // by a network of narrow dark lanes, where the noise crosses its middle. Each size fades in only
        // once its grains span several pixels: the blurred levels of the texture have no lanes to show.
        float g1 = cells(p, 180.0, grain, vec3(time * 30.0, 0.0, 0.0)), g2 = cells(p, 700.0, grain, vec3(0.0, time * 80.0, 0.0));
        float lanes = max(smoothstep(0.015, 0.08, abs(g1 - 0.5)), smoothstep(0.12, 0.3, grain * 180.0 * 4.0))
                    * max(smoothstep(0.015, 0.08, abs(g2 - 0.5)), smoothstep(0.12, 0.3, grain * 700.0 * 4.0));
        boil *= 0.35 + 0.65 * lanes;
        // The rising gas is the hottest and the whitest; between the cells it sinks, cooler and deeper
        // in colour, but still glowing: a lane between two cells is darker than a cell, not brown.
        vec3 gas = mix(uColor * uColor * 0.85, uColor, boil) * (0.50 + 0.70 * boil) + mix(uColor, vec3(1.0), 0.6) * (boil * boil * boil);
        // Spots in small groups, a dark heart in a paler ring.
        float field = cells(p, 3.0, grain, vec3(0.37) + vec3(time * 0.2)) * 0.7 + cells(p, 15.0, grain, vec3(0.11)) * 0.3;
        float spots = smoothstep(0.655, 0.675, field) * 0.5 + smoothstep(0.678, 0.70, field) * 0.38;
        gas *= mix(vec3(1.0), vec3(0.75, 0.48, 0.30), spots) * (1.0 - spots);
        // The limb is dimmer and redder than the middle of the disc: the eye looks there into the cooler
        // upper layers (the Sun's limb is at four tenths of its centre). A disc still too small and too
        // bright to be looked at is an even white.
        float limb = mix(1.0, 0.44 + 0.56 * pow(mu, 0.5), uDetail);
        vec3 col = mix(uColor, gas, uDetail) * (uSurface * limb);
        col *= mix(vec3(1.0), mix(vec3(1.0, 0.72, 0.48), vec3(1.0), smoothstep(0.0, 0.6, mu)), uDetail);
        gl_FragDepth = uNearRadii / max(t * dot(dir, uFwd), uNearRadii);
        oCol = vec4(col, cover);
    } else {
        if (cover >= 1.0) discard;
        // Height of the ray's nearest point above the surface; a ray that leaves the star behind is
        // nearest at the camera, which then sits inside the corona.
        float h = (along > 0.0 ? miss : camR) - 1.0;
        if (h > 4.0) discard;
        h = max(h, 0.0);
        vec3 q = normalize(uCam + dir * max(along, 0.0));
        float time = uTime * 0.02;
        // Streamers that reach far out over some places of the limb, and flames that lick up from it.
        float streamer = textureLod(uNoise, q * 1.1 + vec3(0.0, time * 0.2, 0.0), 0.0).r;
        float flame = textureLod(uNoise, q * 9.0 + vec3(time, -h * 3.0, 0.0), 0.0).r;
        float reach = 0.08 + 0.55 * streamer * streamer * streamer;
        float glow = 0.35 * exp(-h / 0.022) + 0.45 * exp(-h / (0.012 + 0.11 * flame * flame * flame))
                   + 0.12 * exp(-h / reach) + 0.03 / (1.0 + h * h * 16.0);
        // Half of the corona is behind a camera that looks away from the star.
        float depth = 0.5 + 0.5 * clamp(along / max(miss, 1e-3), -1.0, 1.0);
        float edge = 1.0 - smoothstep(2.5, 4.0, h);
        vec3 col = mix(uColor, vec3(1.0), 0.3) * (uDetail * glow * depth * edge * (1.0 - cover));
        // At the depth the surface pass gives a pixel it only partly covers, so the two meet there.
        float t = along - sqrt(max(1.0 - miss * miss, 0.0));
        gl_FragDepth = along > 0.0 ? uNearRadii / max(t * dot(dir, uFwd), uNearRadii) : 1.0;
        oCol = vec4(col, 1.0);
    }
})";

const char* kDotVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uPos;
uniform float uSize;
void main() {
    gl_Position = uViewProj * vec4(uPos, 1.0);
    gl_PointSize = uSize;
})";
const char* kDotFs = R"(#version 450 core
uniform vec3 uColor;
out vec4 oCol;
void main() {
    vec2 p = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(p, p);
    if (r2 > 1.0) discard;
    oCol = vec4(uColor * (1.0 - r2), 1.0);
})";

// Rings: a flat annulus in the planet's equatorial plane. Each vertex is the cosine and sine of its
// angle, and 0 on the inner edge or 1 on the outer one; the outer edge is pushed out so that its
// straight segments still enclose the circle, which the fragment shader then cuts exactly.
constexpr int kRingSegments = 512;
constexpr int kRingProfileSamples = 2048;
const char* kRingVs = R"(#version 450 core
layout(location=0) in vec3 aRing;
uniform mat4 uViewProj;
uniform vec3 uCenter, uU, uV;     // planet centre relative to the camera (km), and two axes of the ring plane
uniform float uRadius, uInner, uOuter, uEdge;
out vec2 vLocal; out vec3 vRel;
void main() {
    vLocal = aRing.xy * (aRing.z < 0.5 ? uInner : uOuter * uEdge);    // in planet radii
    vRel = uCenter + (uU * vLocal.x + uV * vLocal.y) * uRadius;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kRingFs = R"(#version 450 core
in vec2 vLocal; in vec3 vRel;
uniform sampler1D uProfile;       // colour, and optical depth in alpha, from the inner edge to the outer one
uniform vec3 uU, uV, uNormal, uSunDir, uSunColor;
uniform float uRadius, uInner, uOuter, uForward;
uniform float uClearM;            // round a camera among the rocks, the sheet gives way to them within this distance
uniform uint uSeed;
out vec4 oCol;
float hash1(uint x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return float(x) * (1.0 / 4294967295.0);
}
float vnoise(float x) {
    float i = floor(x), f = x - i;
    uint k = uint(int(i)) + uSeed;
    return mix(hash1(k), hash1(k + 1u), f * f * (3.0 - 2.0 * f)) * 2.0 - 1.0;
}
// Henyey-Greenstein phase function, 1 on average over the sphere.
float hg(float c, float g) {
    float d = 1.0 + g * g - 2.0 * g * c;
    return (1.0 - g * g) / (d * sqrt(d));
}
void main() {
    float r = length(vLocal);
    float u = (r - uInner) / (uOuter - uInner);
    if (u < 0.0 || u > 1.0) discard;
    vec4 prof = texture(uProfile, u);
    // Ringlets finer than the profile: noise at three sizes, each fading out before it gets smaller than a pixel.
    float km = r * uRadius, px = fwidth(km);
    float detail = vnoise(km / 260.0) * 0.45 * (1.0 - smoothstep(0.25, 0.8, px / 260.0))
                 + vnoise(km / 37.0) * 0.35 * (1.0 - smoothstep(0.25, 0.8, px / 37.0))
                 + vnoise(km / 5.0) * 0.25 * (1.0 - smoothstep(0.25, 0.8, px / 5.0));
    float tau = prof.a * max(1.0 + detail, 0.0);
    if (uClearM > 0.0) tau *= smoothstep(0.3 * uClearM, uClearM, length(vRel) * 1000.0);

    // Single scattering in a thin slab of particles: lit from one face, seen from either.
    vec3 toCam = normalize(-vRel);
    float cn = dot(toCam, uNormal), sn = dot(uSunDir, uNormal);
    float mu = max(abs(cn), 0.002), mu0 = max(abs(sn), 1e-4);
    float alpha = 1.0 - exp(-tau / mu);
    float scattered;
    if (cn * sn > 0.0) scattered = mu0 / (mu0 + mu) * (1.0 - exp(-tau / mu0 - tau / mu));
    else if (abs(mu - mu0) < 1e-3) scattered = tau / mu * exp(-tau / mu);
    else scattered = mu0 / (mu - mu0) * (exp(-tau / mu) - exp(-tau / mu0));
    // Large icy particles light back towards the sun; fine dust lights forwards, so a dusty ring
    // shines brightest looking towards the sun through it.
    float cosAngle = dot(-uSunDir, toCam);
    float phase = mix(0.85 * hg(cosAngle, -0.35) + 0.15 * hg(cosAngle, 0.5), 0.25 * hg(cosAngle, -0.2) + 0.75 * hg(cosAngle, 0.75), uForward);
    // The planet's shadow across the rings.
    vec3 p = uU * vLocal.x + uV * vLocal.y;
    float along = dot(p, uSunDir);
    float lit = along < 0.0 ? smoothstep(0.99, 1.01, sqrt(max(dot(p, p) - along * along, 0.0))) : 1.0;
    vec3 col = prof.rgb * (uSunColor * (0.55 * phase * scattered * lit) + vec3(0.004) * alpha);
    oCol = vec4(col, alpha);     // premultiplied: the light scattered, and how much of the background is hidden
})";

// A ringed planet too small to show its disc: a point with its rings round it, drawn as one sprite.
// The rings are worked out per pixel from the projected axes of their plane (pixels per planet radius),
// at least as large as the point stands for the planet, so a far Saturn is a little ringed point.
const char* kRingDotVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uPos;
uniform float uSize;
void main() {
    gl_Position = uViewProj * vec4(uPos, 1.0);
    gl_PointSize = uSize;
})";
const char* kRingDotFs = R"(#version 450 core
uniform sampler1D uProfile;
uniform mat2 uToPlane;            // screen pixels (x right, y up) to ring-plane coordinates in planet radii
uniform vec2 uDepth;              // how far behind the planet's centre a point of the plane is, per radius along each axis
uniform float uSize, uDisc, uInner, uOuter, uMu, uLight, uThin;
uniform vec3 uColor;              // the point's own colour
out vec4 oCol;
void main() {
    vec2 centre = (gl_PointCoord - 0.5) * uSize;
    centre.y = -centre.y;
    vec3 sum = vec3(0.0);
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) {
            vec2 q = centre + (vec2(i, j) - 1.5) * 0.25;
            float d2 = dot(q, q) / (uDisc * uDisc);
            vec3 planet = d2 < 1.0 ? uColor * (1.0 - d2) : vec3(0.0);
            vec2 ab = uToPlane * q;
            float r = length(ab), u = (r - uInner) / (uOuter - uInner);
            vec3 ring = vec3(0.0);
            float alpha = 0.0;
            if (u > 0.0 && u < 1.0) {
                vec4 prof = textureLod(uProfile, u, 3.0);
                alpha = 1.0 - exp(-prof.a / uMu);
                ring = prof.rgb * (alpha * uLight * uThin);
            }
            // The half of the rings behind the planet is hidden by it.
            bool behind = dot(ab, uDepth) > 0.0;
            sum += d2 < 1.0 ? (behind ? planet : mix(planet, ring, alpha)) : ring;
        }
    oCol = vec4(sum / 16.0, 1.0);
})";

// The rocks of the rings round a ship flying through them, made in the vertex shader from the number of
// the instance: a cell of a grid that follows the camera in the plane of the rings, and a place in it.
// A place holds a rock with a chance that grows with the optical depth of the ring there; its spot,
// height in the layer, size, shape and turn come from a hash of the cell, the place and the ring.
const char* kRockVs = R"(#version 450 core
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
uniform mat4 uViewProj;           // positions in km from the camera
uniform vec3 uU, uV, uN;          // the plane of the rings and its normal
uniform ivec2 uCamCell;           // the camera's cell along uU and uV
uniform vec2 uCamFrac;            // and where it is in that cell, metres
uniform vec2 uCamPlane;           // the camera's place in the plane, metres from the axis
uniform vec3 uCamRel;             // the camera from the planet's centre, metres
uniform float uCamHeight, uCell, uMinSize, uMaxSize, uRange, uSlab, uRadiusM, uInner, uOuter, uFill, uForward;
uniform int uGrid, uPerCell;
uniform uint uSeed;
uniform vec3 uSunDir;
uniform sampler1D uProfile;
out vec3 vNormal; out vec3 vColor; out float vLit;
uint hash(uint x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
float unit(inout uint h) { h = hash(h + 0x9e3779b9u); return float(h) * (1.0 / 4294967295.0); }
vec3 turn(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
void main() {
    int place = gl_InstanceID % uPerCell, c = gl_InstanceID / uPerCell;
    ivec2 g = ivec2(c % uGrid, c / uGrid) - uGrid / 2;
    ivec2 cell = uCamCell + g;
    uint h = hash(uint(cell.x) * 0x8da6b343u ^ hash(uint(cell.y) * 0xd8163841u ^ hash(uint(place) + uSeed)));
    vec2 local = (vec2(g) + vec2(unit(h), unit(h))) * uCell - uCamFrac;      // metres from the camera, in the plane
    float r = length(uCamPlane + local) / uRadiusM;
    float u = (r - uInner) / (uOuter - uInner);
    float tau = u > 0.0 && u < 1.0 ? textureLod(uProfile, u, 0.0).a : 0.0;
    float fill = (1.0 - exp(-1.5 * tau)) * (1.0 - 0.85 * uForward) * uFill;
    float height = ((unit(h) + unit(h) + unit(h)) / 1.5 - 1.0) * uSlab - uCamHeight;
    float size = uMinSize * pow(uMaxSize / uMinSize, pow(unit(h), 2.2));
    float dist = length(vec3(local, height));
    size *= 1.0 - smoothstep(0.55 * uRange, uRange, dist);
    if (unit(h) >= fill || size <= 0.0) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);      // no rock in this place: outside the view
        return;
    }
    vec4 q = normalize(vec4(unit(h), unit(h), unit(h), unit(h)) * 2.0 - 1.0);
    vec3 stretch = vec3(0.55 + 0.6 * unit(h), 0.45 + 0.4 * unit(h), 0.6 + 0.6 * unit(h));
    vec3 body = turn(q, aPos * stretch) * size;
    vec3 n = turn(q, normalize(aNormal / stretch));
    // The rock's own x, y, z go to uU, uN, -uV: a turn, not a mirror, so its faces keep their winding.
    vec3 rel = uU * (local.x + body.x) + uV * (local.y - body.z) + uN * (height + body.y);
    vNormal = uU * n.x - uV * n.z + uN * n.y;
    vec4 prof = textureLod(uProfile, clamp(u, 0.0, 1.0), 2.0);
    vColor = prof.rgb * (0.75 + 0.5 * unit(h));
    // In the planet's shadow?
    vec3 p = uCamRel + rel;
    float along = dot(p, uSunDir);
    vLit = along < 0.0 ? smoothstep(0.99, 1.01, length(p - uSunDir * along) / uRadiusM) : 1.0;
    gl_Position = uViewProj * vec4(rel * 0.001, 1.0);
})";
const char* kRockFs = R"(#version 450 core
in vec3 vNormal; in vec3 vColor; in float vLit;
uniform vec3 uSunDir, uSunColor, uPlanetLight;
out vec4 oCol;
void main() {
    vec3 n = normalize(vNormal);
    float sun = max(dot(n, uSunDir), 0.0) * vLit;
    // The light of the planet and of the ring around fills the shadowed sides a little.
    vec3 col = vColor * (uSunColor * (0.9 * sun) + uPlanetLight);
    oCol = vec4(col, 1.0);
})";

// A lumpy rock: an icosahedron split once, its corners pushed in and out, with flat faces.
std::vector<float> rockMesh() {
    const double t = (1.0 + std::sqrt(5.0)) / 2.0;
    std::vector<dvec3> v = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                            {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    std::vector<std::array<int, 3>> f = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
                                         {11, 10, 2}, {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8},
                                         {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    for (dvec3& p : v) p = normalize(p);
    std::vector<std::array<int, 3>> split;
    std::unordered_map<uint64_t, int> middle;
    auto mid = [&](int a, int b) {
        const uint64_t key = uint64_t(std::min(a, b)) << 32 | uint64_t(std::max(a, b));
        if (auto it = middle.find(key); it != middle.end()) return it->second;
        v.push_back(normalize(v[size_t(a)] + v[size_t(b)]));
        return middle[key] = int(v.size()) - 1;
    };
    for (const auto& tri : f) {
        const int ab = mid(tri[0], tri[1]), bc = mid(tri[1], tri[2]), ca = mid(tri[2], tri[0]);
        split.push_back({tri[0], ab, ca});
        split.push_back({tri[1], bc, ab});
        split.push_back({tri[2], ca, bc});
        split.push_back({ab, bc, ca});
    }
    for (size_t i = 0; i < v.size(); ++i) v[i] = v[i] * (0.78 + 0.34 * double(mix64(0x524F434Bull + i) >> 11) * (1.0 / 9007199254740992.0));
    std::vector<float> out;
    for (const auto& tri : split) {
        const dvec3 a = v[size_t(tri[0])], b = v[size_t(tri[1])], c = v[size_t(tri[2])];
        const dvec3 n = normalize(cross(b - a, c - a));
        for (const dvec3& p : {a, b, c}) out.insert(out.end(), {float(p.x * 0.5), float(p.y * 0.5), float(p.z * 0.5), float(n.x), float(n.y), float(n.z)});
    }
    return out;
}

struct Atmosphere {
    float color[3];
    float strength;
};
Atmosphere atmosphereOf(const Planet& p) {
    if (!p.atmosphere) return {{0, 0, 0}, 0.0f};
    switch (p.type) {
        case PlanetType::Terran:
        case PlanetType::Ocean: return {{0.30f, 0.52f, 1.0f}, 1.0f};
        case PlanetType::Desert: return {{0.85f, 0.60f, 0.42f}, 0.6f};
        case PlanetType::Lava: return {{0.62f, 0.30f, 0.20f}, 0.7f};
        case PlanetType::Ice: return {{0.60f, 0.76f, 0.96f}, 0.5f};
        case PlanetType::GasGiant: return {{0.85f, 0.72f, 0.55f}, 0.8f};
        case PlanetType::IceGiant: return {{0.50f, 0.76f, 0.96f}, 0.8f};
        default: return {{0, 0, 0}, 0.0f};
    }
}
void planetDotColor(PlanetType t, float rgb[3]) {
    static const float colors[8][3] = {{1.0f, 0.45f, 0.2f}, {0.6f, 0.6f, 0.6f}, {0.9f, 0.7f, 0.45f}, {0.4f, 0.75f, 1.0f},
                                       {0.3f, 0.55f, 1.0f}, {0.85f, 0.93f, 1.0f}, {0.95f, 0.8f, 0.6f}, {0.55f, 0.85f, 1.0f}};
    for (int i = 0; i < 3; ++i) rgb[i] = colors[int(t)][i];
}

}  // namespace

size_t PlanetRenderer::ChunkKeyHash::operator()(const ChunkKey& k) const {
    return size_t(hashCombine(uint64_t(k.planet), uint64_t(k.face), uint64_t(k.level), uint64_t(k.i), uint64_t(k.j)));
}

PlanetRenderer::PlanetRenderer(JobSystem& jobs) : jobs_(jobs) {
    const std::string terrainFs = std::string(kTerrainFsHead) + kPbrGlsl + kAtmosphereGlsl + kSunShadowGlsl + kTerrainFsBody;
    const std::string skyFs = std::string(kSkyFsHead) + kAtmosphereGlsl + kSkyFsBody;
    terrainProgram_ = makeProgram("terrain", kTerrainVs, terrainFs.c_str());
    skyProgram_ = makeProgram("sky", kSkyVs, skyFs.c_str());
    auroraProgram_ = makeProgram("aurora", kSkyVs, kAuroraFs);
    starProgram_ = makeProgram("star", kSkyVs, kStarFs);
    dotProgram_ = makeProgram("dot", kDotVs, kDotFs);
    ringProgram_ = makeProgram("ring", kRingVs, kRingFs);
    ringDotProgram_ = makeProgram("ring dot", kRingDotVs, kRingDotFs);
    rockProgram_ = makeProgram("ring rocks", kRockVs, kRockFs);
    plumeProgram_ = makeProgram("volcano plume", kPlumeVs, kPlumeFs);
    noise_ = makeNoiseTexture3D();
    ground_ = makeGroundTextures();

    std::vector<uint32_t> idx = chunkIndices();
    chunkIndexCount_ = GLsizei(idx.size());
    glGenBuffers(1, &chunkIbo_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, chunkIbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * sizeof(uint32_t)), idx.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    glGenVertexArrays(1, &emptyVao_);

    {
        std::vector<float> ring;
        for (int s = 0; s <= kRingSegments; ++s) {
            const double a = 2.0 * kPi * s / kRingSegments;
            for (float edge : {0.0f, 1.0f}) ring.insert(ring.end(), {float(std::cos(a)), float(std::sin(a)), edge});
        }
        glGenVertexArrays(1, &ringVao_);
        glGenBuffers(1, &ringVbo_);
        glBindVertexArray(ringVao_);
        glBindBuffer(GL_ARRAY_BUFFER, ringVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(ring.size() * sizeof(float)), ring.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);
    }
    {
        const std::vector<float> rock = rockMesh();
        rockVertexCount_ = GLsizei(rock.size() / 6);
        glGenVertexArrays(1, &rockVao_);
        glGenBuffers(1, &rockVbo_);
        glBindVertexArray(rockVao_);
        glBindBuffer(GL_ARRAY_BUFFER, rockVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(rock.size() * sizeof(float)), rock.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
    }
    glBindVertexArray(0);
}

PlanetRenderer::~PlanetRenderer() {
    clearChunks();
    for (const ChunkBuffers& b : pool_) {
        glDeleteBuffers(1, &b.vbo);
        glDeleteVertexArrays(1, &b.vao);
    }
    glDeleteBuffers(1, &chunkIbo_);
    glDeleteTextures(1, &noise_);
    glDeleteTextures(1, &ground_.albedo);
    glDeleteTextures(1, &ground_.normal);
    glDeleteVertexArrays(1, &emptyVao_);
    glDeleteProgram(terrainProgram_);
    glDeleteProgram(skyProgram_);
    glDeleteProgram(auroraProgram_);
    glDeleteProgram(starProgram_);
    glDeleteProgram(dotProgram_);
    glDeleteProgram(ringProgram_);
    glDeleteProgram(ringDotProgram_);
    glDeleteProgram(rockProgram_);
    glDeleteProgram(plumeProgram_);
    glDeleteBuffers(1, &rockVbo_);
    glDeleteVertexArrays(1, &rockVao_);
    glDeleteBuffers(1, &ringVbo_);
    glDeleteVertexArrays(1, &ringVao_);
    clearRingTextures();
}

void PlanetRenderer::clearRingTextures() {
    for (GLuint t : ringTex_)
        if (t) glDeleteTextures(1, &t);
    ringTex_.clear();
}

void PlanetRenderer::recycle(Chunk& chunk) {
    pool_.push_back({chunk.vao, chunk.vbo});
    chunk.vao = chunk.vbo = 0;
}

void PlanetRenderer::trimPool() {
    for (int n = 0; n < 16 && pool_.size() > kPoolSize; ++n) {
        glDeleteBuffers(1, &pool_.back().vbo);
        glDeleteVertexArrays(1, &pool_.back().vao);
        pool_.pop_back();
    }
}

void PlanetRenderer::clearChunks() {
    for (auto& [key, chunk] : chunks_) recycle(chunk);
    chunks_.clear();
    pending_.clear();
}

void PlanetRenderer::setSystem(const StarSystem* system) {
    clearChunks();
    ++generation_;   // results of jobs still running for the old system are ignored
    terrains_.clear();
    clearRingTextures();
    hasSystem_ = system != nullptr;
    if (!system) return;
    system_ = *system;
    for (const Planet& p : system_.planets) {
        terrains_.push_back(std::make_shared<Terrain>(p));
        // Its rivers, settlements and vista take up to a second the first time they are asked for: worked out
        // here in the background, so that the picture does not freeze on the way to it.
        if (terrains_.back()->solid())
            jobs_.submit([later = std::weak_ptr<const Terrain>(terrains_.back())] {
                if (const auto terrain = later.lock()) terrain->vista();
            });
        GLuint tex = 0;
        if (p.rings.present()) {
            // The radial profile of the rings, with its mipmaps for when they are seen from far.
            const std::vector<float> profile = ringProfile(p.rings, kRingProfileSamples);
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_1D, tex);
            glTexImage1D(GL_TEXTURE_1D, 0, GL_RGBA16F, kRingProfileSamples, 0, GL_RGBA, GL_FLOAT, profile.data());
            glGenerateMipmap(GL_TEXTURE_1D);
            glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_1D, 0);
        }
        ringTex_.push_back(tex);
    }
    setClock(clock_);
}

void PlanetRenderer::setClock(double clock) {
    clock_ = clock;
    spins_.clear();
    if (!hasSystem_) return;
    for (const Planet& p : system_.planets) spins_.push_back(planetSpin(p, clock_));
}

void PlanetRenderer::setWaterLights(int planet, WaterLights lights) {
    lightsPlanet_ = planet;
    waterLights_ = std::move(lights);
}

const Terrain* PlanetRenderer::terrain(int planet) const {
    return hasSystem_ && planet >= 0 && size_t(planet) < terrains_.size() ? terrains_[size_t(planet)].get() : nullptr;
}

Quat PlanetRenderer::spin(int planet) const {
    return hasSystem_ && planet >= 0 && size_t(planet) < spins_.size() ? spins_[size_t(planet)] : Quat();
}

SpunTerrain PlanetRenderer::ground(int planet) const { return {terrain(planet), spin(planet)}; }

double PlanetRenderer::altitude(int planet, const dvec3& posKm) const {
    const Terrain* t = terrain(planet);
    if (!t) return 1e30;
    dvec3 rel = posKm - system_.planets[size_t(planet)].posKm;
    double r = length(rel);
    if (r > t->radiusKm() + 200.0) return r - t->radiusKm();
    return r - (t->radiusKm() + t->surfaceHeight(spins_[size_t(planet)].conjugate().rotate(rel / r)));
}

bool PlanetRenderer::idle() const {
    if (!pending_.empty()) return false;
    std::lock_guard<std::mutex> lock(shared_->mutex);
    return shared_->done.empty();
}

void PlanetRenderer::pump() {
    collectResults();
    evict();
}

PlanetRenderer::Chunk* PlanetRenderer::lookup(const ChunkKey& key) {
    auto it = chunks_.find(key);
    if (it == chunks_.end()) return nullptr;
    it->second.lastUsed = frame_;
    return &it->second;
}

void PlanetRenderer::request(const ChunkKey& key, bool first) {
    // The chunks under the camera go past the limit, and before the others: until they come, a
    // coarser one is drawn there, which may stand over the eyes.
    if (pending_.count(key) || (pending_.size() >= kMaxPendingChunks && !first)) return;
    pending_.insert(key);
    auto job = [shared = shared_, terrain = terrains_[size_t(key.planet)], key, generation = generation_, first] {
        Result r{generation, key, buildChunk(*terrain, key.face, key.level, key.i, key.j)};
        std::lock_guard<std::mutex> lock(shared->mutex);
        if (first) shared->done.insert(shared->done.begin(), std::move(r));
        else shared->done.push_back(std::move(r));
    };
    if (first) jobs_.submitFirst(std::move(job));
    else jobs_.submit(std::move(job));
}

bool PlanetRenderer::underCamera(const ChunkKey& key) const {
    if (key.planet != nadir_.planet || key.face != nadir_.face) return false;
    const double cells = double(1 << key.level);
    const double i = (nadir_.u + 1.0) * 0.5 * cells, j = (nadir_.v + 1.0) * 0.5 * cells;
    return i >= double(key.i) && i <= double(key.i + 1) && j >= double(key.j) && j <= double(key.j + 1);
}

void PlanetRenderer::refineUnderCamera(int index, const Terrain& terrain, double altKm) {
    // The ground under the camera is drawn from the line of chunks that holds the eye's place, from
    // its face down to the finest level. A chunk's key comes from the eye's place alone, not from the
    // chunk above it, so the whole line can be asked for at once and built in parallel, ahead of every
    // other chunk: the ground under the eye is fine within a few frames. Walked a level per frame as
    // select() does for what it passes through, a coarse one stands over the eyes for seconds on a
    // busy machine, and the camera rises over it (Game::render): an aerial view of where the walker
    // stands. Only the levels the split would ask for are worked out: a chunk splits when the camera
    // comes within eight of its radii, about six of a cell's edge, so above that height the chunk is
    // drawn as it stands, however fine its children would be.
    const int face = nadir_.face;
    ChunkKey key{index, face, 0, 0, 0};
    for (int level = 0; level < terrain.maxLevel(); ++level) {
        const double edgeKm = 2.0 * terrain.radiusKm() / double(int64_t(1) << level);
        if (altKm > 6.0 * edgeKm) break;
        if (!chunks_.count(key)) request(key, true);
        for (int n = 0; n < 4; ++n) {
            const ChunkKey kid{index, face, level + 1, key.i * 2 + (n & 1), key.j * 2 + (n >> 1)};
            if (!chunks_.count(kid)) request(kid, true);
        }
        const int64_t cells = int64_t(1) << (level + 1);
        key = {index, face, level + 1, int(std::clamp(int64_t((nadir_.u + 1.0) * 0.5 * double(cells)), int64_t(0), cells - 1)),
               int(std::clamp(int64_t((nadir_.v + 1.0) * 0.5 * double(cells)), int64_t(0), cells - 1))};
    }
}

double PlanetRenderer::drawnAboveKm(int planet, const dvec3& posKm) const {
    const Terrain* t = terrain(planet);
    if (!t || !t->solid()) return 0.0;
    // The chunks drawn under the point, as select() chooses them, from a face down.
    const dvec3 rel = spins_[size_t(planet)].conjugate().rotate(posKm - system_.planets[size_t(planet)].posKm);
    const dvec3 dir = normalize(rel);
    double u, v;
    const int face = cubePlace(dir, u, v);
    ChunkKey key{planet, face, 0, 0, 0};
    auto it = chunks_.find(key);
    if (it == chunks_.end()) return 0.0;
    while (key.level < t->maxLevel() && length(it->second.center - rel) < it->second.radius * kSplitFactor) {
        bool ready = true;
        for (int n = 0; n < 4 && ready; ++n) ready = chunks_.count({planet, face, key.level + 1, key.i * 2 + (n & 1), key.j * 2 + (n >> 1)}) > 0;
        if (!ready) break;
        const int64_t cells = int64_t(1) << (key.level + 1);
        key = {planet, face, key.level + 1, int(std::clamp(int64_t((u + 1.0) * 0.5 * double(cells)), int64_t(0), cells - 1)),
               int(std::clamp(int64_t((v + 1.0) * 0.5 * double(cells)), int64_t(0), cells - 1))};
        it = chunks_.find(key);
    }
    if (key.level >= t->maxLevel()) return 0.0;
    return std::max(meshHeight(*t, key.level, dir) - t->surfaceHeight(dir), 0.0);
}

void PlanetRenderer::collectResults() {
    std::vector<Result> done;
    {
        std::lock_guard<std::mutex> lock(shared_->mutex);
        if (shared_->done.size() <= kMaxUploadsPerFrame) {
            done.swap(shared_->done);
        } else {
            done.assign(std::make_move_iterator(shared_->done.begin()),
                        std::make_move_iterator(shared_->done.begin() + kMaxUploadsPerFrame));
            shared_->done.erase(shared_->done.begin(), shared_->done.begin() + kMaxUploadsPerFrame);
        }
    }
    const auto start = std::chrono::steady_clock::now();
    size_t used = 0;
    for (; used < done.size(); ++used) {
        // Past the frame's budget the rest wait for the next frame (at least two go each frame).
        if (used >= 2 && std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > kUploadBudgetMs) break;
        Result& r = done[used];
        if (r.generation != generation_) continue;
        pending_.erase(r.key);
        Chunk c;
        c.center = r.mesh.center;
        c.radius = r.mesh.radius;
        c.lastUsed = frame_;
        const GLsizeiptr bytes = GLsizeiptr(r.mesh.vertices.size() * sizeof(ChunkVertex));
        if (!pool_.empty() && bytes == GLsizeiptr(kChunkGrid * kChunkGrid * sizeof(ChunkVertex))) {
            c.vao = pool_.back().vao;
            c.vbo = pool_.back().vbo;
            pool_.pop_back();
            glNamedBufferSubData(c.vbo, 0, bytes, r.mesh.vertices.data());
        } else {
            glGenVertexArrays(1, &c.vao);
            glGenBuffers(1, &c.vbo);
            glBindVertexArray(c.vao);
            glBindBuffer(GL_ARRAY_BUFFER, c.vbo);
            glBufferData(GL_ARRAY_BUFFER, bytes, r.mesh.vertices.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, chunkIbo_);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, px)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 4, GL_INT_2_10_10_10_REV, GL_TRUE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, normal)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, r)));
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, height)));
            glEnableVertexAttribArray(4);
            glVertexAttribPointer(4, 1, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, parentSlope)));
            glEnableVertexAttribArray(5);
            glVertexAttribPointer(5, 3, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, dry)));
            glEnableVertexAttribArray(6);
            glVertexAttribPointer(6, 1, GL_FLOAT, GL_FALSE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, water)));
            glBindVertexArray(0);
        }
        if (auto it = chunks_.find(r.key); it != chunks_.end()) recycle(it->second);
        chunks_.insert_or_assign(r.key, c);
    }
    if (used < done.size()) {
        // Back to the front of the queue, in their order.
        std::lock_guard<std::mutex> lock(shared_->mutex);
        shared_->done.insert(shared_->done.begin(), std::make_move_iterator(done.begin() + ptrdiff_t(used)), std::make_move_iterator(done.end()));
    }
    trimPool();
}

void PlanetRenderer::evict() {
    if (chunks_.size() <= kChunkCacheSize) return;
    for (auto it = chunks_.begin(); it != chunks_.end();) {
        if (it->second.lastUsed + 240 < frame_) {
            recycle(it->second);
            it = chunks_.erase(it);
        } else {
            ++it;
        }
    }
}

// Returns false when this chunk is not available yet, so the caller must draw its own mesh instead.
bool PlanetRenderer::select(const ChunkKey& key, const Terrain& terrain, const dvec3& camRel, const FrameView& view,
                            double horizonAngle, std::vector<const Chunk*>& out) {
    Chunk* chunk = lookup(key);
    if (!chunk) {
        request(key);
        return false;
    }
    const dvec3 rel = chunk->center - camRel;
    const double dist = length(rel);

    if (key.level >= 1) {
        // Hidden behind the horizon?
        double cosAngle = dot(normalize(chunk->center), normalize(camRel));
        double angle = std::acos(clampd(cosAngle, -1.0, 1.0));
        if (angle > horizonAngle + chunk->radius / terrain.radiusKm()) return true;
        // Outside the view frustum?
        double z = dot(rel, view.basis.fwd), x = dot(rel, view.basis.right), y = dot(rel, view.basis.up);
        double tx = view.tanHalfFovY * view.aspect, ty = view.tanHalfFovY;
        if (z < -chunk->radius) return true;
        if (std::fabs(x) - z * tx > chunk->radius * std::sqrt(1 + tx * tx)) return true;
        if (std::fabs(y) - z * ty > chunk->radius * std::sqrt(1 + ty * ty)) return true;
    }

    if (key.level < terrain.maxLevel() && dist < chunk->radius * kSplitFactor) {
        ChunkKey kids[4];
        bool ready = true;
        // Those under the camera before the others: all four, for none replaces its parent without the rest.
        const bool under = underCamera(key);
        for (int n = 0; n < 4; ++n) {
            kids[n] = {key.planet, key.face, key.level + 1, key.i * 2 + (n & 1), key.j * 2 + (n >> 1)};
            if (!lookup(kids[n])) {
                request(kids[n], under);
                ready = false;
            }
        }
        if (ready) {
            for (const ChunkKey& kid : kids) select(kid, terrain, camRel, view, horizonAngle, out);
            return true;
        }
    }
    out.push_back(chunk);
    return true;
}

void PlanetRenderer::drawPlanet(int index, const FrameView& systemView) {
    const Planet& planet = system_.planets[size_t(index)];
    const Terrain& terrain = *terrains_[size_t(index)];
    const dvec3 systemCenter = planet.posKm - systemView.camKm;   // planet centre relative to the camera
    const double camR = length(systemCenter);
    const double radius = planet.radiusKm;
    const double pixels = radius / camR * systemView.pixelsPerRadian;

    if (pixels < 1.5) {
        float rgb[3];
        planetDotColor(planet.type, rgb);
        if (planet.rings.present() && ringTex_[size_t(index)]) {
            drawRingDot(index, systemView, rgb);
            return;
        }
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glUseProgram(dotProgram_);
        setMat4(dotProgram_, "uViewProj", systemView.viewProj);
        setVec3(dotProgram_, "uPos", systemCenter);
        setFloat(dotProgram_, "uSize", 3.5);
        glUniform3f(glGetUniformLocation(dotProgram_, "uColor"), rgb[0] * 0.7f, rgb[1] * 0.7f, rgb[2] * 0.7f);
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_POINTS, 0, 1);
        return;
    }

    // The planet turns: from here on everything is worked out in its own frame, in which its ground
    // stands still. The camera and the sun are taken into that frame; a point of it reaches the
    // screen through the planet's spin, then the view.
    const Quat spin = spins_[size_t(index)], unspin = spin.conjugate();
    FrameView view = systemView;
    view.basis = {unspin.rotate(systemView.basis.right), unspin.rotate(systemView.basis.up), unspin.rotate(systemView.basis.fwd)};
    const dvec3 spinAxes[3] = {spin.rotate({1, 0, 0}), spin.rotate({0, 1, 0}), spin.rotate({0, 0, 1})};
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 4; ++r)
            view.viewProj.m[c * 4 + r] = float(double(systemView.viewProj.m[r]) * spinAxes[c].x + double(systemView.viewProj.m[4 + r]) * spinAxes[c].y +
                                               double(systemView.viewProj.m[8 + r]) * spinAxes[c].z);
    const dvec3 center = unspin.rotate(systemCenter);
    const dvec3 camRel = -center;                        // camera relative to the planet centre

    const Atmosphere atm = atmosphereOf(planet);
    const double shell = radius * 0.014;
    const double ground = terrain.solid() ? radius - 8.0 : radius;
    const double atmR = radius + shell;
    const dvec3 up = camRel / camR;
    const dvec3 sunDir = unspin.rotate(normalize(-planet.posKm));
    float sunRgb[3];
    temperatureToRgb(system_.star.temp, sunRgb);
    auto setAtmosphere = [&](GLuint prog) {
        setVec3(prog, "uPlanetUp", up);
        setVec3(prog, "uSunDir", sunDir);
        glUniform3f(glGetUniformLocation(prog, "uAtmColor"), atm.color[0], atm.color[1], atm.color[2]);
        glUniform3f(glGetUniformLocation(prog, "uSunTint"), 0.6f + 0.4f * sunRgb[0], 0.6f + 0.4f * sunRgb[1], 0.6f + 0.4f * sunRgb[2]);
        setFloat(prog, "uCamR", camR);
        setFloat(prog, "uCAtm", (camR - atmR) * (camR + atmR));
        setFloat(prog, "uCGround", std::max((camR - ground) * (camR + ground), 1e-6));
        setFloat(prog, "uAlt", std::max(camR - radius, 0.0));
        setFloat(prog, "uPlanetR", radius);
        setFloat(prog, "uShell", shell);
        setFloat(prog, "uAtmStrength", atm.strength);
    };

    const double clouds = planet.type == PlanetType::Terran || planet.type == PlanetType::Ocean ? 1.0 : 0.0;
    Rng seedRng(planet.seed);
    const float seed[3] = {float(seedRng.uniform()), float(seedRng.uniform()), float(seedRng.uniform())};
    if (atm.strength > 0.0f) {
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(skyProgram_);
        setAtmosphere(skyProgram_);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_3D, noise_);
        setInt(skyProgram_, "uNoise", 0);
        glUniform3f(glGetUniformLocation(skyProgram_, "uSeed"), seed[0], seed[1], seed[2]);
        glUniform3f(glGetUniformLocation(skyProgram_, "uSunColor"), 0.6f + 0.4f * sunRgb[0], 0.6f + 0.4f * sunRgb[1], 0.6f + 0.4f * sunRgb[2]);
        setFloat(skyProgram_, "uTime", view.time);
        setFloat(skyProgram_, "uClouds", clouds);
        setVec3(skyProgram_, "uRight", view.basis.right);
        setVec3(skyProgram_, "uUp", view.basis.up);
        setVec3(skyProgram_, "uFwd", view.basis.fwd);
        glUniform2f(glGetUniformLocation(skyProgram_, "uTan"), float(view.tanHalfFovY * view.aspect), float(view.tanHalfFovY));
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    // Horizon: how far around the planet the camera can see, mountains included.
    const double low = radius - kTerrainRelief;
    const double horizon = std::acos(clampd(low / std::max(camR, low), -1.0, 1.0)) + std::acos(low / (radius + kTerrainRelief));
    std::vector<const Chunk*> visible;
    nadir_.planet = index;
    nadir_.face = cubePlace(normalize(camRel), nadir_.u, nadir_.v);
    // Near the ground the line of chunks under the eye goes to the front of the queue all at once, so
    // the ground the eye stands on is fine within a few frames and the camera need not rise over a
    // coarse one standing above it (see refineUnderCamera).
    if (terrain.solid()) {
        const double altKm = camR - terrain.radiusKm() - terrain.surfaceHeight(normalize(camRel));
        if (altKm < 2.0) refineUnderCamera(index, terrain, altKm);
    }
    for (int face = 0; face < 6; ++face) select({index, face, 0, 0, 0}, terrain, camRel, view, horizon, visible);
    // Near to far, so that the depth test rejects the hidden ground before it is shaded: near the
    // surface the hills and the skirts of the chunks would otherwise shade most pixels several times.
    std::sort(visible.begin(), visible.end(), [&](const Chunk* a, const Chunk* b) {
        const dvec3 ra = center + a->center, rb = center + b->center;
        return dot(ra, ra) < dot(rb, rb);
    });

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUseProgram(terrainProgram_);
    setMat4(terrainProgram_, "uViewProj", view.viewProj);
    bindSunShadows(terrainProgram_, dvec3(0, 0, 0), dvec3(1, 0, 0), dvec3(0, 1, 0), dvec3(0, 0, 1));
    {
        // The shadow maps are read with points of the system frame.
        const float m[9] = {float(spinAxes[0].x), float(spinAxes[0].y), float(spinAxes[0].z), float(spinAxes[1].x), float(spinAxes[1].y),
                            float(spinAxes[1].z), float(spinAxes[2].x), float(spinAxes[2].y), float(spinAxes[2].z)};
        glUniformMatrix3fv(glGetUniformLocation(terrainProgram_, "uSpin"), 1, GL_FALSE, m);
    }
    setAtmosphere(terrainProgram_);
    // Night moonlight direction: pick the brightest companion planet above the horizon, else opposite the sun.
    dvec3 moonDir = -sunDir;
    double bestMoonScore = 0.0;
    for (size_t j = 0; j < system_.planets.size(); ++j) {
        if (int(j) == index) continue;
        const dvec3 relP = system_.planets[j].posKm - planet.posKm;
        const double dP = length(relP);
        if (dP < 1.0) continue;
        const dvec3 dirP = unspin.rotate(relP / dP);
        const double elev = dot(dirP, up);
        if (elev <= 0.04) continue;
        const double score = (system_.planets[j].radiusKm / dP) * (0.3 + 0.7 * std::max(dot(dirP, view.basis.fwd), 0.0));
        if (score > bestMoonScore) {
            bestMoonScore = score;
            moonDir = dirP;
        }
    }
    setVec3(terrainProgram_, "uMoonDir", moonDir);
    glUniform3f(glGetUniformLocation(terrainProgram_, "uSunColor"), 0.6f + 0.4f * sunRgb[0], 0.6f + 0.4f * sunRgb[1], 0.6f + 0.4f * sunRgb[2]);
    setFloat(terrainProgram_, "uEmissive", planet.type == PlanetType::Lava ? 1.0 : 0.0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(terrainProgram_, "uNoise", 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, ground_.albedo);
    setInt(terrainProgram_, "uGroundAlbedo", 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, ground_.normal);
    setInt(terrainProgram_, "uGroundNormal", 2);
    glActiveTexture(GL_TEXTURE0);
    {
        // The planet's four materials: main ground, rock, secondary ground, snow.
        int layers[4] = {kRegolith, kRock, kRegolith, kRegolith};
        switch (planet.type) {
            case PlanetType::Terran:
            case PlanetType::Ocean: layers[0] = kGrass; layers[2] = kSand; layers[3] = kSnow; break;
            case PlanetType::Desert: layers[0] = kSand; layers[2] = kRegolith; layers[3] = kSnow; break;
            case PlanetType::Ice: layers[0] = kSnow; layers[2] = kRegolith; layers[3] = kSnow; break;
            case PlanetType::Lava: layers[0] = kBasalt; layers[2] = kBasalt; layers[3] = kBasalt; break;
            default: break;
        }
        glUniform4iv(glGetUniformLocation(terrainProgram_, "uLayers"), 1, layers);
    }
    setInt(terrainProgram_, "uGiant", terrain.solid() ? 0 : 1);
    setVec3(terrainProgram_, "uAxis", dvec3(0, 1, 0));   // the pole, in the planet's own frame
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_1D, ringTex_[size_t(index)]);
    setInt(terrainProgram_, "uRingProfile", 3);
    glActiveTexture(GL_TEXTURE0);
    setFloat(terrainProgram_, "uRingInner", planet.rings.present() ? planet.rings.innerRadii * radius : 0.0);
    setFloat(terrainProgram_, "uRingOuter", planet.rings.present() ? planet.rings.outerRadii * radius : 0.0);
    setFloat(terrainProgram_, "uTime", view.time);
    setFloat(terrainProgram_, "uClouds", clouds);
    {
        // The lamps by the water, turned into the planet's frame with the rest, and the decks over it.
        const std::vector<WaterLight>& lights = waterLights_.lights;
        const std::vector<WaterDeck>& decks = waterLights_.decks;
        const int count = index == lightsPlanet_ ? int(std::min(lights.size(), size_t(kMaxWaterLights))) : 0;
        const int deckCount = count > 0 ? int(std::min(decks.size(), size_t(kMaxWaterDecks))) : 0;
        float at[kMaxWaterLights * 3], to[kMaxWaterLights * 3], rgb[kMaxWaterLights * 3];
        int deckOf[kMaxWaterLights], decksOf[kMaxWaterLights];
        float deck[kMaxWaterDecks * 9];
        auto put = [](float* out, const dvec3& v) { out[0] = float(v.x), out[1] = float(v.y), out[2] = float(v.z); };
        for (int i = 0; i < count; ++i) {
            const WaterLight& l = lights[size_t(i)];
            put(at + i * 3, unspin.rotate(l.relKm));
            put(to + i * 3, unspin.rotate(l.toKm));
            for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = l.rgb[c];
            const bool held = l.deck >= 0 && l.deck + l.decks <= deckCount;
            deckOf[i] = held ? l.deck : -1;
            decksOf[i] = held ? l.decks : 0;
        }
        for (int i = 0; i < deckCount; ++i) {
            const WaterDeck& d = decks[size_t(i)];
            put(deck + i * 9, unspin.rotate(d.centreKm));
            put(deck + i * 9 + 3, unspin.rotate(d.halfAlong));
            put(deck + i * 9 + 6, unspin.rotate(d.halfAcross));
        }
        setInt(terrainProgram_, "uLamps", count);
        if (count > 0) {
            glUniform3fv(glGetUniformLocation(terrainProgram_, "uLampAt"), count, at);
            glUniform3fv(glGetUniformLocation(terrainProgram_, "uLampTo"), count, to);
            glUniform3fv(glGetUniformLocation(terrainProgram_, "uLampRgb"), count, rgb);
            glUniform1iv(glGetUniformLocation(terrainProgram_, "uLampDeck"), count, deckOf);
            glUniform1iv(glGetUniformLocation(terrainProgram_, "uLampDecks"), count, decksOf);
            if (deckCount > 0) glUniform3fv(glGetUniformLocation(terrainProgram_, "uDeck"), deckCount * 3, deck);
        }
    }
    glUniform3f(glGetUniformLocation(terrainProgram_, "uSeed"), seed[0], seed[1], seed[2]);
    {
        const Terrain::SurfaceLayers l = terrain.layers();
        auto rgb = [&](const char* name, const float c[3]) { glUniform3fv(glGetUniformLocation(terrainProgram_, name), 1, c); };
        setInt(terrainProgram_, "uSea", l.sea ? 1 : 0);
        setInt(terrainProgram_, "uMottledSea", l.mottledSea ? 1 : 0);
        setInt(terrainProgram_, "uShoreMaterial", l.shoreIsMaterial ? 1 : 0);
        setInt(terrainProgram_, "uRockColored", l.rockColored ? 1 : 0);
        rgb("uShallow", l.shallow);
        rgb("uDeep", l.deep);
        rgb("uShore", l.shore);
        rgb("uRock", l.rock);
        rgb("uSnow", l.snow);
        rgb("uTint", l.tint);
        setFloat(terrainProgram_, "uDeepKm", l.deepKm);
        setFloat(terrainProgram_, "uSeaIce", l.seaIceLatitude);
        setFloat(terrainProgram_, "uShoreKm", l.shoreKm);
        setFloat(terrainProgram_, "uPolarSnow", l.polarSnowLatitude);
        glUniform3f(glGetUniformLocation(terrainProgram_, "uRockSlope"), l.rockSlope[0], l.rockSlope[1], l.rockSlopeShare);
        glUniform2fv(glGetUniformLocation(terrainProgram_, "uRockHeight"), 1, l.rockHeightKm);
        glUniform2fv(glGetUniformLocation(terrainProgram_, "uFlats"), 1, l.flatsNoise);
        setFloat(terrainProgram_, "uStrata", l.strata);
        glUniform3f(glGetUniformLocation(terrainProgram_, "uSnowLine"), l.snowLineKm, l.snowLineLatitude, l.snowWidthKm);
        setFloat(terrainProgram_, "uDetailKm", l.detailKm);
        // A chunk is split when nearer than kSplitFactor of its bounding radii (about 0.83 of its edge),
        // so the spacing of the vertices seen at a distance d lies between d / 212 and d / 425.
        setFloat(terrainProgram_, "uMeshSpacing", 1.0 / (kSplitFactor * 0.83 * kChunkQuads * std::sqrt(2.0)));
        setFloat(terrainProgram_, "uPixelSize", 1.0 / view.pixelsPerRadian);
    }
    const GLint offsetLoc = glGetUniformLocation(terrainProgram_, "uOffset");
    const GLint detailLoc = glGetUniformLocation(terrainProgram_, "uDetailTile");
    const GLint tileLoc[3] = {glGetUniformLocation(terrainProgram_, "uTile0"), glGetUniformLocation(terrainProgram_, "uTile1"),
                              glGetUniformLocation(terrainProgram_, "uTile2")};
    const double tileKm[3] = {0.016, 0.45, 14.0};
    for (const Chunk* c : visible) {
        dvec3 off = center + c->center;
        glUniform3f(offsetLoc, float(off.x), float(off.y), float(off.z));
        for (int t = 0; t < 3; ++t) {
            auto frac = [&](double v) { return float(v / tileKm[t] - std::floor(v / tileKm[t])); };
            glUniform3f(tileLoc[t], frac(c->center.x), frac(c->center.y), frac(c->center.z));
        }
        setFloat(terrainProgram_, "uMorph", 1.0 / (2.0 * kSplitFactor * c->radius));
        float detail[kDetailOctaves * 3];
        for (int o = 0; o < kDetailOctaves; ++o) {
            const double scale = 0.25 / (kDetailBaseKm * std::ldexp(1.0, o));
            for (int a = 0; a < 3; ++a) {
                const double v = (a == 0 ? c->center.x : a == 1 ? c->center.y : c->center.z) * scale;
                detail[o * 3 + a] = float(v - std::floor(v));
            }
        }
        glUniform3fv(detailLoc, kDetailOctaves, detail);
        glBindVertexArray(c->vao);
        glDrawElements(GL_TRIANGLES, chunkIndexCount_, GL_UNSIGNED_INT, nullptr);
    }
    glBindVertexArray(0);

    // Polar Auroras (Aurora Borealis / Australis): volumetric plasma curtains hugging the upper
    // atmosphere around the magnetic poles of magnetized Terran, Ocean, and Ice worlds.
    const bool hasAurora = atm.strength > 0.0f && pixels > 18.0 &&
                           (planet.type == PlanetType::Terran || planet.type == PlanetType::Ocean || planet.type == PlanetType::Ice);
    if (hasAurora) {
        Rng auroraRng(planet.seed ^ 0x4155524F5241ull);
        const double tilt = (10.0 + 6.0 * auroraRng.uniform()) * (kPi / 180.0);
        const double az = auroraRng.uniform() * 2.0 * kPi;
        const dvec3 magAxis = normalize(dvec3(std::sin(tilt) * std::cos(az), std::cos(tilt), std::sin(tilt) * std::sin(az)));
        const double strength = (0.95 + 0.35 * auroraRng.uniform()) * (planet.type == PlanetType::Ice ? 1.15 : 1.0);
        const double rBase = radius * 1.012;
        const double rTop = radius * 1.052;
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GREATER);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glUseProgram(auroraProgram_);
        setVec3(auroraProgram_, "uRight", view.basis.right);
        setVec3(auroraProgram_, "uUp", view.basis.up);
        setVec3(auroraProgram_, "uFwd", view.basis.fwd);
        glUniform2f(glGetUniformLocation(auroraProgram_, "uTan"), float(view.tanHalfFovY * view.aspect), float(view.tanHalfFovY));
        setVec3(auroraProgram_, "uPlanetUp", up);
        setVec3(auroraProgram_, "uSunDir", sunDir);
        setVec3(auroraProgram_, "uMagAxis", magAxis);
        glUniform3f(glGetUniformLocation(auroraProgram_, "uSeed"), seed[0], seed[1], seed[2]);
        setFloat(auroraProgram_, "uCamR", camR);
        setFloat(auroraProgram_, "uPlanetR", radius);
        setFloat(auroraProgram_, "uRBase", rBase);
        setFloat(auroraProgram_, "uRTop", rTop);
        setFloat(auroraProgram_, "uCBase", (camR - rBase) * (camR + rBase));
        setFloat(auroraProgram_, "uCTop", (camR - rTop) * (camR + rTop));
        setFloat(auroraProgram_, "uCPlanet", std::max((camR - ground) * (camR + ground), 1e-6));
        setFloat(auroraProgram_, "uNearKm", double(view.viewProj.m[14]));
        setFloat(auroraProgram_, "uTime", view.time);
        setFloat(auroraProgram_, "uAuroraStrength", strength);
        setFloat(auroraProgram_, "uClouds", clouds);
        setFloat(auroraProgram_, "uAlt", std::max(camR - radius, 0.0));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_3D, noise_);
        setInt(auroraProgram_, "uNoise", 0);
        glBindVertexArray(emptyVao_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    // The smoke of the volcanoes of a lava world that has air to hold it, far to near.
    constexpr double kPlumesWithinKm = 300.0;
    if (planet.type != PlanetType::Lava || atm.strength <= 0.0f || camR - radius > kPlumesWithinKm) return;
    std::vector<Terrain::Volcano> smoking = terrain.volcanoes(up);
    auto footOf = [&](const Terrain::Volcano& v) { return center + v.dir * (radius + v.floorKm); };
    std::sort(smoking.begin(), smoking.end(), [&](const Terrain::Volcano& a, const Terrain::Volcano& b) { return length(footOf(a)) > length(footOf(b)); });
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    glUseProgram(plumeProgram_);
    setMat4(plumeProgram_, "uViewProj", view.viewProj);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(plumeProgram_, "uNoise", 0);
    glUniform3f(glGetUniformLocation(plumeProgram_, "uSunColor"), 0.6f + 0.4f * sunRgb[0], 0.6f + 0.4f * sunRgb[1], 0.6f + 0.4f * sunRgb[2]);
    setFloat(plumeProgram_, "uTime", view.time);
    glBindVertexArray(emptyVao_);
    for (const Terrain::Volcano& v : smoking) {
        const dvec3 foot = footOf(v);
        const double dist = length(foot);
        if (dist > kPlumesWithinKm) continue;
        const double tall = 7.0 + 5.0 * double(v.key % 97) / 97.0, half = 9.0 * v.craterKm + 0.45 * tall;
        // The wind blows along the parallels; what is seen of it is its share across the view.
        const dvec3 across = cross(foot, v.dir);
        if (length(across) < 1e-6) continue;
        const dvec3 aside = normalize(across);
        const double day = smoothstep(-0.1, 0.3, dot(v.dir, sunDir));
        setVec3(plumeProgram_, "uFoot", foot);
        setVec3(plumeProgram_, "uUpward", v.dir);
        setVec3(plumeProgram_, "uAside", aside);
        setFloat(plumeProgram_, "uHeight", tall);
        setFloat(plumeProgram_, "uHalf", half);
        setFloat(plumeProgram_, "uCrater", v.craterKm);
        setFloat(plumeProgram_, "uLean", 0.4 * tall * dot(aside, normalize(cross(dvec3(0, 1, 0), v.dir))));
        setFloat(plumeProgram_, "uSeedAt", double(v.key % 1009) / 1009.0);
        setFloat(plumeProgram_, "uDay", day);
        setFloat(plumeProgram_, "uHaze", (1.0 - std::exp(-dist / 160.0)) * atm.strength);
        glUniform3f(glGetUniformLocation(plumeProgram_, "uAir"), atm.color[0] * float(day), atm.color[1] * float(day), atm.color[2] * float(day));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void PlanetRenderer::drawRingDot(int index, const FrameView& view, const float rgb[3]) {
    const Planet& planet = system_.planets[size_t(index)];
    const dvec3 center = planet.posKm - view.camKm;
    const double dist = length(center);
    // Pixels per planet radius: the true ones, or as many as the point stands for, if more.
    constexpr double kDotRadiusPx = 1.75;
    const double perRadius = std::max(planet.radiusKm / dist * view.pixelsPerRadian, kDotRadiusPx);
    const dvec3 axis = planetAxis(planet);
    const dvec3 u = normalize(cross(axis, std::fabs(axis.x) < 0.9 ? dvec3(1, 0, 0) : dvec3(0, 0, 1)));
    const dvec3 v = cross(axis, u);
    // Seen from this far the projection is a parallel one: the plane's two axes on the screen.
    const dvec3 toCam = -center / dist;
    const dvec3 right = view.basis.right, up = view.basis.up;
    // A = the screen (pixels) of a point (a, b) of the plane, in planet radii.
    double a11 = dot(u, right) * perRadius, a12 = dot(v, right) * perRadius;
    double a21 = dot(u, up) * perRadius, a22 = dot(v, up) * perRadius;
    // Seen edge on, the ellipse would vanish: its small axis is kept to a pixel, along the screen
    // direction it lies in (that of the pole), and its light is dimmed instead.
    double thin = 1.0;
    {
        constexpr double kMinMinor = 0.6;          // pixels per radius
        double nx = dot(axis, right), ny = dot(axis, up);
        const double nl = std::hypot(nx, ny);
        const double wx = dot(u, toCam), wy = dot(v, toCam), wl = std::hypot(wx, wy);
        if (nl > 1e-9 && wl > 1e-9) {
            nx /= nl;
            ny /= nl;
            // How far the plane's direction towards the camera reaches along the pole's direction on screen.
            const double minor = (nx * (a11 * wx + a12 * wy) + ny * (a21 * wx + a22 * wy)) / wl;
            if (std::fabs(minor) < kMinMinor) {
                const double add = (minor < 0.0 ? -1.0 : 1.0) * (kMinMinor - std::fabs(minor)) / wl;
                a11 += nx * add * wx;
                a12 += nx * add * wy;
                a21 += ny * add * wx;
                a22 += ny * add * wy;
                thin = 0.35 + 0.65 * std::fabs(minor) / kMinMinor;
            }
        }
    }
    const double det = a11 * a22 - a12 * a21;
    if (std::fabs(det) < 1e-12) return;
    // Its inverse: screen to plane (GLSL matrices are given by columns).
    const float toPlane[4] = {float(a22 / det), float(-a21 / det), float(-a12 / det), float(a11 / det)};
    const double outerPx = planet.rings.outerRadii * std::max(std::hypot(a11, a21), std::hypot(a12, a22));
    const double size = 2.0 * std::ceil(outerPx + 1.5);
    // The rings lit on the side the camera sees, or through them from the dark side (fine dust the most).
    const double cn = dot(toCam, axis), sn = dot(normalize(-planet.posKm), axis);
    const double light = (cn * sn > 0.0 ? 0.8 : 0.8 * (0.25 + 0.55 * planet.rings.forward)) * std::fabs(sn) / std::max(std::fabs(sn), 0.05);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glUseProgram(ringDotProgram_);
    setMat4(ringDotProgram_, "uViewProj", view.viewProj);
    setVec3(ringDotProgram_, "uPos", center);
    setFloat(ringDotProgram_, "uSize", size);
    setFloat(ringDotProgram_, "uDisc", kDotRadiusPx);
    setFloat(ringDotProgram_, "uInner", planet.rings.innerRadii);
    setFloat(ringDotProgram_, "uOuter", planet.rings.outerRadii);
    setFloat(ringDotProgram_, "uMu", std::max(std::fabs(cn), 0.02));
    setFloat(ringDotProgram_, "uLight", light);
    setFloat(ringDotProgram_, "uThin", thin);
    glUniformMatrix2fv(glGetUniformLocation(ringDotProgram_, "uToPlane"), 1, GL_FALSE, toPlane);
    glUniform2f(glGetUniformLocation(ringDotProgram_, "uDepth"), float(-dot(u, toCam)), float(-dot(v, toCam)));
    glUniform3f(glGetUniformLocation(ringDotProgram_, "uColor"), rgb[0] * 0.7f, rgb[1] * 0.7f, rgb[2] * 0.7f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_1D, ringTex_[size_t(index)]);
    setInt(ringDotProgram_, "uProfile", 0);
    glBindVertexArray(emptyVao_);
    glDrawArrays(GL_POINTS, 0, 1);
    glBindVertexArray(0);
}

void PlanetRenderer::drawRingRocks(int index, const FrameView& view) {
    const Planet& planet = system_.planets[size_t(index)];
    if (!planet.rings.present() || !ringTex_[size_t(index)]) return;
    const dvec3 camRel = view.camKm - planet.posKm;          // the camera from the planet's centre, km
    const RingPlace place = ringPlace(planet, camRel);
    if (!nearRingRocks(planet, place)) return;
    const dvec3 axis = planetAxis(planet);
    const dvec3 u = normalize(cross(axis, std::fabs(axis.x) < 0.9 ? dvec3(1, 0, 0) : dvec3(0, 0, 1)));
    const dvec3 v = cross(axis, u);
    const double camU = dot(camRel, u) * 1000.0, camV = dot(camRel, v) * 1000.0;   // metres in the plane
    const dvec3 sunDir = normalize(-planet.posKm);
    float sunRgb[3];
    temperatureToRgb(system_.star.temp, sunRgb);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glUseProgram(rockProgram_);
    setMat4(rockProgram_, "uViewProj", view.viewProj);
    setVec3(rockProgram_, "uU", u);
    setVec3(rockProgram_, "uV", v);
    setVec3(rockProgram_, "uN", axis);
    glUniform2f(glGetUniformLocation(rockProgram_, "uCamPlane"), float(camU), float(camV));
    setVec3(rockProgram_, "uCamRel", camRel * 1000.0);
    setFloat(rockProgram_, "uCamHeight", place.heightKm * 1000.0);
    setFloat(rockProgram_, "uSlab", ringSlabHalfM(planet.rings));
    setFloat(rockProgram_, "uRadiusM", planet.radiusKm * 1000.0);
    setFloat(rockProgram_, "uInner", planet.rings.innerRadii);
    setFloat(rockProgram_, "uOuter", planet.rings.outerRadii);
    setFloat(rockProgram_, "uForward", planet.rings.forward);
    setFloat(rockProgram_, "uFill", 1.0);
    setVec3(rockProgram_, "uSunDir", sunDir);
    glUniform3f(glGetUniformLocation(rockProgram_, "uSunColor"), 0.6f + 0.4f * sunRgb[0], 0.6f + 0.4f * sunRgb[1], 0.6f + 0.4f * sunRgb[2]);
    // The planet's day side and the ring around light the shadowed faces a little.
    const double planetLit = 0.5 + 0.5 * dot(normalize(camRel), sunDir);
    const float fillLight = float(0.025 + 0.05 * planetLit);
    glUniform3f(glGetUniformLocation(rockProgram_, "uPlanetLight"), fillLight, fillLight * 0.95f, fillLight * 0.9f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_1D, ringTex_[size_t(index)]);
    setInt(rockProgram_, "uProfile", 0);
    glBindVertexArray(rockVao_);
    for (int t = 0; t < kRingRockTiers; ++t) {
        const RingRockTier& tier = ringRockTier(t);
        const double cu = std::floor(camU / tier.cellM), cv = std::floor(camV / tier.cellM);
        glUniform2i(glGetUniformLocation(rockProgram_, "uCamCell"), GLint(cu), GLint(cv));
        glUniform2f(glGetUniformLocation(rockProgram_, "uCamFrac"), float(camU - cu * tier.cellM), float(camV - cv * tier.cellM));
        setFloat(rockProgram_, "uCell", tier.cellM);
        setFloat(rockProgram_, "uMinSize", tier.minSizeM);
        setFloat(rockProgram_, "uMaxSize", tier.maxSizeM);
        setFloat(rockProgram_, "uRange", tier.rangeM);
        setInt(rockProgram_, "uGrid", tier.grid);
        setInt(rockProgram_, "uPerCell", tier.perCell);
        glUniform1ui(glGetUniformLocation(rockProgram_, "uSeed"), GLuint(hashCombine(planet.rings.seed ^ planet.seed, uint64_t(t))));
        // Only the tiers whose rocks can reach the camera's height.
        if (std::fabs(place.heightKm * 1000.0) > tier.rangeM + ringSlabHalfM(planet.rings) + tier.maxSizeM) continue;
        glDrawArraysInstanced(GL_TRIANGLES, 0, rockVertexCount_, tier.grid * tier.grid * tier.perCell);
    }
    glBindVertexArray(0);
    glDisable(GL_CULL_FACE);
}

// The rings of a planet, after every opaque body is drawn: they hide what lies behind them in
// proportion to their optical depth, and add the sunlight their particles scatter.
void PlanetRenderer::drawRings(int index, const FrameView& view) {
    const Planet& planet = system_.planets[size_t(index)];
    if (!planet.rings.present() || !ringTex_[size_t(index)]) return;
    const dvec3 center = planet.posKm - view.camKm;
    if (planet.radiusKm / length(center) * view.pixelsPerRadian < 1.5) return;
    const dvec3 axis = planetAxis(planet);
    const dvec3 u = normalize(cross(axis, std::fabs(axis.x) < 0.9 ? dvec3(1, 0, 0) : dvec3(0, 0, 1)));
    const dvec3 v = cross(axis, u);
    float sunRgb[3];
    temperatureToRgb(system_.star.temp, sunRgb);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    glUseProgram(ringProgram_);
    setMat4(ringProgram_, "uViewProj", view.viewProj);
    setVec3(ringProgram_, "uCenter", center);
    setVec3(ringProgram_, "uU", u);
    setVec3(ringProgram_, "uV", v);
    setVec3(ringProgram_, "uNormal", axis);
    setVec3(ringProgram_, "uSunDir", normalize(-planet.posKm));
    glUniform3f(glGetUniformLocation(ringProgram_, "uSunColor"), 0.6f + 0.4f * sunRgb[0], 0.6f + 0.4f * sunRgb[1], 0.6f + 0.4f * sunRgb[2]);
    setFloat(ringProgram_, "uRadius", planet.radiusKm);
    setFloat(ringProgram_, "uInner", planet.rings.innerRadii);
    setFloat(ringProgram_, "uOuter", planet.rings.outerRadii);
    setFloat(ringProgram_, "uEdge", 1.0 / std::cos(kPi / kRingSegments));
    setFloat(ringProgram_, "uForward", planet.rings.forward);
    glUniform1ui(glGetUniformLocation(ringProgram_, "uSeed"), GLuint(planet.rings.seed ^ planet.seed));
    // Among the rocks (drawRingRocks), the sheet that stands for them from afar gives way to them.
    const bool amongRocks = nearRingRocks(planet, ringPlace(planet, view.camKm - planet.posKm));
    setFloat(ringProgram_, "uClearM", amongRocks ? 0.8 * ringRockTier(kRingRockTiers - 1).rangeM : 0.0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_1D, ringTex_[size_t(index)]);
    setInt(ringProgram_, "uProfile", 0);
    glBindVertexArray(ringVao_);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 2 * (kRingSegments + 1));
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

void PlanetRenderer::drawStar(const FrameView& view) {
    if (system_.star.cls == StarClass::BlackHole) return;   // drawn by the lensing pass
    const double radius = system_.star.radius * kSolarRadiusKm;
    const double dist = length(view.camKm);
    if (dist <= radius || radius / dist * view.pixelsPerRadian < 0.7) return;
    float rgb[3];
    starLightRgb(system_.star.temp, rgb);
    const double stop = starDiscStop(starDiscHalf(radius, dist, view.tanHalfFovY));
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glUseProgram(starProgram_);
    setVec3(starProgram_, "uRight", view.basis.right);
    setVec3(starProgram_, "uUp", view.basis.up);
    setVec3(starProgram_, "uFwd", view.basis.fwd);
    glUniform2f(glGetUniformLocation(starProgram_, "uTan"), float(view.tanHalfFovY * view.aspect), float(view.tanHalfFovY));
    setVec3(starProgram_, "uCam", view.camKm / radius);
    // The near plane is the constant the projection keeps in its last column (see viewProjection).
    setFloat(starProgram_, "uNearRadii", double(view.viewProj.m[14]) / radius);
    setFloat(starProgram_, "uPixel", 1.0 / view.pixelsPerRadian);
    // The point is nearly white whatever the star. The disc has the colour of its temperature as the eye
    // takes it, at the same luminance for every star: a screen cannot be bright enough to dazzle and show
    // a colour at once, and the surface must stay readable, neither a white blank nor a dark smudge. So
    // the Sun is a warm white, Betelgeuse orange-red and Rigel blue-white, nearly as bright as each
    // other; the palest a little brighter, or a white star would look grey.
    const double luminance = std::max(0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2], 0.05);
    const double wanted = kStarDiscLuminance * (1.0 + 0.3 * std::min({rgb[0], rgb[1], rgb[2]}));
    float color[3];
    for (int i = 0; i < 3; ++i) color[i] = float(lerp(0.5 + 0.5 * rgb[i], rgb[i] * wanted / luminance, stop));
    glUniform3f(glGetUniformLocation(starProgram_, "uColor"), color[0], color[1], color[2]);
    // A disc of a few pixels is a blinding point, as it always was; one large enough to show its
    // surface is seen as through a dark glass, or it would be a blank white circle.
    setFloat(starProgram_, "uSurface", lerp(kStarPointBrightness, kStarDiscBrightness, stop));
    setFloat(starProgram_, "uDetail", stop);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_3D, noise_);
    setInt(starProgram_, "uNoise", 0);
    setFloat(starProgram_, "uTime", view.time);
    glBindVertexArray(emptyVao_);
    // The surface, its edge smoothed into what lies behind...
    glDepthMask(GL_TRUE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    setInt(starProgram_, "uPass", 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    // ...then the corona, a light added over the sky and over the planets beyond it.
    if (stop > 0.0) {
        // GEQUAL: the edge pixels the surface only partly covers carry its depth, and the corona must
        // still light the part of them it leaves to the sky.
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_GEQUAL);
        glBlendFunc(GL_ONE, GL_ONE);
        setInt(starProgram_, "uPass", 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDepthFunc(GL_GREATER);
        glDepthMask(GL_TRUE);
    }
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

void PlanetRenderer::draw(const FrameView& view) {
    if (!hasSystem_) return;
    ++frame_;
    {
        WX_TRACE("chunk-upload");
        collectResults();
    }
    glEnable(GL_PROGRAM_POINT_SIZE);

    // Far to near, so the atmosphere of a near planet blends over what lies behind it.
    std::vector<int> order(system_.planets.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = int(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return length(system_.planets[size_t(a)].posKm - view.camKm) > length(system_.planets[size_t(b)].posKm - view.camKm);
    });
    {
        WX_TRACE("planet-bodies");
        for (int index : order) drawPlanet(index, view);
    }
    {
        WX_TRACE("planet-star");
        drawStar(view);
    }
    {
        WX_TRACE("ring-rocks");
        for (int index : order) drawRingRocks(index, view);
    }
    {
        WX_TRACE("planet-rings");
        for (int index : order) drawRings(index, view);
    }
    evict();
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
