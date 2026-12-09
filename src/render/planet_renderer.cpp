#include "render/planet_renderer.h"

#include "render/pbr_glsl.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <string>

#include "core/frame_trace.h"
#include "core/hash.h"
#include "galaxy/spin.h"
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
constexpr double kSplitFactor = 8.0;        // split a chunk when closer than this many bounding radii
constexpr double kTerrainRelief = 14.0;     // km: bound of the terrain height above or below the radius

// Atmosphere maths shared by the sky and the terrain shaders. The camera sits at distance uCamR from
// the planet centre; a view ray is described by mu, the cosine of its angle with the local vertical.
// uCAtm = uCamR^2 - Ratm^2 and uCGround = uCamR^2 - Rground^2 are computed in double precision on the
// CPU, and the roots are written in their cancellation-free form, so this stays exact at ground level.
const char* kAtmosphereGlsl = R"(
uniform vec3 uPlanetUp;      // unit vector from the planet centre to the camera
uniform vec3 uSunDir;
uniform vec3 uAtmColor;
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
vec3 skyColor(vec3 point) {
    float sun = dot(normalize(point), uSunDir);
    float day = smoothstep(-0.25, 0.3, sun);
    vec3 dusk = mix(vec3(1.0, 0.45, 0.2), uAtmColor, smoothstep(-0.05, 0.4, sun));
    return dusk * day;
}
)";

const char* kTerrainVs = R"(#version 450 core
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal; layout(location=2) in vec4 aCol; layout(location=3) in vec4 aMat;
uniform mat4 uViewProj;
uniform vec3 uOffset;
out vec3 vRel; out vec3 vLocal; out vec3 vNormal; out vec4 vCol; out vec4 vMat;
void main() {
    vRel = aPos + uOffset;
    vLocal = aPos;
    vMat = aMat;
    vNormal = aNormal;
    vCol = aCol;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kTerrainFsHead = R"(#version 450 core
in vec3 vRel; in vec3 vLocal; in vec3 vNormal; in vec4 vCol; in vec4 vMat;
uniform vec3 uSunColor;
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
out vec4 oCol;
const vec3 kTileKm = vec3(0.016, 0.45, 14.0);
float noise(vec3 p) { return texture(uNoise, p).r - 0.5; }
// A material projected along the three axes and blended by how much the ground faces each of them.
vec4 groundColor(vec3 p, vec3 w, float layer) {
    return texture(uGroundAlbedo, vec3(p.yz, layer)) * w.x + texture(uGroundAlbedo, vec3(p.xz, layer)) * w.y + texture(uGroundAlbedo, vec3(p.xy, layer)) * w.z;
}
vec3 groundBump(vec3 p, vec3 w, float layer) {
    vec2 tx = texture(uGroundNormal, vec3(p.yz, layer)).xy * 2.0 - 1.0;
    vec2 ty = texture(uGroundNormal, vec3(p.xz, layer)).xy * 2.0 - 1.0;
    vec2 tz = texture(uGroundNormal, vec3(p.xy, layer)).xy * 2.0 - 1.0;
    return w.x * vec3(0.0, tx.x, tx.y) + w.y * vec3(ty.x, 0.0, ty.y) + w.z * vec3(tz.x, tz.y, 0.0);
}
)";
const char* kTerrainFsBody = R"(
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
void main() {
    vec3 n = normalize(vNormal);
    float dist = length(vRel);
    vec3 view = vRel / dist;
    vec3 albedo = vCol.rgb;
    float rough = 0.85;
    vec3 point = uPlanetUp * uCamR + vRel;          // relative to the planet centre
    vec3 dir = normalize(point);
    bool liquid = vCol.a > 0.5;

    if (uGiant == 1) {
        // Gas: turbulent bands along the latitude.
        float turbulence = noise(dir * 1.3 + uSeed) + 0.5 * noise(dir * 3.7 + uSeed.zxy) + 0.25 * noise(dir * 9.1 + uSeed.yzx);
        float north = dot(dir, uAxis);
        float bands = sin(north * 70.0 + turbulence * 9.0) * 0.5 + sin(north * 23.0 + turbulence * 5.0) * 0.5;
        albedo *= 0.86 + 0.16 * bands + 0.35 * turbulence;
    } else if (!liquid) {
        // Ground. The two materials with the largest share here are textured at two sizes (8 m and
        // 56 m per repetition), the finer one near the camera; where they meet, the higher one wins.
        vec3 p0 = vLocal / kTileKm.x + uTile0, p1 = vLocal / kTileKm.y + uTile1, p2 = vLocal / kTileKm.z + uTile2;
        int first = 0, second = 1;
        if (vMat[1] > vMat[0]) { first = 1; second = 0; }
        for (int i = 2; i < 4; ++i) {
            if (vMat[i] > vMat[first]) { second = first; first = i; }
            else if (vMat[i] > vMat[second]) second = i;
        }
        float layerA = float(uLayers[first]), layerB = float(uLayers[second]);
        vec3 w = pow(abs(n), vec3(4.0));
        w /= w.x + w.y + w.z;
        float far = smoothstep(0.012, 0.09, dist);
        vec3 fineP = p0 * 2.0, midP = p1 * 8.0;
        vec4 a = mix(groundColor(fineP, w, layerA), groundColor(midP, w, layerA), far);
        vec4 b = mix(groundColor(fineP, w, layerB), groundColor(midP, w, layerB), far);
        float share = vMat[second] / max(vMat[first] + vMat[second], 1e-4);
        float blend = clamp((share - 0.5) * 3.0 + (b.a - a.a) * 1.2 + 0.5, 0.0, 1.0) * step(0.004, vMat[second]);
        vec4 ground = mix(a, b, blend);
        vec3 bump = mix(mix(groundBump(fineP, w, layerA), groundBump(midP, w, layerA), far),
                        mix(groundBump(fineP, w, layerB), groundBump(midP, w, layerB), far), blend);
        // Larger features than the textures hold: patches, and the planet-wide markings seen from orbit.
        float mid = noise(p1) + noise(p1.zxy * 3.0 + 0.57);
        float coarse = noise(p2) + noise(p2.yzx * 2.0 + 0.13);
        float macro = noise(dir * 6.0 + uSeed) + 0.6 * noise(dir * 19.0 + uSeed.yzx) + 0.4 * noise(dir * 61.0 + uSeed.zxy);
        albedo *= ground.rgb * 2.0 * clamp(1.0 + 0.40 * mid + 0.45 * coarse + 0.55 * macro, 0.4, 1.7);
        n = normalize(n + (bump - n * dot(bump, n)) * (1.0 - smoothstep(1.0, 6.0, dist)));
        // Roughness of the six grounds: grass, rock, sand, snow, regolith, basalt; the hollows are duller.
        const float kRough[6] = float[6](0.92, 0.74, 0.68, 0.50, 0.88, 0.58);
        rough = clamp(mix(kRough[uLayers[first]], kRough[uLayers[second]], blend) + 0.25 * (0.5 - ground.a), 0.3, 1.0);
    } else {
        // Liquid: small moving waves.
        vec3 p0 = vLocal / kTileKm.x + uTile0, p1 = vLocal / kTileKm.y + uTile1;
        vec3 drift = vec3(uTime * 0.06, uTime * 0.02, uTime * 0.045);
        vec3 wave = vec3(noise(p0 + drift), noise(p0.yzx * 2.0 - drift), noise(p0.zxy * 3.0 + drift.yzx));
        wave += vec3(noise(p1 * 4.0 + drift * 0.3), noise(p1.yzx * 5.0 - drift * 0.3), noise(p1.zxy * 6.0 + drift * 0.2));
        n = normalize(n + (wave - n * dot(wave, n)) * 0.22);
    }

    // The sun, with the sheen each ground has (dull for grass and dust, brighter for snow and wet
    // sand), and under an atmosphere the light of the sky, which keeps the shadows from going black.
    vec3 ambient = vec3(0.015);
    if (uAtmStrength > 0.0 && uGiant == 0) ambient += skyColor(point) * uAtmStrength * 0.20 * (0.65 + 0.35 * max(dot(n, dir), 0.0));
    // Near the camera, the shadows of what stands on the ground (buildings, trees, the ship).
    float sunFade;
    float sunShare = sunShadowAt(uSpin * (vRel + vNormal * 0.0002), sunFade);
    vec3 sunColor = uSunColor * (sunShare < 0.0 ? 1.0 : mix(sunShare, 1.0, sunFade)) * ringShadow(point);
    vec3 col = liquid || uGiant == 1 ? albedo * max(dot(n, uSunDir), 0.0) * sunColor
                                     : pbrLight(albedo, 0.0, rough, n, -view, uSunDir, sunColor);
    col += albedo * ambient;
    if (liquid) {
        vec3 h = normalize(uSunDir - view);
        col += sunColor * pow(max(dot(n, h), 0.0), 120.0) * 1.2 * (1.0 - uEmissive);
        // Lava glows on its own, brighter where it churns.
        col += vCol.rgb * uEmissive * (1.3 + 1.2 * noise(vLocal / kTileKm.y + uTile1 + vec3(uTime * 0.01)));
    }
    if (uClouds > 0.0) {
        // Clouds, seen from above them; they thin out as the ship goes down through their layer.
        vec3 q = dir * 2.3 + uSeed + vec3(uTime * 0.0006, 0.0, 0.0);
        float c = noise(q) * 0.6 + noise(q * 2.7 + 0.4) * 0.3 + noise(q * 7.9 + 0.8) * 0.15 + noise(q * 23.0) * 0.07;
        float cover = smoothstep(0.02, 0.13, c) * uClouds * smoothstep(5.0, 30.0, uAlt);
        col = mix(col, vec3(0.95) * (max(dot(dir, uSunDir), 0.0) * uSunColor + 0.02), cover * 0.93);
    }
    if (uAtmStrength > 0.0) {
        vec2 range = shellRange(dot(view, uPlanetUp));
        float path = max(min(range.y, dist) - range.x, 0.0);
        float weight = max(exp(-uAlt * 3.0 / uShell), 0.1);
        float fog = 1.0 - exp(-path * weight * uAtmStrength * 0.22 / uShell);
        col = mix(col, skyColor(point), fog);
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
    vec3 col = skyColor(point);
    float lit = max(max(col.r, col.g), col.b);
    alpha *= smoothstep(0.0, 0.25, lit);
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
        vec3 gas = mix(uColor * uColor * 0.85, uColor, boil) * (0.50 + 0.70 * boil) + vec3(1.0, 0.93, 0.78) * (boil * boil * boil);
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
    starProgram_ = makeProgram("star", kSkyVs, kStarFs);
    dotProgram_ = makeProgram("dot", kDotVs, kDotFs);
    ringProgram_ = makeProgram("ring", kRingVs, kRingFs);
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
    glDeleteProgram(starProgram_);
    glDeleteProgram(dotProgram_);
    glDeleteProgram(ringProgram_);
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

PlanetRenderer::Chunk* PlanetRenderer::lookup(const ChunkKey& key) {
    auto it = chunks_.find(key);
    if (it == chunks_.end()) return nullptr;
    it->second.lastUsed = frame_;
    return &it->second;
}

void PlanetRenderer::request(const ChunkKey& key) {
    if (pending_.count(key) || pending_.size() >= kMaxPendingChunks) return;
    pending_.insert(key);
    jobs_.submit([shared = shared_, terrain = terrains_[size_t(key.planet)], key, generation = generation_] {
        Result r{generation, key, buildChunk(*terrain, key.face, key.level, key.i, key.j)};
        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->done.push_back(std::move(r));
    });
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
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, nx)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, r)));
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ChunkVertex), reinterpret_cast<void*>(offsetof(ChunkVertex, m0)));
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
        for (int n = 0; n < 4; ++n) {
            kids[n] = {key.planet, key.face, key.level + 1, key.i * 2 + (n & 1), key.j * 2 + (n >> 1)};
            if (!lookup(kids[n])) {
                request(kids[n]);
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
    glUniform3f(glGetUniformLocation(terrainProgram_, "uSeed"), seed[0], seed[1], seed[2]);
    const GLint offsetLoc = glGetUniformLocation(terrainProgram_, "uOffset");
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
        glBindVertexArray(c->vao);
        glDrawElements(GL_TRIANGLES, chunkIndexCount_, GL_UNSIGNED_INT, nullptr);
    }
    glBindVertexArray(0);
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
    temperatureToRgb(system_.star.temp, rgb);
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
    // The point is nearly white whatever the star. The disc has the colour of its temperature, deepened:
    // a screen cannot be bright enough to dazzle and show a colour at once, and the black body's own
    // colours are pale (the Sun's is 1, 0.95, 0.90).
    const double palest = std::max(double(std::min({rgb[0], rgb[1], rgb[2]})), 0.05);
    const double deepen = clampd(std::log(0.3) / std::log(std::min(palest, 0.99)), 2.0, 12.0);
    float color[3];
    for (int i = 0; i < 3; ++i) color[i] = float(lerp(0.5 + 0.5 * rgb[i], std::pow(double(rgb[i]), deepen), stop));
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
        WX_TRACE("planet-rings");
        for (int index : order) drawRings(index, view);
    }
    evict();
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
