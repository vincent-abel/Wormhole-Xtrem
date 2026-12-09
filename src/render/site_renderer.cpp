#include "render/site_renderer.h"

#include "planet/collision.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>

#include "core/hash.h"
#include "render/ground_textures.h"
#include "render/pbr_glsl.h"

namespace wx {

namespace {

constexpr double kGatePavingM = 34.0;      // radius of the paved circle round a gate that has no city
constexpr int kCityMapSize = 1024;         // texels across the map of roof heights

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
// Shared by the ground and the buildings: the built materials and the light of the place.
const char* kSiteMaterialGlsl = R"(
uniform sampler2DArray uAlbedo, uNormalMap;
uniform mat3 uAxesF;           // columns: east, up, north (the site's axes in world space)
// A built material at a point of a flat surface: colour (height in alpha) and the x, y of its normal.
vec4 builtColour(float layer, vec2 uv) { return texture(uAlbedo, vec3(uv, layer)); }
vec2 builtBump(float layer, vec2 uv) { return texture(uNormalMap, vec3(uv, layer)).xy * 2.0 - 1.0; }
// What the sky and the ground send to a surface of the site.
// The sky lights a surface about a third as much as the sun does, and less blue than it looks.
vec3 skyAbove() { return mix(vec3(dot(uSky, vec3(0.3, 0.5, 0.2))), uSky, 0.5) * 0.42 + 0.004; }
vec3 skyBelow() { return vec3(0.24, 0.22, 0.19) * (dot(uSky, vec3(0.3, 0.5, 0.2)) * 0.85 + 0.01); }
// Light on a surface given in the site's axes. `sun` is the share of sunlight that reaches it.
vec3 siteLight(vec3 albedo, float metal, float rough, vec3 n, vec3 toEye, float ao, float sun) {
    return pbrLight(albedo, metal, rough, n, toEye, uSunSite, uSunColor * sun)
         + pbrAmbient(albedo, metal, rough, n, toEye, ao, vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow());
}
)";
const char* kGroundFs = R"(
in vec3 vRel; in vec2 vSite;
uniform float uCity, uRadius, uOpen;
uniform vec2 uLobes;
uniform vec3 uLawn;
uniform vec4 uShip;        // where the ship stands (x, z) and the way it points (x, z)
uniform float uShipShadow;
out vec4 oCol;
const float kPlaza = 96.0, kBlock = 64.0;
void main() {
    float r = length(vSite), angle = atan(vSite.y, vSite.x);
    float dist = length(vRel) * 1000.0;
    float coarse = texture(uNoise, vec3(vSite * 0.013, 0.31)).r;
    float stain = rich(vec3(vSite * 0.047, 0.55)) * 0.6 + rich(vec3(vSite * 0.21, 0.71)) * 0.4;
    vec3 albedo, glow = vec3(0.0);
    vec2 bump = vec2(0.0);
    float rough = 0.8, alpha = 1.0, hollow = 0.0;
    if (uCity < 0.5 || r < kPlaza) {
        // Rings of cut stone slabs round the gate. Every slab has its own tone and lies a hair
        // askew, so the joints catch the light.
        float ring = r / 3.0, ri = floor(ring);
        float count = max(6.0, floor(ri * 6.2832 * 3.0 / 3.3));
        float around = (angle / 6.2832 + 0.5) * count + 0.37 * ri;
        float af = fract(around);
        float edge = min(min(fract(ring), 1.0 - fract(ring)) * 3.0, min(af, 1.0 - af) * 6.2832 * max(r, 1.0) / count);
        vec2 slab = vec2(ri, floor(around));
        float tone = hash(slab);
        vec2 uv = vSite / 3.0 + slab * 0.37;
        vec4 stone = builtColour(3.0, uv);
        albedo = stone.rgb * 1.45 * (0.80 + 0.40 * tone) * (0.78 + 0.44 * stain);
        bump = builtBump(3.0, uv) + (vec2(hash(slab + 1.3), hash(slab + 2.7)) - 0.5) * 0.05;
        rough = 0.42 + 0.3 * stone.a * stain;
        float joint = 1.0 - smoothstep(0.012, 0.03, edge);
        hollow = joint * visible(0.06, r);
        albedo *= 1.0 - 0.18 * (1.0 - smoothstep(0.0, 0.25, edge)) * visible(3.0, r);
        // Inlaid rings of dark stone, seven rays for the seven locks, and the walk from the console to the steps.
        float inlay = max(max(line(r - 11.5, 0.30), line(r - 30.0, 0.22)), line(r - 60.0, 0.22) * uCity);
        float ray = line(sin((angle - 1.5708) * 3.5) * r * 0.2857, 0.16) * step(11.5, r) * step(r, 30.0);
        float dark = max(inlay, ray);
        albedo = mix(albedo, vec3(0.045, 0.047, 0.055) * (0.7 + 0.6 * stone.rgb / 0.33), dark * 0.95);
        rough = mix(rough, 0.22, dark);
        float walk = step(abs(vSite.x), 1.7) * step(vSite.y, -9.0) * step(-30.0, vSite.y);
        albedo = mix(albedo, albedo * 1.22, walk);
        float brass = line(abs(vSite.x) - 1.7, 0.07) * step(vSite.y, -9.0) * step(-30.0, vSite.y);
        albedo = mix(albedo, vec3(0.55, 0.40, 0.16), brass);
        rough = mix(rough, 0.3, brass);
        // The inner ring lights up with the gate.
        glow += vec3(0.25, 0.60, 1.0) * line(r - 11.5, 0.12) * (0.25 + 2.2 * uOpen) * (0.8 + 0.2 * sin(uTime * 4.0 - angle * 7.0));
        if (uCity < 0.5) alpha = 1.0 - smoothstep(0.72, 0.98, r / uRadius + (coarse - 0.5) * 0.25 + (stain - 0.5) * 0.12);
        else albedo = mix(albedo, vec3(0.045, 0.047, 0.055), line(r - 94.5, 0.6));
    } else {
        vec2 g = vSite / kBlock;
        vec2 lot = floor(g + 0.5);
        vec2 d = abs(fract(g) - 0.5) * kBlock;          // distance to the two nearest street centre lines
        float across = min(d.x, d.y), other = max(d.x, d.y);
        float along = d.y < d.x ? vSite.x : vSite.y;
        bool avenue = abs(vSite.x) < 40.0 && vSite.y < 0.0 && vSite.y > -420.0;
        if (avenue) {
            // The avenue that leads to the gate: large stone slabs, a dark band along its axis, lamps on both sides.
            vec2 cell = floor(vSite / 4.0), f = fract(vSite / 4.0);
            float edge = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * 4.0;
            vec2 uv = vSite / 3.0 + cell * 0.41;
            vec4 stone = builtColour(3.0, uv);
            albedo = stone.rgb * 1.45 * (0.85 + 0.35 * hash(cell)) * (0.8 + 0.4 * stain);
            bump = builtBump(3.0, uv) + (vec2(hash(cell + 1.3), hash(cell + 2.7)) - 0.5) * 0.05;
            rough = 0.45 + 0.3 * stone.a * stain;
            hollow = (1.0 - smoothstep(0.012, 0.03, edge)) * visible(0.06, vSite.x);
            float dark = max(line(abs(vSite.x) - 1.7, 0.25), line(abs(vSite.x) - 38.5, 0.5));
            albedo = mix(albedo, vec3(0.045, 0.047, 0.055), dark);
            vec2 lamp = vec2(abs(vSite.x) - 14.0, (fract(vSite.y / 16.0) - 0.5) * 16.0);
            glow += vec3(1.0, 0.78, 0.50) * exp(-dot(lamp, lamp) / 14.0) * uNight * 1.1;
            albedo = mix(albedo, vec3(0.9, 0.85, 0.7), (1.0 - smoothstep(0.25, 0.4, length(lamp))) * 0.8);
        } else if (across < 6.5) {
            // Roadway: asphalt, a dashed centre line, solid edge lines, zebra crossings at the corners,
            // all of it worn where the wheels pass and darker where oil dripped.
            vec2 uv = vSite / 4.0;
            vec4 tar = builtColour(4.0, uv);
            float wear = rich(vec3(vSite * 0.045, 0.9));
            albedo = tar.rgb * (0.75 + 0.5 * stain) * (1.0 + 0.5 * smoothstep(0.55, 0.75, wear));
            float lanes = exp(-pow((across - 3.2) / 1.1, 2.0));                                  // polished wheel tracks
            albedo *= 1.0 + 0.25 * lanes;
            bump = builtBump(4.0, uv);
            rough = 0.88 - 0.25 * lanes * tar.a;
            float crossing = step(other, 6.5);
            float marks = line(across, 0.10) * step(0.45, fract(along / 6.0)) + line(across - 5.9, 0.08);
            float zebra = step(7.6, other) * step(other, 10.8) * step(across, 5.4) * step(0.5, fract(across / 1.1));
            float paint = clamp(marks * (1.0 - crossing) * step(11.5, other) + zebra, 0.0, 1.0) * visible(0.5, across);
            paint *= smoothstep(0.15, 0.45, tar.a + 0.5 * wear);                                 // paint gone from the hollows
            albedo = mix(albedo, vec3(0.62, 0.62, 0.58) * (0.75 + 0.3 * stain), paint * 0.92);
            rough = mix(rough, 0.6, paint);
        } else if (across < 10.0) {
            // Pavement: small slabs behind a stone kerb.
            vec2 uv = vSite / 2.4;
            vec4 pave = builtColour(5.0, uv);
            albedo = pave.rgb * (0.8 + 0.4 * stain);
            bump = builtBump(5.0, uv);
            rough = 0.80;
            float kerb = line(across - 6.7, 0.2);
            vec4 stone = builtColour(3.0, vSite / 3.0);
            albedo = mix(albedo, stone.rgb * 1.15, kerb);
            // Street lamps every 32 m light a pool on the ground at night.
            vec2 lamp = vec2(across - 8.0, (fract(along / 32.0) - 0.5) * 32.0);
            glow += vec3(1.0, 0.78, 0.50) * exp(-dot(lamp, lamp) / 18.0) * uNight;
        } else {
            // Lots: a paved court or a lawn round the building; a path crosses the lawns.
            float kind = hash(lot * 1.37 + 5.0);
            vec2 local = vSite - lot * kBlock;
            float path = max(line(local.x + local.y, 1.2), line(local.x - local.y, 1.2));
            bool lawn = kind < 0.45 && path < 0.5;
            if (lawn) {
                vec2 uv = vSite / 6.0;
                vec4 grass = builtColour(8.0, uv) * 0.6 + builtColour(8.0, uv.yx * 0.23 + 0.4) * 0.4;
                albedo = uLawn * grass.rgb * 2.0 * (0.75 + 0.5 * stain);
                bump = builtBump(8.0, uv) * 1.5;
                rough = 0.9;
            } else {
                vec2 uv = vSite.yx / 3.3 + lot * 0.13;
                vec4 pave = builtColour(5.0, uv);
                albedo = pave.rgb * mix(vec3(1.0, 0.93, 0.85), vec3(1.1, 1.0, 0.9), hash(lot)) * (0.8 + 0.4 * stain);
                bump = builtBump(5.0, uv);
                rough = 0.78;
            }
        }
        // The edge of the city breaks up into the open ground.
        float rim = uRadius * (0.78 + 0.14 * sin(3.0 * angle + uLobes.x) + 0.08 * sin(5.0 * angle + uLobes.y));
        alpha = 1.0 - smoothstep(rim - 6.0, rim + 34.0, r + (coarse - 0.5) * 30.0);
    }
    albedo *= 1.0 - 0.6 * hollow;
    // Relief fades with the distance, so that the ground does not glitter far away.
    bump *= 1.0 - smoothstep(30.0, 220.0, dist);
    vec3 n = normalize(vec3(bump.x * 1.4, 1.0, bump.y * 1.4));
    vec3 toEye = normalize(-vRel * uAxesF);
    vec3 p = vec3(vSite.x, 0.05, vSite.y);
    // The ship throws a soft shadow when it is on the ground or close above it.
    vec2 fromShip = vSite - uShip.xy;
    vec2 inShip = vec2(dot(fromShip, vec2(uShip.w, -uShip.z)), dot(fromShip, uShip.zw)) / vec2(10.5, 24.0);
    float shade = uShipShadow * (1.0 - smoothstep(0.5, 1.1, length(inShip)));
    float sun = cityShadow(p) * (1.0 - 0.85 * shade);
    float ao = cityOcclusion(p) * (1.0 - 0.45 * shade) * (1.0 - 0.5 * hollow);
    vec3 col = siteLight(albedo, 0.0, rough, n, toEye, ao, sun) + glow * (0.4 + 0.6 * albedo * 3.0);
    oCol = vec4(haze(col, length(vRel)), alpha);
})";

const char* kBuildingVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;    // x, z, half width, half depth
layout(location=3) in vec4 aInfo;   // top, style, seed, 1 on the highest tier of a building
layout(location=4) in vec4 aMore;   // bottom, kind (0 walls with windows, 1 stone trim, 2 machinery, 3 mast)
out vec3 vRel; out vec3 vLocal; out vec3 vN; out vec2 vFace; out vec2 vTop;
// The same for every point of a box: not interpolated, so that numbers drawn from them do not flicker.
flat out vec4 vInfo; flat out vec2 vMore; flat out vec2 vHalf; flat out float vLen;
void main() {
    vec3 local = vec3(aBox.x + aPos.x * aBox.z, mix(aMore.x, aInfo.x, aPos.y), aBox.y + aPos.z * aBox.w);
    vRel = placed(local);
    vLocal = local;
    vN = aNormal;
    bool alongZ = abs(aNormal.x) > 0.5;
    vFace = vec2(alongZ ? local.z - aBox.y : local.x - aBox.x, local.y);
    vLen = 2.0 * (alongZ ? aBox.w : aBox.z);
    vInfo = aInfo;
    vMore = aMore.xy;
    vTop = aPos.xz * aBox.zw;
    vHalf = aBox.zw;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kBuildingFs = R"(
in vec3 vRel; in vec3 vLocal; in vec3 vN; in vec2 vFace; in vec2 vTop;
flat in vec4 vInfo; flat in vec2 vMore; flat in vec2 vHalf; flat in float vLen;
out vec4 oCol;
// What a pane of glass mirrors: the sky, and low on the horizon the dark outline of the buildings across the street.
vec3 mirrored(vec3 d, float seed) {
    vec3 sky = pbrSky(d, vec3(0.0, 1.0, 0.0), uSky * (0.55 + 0.45 * smoothstep(0.0, 0.6, d.y)) + 0.004, skyBelow() * 1.5, 0.05);
    float az = atan(d.z, d.x) * 9.0 + seed * 40.0;
    float roofs = 0.05 + 0.34 * hash(vec2(floor(az), 3.0)) * hash(vec2(floor(az * 0.37), 7.0));
    float town = (1.0 - smoothstep(roofs - 0.02, roofs + 0.02, d.y)) * smoothstep(-0.02, 0.02, d.y);
    vec3 facade = skyBelow() * 1.6 + uSky * 0.10;
    return mix(sky, facade, town * 0.85);
}
void main() {
    int style = int(vInfo.y + 0.5), kind = int(vMore.y + 0.5);
    float seed = vInfo.z;
    vec3 N = normalize(vN);
    vec3 V = normalize(vRel * uAxesF);                 // from the eye to the surface, in the site's axes
    vec3 toEye = -V;
    float dist = length(vRel) * 1000.0;
    float fade = 1.0 - smoothstep(60.0, 400.0, dist);  // fine relief fades with the distance
    vec3 albedo = vec3(0.3), n = N, glow = vec3(0.0);
    float metal = 0.0, rough = 0.7, ao = 1.0, sunShare = 1.0;
    vec3 p = vLocal + N * 2.6;                         // where the shadow of the town is looked up
    bool done = false;                                 // glass sets its colour itself
    vec3 col = vec3(0.0);
    float stain = rich(vec3(vFace.x * 0.9, vFace.y * 0.05, seed * 5.0)) * 0.6 + rich(vec3(vFace * 0.11, seed * 9.0)) * 0.4;

    if (N.y > 0.5) {
        // A top face: gravel on a roof, stone on a ledge, sheet metal on machinery.
        vec2 inset = vHalf - abs(vTop);
        float border = min(inset.x, inset.y);
        if (kind == 0) {
            vec2 uv = vTop / 3.0 + seed * 7.0;
            vec4 gravel = builtColour(7.0, uv);
            albedo = gravel.rgb * (0.8 + 0.4 * rich(vec3(vTop * 0.07, seed)));
            vec2 b = builtBump(7.0, uv) * fade;
            n = normalize(vec3(b.x, 1.0, b.y));
            rough = 0.9;
            ao = 0.55 + 0.45 * smoothstep(0.0, 2.5, border);       // dirt gathers along the parapet
            // A landing circle on some towers.
            float pad = step(0.85, fract(seed * 3.7)) * step(11.0, min(vHalf.x, vHalf.y)) * vInfo.w;
            float ring = length(vTop);
            albedo = mix(albedo, vec3(0.10, 0.11, 0.10), pad * step(ring, 9.0));
            float paint = pad * max(line(ring - 8.2, 0.25), max(line(abs(vTop.x) - 2.2, 0.3) * step(abs(vTop.y), 3.2), line(vTop.y, 0.3) * step(abs(vTop.x), 2.2)));
            albedo = mix(albedo, vec3(0.70, 0.66, 0.40), paint);
        } else if (kind == 1) {
            vec4 c = builtColour(1.0, vTop / 4.8 + seed);
            albedo = c.rgb * 1.25 * (0.75 + 0.4 * stain);
            rough = 0.8;
        } else {
            vec4 c = builtColour(6.0, vTop / 2.4 + seed);
            albedo = c.rgb * 0.8;
            metal = 0.9; rough = 0.45;
        }
        p = vLocal + vec3(0.0, 0.4, 0.0);
    } else if (kind != 0 || N.y < -0.5) {
        // Trim and machinery.
        vec2 uv = vFace / (kind == 2 ? 2.4 : 4.8) + seed * 3.0;
        if (kind == 2) {
            // An air handler: sheet metal with a grille of slats on every side.
            vec4 c = builtColour(6.0, uv);
            float slat = fract(vFace.y / 0.12);
            bool grille = abs(fract(vFace.x / 2.2) - 0.5) < 0.36 && vFace.y - vMore.x > 0.25 && vInfo.x - vFace.y > 0.25;
            albedo = c.rgb * (grille ? 0.25 + 0.5 * smoothstep(0.2, 0.7, slat) : 0.85);
            if (grille) n = normalize(N + vec3(0.0, (slat - 0.5) * 1.2 * fade, 0.0));
            metal = 0.9; rough = 0.5;
        } else if (kind == 3) {
            albedo = vec3(0.10, 0.10, 0.11); metal = 1.0; rough = 0.4;
            // A red warning light blinks at the top of the mast.
            glow = vec3(1.0, 0.06, 0.03) * step(vInfo.x - 1.2, vFace.y) * (0.3 + 3.0 * step(0.55, fract(uTime * 0.7 + seed * 5.0)));
        } else {
            vec4 c = builtColour(1.0, uv);
            vec2 b = builtBump(1.0, uv) * fade;
            vec3 T = abs(N.x) > 0.5 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
            n = normalize(N + T * b.x + vec3(0.0, b.y, 0.0));
            albedo = c.rgb * 1.25 * (0.72 + 0.45 * stain);
            rough = 0.8;
            ao = 0.75 + 0.25 * c.a;
        }
    } else {
        // A wall with windows. Each bay of each floor has an opening cut into the wall: looking into
        // it, the eye meets the glass set back in the wall, or one of the four sides of the cut.
        vec3 T = abs(N.x) > 0.5 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
        // Per style: bay width, floor height, depth of the cut, wall material, its tile size.
        float bayW = style == 0 ? 3.6 : (style == 1 ? 3.0 : (style == 2 ? 1.6 : 5.4));
        float floorH = style == 1 ? 3.1 : 3.6;
        float depth = style == 0 ? 0.42 : (style == 1 ? 0.28 : (style == 2 ? 0.12 : 0.34));
        float layer = style == 0 ? 1.0 : (style == 1 ? 2.0 : 6.0);
        float tile = style == 0 ? 4.8 : (style == 1 ? 2.56 : 4.8);
        float bays = max(1.0, floor(vLen / bayW + 0.5));
        float bw = vLen / bays;
        vec2 q = vec2(vFace.x + vLen * 0.5, vFace.y);
        vec2 cell = vec2(floor(q.x / bw), floor(q.y / floorH));
        vec2 f = vec2(q.x - cell.x * bw, q.y - cell.y * floorH);
        bool street = cell.y < 0.5;
        // The opening, in metres from the bay's lower left corner.
        vec2 lo, hi;
        if (style == 0) { lo = vec2(0.55, 0.95); hi = vec2(bw - 0.55, 2.95); }
        else if (style == 1) { lo = vec2(bw * 0.5 - 0.62, 0.95); hi = vec2(bw * 0.5 + 0.62, 2.60); }
        else if (style == 2) { lo = vec2(0.045, 0.045); hi = vec2(bw - 0.045, floorH - 0.045); }
        else { lo = vec2(0.22, 1.00); hi = vec2(bw - 0.22, 2.75); }
        if (street && style != 2) { lo = vec2(0.35, 0.30); hi = vec2(bw - 0.35, 2.95); depth = 0.5; }
        bool solid = q.y < 0.0 || (cell.y + 1.0) * floorH > vInfo.x - 0.5 || (cell.y) * floorH < vMore.x - 0.01;
        float h1 = hash(cell + seed * 13.7 + T.x * 3.0), h2 = hash(cell * 1.7 + seed * 5.1 + T.z * 2.0);
        float vt = dot(V, T), vb = V.y, vn = max(-dot(V, N), 1e-3);
        bool opening = !solid && f.x > lo.x && f.x < hi.x && f.y > lo.y && f.y < hi.y;
        vec2 at = f;                 // the point that is finally seen, in the bay's metres
        float deep = 0.0;            // and how far inside the wall it is
        bool glass = false;
        vec3 wallN = N;
        bool side = false;           // true on one of the four sides of the cut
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
        // Sunlight inside the cut: the sun must see the point through the opening.
        float sn = dot(uSunSite, N);
        if (deep > 0.0 && sn > 0.0) {
            vec2 e = at + vec2(dot(uSunSite, T), uSunSite.y) * (deep / sn);
            float m = min(min(e.x - lo.x, hi.x - e.x), min(e.y - lo.y, hi.y - e.y));
            sunShare = smoothstep(-0.04, 0.04, m);
        }
        if (glass) {
            // The window itself: a frame, panes, and behind them a room.
            vec2 size = hi - lo, w = at - lo;
            float panes = style == 2 ? 1.0 : (street ? max(1.0, floor(size.x / 1.6)) : max(1.0, floor(size.x / 1.25)));
            float px = fract(w.x / size.x * panes) * size.x / panes;
            float frame = min(min(px, size.x / panes - px), min(w.y, size.y - w.y));
            float bar = style == 1 ? abs(w.y - size.y * 0.55) : 1.0;
            bool framed = frame < (style == 2 ? 0.035 : 0.055) || bar < 0.025;
            bool spandrel = style == 2 && f.y < 0.95;                     // the opaque panel that hides the floor slab
            if (framed || spandrel) {
                albedo = spandrel && !framed ? vec3(0.03, 0.045, 0.06) * (0.8 + 0.4 * h2) : vec3(0.06, 0.065, 0.07);
                metal = spandrel && !framed ? 0.0 : 1.0;
                rough = spandrel && !framed ? 0.12 : 0.42;
                n = N;
            } else {
                // The room: its far wall, side walls, floor and ceiling, met by the same line of sight.
                float roomD = style == 2 ? 7.0 : 4.5;
                vec3 o = vec3(at.x, at.y, 0.0), d = vec3(vt, vb, vn);
                float tx = d.x > 0.0 ? (bw - o.x) / d.x : (d.x < 0.0 ? -o.x / d.x : 1e9);
                float ty = d.y > 0.0 ? (floorH - 0.25 - o.y) / d.y : (d.y < 0.0 ? (0.05 - o.y) / d.y : 1e9);
                float tz = roomD / d.z;
                float t = min(tx, min(ty, tz));
                vec3 hit = o + d * t;
                float room = hash(cell * 0.71 + seed * 3.3 + T.x);
                vec3 wall = mix(vec3(0.62, 0.58, 0.50), vec3(0.42, 0.50, 0.56), room) * (0.7 + 0.3 * hash(cell + 9.0));
                vec3 inside;
                bool ceiling = false;
                if (tz <= tx && tz <= ty) {
                    inside = wall;
                    // Something against the far wall: a cupboard, a picture, a door.
                    vec2 w2 = vec2(fract(hit.x / bw * 2.0 + room), hit.y);
                    if (w2.x < 0.38 && w2.y < 1.9 + room) inside = wall * vec3(0.45, 0.38, 0.30);
                    if (abs(w2.x - 0.7) < 0.1 && abs(w2.y - 1.7) < 0.3) inside = vec3(0.3 + 0.5 * room, 0.35, 0.3);
                } else if (ty <= tx) {
                    ceiling = d.y > 0.0;
                    inside = ceiling ? vec3(0.78) : vec3(0.16, 0.13, 0.11) * (0.7 + 0.6 * room);
                    // Light panels in the ceiling.
                    if (ceiling && abs(fract(hit.x / 1.8) - 0.5) < 0.22 && abs(fract(hit.z / 2.4) - 0.5) < 0.12) inside = vec3(2.2);
                } else inside = wall * 0.85;
                // Who has the light on: a few by day, most at night; they change through the evening.
                float slot = floor(uTime / 11.0 + h1 * 11.0);
                float chance = hash(cell + seed * 13.7 + slot * 0.61);
                float on = step(1.0 - 0.10 - 0.55 * uNight - (street && style != 2 ? 0.6 : 0.0), chance);
                vec3 lamp = h2 > 0.85 ? vec3(0.55, 0.70, 1.0) * (0.75 + 0.25 * sin(uTime * 11.0 + h1 * 60.0)) : mix(vec3(1.0, 0.78, 0.50), vec3(1.0, 0.93, 0.82), h2);
                float daylight = (0.10 + 0.55 * exp(-hit.z * 0.55)) * (1.0 - uNight) * (0.4 + 0.6 * dot(uSky, vec3(0.33)));
                vec3 seen = inside * (daylight * mix(vec3(1.0), uSunColor, 0.5) + lamp * on * (ceiling ? 0.9 : 0.55));
                // Blinds drawn part of the way down, behind the glass.
                float blind = step(0.55, h2) * step(size.y * (1.0 - (0.2 + 0.6 * h1)), w.y) * (style == 2 ? 0.0 : 1.0) * (street ? 0.0 : 1.0);
                vec3 slats = vec3(0.66, 0.63, 0.56) * (0.75 + 0.25 * step(0.5, fract(w.y / 0.05)));
                float lightOnBlind = max(dot(N, uSunSite), 0.0) * sunShare * cityShadow(p);
                seen = mix(seen, slats * (0.25 * dot(skyAbove(), vec3(0.33)) + 0.7 * lightOnBlind * uSunColor + lamp * on * 0.35), blind);
                // The glass: it mirrors more at a glancing angle, and tints what is seen through it.
                // No two panes sit quite in the same plane, so each mirrors a slightly different piece of sky.
                vec2 pane = cell * 7.0 + floor(w.x / size.x * panes);
                vec3 gn = normalize(N + T * (hash(pane + seed) - 0.5) * 0.035 + vec3(0.0, 1.0, 0.0) * (hash(pane + seed + 4.7) - 0.5) * 0.035);
                float fres = 0.045 + 0.955 * pow(1.0 - max(dot(toEye, gn), 0.0), 5.0);
                vec3 tint = style == 2 ? mix(vec3(0.45, 0.62, 0.70), vec3(0.62, 0.55, 0.45), fract(seed * 5.3)) : vec3(0.82, 0.88, 0.86);
                col = mirrored(reflect(V, gn), seed) * fres + seen * tint * (1.0 - fres);
                col += pbrLight(vec3(0.0), 0.0, 0.04, gn, toEye, uSunSite, uSunColor * cityShadow(p) * sunShare);
                done = true;
            }
        } else {
            // The wall, or the side of a cut: its material laid by metres, stained where rain runs.
            vec2 uv = (side ? (abs(wallN.y) > 0.5 ? vec2(q.x, deep) : vec2(deep, q.y)) : q) / tile + seed * 7.0;
            vec4 c = builtColour(layer, uv);
            vec2 b = builtBump(layer, uv) * fade;
            vec3 tangent = abs(wallN.y) > 0.5 ? T : (side ? N : T);
            n = normalize(wallN + tangent * b.x + (abs(wallN.y) > 0.5 ? N : vec3(0.0, 1.0, 0.0)) * b.y);
            vec3 tintWall = style == 0 ? vec3(1.15, 1.12, 1.06) * (0.85 + 0.4 * fract(seed * 7.31))
                          : style == 1 ? mix(vec3(1.0), vec3(1.15, 0.95, 0.75), fract(seed * 7.31))
                          : style == 2 ? vec3(0.42, 0.45, 0.50)
                          : mix(vec3(1.15, 1.15, 1.12), vec3(0.75, 0.62, 0.48), step(0.6, fract(seed * 7.31)));
            albedo = c.rgb * tintWall * (0.70 + 0.50 * stain);
            metal = style >= 2 ? 0.85 : 0.0;
            rough = style >= 2 ? 0.42 + 0.2 * stain : 0.82;
            ao = (0.7 + 0.3 * c.a) * (1.0 - 0.55 * clamp(deep / depth, 0.0, 1.0) * (side ? 1.0 : 0.0));
            // Stone sills and lintels on brick, a darker band under every window where water runs off.
            if (!solid && !side) {
                float under = step(lo.x - 0.1, f.x) * step(f.x, hi.x + 0.1) * step(f.y, lo.y) * step(lo.y - 0.9, f.y);
                albedo *= 1.0 - 0.22 * under * rich(vec3(q.x * 2.0, q.y * 0.25, seed));
                if (style == 1) {
                    float stone = step(lo.x - 0.12, f.x) * step(f.x, hi.x + 0.12) * (step(lo.y - 0.16, f.y) * step(f.y, lo.y) + step(hi.y, f.y) * step(f.y, hi.y + 0.22));
                    albedo = mix(albedo, builtColour(1.0, q / 4.8).rgb * 1.5, stone);
                }
                if (style == 0) albedo *= 1.0 - 0.12 * step(abs(f.x - bw) , 0.08) - 0.12 * step(f.x, 0.08);     // joints between the cast panels
                // A band over the shop fronts carries their signs, lit at night.
                if (street && style != 2 && f.y > 3.02 && f.y < 3.5) {
                    vec3 sign = 0.15 + 0.7 * vec3(hash(cell + 3.0 + seed), hash(cell + 7.0 + seed), hash(cell + 11.0 + seed));
                    float letters = step(0.35, rich(vec3(q.x * 2.2, 0.5, seed + cell.x))) * step(abs(f.y - 3.26), 0.13) * step(abs(f.x - bw * 0.5), bw * 0.32);
                    albedo = mix(sign * 0.5, vec3(0.9), letters);
                    glow = albedo * (0.15 + 1.2 * uNight) * (0.4 + 0.6 * letters);
                    rough = 0.5; metal = 0.0;
                }
            }
            if (q.y < 0.9 && q.y > 0.0) albedo *= 0.72 + 0.28 * smoothstep(0.0, 0.9, q.y);    // splashes of the street at the foot of the wall
        }
        // The foot of a wall is darker than its top: less sky reaches it.
        ao *= cityOcclusion(vLocal + N * 6.0) * (0.78 + 0.22 * smoothstep(0.0, 25.0, vLocal.y));
    }
    if (!done) col = siteLight(albedo, metal, rough, n, toEye, ao, cityShadow(p) * sunShare) + glow;
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

}  // namespace

SiteRenderer::SiteRenderer(const std::string& assetsDirectory) : crowd_(assetsDirectory) {
    const std::string groundFs = std::string(kPbrGlsl) + kSiteMaterialGlsl + kGroundFs;
    const std::string buildingFs = std::string(kPbrGlsl) + kSiteMaterialGlsl + kBuildingFs;
    groundProgram_ = siteProgram("site ground", kGroundVs, groundFs.c_str());
    buildingProgram_ = siteProgram("buildings", kBuildingVs, buildingFs.c_str());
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
    for (GLuint i = 0; i < 3; ++i) {
        glEnableVertexAttribArray(2 + i);
        glVertexAttribPointer(2 + i, 4, GL_FLOAT, GL_FALSE, 12 * sizeof(float), reinterpret_cast<void*>(size_t(i) * 4 * sizeof(float)));
        glVertexAttribDivisor(2 + i, 1);
    }
    glBindVertexArray(0);
}

SiteRenderer::~SiteRenderer() {
    for (GLuint b : {groundVbo_, cubeVbo_, buildingVbo_}) glDeleteBuffers(1, &b);
    for (GLuint v : {groundVao_, cubeVao_}) glDeleteVertexArrays(1, &v);
    for (GLuint p : {groundProgram_, buildingProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
    if (cityHeight_) glDeleteTextures(1, &cityHeight_);
}

void SiteRenderer::setSite(const Site& site) {
    site_ = site;
    crowd_.setSite(site);
    // Every building is a stack of boxes: one to three tiers of walls, each narrower than the one below,
    // and round them a plinth, ledges, a cornice and a parapet of stone; on the top roof, machinery,
    // and on the tallest a mast. The tiers also go into the map of roof heights, for the shadows.
    std::vector<float> data;
    std::vector<float> heights(size_t(kCityMapSize) * kCityMapSize, 0.0f);
    boxCount_ = 0;
    auto box = [&](float x, float z, float halfW, float halfD, float bottom, float top, float style, float seed, float kind, bool roof) {
        data.insert(data.end(), {x, z, halfW, halfD, top, style, seed, roof ? 1.0f : 0.0f, bottom, kind, 0.0f, 0.0f});
        ++boxCount_;
    };
    auto shade = [&](float x, float z, float halfW, float halfD, float top) {
        const double scale = kCityMapSize / (2.0 * kCityMapHalfM);
        const int x0 = std::max(0, int(std::ceil((x - halfW + kCityMapHalfM) * scale - 0.5))), x1 = std::min(kCityMapSize - 1, int(std::floor((x + halfW + kCityMapHalfM) * scale - 0.5)));
        const int z0 = std::max(0, int(std::ceil((z - halfD + kCityMapHalfM) * scale - 0.5))), z1 = std::min(kCityMapSize - 1, int(std::floor((z + halfD + kCityMapHalfM) * scale - 0.5)));
        for (int j = z0; j <= z1; ++j)
            for (int i = x0; i <= x1; ++i) heights[size_t(j) * kCityMapSize + size_t(i)] = std::max(heights[size_t(j) * kCityMapSize + size_t(i)], top);
    };
    for (const Building& b : site_.buildings) {
        Rng rng(hashCombine(uint64_t(b.seed), 0x54494552ull));
        const float seed = float(b.seed % 4096) / 4096.0f, style = float(b.style);
        const bool masonry = b.style == 0 || b.style == 1;
        // Tiers: {scale of the footprint, top}, the same boxes the collisions use.
        const std::vector<SolidBox> solid = buildingTiers(b);
        float tiers[3][2] = {{1.0f, b.height}, {0, 0}, {0, 0}};
        const int count = int(std::min<size_t>(3, solid.size()));
        for (int t = 0; t < count; ++t) {
            tiers[t][0] = float(solid[size_t(t)].halfW / double(b.halfW));
            tiers[t][1] = float(solid[size_t(t)].top);
        }
        float bottom = -4.0f;
        for (int t = 0; t < count; ++t) {
            const float hw = b.halfW * tiers[t][0], hd = b.halfD * tiers[t][0], top = tiers[t][1];
            const bool last = t == count - 1;
            box(b.x, b.z, hw, hd, bottom, top, style, seed, 0, last);
            shade(b.x, b.z, hw, hd, top);
            // Parapet: four low walls round the roof, capped by a cornice that overhangs the facade.
            const float wall = 0.35f, rise = masonry ? 1.1f : 0.7f, out = masonry ? 0.45f : 0.12f;
            for (int side = 0; side < 4; ++side) {
                const bool alongX = side < 2;
                const float sign = side % 2 ? 1.0f : -1.0f;
                box(b.x + (alongX ? 0.0f : sign * (hw - wall * 0.5f)), b.z + (alongX ? sign * (hd - wall * 0.5f) : 0.0f), alongX ? hw : wall * 0.5f, alongX ? wall * 0.5f : hd,
                    top - 0.2f, top + rise, style, seed, 1, false);
                box(b.x + (alongX ? 0.0f : sign * (hw + out * 0.5f - 0.2f)), b.z + (alongX ? sign * (hd + out * 0.5f - 0.2f) : 0.0f), alongX ? hw + out : out * 0.5f + 0.2f,
                    alongX ? out * 0.5f + 0.2f : hd + out, top + rise - 0.45f, top + rise, style, seed, 1, false);
            }
            // Ledges every few floors on stone and brick; a band over the shops at street level.
            if (masonry) {
                const float every = 3.6f * float(rng.rangeInt(3, 6));
                for (float y = std::max(bottom, 0.0f) + every; y < top - 5.0f; y += every) box(b.x, b.z, hw + 0.22f, hd + 0.22f, y - 0.32f, y, style, seed, 1, false);
            }
            if (t == 0 && b.style != 2) box(b.x, b.z, hw + 0.30f, hd + 0.30f, 3.55f, 3.95f, style, seed, 1, false);
            bottom = top - 0.5f;
        }
        // Plinth.
        box(b.x, b.z, b.halfW + 0.25f, b.halfD + 0.25f, -4.0f, b.style == 2 ? 0.25f : 0.6f, style, seed, 1, false);
        // Roof machinery on the highest tier: air handlers, and a hut over the stairs.
        const float hw = b.halfW * tiers[count - 1][0], hd = b.halfD * tiers[count - 1][0], roof = tiers[count - 1][1];
        const int units = rng.rangeInt(2, 5);
        for (int k = 0; k < units; ++k) {
            const float uw = float(rng.range(0.9, 2.2)), ud = float(rng.range(0.9, 2.6)), uh = float(rng.range(1.0, 2.2));
            const float ux = float(rng.range(-0.62, 0.62)) * (hw - uw - 0.8f), uz = float(rng.range(-0.62, 0.62)) * (hd - ud - 0.8f);
            const float padChance = seed * 3.7f - std::floor(seed * 3.7f);
            if (padChance >= 0.85f && std::hypot(ux, uz) < 10.5f && hw >= 11.0f && hd >= 11.0f) continue;      // keep the landing circle clear
            box(b.x + ux, b.z + uz, uw, ud, roof, roof + uh, style, seed + 0.01f * float(k), 2, false);
        }
        if (hw > 5.0f && hd > 5.0f) box(b.x + hw * 0.55f, b.z - hd * 0.55f, 1.8f, 1.6f, roof, roof + 2.9f, 0.0f, seed, 1, false);
        if (b.height >= 125.0f) box(b.x, b.z, 0.22f, 0.22f, roof, b.height * 1.34f, style, seed, 3, false);
    }
    glBindBuffer(GL_ARRAY_BUFFER, buildingVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STATIC_DRAW);

    if (cityHeight_) glDeleteTextures(1, &cityHeight_);
    cityHeight_ = 0;
    if (!site_.buildings.empty()) {
        glGenTextures(1, &cityHeight_);
        glBindTexture(GL_TEXTURE_2D, cityHeight_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, kCityMapSize, kCityMapSize, 0, GL_RED, GL_FLOAT, heights.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
}

// Selects one of this renderer's programs: the site's common uniforms, the built materials, the axes.
void SiteRenderer::use(GLuint prog, const SiteView& view) const {
    setSiteCommon(prog, view, noise_);
    const GroundTextures& built = builtTextures();
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, built.albedo);
    setInt(prog, "uAlbedo", 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, built.normal);
    setInt(prog, "uNormalMap", 2);
    glActiveTexture(GL_TEXTURE0);
    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z), float(view.up.x),    float(view.up.y),
                           float(view.up.z),   float(view.north.x), float(view.north.y), float(view.north.z)};
    glUniformMatrix3fv(glGetUniformLocation(prog, "uAxesF"), 1, GL_FALSE, axes);
}

void SiteRenderer::draw(const SiteView& given) {
    SiteView view = given;
    view.cityHeightTex = cityHeight_;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);

    // The ground first, blended into the terrain at its edge and without writing depth: everything
    // else stands on it.
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    use(groundProgram_, view);
    setFloat(groundProgram_, "uCity", site_.city ? 1.0 : 0.0);
    setFloat(groundProgram_, "uRadius", site_.city ? kCityRadiusM : kGatePavingM);
    setFloat(groundProgram_, "uPlanetR", view.planetRadiusM);
    setFloat(groundProgram_, "uOpen", view.gateOpen);
    glUniform2f(glGetUniformLocation(groundProgram_, "uLobes"), site_.lobeA, site_.lobeB);
    glUniform3f(glGetUniformLocation(groundProgram_, "uLawn"), view.lawn[0], view.lawn[1], view.lawn[2]);
    glUniform4f(glGetUniformLocation(groundProgram_, "uShip"), float(view.shipM.x), float(view.shipM.z), float(view.shipDir.x), float(view.shipDir.z));
    setFloat(groundProgram_, "uShipShadow", view.shipShadow);
    glBindVertexArray(groundVao_);
    glDrawArrays(GL_TRIANGLES, 0, groundCount_);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);

    if (boxCount_ > 0) {
        use(buildingProgram_, view);
        glBindVertexArray(cubeVao_);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 36, boxCount_);
    }

    // Then the gate, what moves, and last the surface of the open gate, which is blended over the rest.
    gate_.draw(view);
    crowd_.draw(view);
    gate_.drawSurface(view);
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
