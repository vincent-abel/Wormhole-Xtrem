#include "render/site_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <unordered_map>

#include "core/hash.h"
#include "planet/collision.h"
#include "render/ground_textures.h"
#include "render/pbr_glsl.h"

namespace wx {

namespace {

constexpr double kGatePavingM = 34.0;
constexpr int kCityMapSize = 1024;
constexpr GLsizei kFloatsPerInstance = 16;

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
uniform vec2 uLobes;
uniform vec3 uLawn;
uniform vec4 uShip;
uniform float uShipShadow;
out vec4 oCol;
const float kPlaza = 96.0, kBlock = 64.0;
void main() {
    float r = length(vSite), angle = atan(vSite.y, vSite.x);
    float dist = length(vRel) * 1000.0;
    float coarse = texture(uNoise, vec3(vSite * 0.013, 0.31)).r;
    float stain = rich(vec3(vSite * 0.047, 0.55)) * 0.6 + rich(vec3(vSite * 0.21, 0.71)) * 0.4;
    bool ruins = (uState == 1);
    float nightLit = ruins ? 0.0 : uNight;
    vec3 albedo = vec3(0.3), glow = vec3(0.0);
    vec2 bump = vec2(0.0);
    float rough = 0.8, metal = 0.0, alpha = 1.0, hollow = 0.0;

    if (uCity < 0.5 || uEra == 1) {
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
            float southPath = smoothstep(5.5, 1.8, abs(vSite.x + 2.8 * sin(vSite.y * 0.045))) * step(vSite.y, 8.0);
            float spoke = abs(sin(angle * 3.0 + 0.6 * sin(r * 0.035)));
            float dirtMask = clamp(max(1.0 - smoothstep(18.0, 48.0, r), max(southPath, 1.0 - smoothstep(0.10, 0.34, spoke))) * (0.75 + 0.35 * stain), 0.0, 1.0);
            vec3 earth = builtAlbedo(21.0, dirtTex, vec3(0.58, 0.43, 0.28)) * (0.72 + 0.48 * stain);
            vec3 meadow = uLawn * grassTex.rgb * 2.1 * (0.72 + 0.50 * stain);
            albedo = mix(meadow, earth, dirtMask);
            bump = mix(builtBump(8.0, vSite / 5.5) * 1.4, mix(builtBump(21.0, uv), builtBump(22.0, uv), wet) * 1.1, dirtMask);
            rough = 0.92;
            // Inner ancient flagstones directly under gate steps
            float apron = 1.0 - smoothstep(10.5, 19.0, r + (stain - 0.5) * 3.0);
            albedo = mix(albedo, builtAlbedo(23.0, stone, vec3(0.62, 0.58, 0.50)), apron);
            bump = mix(bump, builtBump(23.0, vSite / 3.0), apron);
            float rim = uRadius * (0.78 + 0.14 * sin(3.0 * angle + uLobes.x) + 0.08 * sin(5.0 * angle + uLobes.y));
            alpha = 1.0 - smoothstep(rim - 12.0, rim + 36.0, r + (coarse - 0.5) * 32.0);
            // Warm bonfire/torch glow pools near clearing edge
            glow += vec3(1.0, 0.48, 0.14) * exp(-pow((r - 24.0) / 7.5, 2.0)) * max(0.0, sin(angle * 4.0)) * nightLit * 0.55;
        }
    } else if (r < kPlaza) {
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
            // Sci-Fi luminous cut granite plaza
            float ring = r / 3.0, ri = floor(ring);
            float count = max(6.0, floor(ri * 6.2832 * 3.0 / 3.3));
            float around = (angle / 6.2832 + 0.5) * count + 0.37 * ri;
            float af = fract(around);
            float edge = min(min(fract(ring), 1.0 - fract(ring)) * 3.0, min(af, 1.0 - af) * 6.2832 * max(r, 1.0) / count);
            vec2 slab = vec2(ri, floor(around));
            float tone = hash(slab);
            vec2 uv = vSite / 3.0 + slab * 0.37;
            vec4 stone = builtColour(3.0, uv);

            albedo = builtAlbedo(3.0, stone, vec3(1.16, 1.18, 1.24)) * (0.84 + 0.32 * tone) * (0.80 + 0.38 * stain);
            bump = builtBump(3.0, uv) + (vec2(hash(slab + 1.3), hash(slab + 2.7)) - 0.5) * 0.05;
            rough = builtRough(3.0, stone, 0.34);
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
        vec2 g = vSite / kBlock;
        vec2 lot = floor(g + 0.5);
        vec2 d = abs(fract(g) - 0.5) * kBlock;
        float across = min(d.x, d.y), other = max(d.x, d.y);
        float along = d.y < d.x ? vSite.x : vSite.y;
        bool avenue = abs(vSite.x) < 40.0 && vSite.y < 0.0 && vSite.y > -min(420.0, uRadius * 0.55);

        if (avenue) {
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
            if (uEra == 4 && abs(abs(vSite.x) - 23.0) < 3.4 && !ruins) {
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
            glow += lampCol * exp(-dot(lamp, lamp) / 14.0) * nightLit * (uEra == 2 ? 0.65 : 1.05);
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
                glow += vec3(1.0, 0.62, 0.26) * exp(-dot(torch, torch) / 14.0) * nightLit * 0.70;
            } else {
                vec2 uv = vSite / 2.4;
                vec4 pave = builtColour(uEra == 3 ? 2.0 : 5.0, uv);
                vec3 pTint = uEra == 3 ? vec3(0.68, 0.56, 0.50) : vec3(1.12, 1.14, 1.18);
                albedo = builtAlbedo(uEra == 3 ? 2.0 : 5.0, pave, pTint) * (0.82 + 0.36 * stain);
                bump = builtBump(uEra == 3 ? 2.0 : 5.0, uv);
                rough = uEra == 4 ? 0.62 : 0.78;
                float kerb = line(across - 6.7, 0.2);
                albedo = mix(albedo, vec3(0.84, 0.86, 0.90), kerb * (uEra == 4 ? 0.8 : 0.4));
                vec2 lamp = vec2(across - 8.0, (fract(along / 32.0) - 0.5) * 32.0);
                vec3 lCol = uEra == 4 ? vec3(0.45, 0.85, 1.0) : vec3(1.0, 0.68, 0.34);
                glow += lCol * exp(-dot(lamp, lamp) / 18.0) * nightLit * 0.95;
            }
        } else {
            float kind = hash(lot * 1.37 + 5.0);
            vec2 local = vSite - lot * kBlock;
            float path = max(line(local.x + local.y, 1.2), line(local.x - local.y, 1.2));
            bool lawn = (kind < (uEra == 2 ? 0.65 : (uEra == 3 ? 0.20 : 0.48))) && path < 0.5;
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

        if (ruins) {
            float moss = smoothstep(0.46, 0.74, stain);
            vec4 grass = builtColour(8.0, vSite / 5.5);
            albedo = mix(albedo * 0.66, uLawn * grass.rgb * 1.65, moss * 0.72);
            glow = vec3(0.0);
        }

        float rim = uRadius * (0.78 + 0.14 * sin(3.0 * angle + uLobes.x) + 0.08 * sin(5.0 * angle + uLobes.y));
        alpha = 1.0 - smoothstep(rim - 6.0, rim + 34.0, r + (coarse - 0.5) * 30.0);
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
    vec3 col = siteLight(albedo, metal, rough, n, toEye, ao, sun) + glow * (0.4 + 0.6 * albedo * 3.0);
    oCol = vec4(haze(col, length(vRel)), alpha);
})";

const char* kBuildingVs = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;   // cx, cz, halfW, halfD
layout(location=3) in vec4 aSpan;  // bottom, top, cosYaw, sinYaw
layout(location=4) in vec4 aInfo;  // style, seed, kind, roofFlag
layout(location=5) in vec4 aTint;  // r, g, b, cylFlag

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
    float stain = rich(vec3(vFace.x * 0.9, vFace.y * 0.05, seed * 5.0)) * 0.6 + rich(vec3(vFace * 0.11, seed * 9.0)) * 0.4;

    if (kind == 6) {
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
        float slat = builtPhoto(metalL) ? 1.0 : fract(vFace.y / 0.14);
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
        rough = builtRough(plinthL, c, (uEra == 4) ? 0.48 : 0.78);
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
                bayW = (style == 1) ? 1.8 : ((style == 3) ? 4.8 : 3.4);
                floorH = (style == 1) ? 3.5 : 3.6;
                depth = (style == 1) ? 0.14 : 0.34;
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
                lo = vec2(0.22, 0.90);
                hi = vec2(bw - 0.22, 2.85);
            } else {
                lo = vec2(0.42, 0.85);
                hi = vec2(bw - 0.42, 2.95);
            }
            if (street && style != 1 && uEra >= 3) {
                lo = vec2(0.35, 0.30);
                hi = vec2(bw - 0.35, 2.90);
            }

            bool solid = q.y < 0.0 || (cell.y + 1.0) * floorH > topY - 0.5 || cell.y * floorH < botY - 0.01;
            float h1 = hash(cell + seed * 13.7 + T.x * 3.0);
            float h2 = hash(cell * 1.7 + seed * 5.1 + T.z * 2.0);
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
                    albedo = spandrel ? vTint.rgb * 0.92 : vec3(0.42, 0.48, 0.54);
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
                    float on = step(1.0 - 0.12 - (uEra == 2 ? 0.35 : 0.58) * nightLit, chance);
                    vec3 lamp = uEra == 4
                        ? (h2 > 0.55 ? vec3(0.45, 0.85, 1.0) : vec3(1.0, 0.92, 0.78))
                        : vec3(1.0, 0.64, 0.28);
                    float daylight = (0.20 + 0.55 * exp(-hit.z * 0.55)) * (1.0 - uNight) * (0.5 + 0.5 * dot(uSky, vec3(0.33)));
                    vec3 seen = inside * (daylight + lamp * on * 0.85);
                    vec2 pane = cell * 7.0 + floor(w.x / size.x * panes);
                    float jAmt = 0.025 * (1.0 - farSmooth);
                    vec3 gn = normalize(N + T * (hash(pane + seed) - 0.5) * jAmt + vec3(0.0, 1.0, 0.0) * (hash(pane + seed + 4.7) - 0.5) * jAmt);
                    float fres = 0.14 + 0.86 * pow(1.0 - max(dot(toEye, gn), 0.0), 3.6);
                    vec3 gTint = (uEra == 4) ? vec3(0.36, 0.68, 0.90) : vec3(0.65, 0.62, 0.58);
                    vec3 reflGlass = mirrored(reflect(V, gn), seed);
                    vec3 nearGlass = mix(seen * gTint, reflGlass, fres);
                    vec3 distGlass = mix(vec3(0.20, 0.46, 0.70) * (0.4 + 0.6 * max(dot(N, uSunSite), 0.0)) + lamp * on * 0.28, reflGlass, clamp(fres + 0.25, 0.0, 1.0));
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
    oCol = vec4(haze(col, length(vRel)), 1.0);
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

uint64_t gridKey(int gx, int gz) {
    return (uint64_t(uint32_t(gx)) << 32) | uint64_t(uint32_t(gz));
}

}  // namespace

SiteRenderer::SiteRenderer(const std::string& assetsDirectory) : crowd_(assetsDirectory) {
    const std::string groundFs = std::string(kPbrGlsl) + kBuiltMaterialGlsl + kSiteMaterialGlsl + kGroundFs;
    const std::string buildingFs = std::string(kPbrGlsl) + kBuiltMaterialGlsl + kSiteMaterialGlsl + kBuildingFs;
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
    glBindVertexArray(0);
}

SiteRenderer::~SiteRenderer() {
    for (GLuint b : {groundVbo_, buildingVbo_}) glDeleteBuffers(1, &b);
    glDeleteVertexArrays(1, &groundVao_);
    glDeleteVertexArrays(kArchShapeCount, shapeVaos_.data());
    meshes_.destroy();
    for (GLuint p : {groundProgram_, buildingProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
    if (cityHeight_) glDeleteTextures(1, &cityHeight_);
}

void SiteRenderer::setSite(const Site& site) {
    site_ = site;
    crowd_.setSite(site);

    std::array<std::vector<float>, kArchShapeCount> buckets;
    std::vector<float> heights(size_t(kCityMapSize) * kCityMapSize, 0.0f);
    boxCount_ = 0;

    auto addPart = [&](ArchShape shape, float x, float z, float hw, float hd, float bot, float top, float yawRad,
                       float style, float seed, float kind, bool roof, float r, float g, float bl, float cyl = 0.0f) {
        if (top <= bot + 0.02f || hw <= 0.01f || hd <= 0.01f) return;
        const int idx = int(shape);
        const float c = std::cos(yawRad), s = std::sin(yawRad);
        buckets[size_t(idx)].insert(buckets[size_t(idx)].end(), {
            x, z, hw, hd,
            bot, top, c, s,
            style, seed, kind, roof ? 1.0f : 0.0f,
            r, g, bl, cyl,
        });
        ++boxCount_;
    };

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

    const bool ruins = (site_.state == SettlementState::Ruins);
    std::unordered_map<uint64_t, const Building*> lotGrid;
    lotGrid.reserve(site_.buildings.size());

    for (const Building& b : site_.buildings) {
        const int gx = int(std::lround(double(b.x) / 64.0));
        const int gz = int(std::lround(double(b.z) / 64.0));
        lotGrid[gridKey(gx, gz)] = &b;

        Rng rng(hashCombine(uint64_t(b.seed), 0x54494552ull));
        const float seed = float(b.seed % 4096) / 4096.0f;
        const float style = float(b.style);
        const float yawCardinal = float(rng.rangeInt(0, 3)) * float(kPi * 0.5);

        switch (site_.era) {
        case CivilizationEra::Prehistoric: {
            const float rBase = std::min(b.halfW, b.halfD);
            auto addHut = [&](float hx, float hz, float hwR, float hh, float phaseSeed) {
                const float wH = std::clamp(hh * 0.42f, 1.8f, 3.0f);
                addPart(ArchShape::Cylinder, hx, hz, hwR, hwR, -2.0f, wH, 0.0f, 0.0f, phaseSeed, 0.0f, false,
                        0.76f, 0.58f, 0.40f, 1.0f);
                addPart(ArchShape::Cone, hx, hz, hwR * 1.24f, hwR * 1.24f, wH - 0.35f, hh, 0.0f, 0.0f, phaseSeed,
                        4.0f, true, 0.86f, 0.68f, 0.38f, 1.0f);
                shade(hx, hz, hwR, hwR, hh);
            };
            auto addTree = [&](float tx, float tz, float scaleT) {
                addPart(ArchShape::TaperBox, tx, tz, 0.42f * scaleT, 0.42f * scaleT, -1.0f, 3.8f * scaleT, 0.0f,
                        style, seed, 1.0f, false, 0.46f, 0.32f, 0.20f);
                addPart(ArchShape::Foliage, tx, tz, 2.8f * scaleT, 2.8f * scaleT, 3.0f * scaleT, 7.2f * scaleT,
                        yawCardinal, style, seed, 6.0f, false, 0.90f, 1.0f, 0.88f);
            };
            if (b.style == 0) {
                const float rWall = std::max(2.8f, rBase * 0.56f);
                addHut(b.x, b.z, rWall, b.height, seed);
                addHut(b.x + rWall * 1.6f * std::cos(yawCardinal + 1.2f),
                       b.z + rWall * 1.6f * std::sin(yawCardinal + 1.2f), rWall * 0.68f, b.height * 0.72f, seed);
                if (!ruins) {
                    const float fx = b.x + rWall * 1.45f * std::cos(yawCardinal);
                    const float fz = b.z + rWall * 1.45f * std::sin(yawCardinal);
                    addPart(ArchShape::Cylinder, fx, fz, 1.05f, 1.05f, -0.5f, 0.35f, 0.0f, style, seed, 1.0f, false,
                            0.52f, 0.48f, 0.44f, 1.0f);
                    addPart(ArchShape::Cone, fx, fz, 0.52f, 0.52f, 0.25f, 1.40f, 0.0f, style, seed, 3.0f, false, 1.0f,
                            0.52f, 0.14f, 1.0f);
                }
            } else if (b.style == 1) {
                const float w = std::min(b.halfW, b.halfD) * 0.65f;
                const float d = std::max(b.halfW, b.halfD) * 0.90f;
                const float wallH = std::clamp(b.height * 0.38f, 1.6f, 2.8f);
                addPart(ArchShape::BevelBox, b.x, b.z, w, d, -2.0f, wallH, yawCardinal, style, seed, 0.0f, false, 0.68f,
                        0.52f, 0.36f);
                addPart(ArchShape::GableRoof, b.x, b.z, w * 1.16f, d * 1.08f, wallH - 0.2f, b.height, yawCardinal, style,
                        seed, 4.0f, true, 0.82f, 0.64f, 0.34f);
                shade(b.x, b.z, b.halfW * 0.8f, b.halfD * 0.8f, b.height);
            } else if (b.style == 2) {
                addPart(ArchShape::BevelBox, b.x, b.z, rBase * 0.32f, rBase * 0.24f, -1.0f, 0.9f, yawCardinal, style,
                        seed, 1.0f, true, 0.58f, 0.55f, 0.50f);
                const int stones = 6;
                const float rad = std::max(3.5f, rBase * 0.66f);
                for (int k = 0; k < stones; ++k) {
                    const float a = float(2.0 * kPi * double(k) / stones) + seed * 3.0f;
                    const float sx = b.x + rad * std::cos(a), sz = b.z + rad * std::sin(a);
                    const float sh = b.height * float(rng.range(0.55, 1.0));
                    addPart(ArchShape::TaperBox, sx, sz, 0.85f, 0.55f, -1.0f, sh, a, style, seed, 1.0f, true, 0.60f,
                            0.58f, 0.54f);
                    shade(sx, sz, 0.85f, 0.85f, sh);
                }
            } else {
                const float rMound = std::max(3.2f, rBase * 0.72f);
                const float moundH = std::max(1.8f, b.height * 0.42f);
                addPart(ArchShape::TaperBox, b.x, b.z, rMound, rMound, -2.0f, moundH, yawCardinal, style, seed, 1.0f,
                        false, 0.62f, 0.52f, 0.38f);
                addPart(ArchShape::Cylinder, b.x, b.z, 0.65f, 0.65f, moundH - 0.3f, b.height * 1.15f, 0.0f, style, seed,
                        1.0f, true, 0.56f, 0.38f, 0.24f, 1.0f);
                shade(b.x, b.z, rMound * 0.8f, rMound * 0.8f, b.height);
            }
            if (rng.uniform() < 0.75) {
                addTree(b.x - b.halfW * 1.15f, b.z + b.halfD * 0.95f, float(rng.range(0.85, 1.35)));
            }
            break;
        }

        case CivilizationEra::Medieval: {
            const float hw = b.halfW * 0.84f, hd = b.halfD * 0.84f;
            if (b.style == 0) {
                const float groundH = std::min(3.8f, b.height * 0.34f);
                const float wallTop = b.height;
                const float ridgeYaw = (hw > hd) ? yawCardinal + float(kPi * 0.5) : yawCardinal;
                const float rw = (hw > hd) ? hd : hw, rd = (hw > hd) ? hw : hd;
                const float roofH = std::clamp(rw * 0.72f, 3.8f, 8.5f);
                addPart(ArchShape::BevelBox, b.x, b.z, hw * 0.94f, hd * 0.94f, -3.0f, groundH, yawCardinal, 2.0f, seed,
                        0.0f, false, 0.78f, 0.73f, 0.64f);
                addPart(ArchShape::BevelBox, b.x, b.z, hw, hd, groundH - 0.15f, wallTop, yawCardinal, 0.0f, seed, 0.0f,
                        false, 0.92f, 0.87f, 0.76f);
                const bool redTile = rng.uniform() < 0.70;
                addPart(ArchShape::GableRoof, b.x, b.z, rw * 1.06f, rd * 1.04f, wallTop - 0.15f, wallTop + roofH,
                        ridgeYaw, style, seed, 4.0f, true, redTile ? 0.76f : 0.38f, redTile ? 0.36f : 0.42f,
                        redTile ? 0.24f : 0.48f);
                addPart(ArchShape::BevelBox, b.x + rw * 0.42f, b.z - rd * 0.30f, 0.65f, 0.65f, wallTop,
                        wallTop + roofH + 1.8f, 0.0f, style, seed, 1.0f, false, 0.68f, 0.64f, 0.58f);
                shade(b.x, b.z, hw, hd, wallTop + roofH);
            } else if (b.style == 1) {
                const float wallTop = b.height;
                const float ridgeYaw = (hw > hd) ? float(kPi * 0.5) : 0.0f;
                const float rw = (hw > hd) ? hd : hw, rd = (hw > hd) ? hw : hd;
                const float roofH = std::clamp(rw * 0.60f, 3.5f, 7.5f);
                addPart(ArchShape::BevelBox, b.x, b.z, hw, hd, -3.0f, wallTop, 0.0f, 1.0f, seed, 0.0f, false, 0.88f,
                        0.82f, 0.72f);
                addPart(ArchShape::HipRoof, b.x, b.z, rw * 1.06f, rd * 1.06f, wallTop - 0.12f, wallTop + roofH,
                        ridgeYaw, style, seed, 4.0f, true, 0.64f, 0.34f, 0.24f);
                const float tx = b.x + hw * 0.78f, tz = b.z + hd * 0.78f;
                addPart(ArchShape::Cylinder, tx, tz, 2.2f, 2.2f, -2.0f, wallTop + 3.2f, 0.0f, style, seed, 1.0f, false,
                        0.80f, 0.75f, 0.66f, 1.0f);
                addPart(ArchShape::Cone, tx, tz, 2.45f, 2.45f, wallTop + 3.1f, wallTop + 7.4f, 0.0f, style, seed, 4.0f,
                        true, 0.34f, 0.38f, 0.46f, 1.0f);
                shade(b.x, b.z, hw, hd, wallTop + roofH);
            } else if (b.style == 2) {
                // Fortified stone castle keep + 4 corner turrets + arched gatehouse
                const float kw = hw * 0.74f, kd = hd * 0.74f;
                addPart(ArchShape::TaperBox, b.x, b.z, kw * 1.15f, kd * 1.15f, -4.0f, 3.5f, 0.0f, style, seed, 1.0f,
                        false, 0.70f, 0.66f, 0.58f);
                addPart(ArchShape::BevelBox, b.x, b.z, kw, kd, 3.2f, b.height, 0.0f, 2.0f, seed, 0.0f, true, 0.84f,
                        0.79f, 0.69f);
                // Crenellated battlements around keep roof
                for (int m = -1; m <= 1; m += 2) {
                    addPart(ArchShape::BevelBox, b.x, b.z + float(m) * (kd - 0.5f), kw * 0.28f, 0.5f, b.height,
                            b.height + 1.5f, 0.0f, style, seed, 1.0f, false, 0.82f, 0.77f, 0.67f);
                    addPart(ArchShape::BevelBox, b.x + float(m) * (kw - 0.5f), b.z, 0.5f, kd * 0.28f, b.height,
                            b.height + 1.5f, 0.0f, style, seed, 1.0f, false, 0.82f, 0.77f, 0.67f);
                }
                addPart(ArchShape::Arch, b.x, b.z - kd - 0.4f, std::min(4.2f, kw * 0.48f), 1.4f, 0.0f, 6.2f, 0.0f,
                        style, seed, 1.0f, false, 0.72f, 0.68f, 0.60f);
                for (float sx : {-1.0f, 1.0f})
                    for (float sz : {-1.0f, 1.0f}) {
                        const float cx = b.x + sx * kw * 0.88f, cz = b.z + sz * kd * 0.88f;
                        const float th = b.height + 3.6f;
                        addPart(ArchShape::Cylinder, cx, cz, 2.5f, 2.5f, -2.0f, th, 0.0f, style, seed, 1.0f, false,
                                0.74f, 0.69f, 0.61f, 1.0f);
                        addPart(ArchShape::Cone, cx, cz, 2.75f, 2.75f, th - 0.2f, th + 5.2f, 0.0f, style, seed, 4.0f,
                                true, 0.34f, 0.38f, 0.46f, 1.0f);
                    }
                shade(b.x, b.z, kw, kd, b.height + 4.0f);
            } else {
                // Gothic Abbey / Bell Spire + Flying Buttresses
                const float naveH = b.height * 0.55f;
                addPart(ArchShape::BevelBox, b.x, b.z, hw * 0.76f, hd * 0.88f, -4.0f, naveH, 0.0f, 3.0f, seed, 0.0f,
                        false, 0.82f, 0.77f, 0.68f);
                addPart(ArchShape::GableRoof, b.x, b.z, hw * 0.80f, hd * 0.90f, naveH - 0.1f, naveH + 6.0f, 0.0f,
                        style, seed, 4.0f, false, 0.36f, 0.40f, 0.46f);
                for (float zf : {-0.45f, 0.45f}) {
                    addPart(ArchShape::Arch, b.x, b.z + zf * hd, hw * 1.04f, 1.1f, 0.0f, naveH * 0.85f, 0.0f, style,
                            seed, 1.0f, false, 0.76f, 0.71f, 0.62f);
                }
                const float tw = std::min(hw, hd) * 0.42f;
                const float towerTop = b.height * 0.86f;
                addPart(ArchShape::BevelBox, b.x, b.z, tw, tw, naveH - 1.0f, towerTop, 0.0f, 3.0f, seed, 0.0f, false,
                        0.84f, 0.79f, 0.70f);
                addPart(ArchShape::Cone, b.x, b.z, tw * 1.08f, tw * 1.08f, towerTop - 0.2f, b.height + 11.0f, 0.0f,
                        style, seed, 4.0f, true, 0.34f, 0.39f, 0.48f, 1.0f);
                addPart(ArchShape::Cylinder, b.x, b.z, 0.22f, 0.22f, b.height + 10.5f, b.height + 14.5f, 0.0f, style,
                        seed, 2.0f, false, 0.75f, 0.65f, 0.38f, 1.0f);
                shade(b.x, b.z, hw * 0.8f, hd * 0.85f, b.height + 8.0f);
            }
            break;
        }

        case CivilizationEra::Industrial: {
            const float hw = b.halfW * 0.90f, hd = b.halfD * 0.90f;
            if (b.style == 0) {
                const float hallH = std::min(b.height, 26.0f);
                addPart(ArchShape::BevelBox, b.x, b.z, hw, hd, -4.0f, 1.6f, 0.0f, style, seed, 1.0f, false, 0.56f,
                        0.54f, 0.52f);
                addPart(ArchShape::BevelBox, b.x, b.z, hw * 0.96f, hd * 0.96f, 1.5f, hallH, 0.0f, 0.0f, seed, 0.0f,
                        false, 0.88f, 0.44f, 0.32f);
                addPart(ArchShape::Sawtooth, b.x, b.z, hw * 0.98f, hd * 0.98f, hallH - 0.1f, hallH + 4.8f, yawCardinal,
                        style, seed, 4.0f, true, 0.48f, 0.54f, 0.60f);
                const float sx = b.x + hw * 0.68f, sz = b.z + hd * 0.68f;
                const float stackTop = hallH + 16.0f + seed * 12.0f;
                addPart(ArchShape::TaperBox, sx, sz, 2.2f, 2.2f, 0.0f, 8.0f, 0.0f, style, seed, 1.0f, false, 0.78f,
                        0.40f, 0.30f);
                addPart(ArchShape::Cylinder, sx, sz, 1.45f, 1.45f, 7.5f, stackTop, 0.0f, style, seed, 3.0f, false,
                        0.52f, 0.32f, 0.26f, 1.0f);
                shade(b.x, b.z, hw, hd, hallH + 4.5f);
            } else if (b.style == 1) {
                const float wallTop = b.height;
                addPart(ArchShape::BevelBox, b.x, b.z, hw, hd, -4.0f, 4.2f, 0.0f, style, seed, 1.0f, false, 0.76f,
                        0.72f, 0.65f);
                addPart(ArchShape::BevelBox, b.x, b.z, hw * 0.94f, hd * 0.94f, 4.0f, wallTop, 0.0f, 1.0f, seed, 0.0f,
                        false, 0.86f, 0.46f, 0.34f);
                addPart(ArchShape::HipRoof, b.x, b.z, hw * 0.98f, hd * 0.98f, wallTop - 0.1f, wallTop + 4.5f, 0.0f,
                        style, seed, 4.0f, true, 0.34f, 0.36f, 0.40f);
                addPart(ArchShape::Cylinder, b.x - hw * 0.45f, b.z - hd * 0.45f, 1.6f, 1.6f, wallTop + 3.5f,
                        wallTop + 7.2f, 0.0f, style, seed, 2.0f, false, 0.46f, 0.40f, 0.36f, 1.0f);
                shade(b.x, b.z, hw, hd, wallTop + 4.5f);
            } else if (b.style == 2) {
                const float hallTop = b.height * 0.78f;
                const float domeR = std::min(hw, hd) * 0.60f;
                const float drumH = std::clamp(domeR * 0.42f, 2.5f, 5.2f);
                const float domeH = domeR * 0.82f;
                addPart(ArchShape::BevelBox, b.x, b.z, hw, hd, -4.0f, hallTop, 0.0f, 2.0f, seed, 0.0f, false, 0.86f,
                        0.80f, 0.70f);
                addPart(ArchShape::Arch, b.x, b.z - hd - 0.4f, hw * 0.55f, 1.4f, 0.0f, 7.5f, 0.0f, style, seed, 1.0f,
                        false, 0.80f, 0.75f, 0.66f);
                addPart(ArchShape::Cylinder, b.x, b.z, domeR, domeR, hallTop - 0.3f, hallTop + drumH, 0.0f, style, seed,
                        1.0f, false, 0.84f, 0.78f, 0.68f, 1.0f);
                addPart(ArchShape::Dome, b.x, b.z, domeR * 0.96f, domeR * 0.96f, hallTop + drumH - 0.2f,
                        hallTop + drumH + domeH, 0.0f, style, seed, 4.0f, true, 0.36f, 0.74f, 0.58f, 1.0f);
                addPart(ArchShape::Cylinder, b.x, b.z, 0.6f, 0.6f, hallTop + drumH + domeH - 0.3f,
                        hallTop + drumH + domeH + 2.8f, 0.0f, style, seed, 2.0f, false, 0.55f, 0.50f, 0.40f, 1.0f);
                shade(b.x, b.z, hw, hd, hallTop + drumH + domeH * 0.6f);
            } else {
                const float rad = std::min(hw, hd) * 0.72f;
                const float cylTop = b.height * 0.82f;
                const float capH = rad * 0.34f;
                addPart(ArchShape::Cylinder, b.x, b.z, rad, rad, -4.0f, cylTop, 0.0f, style, seed, 2.0f, false,
                        0.38f, 0.42f, 0.46f, 1.0f);
                addPart(ArchShape::Dome, b.x, b.z, rad * 0.96f, rad * 0.96f, cylTop - 0.2f, cylTop + capH, 0.0f,
                        style, seed, 2.0f, true, 0.42f, 0.45f, 0.50f, 1.0f);
                for (int gIdx = 0; gIdx < 6; ++gIdx) {
                    const float angG = float(2.0 * kPi * double(gIdx) / 6.0);
                    addPart(ArchShape::BevelBox, b.x + rad * 1.02f * std::cos(angG), b.z + rad * 1.02f * std::sin(angG),
                            0.45f, 0.45f, 0.0f, cylTop + 1.8f, angG, style, seed, 2.0f, false, 0.30f, 0.34f, 0.38f);
                }
                addPart(ArchShape::TaperBox, b.x + rad * 0.85f, b.z - rad * 0.85f, 2.0f, 2.0f, -2.0f, b.height * 1.15f,
                        0.0f, style, seed, 3.0f, false, 0.56f, 0.34f, 0.28f);
                shade(b.x, b.z, rad, rad, cylTop);
            }
            break;
        }

        case CivilizationEra::SciFi:
        case CivilizationEra::None: {
            const std::vector<SolidBox> solid = buildingTiers(b);
            float tiers[3][2] = {{1.0f, b.height}, {0, 0}, {0, 0}};
            const int count = int(std::min<size_t>(3, solid.size()));
            for (int t = 0; t < count; ++t) {
                tiers[t][0] = float(solid[size_t(t)].halfW / double(b.halfW));
                tiers[t][1] = float(solid[size_t(t)].top);
            }
            const bool isCyl = (b.style == 1);
            const bool isBio = (b.style == 2);
            const bool isMono = (b.style == 3);
            const float wallStyle = (b.style == 1) ? 1.0f : (b.style == 2 ? 0.0f : (b.style == 3 ? 3.0f : 0.0f));
            float wr = 0.98f, wg = 0.99f, wb = 1.00f;
            if (isCyl) { wr = 0.88f; wg = 0.94f; wb = 1.00f; }
            else if (isBio) { wr = 0.99f; wg = 0.96f; wb = 0.90f; }
            else if (isMono) { wr = 0.72f; wg = 0.78f; wb = 0.86f; }

            // Ground plinth podium
            addPart(ArchShape::BevelBox, b.x, b.z, b.halfW + 0.35f, b.halfD + 0.35f, -4.0f, 1.2f, 0.0f, wallStyle, seed,
                    1.0f, false, 0.74f, 0.80f, 0.88f);

            float bottom = 0.8f;
            for (int t = 0; t < count; ++t) {
                const float hw = b.halfW * tiers[t][0], hd = b.halfD * tiers[t][0], top = tiers[t][1];
                const bool last = (t == count - 1);
                if (isCyl) {
                    const float rCyl = std::min(hw, hd) * 0.94f;
                    addPart(ArchShape::Cylinder, b.x, b.z, rCyl, rCyl, bottom, top, 0.0f, 1.0f, seed, 0.0f, last, wr,
                            wg, wb, 1.0f);
                    addPart(ArchShape::Cylinder, b.x, b.z, rCyl * 1.06f, rCyl * 1.06f, top - 0.5f, top + 0.6f, 0.0f,
                            wallStyle, seed, 1.0f, false, 0.88f, 0.92f, 0.97f, 1.0f);
                    shade(b.x, b.z, rCyl, rCyl, top);
                } else {
                    const ArchShape bodyShape = isBio ? ArchShape::TaperBox : ArchShape::BevelBox;
                    addPart(bodyShape, b.x, b.z, hw, hd, bottom, top, 0.0f, wallStyle, seed, 0.0f, last, wr, wg, wb);
                    addPart(ArchShape::BevelBox, b.x, b.z, hw * (isBio ? 0.72f : 1.02f), hd * (isBio ? 0.72f : 1.02f),
                            top - 0.5f, top + 0.5f, 0.0f, wallStyle, seed, 1.0f, false, 0.82f, 0.87f, 0.94f);
                    shade(b.x, b.z, hw, hd, top);
                }
                if (isBio && !ruins && top < 120.0f) {
                    addPart(ArchShape::Foliage, b.x + hw * 0.42f, b.z - hd * 0.42f, 2.2f, 2.2f, top + 0.4f, top + 4.4f,
                            0.0f, style, seed, 6.0f, false, 0.95f, 1.0f, 0.95f);
                }
                bottom = top - 0.4f;
            }

            // Sculptural crowns replacing ugly rooftop machinery cubes
            const float hw = b.halfW * tiers[count - 1][0], hd = b.halfD * tiers[count - 1][0], roof = tiers[count - 1][1];
            const float rCrown = std::min(hw, hd);
            if (b.style == 0) {
                if (b.height >= 45.0f) {
                    addPart(ArchShape::Arch, b.x, b.z, rCrown * 0.78f, rCrown * 0.14f, roof, roof + 8.5f, 0.0f, style,
                            seed, 1.0f, false, 0.92f, 0.95f, 0.99f);
                    addPart(ArchShape::Arch, b.x, b.z, rCrown * 0.78f, rCrown * 0.14f, roof, roof + 8.5f,
                            float(kPi * 0.5), style, seed, 1.0f, false, 0.92f, 0.95f, 0.99f);
                }
            } else if (b.style == 1) {
                addPart(ArchShape::Dome, b.x, b.z, rCrown * 0.78f, rCrown * 0.78f, roof + 0.4f,
                        roof + std::max(3.5f, rCrown * 0.55f), 0.0f, style, seed, 5.0f, false, 0.75f, 0.92f, 1.0f,
                        1.0f);
            } else if (b.style == 2) {
                addPart(ArchShape::Dome, b.x, b.z, rCrown * 0.54f, rCrown * 0.54f, roof + 0.4f,
                        roof + std::max(3.0f, rCrown * 0.45f), 0.0f, style, seed, 5.0f, false, 0.72f, 0.95f, 0.88f,
                        1.0f);
            } else {
                addPart(ArchShape::SlantRoof, b.x, b.z, hw * 0.64f, hd * 0.64f, roof + 0.2f, roof + 5.5f, yawCardinal,
                        style, seed, 4.0f, false, 0.28f, 0.46f, 0.72f);
            }

            if (b.height >= 120.0f) {
                addPart(ArchShape::Cylinder, b.x, b.z, 0.34f, 0.34f, roof, b.height * 1.32f, 0.0f, style, seed, 3.0f,
                        false, 0.38f, 0.90f, 1.0f, 1.0f);
            }
            break;
        }
        }
    }

    // Sci-Fi suspended glazed skybridges linking adjacent tall towers across city streets
    if (site_.era == CivilizationEra::SciFi && !ruins) {
        for (const auto& kv : lotGrid) {
            const Building& a = *kv.second;
            if (a.height < 40.0f) continue;
            const int gx = int(std::lround(double(a.x) / 64.0));
            const int gz = int(std::lround(double(a.z) / 64.0));
            const int dirs[2][2] = {{1, 0}, {0, 1}};
            for (const auto& d : dirs) {
                const auto it = lotGrid.find(gridKey(gx + d[0], gz + d[1]));
                if (it == lotGrid.end()) continue;
                const Building& o = *it->second;
                if (o.height < 40.0f) continue;
                // Do not bridge across the open south boulevard
                if (d[0] == 1 && (a.x < 0.0f) != (o.x < 0.0f) && a.z < 0.0f && a.z > -420.0f) continue;
                Rng brng(hashCombine(uint64_t(a.seed), uint64_t(o.seed), 0x425249444745ull));
                if (brng.uniform() > 0.40) continue;

                const float yLow = std::clamp(std::min(a.height, o.height) * float(brng.range(0.45, 0.72)), 18.0f, 75.0f);
                const float mx = 0.5f * (a.x + o.x), mz = 0.5f * (a.z + o.z);
                const float dx = o.x - a.x, dz = o.z - a.z;
                const float spanHalf = std::max(4.0f, 0.5f * std::hypot(dx, dz) - 8.0f);
                const float angle = std::atan2(dx, dz);
                const float seedB = float(a.seed % 4096) / 4096.0f;

                addPart(ArchShape::BevelBox, mx, mz, 2.6f, spanHalf, yLow, yLow + 0.55f, angle, 0.0f, seedB, 2.0f, false,
                        0.72f, 0.78f, 0.86f);
                addPart(ArchShape::BevelBox, mx, mz, 2.3f, spanHalf, yLow + 0.55f, yLow + 3.25f, angle, 0.0f, seedB,
                        5.0f, false, 0.75f, 0.92f, 1.0f);
                addPart(ArchShape::BevelBox, mx, mz, 2.7f, spanHalf, yLow + 3.25f, yLow + 3.75f, angle, 0.0f, seedB,
                        1.0f, false, 0.92f, 0.95f, 0.99f);
            }
        }
    }

    // Pack all non-empty ArchShape buckets into one contiguous instance VBO
    std::vector<float> flat;
    GLsizei runningOffset = 0;
    for (int s = 0; s < kArchShapeCount; ++s) {
        shapeOffsets_[size_t(s)] = runningOffset;
        const GLsizei cnt = GLsizei(buckets[size_t(s)].size() / kFloatsPerInstance);
        shapeCounts_[size_t(s)] = cnt;
        runningOffset += cnt;
        flat.insert(flat.end(), buckets[size_t(s)].begin(), buckets[size_t(s)].end());
    }
    glBindBuffer(GL_ARRAY_BUFFER, buildingVbo_);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(flat.size() * sizeof(float)), flat.data(), GL_STATIC_DRAW);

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

void SiteRenderer::use(GLuint prog, const SiteView& view) const {
    setSiteCommon(prog, view, noise_);
    setInt(prog, "uEra", int(site_.era));
    setInt(prog, "uState", int(site_.state));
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

void SiteRenderer::draw(const SiteView& given) {
    SiteView view = given;
    view.cityHeightTex = cityHeight_;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);

    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    use(groundProgram_, view);
    setFloat(groundProgram_, "uCity", site_.city ? 1.0 : 0.0);
    setFloat(groundProgram_, "uRadius", site_.city ? double(site_.cityRadius) : kGatePavingM);
    setFloat(groundProgram_, "uPlanetR", view.planetRadiusM);
    setFloat(groundProgram_, "uOpen", view.gateOpen);
    glUniform2f(glGetUniformLocation(groundProgram_, "uLobes"), site_.lobeA, site_.lobeB);
    glUniform3f(glGetUniformLocation(groundProgram_, "uLawn"), view.lawn[0], view.lawn[1], view.lawn[2]);
    glUniform4f(glGetUniformLocation(groundProgram_, "uShip"), float(view.shipM.x), float(view.shipM.z),
                float(view.shipDir.x), float(view.shipDir.z));
    setFloat(groundProgram_, "uShipShadow", view.shipShadow);
    glBindVertexArray(groundVao_);
    glDrawArrays(GL_TRIANGLES, 0, groundCount_);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);

    if (boxCount_ > 0) {
        use(buildingProgram_, view);
        glUniform3f(glGetUniformLocation(buildingProgram_, "uLawn"), view.lawn[0], view.lawn[1], view.lawn[2]);
        for (int s = 0; s < kArchShapeCount; ++s) {
            if (shapeCounts_[size_t(s)] == 0) continue;
            glBindVertexArray(shapeVaos_[size_t(s)]);
            bindInstanceAttribsAtOffset(buildingVbo_, shapeOffsets_[size_t(s)]);
            glDrawArraysInstanced(GL_TRIANGLES, 0, meshes_.vertexCount(static_cast<ArchShape>(s)),
                                  shapeCounts_[size_t(s)]);
        }
    }

    gate_.draw(view);
    crowd_.draw(view);
    gate_.drawSurface(view);
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

}  // namespace wx
