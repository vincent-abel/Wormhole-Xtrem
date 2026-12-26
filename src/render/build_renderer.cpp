#include "render/build_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "build/prefabs.h"
#include "image/image_decode.h"
#include "model/build_dress.h"
#include "model/gltf.h"
#include "model/tangents.h"
#include "render/gl_util.h"
#include "render/ground_textures.h"
#include "render/pbr_glsl.h"
#include "render/site_common.h"

namespace wx::build {

namespace {

const char* kBuildVs = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aBox;    // cx, cz, halfW, halfD
layout(location=3) in vec4 aSpan;   // bottom, top, cosYaw, sinYaw
layout(location=4) in vec4 aStyle;  // material, flags, ghostMode, 0
layout(location=5) in vec4 aTint;   // r, g, b, a

out vec3 vRel;
out vec3 vLocal;
out vec3 vN;
out vec3 vNormPos;
out vec2 vFace;
out vec2 vInset;
flat out vec4 vStyle;
flat out vec4 vTint;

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
    vN = normalize(vec3(nScaled.x * c - nScaled.z * s, nScaled.y, nScaled.x * s + nScaled.z * c));
    vNormPos = aPos;
    bool alongZ = abs(aNormal.x) > abs(aNormal.z);
    vFace = abs(aNormal.y) > 0.6 ? vec2(lx, lz) : vec2(alongZ ? lz : lx, ly - aSpan.x);
    vInset = abs(aNormal.y) > 0.6
        ? vec2(aBox.z - abs(lx), aBox.w - abs(lz))
        : vec2((alongZ ? aBox.w - abs(lz) : aBox.z - abs(lx)), min(ly - aSpan.x, aSpan.y - ly));
    vStyle = aStyle;
    vTint = aTint;
    gl_Position = uViewProj * vec4(vRel, 1.0);
}
)";

const char* kBuildFs = R"(
in vec3 vRel;
in vec3 vLocal;
in vec3 vN;
in vec3 vNormPos;
in vec2 vFace;
in vec2 vInset;
flat in vec4 vStyle;
flat in vec4 vTint;

uniform mat3 uAxesF;
uniform float uTiles[9];

out vec4 oCol;


void main() {
    vec3 N = normalize(vN);
    vec3 V = normalize(vRel * uAxesF);
    vec3 toEye = -V;
    float ghost = vStyle.z;

    if (ghost > 0.5) {
        float fres = 0.25 + 0.75 * pow(1.0 - max(dot(toEye, N), 0.0), 2.5);
        vec3 base = ghost < 1.5 ? vec3(0.20, 0.92, 0.46) : vec3(0.96, 0.24, 0.20);
        float edge = 1.0 - smoothstep(0.0, 0.14, min(vInset.x, vInset.y));
        oCol = vec4(base * (0.7 + 0.6 * edge), clamp(0.32 + 0.35 * fres + 0.2 * edge, 0.0, 0.85));
        return;
    }

    int matIdx = clamp(int(vStyle.x + 0.5), 0, 8);
    int flags = int(vStyle.y + 0.5);
    bool isGlass = (flags & 1) != 0;
    bool isEmissive = (flags & 2) != 0;
    bool isChamfer = (flags & 4) != 0;
    bool isFoliage = (flags & 8) != 0;
    bool isMarkings = (flags & 16) != 0;

    if (isEmissive) {
        float pulse = 0.90 + 0.10 * sin(uTime * 3.0 + vLocal.x * 0.2);
        vec3 glow = vTint.rgb * mix(1.4, 2.5, uNight) * pulse;
        oCol = vec4(haze(glow, length(vRel)), 1.0);
        return;
    }

    if (isGlass) {
        float ndv = max(dot(toEye, N), 0.0);
        float fres = 0.10 + 0.90 * pow(1.0 - ndv, 3.8);
        vec3 R = reflect(-toEye, N);
        vec3 daySky = pbrSky(R, vec3(0.0, 1.0, 0.0), skyAbove() * 1.60, skyBelow() * 0.65, 0.03);
        vec3 horizonGlow = mix(uSky * 1.25 + vec3(0.14, 0.16, 0.20), vec3(0.06, 0.09, 0.15), uNight) * exp(-abs(R.y) * 9.0) * 0.65;
        vec3 nightSky = mix(vec3(0.025, 0.035, 0.055), vec3(0.08, 0.13, 0.22), smoothstep(-0.15, 0.65, R.y));
        vec3 refl = mix(daySky, max(daySky, nightSky), uNight) + horizonGlow;
        vec3 tintGlass = mix(vec3(0.015, 0.030, 0.048), vTint.rgb * 0.16, 0.35);
        vec3 glassCol = mix(tintGlass, refl, fres);
        float warmGlow = uNight * (0.55 + 0.45 * sin(vLocal.x * 1.7 + vLocal.y * 2.3)) * (1.0 - 0.55 * fres);
        glassCol += vec3(0.98, 0.72, 0.36) * warmGlow * 0.50;
        float sunVis = cityShadow(vLocal + N * 0.5);
        glassCol += pbrLight(vec3(0.0), 0.0, 0.035, N, toEye, uSunSite, uSunColor * sunVis * 1.7);
        oCol = vec4(haze(glassCol, length(vRel)), 1.0);
        return;
    }

    if (isFoliage) {
        float leafN = texture(uNoise, vLocal * 0.45).r;
        float fineN = texture(uNoise, vLocal * 1.9).r;
        vec3 leafCol = vTint.rgb * mix(0.68, 1.24, leafN * 0.7 + fineN * 0.3);
        vec3 nLeaf = normalize(N + vec3(leafN - 0.5, fineN - 0.5, leafN - 0.5) * 0.35);
        float sun = cityShadow(vLocal + nLeaf * 0.6);
        float ao = cityOcclusion(vLocal + nLeaf * 0.4);
        float wrap = clamp((dot(nLeaf, uSunSite) + 0.45) / 1.45, 0.0, 1.0);
        vec3 col = leafCol * (uSunColor * sun * wrap * 1.15)
                 + pbrAmbient(leafCol, 0.0, 0.85, nLeaf, toEye, ao, vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow());
        oCol = vec4(haze(col, length(vRel)), 1.0);
        return;
    }

    float tile = uTiles[matIdx];
    vec2 uv = vFace / tile;
    vec4 tex = builtColour(float(matIdx), uv);
    vec2 bmp = builtBump(float(matIdx), uv);

    float dist = length(vRel) * 1000.0;
    float fade = 1.0 - smoothstep(60.0, 350.0, dist);
    bmp *= fade * 0.72;

    vec3 upRef = abs(N.y) > 0.92 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
    vec3 T = normalize(cross(upRef, N));
    vec3 B = cross(N, T);
    vec3 n = normalize(N + T * bmp.x + B * bmp.y);

    float texLum = clamp(dot(tex.rgb, vec3(0.30, 0.59, 0.11)), 0.04, 1.0);
    vec3 texBalanced = mix(vec3(0.88), clamp(tex.rgb / max(texLum, 0.12) * 0.78, 0.0, 1.25), 0.38) * (0.78 + 0.28 * texLum);
    vec3 albedo = builtPhoto(float(matIdx)) ? builtPhotoAlbedo(float(matIdx), tex.rgb, vTint.rgb) : texBalanced * vTint.rgb;

    if (isMarkings && N.y > 0.65) {
        vec2 p = vNormPos.xz;
        float r = length(p);
        float ring = smoothstep(0.035, 0.015, abs(r - 0.64));
        float outerRing = smoothstep(0.025, 0.010, abs(r - 0.84));
        float hBarL = step(abs(p.x + 0.18), 0.045) * step(abs(p.y), 0.30);
        float hBarR = step(abs(p.x - 0.18), 0.045) * step(abs(p.y), 0.30);
        float hCross = step(abs(p.y), 0.045) * step(abs(p.x), 0.18);
        float hMask = clamp(hBarL + hBarR + hCross, 0.0, 1.0);
        albedo = mix(albedo, vec3(0.92, 0.74, 0.24), ring * 0.9);
        albedo = mix(albedo, vec3(0.85, 0.88, 0.92), outerRing * 0.75);
        albedo = mix(albedo, vec3(0.94, 0.96, 0.98), hMask * 0.92);
    }

    if (isChamfer) {
        float rim = 1.0 - smoothstep(0.0, 0.08, min(vInset.x, vInset.y));
        albedo *= 1.0 - 0.10 * rim * fade;
    }

    float metal = (matIdx == 0 || matIdx == 6) ? 0.42 : 0.05;
    float rough = builtRough(float(matIdx), tex, (matIdx == 0 || matIdx == 6) ? 0.34 : 0.62);
    float sun = cityShadow(vLocal + N * 0.8);
    float ao = cityOcclusion(vLocal + N * 0.4);
    vec3 ambAbove = mix(skyAbove(), max(skyAbove(), vec3(0.075, 0.115, 0.185)), uNight);
    vec3 ambBelow = mix(skyBelow(), max(skyBelow(), vec3(0.042, 0.048, 0.062)), uNight);
    vec3 moonDir = normalize(vec3(-uSunSite.x * 0.6 + 0.35, 0.62, -uSunSite.z * 0.6 - 0.45));
    vec3 col = pbrLight(albedo, metal, rough, n, toEye, uSunSite, uSunColor * sun)
             + pbrLight(albedo, metal, rough, n, toEye, moonDir, vec3(0.14, 0.19, 0.29) * uNight)
             + pbrAmbient(albedo, metal, rough, n, toEye, ao, vec3(0.0, 1.0, 0.0), ambAbove, ambBelow);
    oCol = vec4(haze(col, length(vRel)), 1.0);
}
)";

const char* kBuildGlbVs = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aTangent;
layout(location=3) in vec2 aUv;
layout(location=4) in vec4 aColor;

uniform vec4 uInstPos;   // x, y, z, scale
uniform vec2 uInstRot;   // cosYaw, sinYaw

out vec3 vRel;
out vec3 vLocal;
out vec3 vN;
out vec4 vT;
out vec2 vUv;
out vec4 vCol;

vec3 rotY(vec3 v, float c, float s) {
    return vec3(v.x * c - v.z * s, v.y, v.x * s + v.z * c);
}

void main() {
    float c = uInstRot.x, s = uInstRot.y;
    vec3 local = uInstPos.xyz + rotY(aPos * uInstPos.w, c, s);
    vRel = placed(local);
    vLocal = local;
    vN = normalize(rotY(aNormal, c, s));
    vT = vec4(normalize(rotY(aTangent.xyz, c, s)), aTangent.w);
    vUv = aUv;
    vCol = aColor;
    gl_Position = uViewProj * vec4(vRel, 1.0);
}
)";

const char* kBuildGlbFs = R"(
in vec3 vRel;
in vec3 vLocal;
in vec3 vN;
in vec4 vT;
in vec2 vUv;
in vec4 vCol;

uniform mat3 uAxesF;
uniform sampler2D uBaseTex;
uniform sampler2D uMrTex;
uniform sampler2D uNormalTex;
uniform vec4 uBaseColor;
uniform vec4 uInstTint;
uniform float uMetallic;
uniform float uRoughness;
uniform float uNormalScale;
uniform vec3 uEmissive;
uniform float uEmissiveStrength;
uniform int uRole;

out vec4 oCol;

void main() {
    vec3 N = normalize(vN);
    vec3 V = normalize(vRel * uAxesF);
    vec3 toEye = -V;

    // Role 2: cyan seam; Role 3: amber seam; Role 8: gold seam (crisp, tasteful by day, clean glow at night)
    if (uRole == 2 || uRole == 3 || uRole == 8) {
        float ndv = max(dot(toEye, N), 0.0);
        float pulse = 0.94 + 0.06 * sin(uTime * 2.4 + vLocal.x * 0.25 + vLocal.z * 0.25);
        vec3 fallbackCol = uRole == 2 ? vec3(0.18, 0.82, 0.98)
                         : (uRole == 3 ? vec3(1.00, 0.58, 0.16) : vec3(0.98, 0.78, 0.30));
        vec3 baseEmis = length(uEmissive) > 0.02 ? uEmissive : (length(uBaseColor.rgb) > 0.05 ? uBaseColor.rgb : fallbackCol);
        float strength = clamp(uEmissiveStrength, 0.85, 1.55);
        float edgeSheen = 0.88 + 0.18 * (1.0 - ndv);
        vec3 glow = baseEmis * strength * mix(0.76, 1.32, uNight) * edgeSheen * pulse;
        oCol = vec4(haze(glow, length(vRel)), 1.0);
        return;
    }

    // Role 7: luminous faceted energy core (cyan / cyan-gold) with strong inner Fresnel core glow & pulse
    if (uRole == 7) {
        float ndv = max(dot(toEye, N), 0.0);
        float fres = pow(1.0 - ndv, 2.0);
        float band = 0.5 + 0.5 * sin(vLocal.y * 8.5 - uTime * 2.2);
        float fine = 0.5 + 0.5 * sin(vLocal.y * 26.0 + vLocal.x * 7.5 + vLocal.z * 7.5);
        float pulse = 0.92 + 0.08 * sin(uTime * 3.1 + vLocal.x * 0.4);
        vec3 crystalTint = length(uEmissive) > 0.05
            ? normalize(uEmissive)
            : (length(uBaseColor.rgb) > 0.05 ? normalize(uBaseColor.rgb) : vec3(0.24, 0.84, 1.00));
        vec3 deepCore = crystalTint * 0.26 + vec3(0.02, 0.09, 0.14);
        vec3 rimGlow = mix(crystalTint * 1.15, vec3(0.72, 0.96, 1.00), 0.35);
        vec3 col = mix(deepCore, rimGlow, clamp(0.26 + 0.66 * fres + 0.18 * band, 0.0, 1.0));
        col *= mix(1.02, 1.52, uNight) * (0.88 + 0.12 * fine) * pulse;
        float sunVis = cityShadow(vLocal + N * 0.4);
        col += pbrLight(vec3(0.0), 0.0, 0.06, N, toEye, uSunSite, uSunColor * sunVis * 0.85);
        oCol = vec4(haze(col, length(vRel)), 1.0);
        return;
    }

    // Role 5: translucent cyan-tinted glass holographic terminal pane (matches prismatic_arch console)
    if (uRole == 5) {
        vec2 uv = vec2(fract(vUv.x), 1.0 - fract(vUv.y));
        float scan = 0.82 + 0.18 * sin(uv.y * 190.0);
        float borderX = 1.0 - smoothstep(0.015, 0.045, min(uv.x, 1.0 - uv.x));
        float borderY = 1.0 - smoothstep(0.020, 0.055, min(uv.y, 1.0 - uv.y));
        float border = max(borderX, borderY);
        // Subtle telemetry header & horizontal info rows
        float header = step(0.82, uv.y) * step(uv.y, 0.92) * step(0.08, uv.x) * step(uv.x, 0.92);
        float rowMask = step(0.14, uv.y) * step(uv.y, 0.76) * step(0.08, uv.x) * step(uv.x, 0.88);
        float rowIdx = floor(uv.y * 14.0);
        float rowBar = smoothstep(0.25, 0.38, fract(uv.y * 14.0)) * (1.0 - smoothstep(0.62, 0.75, fract(uv.y * 14.0)));
        float barLen = 0.38 + 0.46 * fract(sin(rowIdx * 12.9898) * 43758.5453);
        float textLine = rowMask * rowBar * step(uv.x, 0.08 + barLen * 0.78);
        float gridX = 1.0 - smoothstep(0.0, 0.018, abs(fract(uv.x * 8.0) - 0.5) * 2.0);
        float gridY = 1.0 - smoothstep(0.0, 0.018, abs(fract(uv.y * 5.0) - 0.5) * 2.0);
        float grid = max(gridX, gridY) * 0.16;

        float ndv = abs(dot(toEye, N));
        float fres = 0.20 + 0.80 * pow(1.0 - ndv, 2.8);
        vec3 baseTint = vec3(0.04, 0.18, 0.28);
        vec3 uiCyan = vec3(0.26, 0.86, 0.98);
        vec3 uiWarm = vec3(0.95, 0.76, 0.34);
        float uiMask = clamp(border * 0.85 + header * 0.55 + textLine * 0.50 + grid, 0.0, 1.0);
        vec3 col = mix(baseTint, uiCyan, uiMask);
        col = mix(col, uiWarm, header * step(0.76, uv.x) * 0.75);
        col *= scan * mix(0.88, 1.12, uNight);
        float alpha = clamp(0.30 + 0.28 * fres + 0.44 * uiMask, 0.26, 0.86);
        oCol = vec4(haze(col, length(vRel)), alpha);
        return;
    }

    // Role 1: dark-tinted architectural glass with crisp sky/horizon Fresnel reflection & sun specular
    if (uRole == 1) {
        // Subtle architectural glass-pane micro-tilt so large glazed bays catch realistic sky shimmer
        vec3 Tg = normalize(vT.xyz - N * dot(vT.xyz, N));
        vec3 Bg = cross(N, Tg) * (vT.w < 0.0 ? -1.0 : 1.0);
        vec3 nmapG = texture(uNormalTex, vUv).rgb * 2.0 - 1.0;
        vec3 nG = normalize(N + (Tg * nmapG.x + Bg * nmapG.y) * (uNormalScale * 0.35)
                            + Tg * (sin(vLocal.x * 1.9 + vLocal.z * 1.3) * 0.012));

        float ndv = max(dot(toEye, nG), 0.0);
        float fres = 0.16 + 0.84 * pow(1.0 - ndv, 3.0);
        vec3 R = reflect(-toEye, nG);

        // Crisp sky/horizon reflection: deep zenith blue, luminous horizon band, dark ground bounce
        vec3 envRefl = pbrSky(R, vec3(0.0, 1.0, 0.0), skyAbove() * 1.90, skyBelow() * 0.55, 0.02);
        vec3 zenithCol = mix(uSky * 0.85 + vec3(0.08, 0.22, 0.44), vec3(0.04, 0.08, 0.16), uNight);
        vec3 horizCol = mix(uSky * 1.35 + vec3(0.36, 0.38, 0.42), vec3(0.08, 0.12, 0.20), uNight);
        vec3 groundCol = mix(vec3(0.04, 0.045, 0.05), vec3(0.015, 0.02, 0.03), uNight);
        vec3 synthSky = mix(groundCol, zenithCol, smoothstep(-0.08, 0.52, R.y));
        synthSky += horizCol * exp(-abs(R.y) * 8.5) * mix(0.85, 0.35, uNight);
        vec3 refl = mix(envRefl, synthSky, 0.52) + horizCol * exp(-abs(R.y) * 13.0) * (1.0 - uNight) * 0.36;

        // Deep dark-tinted architectural glass body (never matte grey-blue)
        vec3 tintGlass = mix(vec3(0.014, 0.028, 0.046), uBaseColor.rgb * 0.16, 0.32);
        vec3 glassCol = mix(tintGlass, refl, fres);

        // Warm interior architectural floor-band glow at night
        float interiorGrad = 0.55 + 0.45 * smoothstep(-0.25, 0.65, sin(vLocal.y * 2.5 + vLocal.x * 0.45 + vLocal.z * 0.35));
        float warmGlow = uNight * interiorGrad * (1.0 - 0.52 * fres);
        glassCol += vec3(1.00, 0.73, 0.36) * warmGlow * 0.54;

        // Sharp dual-lobe GGX sun specular glint + subtle moon specular at night
        float sunVis = cityShadow(vLocal + nG * 0.5);
        glassCol += pbrLight(vec3(0.0), 0.0, 0.032, nG, toEye, uSunSite, uSunColor * sunVis * 2.0);
        glassCol += pbrLight(vec3(0.0), 0.0, 0.11, nG, toEye, uSunSite, uSunColor * sunVis * 0.55);
        vec3 moonDir = normalize(vec3(-uSunSite.x * 0.6 + 0.35, 0.62, -uSunSite.z * 0.6 - 0.45));
        glassCol += pbrLight(vec3(0.0), 0.0, 0.06, nG, toEye, moonDir, vec3(0.28, 0.38, 0.56) * uNight);
        oCol = vec4(haze(glassCol, length(vRel)), 1.0);
        return;
    }

    // Role 6: double-sided rich botanical foliage with wrap lighting, backlit SSS & COLOR_0 canopy AO
    if (uRole == 6) {
        vec3 Nf = gl_FrontFacing ? N : -N;
        vec4 baseSample = texture(uBaseTex, vUv);
        float wear = vCol.r;
        float cavAo = vCol.g;
        float tone = vCol.b;
        vec3 leafCol = baseSample.rgb * uBaseColor.rgb * mix(0.76, 1.24, tone) * mix(0.50, 1.0, cavAo);
        leafCol *= mix(1.0, 1.14, wear * 0.5);
        float sun = cityShadow(vLocal + Nf * 0.5);
        float ao = cityOcclusion(vLocal + Nf * 0.4) * mix(0.60, 1.0, cavAo);
        float wrap = clamp((dot(Nf, uSunSite) + 0.45) / 1.45, 0.0, 1.0);
        // Backlit chlorophyll subsurface translucency
        float backView = pow(clamp(dot(-uSunSite, toEye), 0.0, 1.0), 2.5);
        float backFace = 0.45 + 0.55 * clamp(dot(-Nf, uSunSite), 0.0, 1.0);
        vec3 sss = leafCol * vec3(1.18, 1.28, 0.62) * (uSunColor * sun * backView * backFace * 0.55);
        vec3 ambAbove = mix(skyAbove(), max(skyAbove(), vec3(0.065, 0.100, 0.155)), uNight);
        vec3 ambBelow = mix(skyBelow(), max(skyBelow(), vec3(0.032, 0.042, 0.048)), uNight);
        vec3 moonDir = normalize(vec3(-uSunSite.x * 0.6 + 0.35, 0.62, -uSunSite.z * 0.6 - 0.45));
        float moonWrap = clamp((dot(Nf, moonDir) + 0.35) / 1.35, 0.0, 1.0);
        vec3 col = leafCol * (uSunColor * sun * wrap * 1.12 + vec3(0.08, 0.12, 0.18) * moonWrap * uNight)
                 + sss
                 + pbrAmbient(leafCol, 0.0, 0.80, Nf, toEye, ao, vec3(0.0, 1.0, 0.0), ambAbove, ambBelow);
        oCol = vec4(haze(col, length(vRel)), 1.0);
        return;
    }

    // Full PBR textured surface with tangent-space normal map & COLOR_0 wear/cavity AO/tone
    vec3 T = normalize(vT.xyz - N * dot(vT.xyz, N));
    vec3 B = cross(N, T) * (vT.w < 0.0 ? -1.0 : 1.0);
    vec3 nmap = texture(uNormalTex, vUv).rgb * 2.0 - 1.0;
    float dist = length(vRel) * 1000.0;
    float fade = 1.0 - smoothstep(80.0, 420.0, dist);
    nmap.xy *= uNormalScale * fade;
    vec3 n = normalize(T * nmap.x + B * nmap.y + N * max(nmap.z, 0.1));

    vec4 baseSample = texture(uBaseTex, vUv);
    vec4 mrSample = texture(uMrTex, vUv);
    float wear = vCol.r;
    float cavAo = vCol.g;
    float tone = vCol.b;

    vec3 albedo = baseSample.rgb * uBaseColor.rgb;
    if (uRole == 4) albedo *= uInstTint.rgb;
    albedo *= mix(0.88, 1.12, tone);
    albedo *= mix(1.0, 1.10, wear * 0.45);
    albedo *= mix(0.55, 1.0, cavAo);

    float metal = clamp(uMetallic * mrSample.b, 0.0, 1.0);
    float rough = clamp(uRoughness * mrSample.g + 0.06 * (1.0 - cavAo) - 0.05 * wear, 0.08, 0.96);

    float sun = cityShadow(vLocal + N * 0.7);
    float ao = cityOcclusion(vLocal + N * 0.4) * mix(0.65, 1.0, cavAo);

    // Night architectural readability: starry sky/moon hemisphere + silvery 3/4 moonlight + warm/cool self-bounce
    vec3 ambAbove = mix(skyAbove(), max(skyAbove(), vec3(0.080, 0.122, 0.195)), uNight);
    vec3 ambBelow = mix(skyBelow(), max(skyBelow(), vec3(0.046, 0.052, 0.068)), uNight);
    vec3 moonDir = normalize(vec3(-uSunSite.x * 0.6 + 0.35, 0.62, -uSunSite.z * 0.6 - 0.45));
    float lowerBand = exp(-max(vLocal.y - 1.5, 0.0) * 0.14);
    vec3 archBounce = albedo * (1.0 - metal * 0.45)
                    * mix(vec3(0.032, 0.058, 0.088), vec3(0.072, 0.052, 0.030), lowerBand * 0.65)
                    * ao * uNight;

    vec3 col = pbrLight(albedo, metal, rough, n, toEye, uSunSite, uSunColor * sun)
             + pbrLight(albedo, metal, rough, n, toEye, moonDir, vec3(0.16, 0.22, 0.34) * uNight)
             + pbrAmbient(albedo, metal, rough, n, toEye, ao, vec3(0.0, 1.0, 0.0), ambAbove, ambBelow)
             + archBounce;
    oCol = vec4(haze(col, length(vRel)), 1.0);
}
)";

struct HeroGlbVertex {
    float px, py, pz;
    float nx, ny, nz;
    float tx, ty, tz, tw;
    float u, v;
    float cr, cg, cb, ca;
};

GLuint makeSolidPixelTex(uint8_t r, uint8_t g, uint8_t b) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    const uint8_t px[4] = {r, g, b, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

GLuint uploadGlbTexture(const Image& img, bool srgb) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return t;
}

int heroRoleFromName(const std::string& name) {
    if (name.find("outpost_glass") != std::string::npos) return 1;
    if (name.find("outpost_seam_cyan") != std::string::npos || name.find("outpost_cyan") != std::string::npos) return 2;
    if (name.find("outpost_seam_amber") != std::string::npos || name.find("outpost_amber") != std::string::npos) return 3;
    if (name.find("outpost_ceramic") != std::string::npos) return 4;
    if (name.find("outpost_holo") != std::string::npos) return 5;
    if (name.find("outpost_foliage") != std::string::npos) return 6;
    if (name.find("outpost_crystal") != std::string::npos) return 7;
    if (name.find("outpost_seam_gold") != std::string::npos) return 8;
    return 0;
}

constexpr std::pair<uint16_t, const char*> kOutpostPrefabNames[] = {
    {0, "foundation"},
    {1, "wall"},
    {2, "wall_window"},
    {3, "pillar"},
    {4, "roof"},
    {5, "ramp"},
    {6, "habitat"},
    {7, "watchtower"},
    {8, "landingpad"},
    {9, "beacon"},
    {10, "signboard"},
    {11, "planter"},
};

size_t styleIndex(OutpostStyle style) {
    const size_t idx = size_t(style);
    return idx < kOutpostStyleCount ? idx : 0;
}

constexpr GLsizei kFloatsPerInstance = 16;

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

BuildRenderer::BuildRenderer(const std::shared_ptr<ModelGpu>& models,
                             const std::string& assetsDirectory,
                             OutpostStyle initialStyle)
    : assetsDirectory_(assetsDirectory), activeStyle_(initialStyle), gpu_(models) {
    if (gpu_) {
        models_ = std::make_unique<ModelRenderer>(gpu_);
        ghostModel_ = std::make_unique<ModelRenderer>(gpu_);
    }
    const std::string fs = std::string(kPbrGlsl) + kBuiltMaterialGlsl + kBuildFs;
    program_ = siteProgram("build_structures", kBuildVs, fs.c_str());
    const std::string glbFs = std::string(kPbrGlsl) + kBuildGlbFs;
    glbProgram_ = siteProgram("build_glb", kBuildGlbVs, glbFs.c_str());
    noise_ = makeNoiseTexture3D();
    whiteTex_ = makeSolidPixelTex(255, 255, 255);
    flatNormalTex_ = makeSolidPixelTex(128, 128, 255);
    meshes_.init();

    glGenVertexArrays(kArchShapeCount, vaos_.data());
    glGenBuffers(1, &instanceVbo_);

    for (int s = 0; s < kArchShapeCount; ++s) {
        glBindVertexArray(vaos_[size_t(s)]);
        meshes_.attachVertexBuffer(static_cast<ArchShape>(s));
        bindInstanceAttribsAtOffset(instanceVbo_, 0);
    }
    glBindVertexArray(0);

    ensureStyleLoaded(activeStyle_);
}

BuildRenderer::~BuildRenderer() {
    auto destroyMap = [](std::unordered_map<uint16_t, std::vector<HeroGlbBatch>>& m) {
        for (const auto& [id, batches] : m) {
            for (const HeroGlbBatch& b : batches) {
                glDeleteBuffers(1, &b.vbo);
                glDeleteBuffers(1, &b.ibo);
                glDeleteVertexArrays(1, &b.vao);
            }
        }
    };
    for (auto& m : styledGlbs_) destroyMap(m);
    destroyMap(legacyGlbs_);
    for (GLuint t : glbTextures_) glDeleteTextures(1, &t);
    if (instanceVbo_) glDeleteBuffers(1, &instanceVbo_);
    glDeleteVertexArrays(kArchShapeCount, vaos_.data());
    meshes_.destroy();
    if (program_) glDeleteProgram(program_);
    if (glbProgram_) glDeleteProgram(glbProgram_);
    if (noise_) glDeleteTextures(1, &noise_);
    if (whiteTex_) glDeleteTextures(1, &whiteTex_);
    if (flatNormalTex_) glDeleteTextures(1, &flatNormalTex_);
}

void BuildRenderer::setStyle(OutpostStyle style) {
    const size_t idx = styleIndex(style);
    if (activeStyle_ == style && styleLoaded_[idx]) return;
    activeStyle_ = style;
    ensureStyleLoaded(activeStyle_);
    if (!structures_.empty()) rebuildStructures();
}

void BuildRenderer::ensureStyleLoaded(OutpostStyle style) {
    const size_t idx = styleIndex(style);
    if (styleLoaded_[idx]) return;
    styleLoaded_[idx] = true;
    if (assetsDirectory_.empty()) return;

    const std::string slug = outpostStyleSlug(style);
    const std::string baseDir = assetsDirectory_ + "/models/";
    for (const auto& [id, name] : kOutpostPrefabNames) {
        const std::string styledFile = "outpost_" + slug + "_" + name + ".glb";
        std::vector<HeroGlbBatch> batches;
        if (loadHeroGlb(baseDir + styledFile, styledFile.c_str(), batches)) {
            styledGlbs_[idx][id] = std::move(batches);
            continue;
        }
        if (legacyGlbs_.find(id) == legacyGlbs_.end()) {
            const std::string legacyFile = std::string("outpost_") + name + ".glb";
            std::vector<HeroGlbBatch> legacyBatches;
            if (loadHeroGlb(baseDir + legacyFile, legacyFile.c_str(), legacyBatches)) {
                legacyGlbs_[id] = std::move(legacyBatches);
            }
        }
    }
}

const std::vector<BuildRenderer::HeroGlbBatch>* BuildRenderer::findHeroBatches(uint16_t prefabId) const {
    const auto& styled = styledGlbs_[styleIndex(activeStyle_)];
    if (const auto it = styled.find(prefabId); it != styled.end()) return &it->second;
    if (const auto it = legacyGlbs_.find(prefabId); it != legacyGlbs_.end()) return &it->second;
    return nullptr;
}

bool BuildRenderer::loadHeroGlb(const std::string& path, const char* label, std::vector<HeroGlbBatch>& outBatches) {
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
        const GLuint tex = uploadGlbTexture(decoded, srgb);
        glbTextures_.push_back(tex);
        uploaded[key] = tex;
        return tex;
    };

    std::vector<HeroGlbBatch> batches;
    for (const model::GltfNode& node : file.nodes) {
        if (node.mesh < 0 || size_t(node.mesh) >= file.meshes.size()) continue;
        for (const model::GltfPrimitive& srcPrim : file.meshes[size_t(node.mesh)]) {
            if (srcPrim.pos.empty() || srcPrim.idx.empty()) continue;
            model::GltfPrimitive prim = srcPrim;
            if (prim.tan.empty() && !prim.nrm.empty() && !prim.uv0.empty()) model::generateTangents(prim);
            const size_t nVerts = prim.vertexCount();
            std::vector<HeroGlbVertex> verts(nVerts);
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

            HeroGlbBatch batch;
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
                batch.role = heroRoleFromName(m.name);
                if (m.base.present()) batch.baseTex = getTex(m.base.image, true, whiteTex_);
                if (m.metalRough.present()) batch.mrTex = getTex(m.metalRough.image, false, whiteTex_);
                if (m.normal.present()) batch.normalTex = getTex(m.normal.image, false, flatNormalTex_);
            }

            glGenVertexArrays(1, &batch.vao);
            glGenBuffers(1, &batch.vbo);
            glGenBuffers(1, &batch.ibo);
            glBindVertexArray(batch.vao);
            glBindBuffer(GL_ARRAY_BUFFER, batch.vbo);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(verts.size() * sizeof(HeroGlbVertex)), verts.data(), GL_STATIC_DRAW);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, batch.ibo);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(prim.idx.size() * sizeof(uint32_t)), prim.idx.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(HeroGlbVertex), reinterpret_cast<void*>(offsetof(HeroGlbVertex, px)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(HeroGlbVertex), reinterpret_cast<void*>(offsetof(HeroGlbVertex, nx)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(HeroGlbVertex), reinterpret_cast<void*>(offsetof(HeroGlbVertex, tx)));
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(HeroGlbVertex), reinterpret_cast<void*>(offsetof(HeroGlbVertex, u)));
            glEnableVertexAttribArray(4);
            glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, sizeof(HeroGlbVertex), reinterpret_cast<void*>(offsetof(HeroGlbVertex, cr)));
            batches.push_back(batch);
        }
    }
    glBindVertexArray(0);
    if (batches.empty()) return false;
    std::fprintf(stderr, "build: loaded %s (%zu batches)\n", label, batches.size());
    outBatches = std::move(batches);
    return true;
}

void BuildRenderer::packBuckets(const std::array<std::vector<WorldBox>, kArchShapeCount>& buckets,
                                float ghostMode,
                                std::vector<float>& out,
                                std::array<GLsizei, kArchShapeCount>& offsets,
                                std::array<GLsizei, kArchShapeCount>& counts) {
    out.clear();
    GLsizei running = 0;
    for (int s = 0; s < kArchShapeCount; ++s) {
        offsets[size_t(s)] = running;
        counts[size_t(s)] = GLsizei(buckets[size_t(s)].size());
        running += counts[size_t(s)];
        for (const WorldBox& b : buckets[size_t(s)]) {
            const float r = float((b.colorRgba >> 24) & 0xFFu) / 255.0f;
            const float g = float((b.colorRgba >> 16) & 0xFFu) / 255.0f;
            const float bl = float((b.colorRgba >> 8) & 0xFFu) / 255.0f;
            const float a = float(b.colorRgba & 0xFFu) / 255.0f;
            out.insert(out.end(), {
                float(b.cx), float(b.cz), float(b.halfW), float(b.halfD),
                float(b.bottom), float(b.top), float(b.cosYaw), float(b.sinYaw),
                float(b.material), float(b.flags), ghostMode, 0.0f,
                r, g, bl, a,
            });
        }
    }
}

void BuildRenderer::setStructures(const std::vector<StructureRecord>& structures) {
    structures_ = structures;
    rebuildStructures();
}

void BuildRenderer::setStructures(const std::vector<StructureRecord>& structures, OutpostStyle style) {
    activeStyle_ = style;
    ensureStyleLoaded(activeStyle_);
    structures_ = structures;
    rebuildStructures();
}

void BuildRenderer::rebuildStructures() {
    std::array<std::vector<WorldBox>, kArchShapeCount> buckets;
    staticTotal_ = 0;
    heroInstances_.clear();
    std::vector<model::ModelInstance> dressed;
    for (const StructureRecord& s : structures_) {
        if (model::ModelInstance instance; gpu_ && model::dressStructure(gpu_->catalog(), s, instance)) {
            dressed.push_back(std::move(instance));
            continue;
        }
        if (findHeroBatches(s.prefabId) != nullptr) {
            HeroInstance hi;
            hi.prefabId = s.prefabId;
            hi.x = s.x;
            hi.y = s.y;
            hi.z = s.z;
            hi.cosYaw = float(std::cos(double(s.yaw)));
            hi.sinYaw = float(std::sin(double(s.yaw)));
            hi.scale = std::clamp(s.scale, 0.25f, 4.0f);
            hi.tint[0] = float((s.colorRgba >> 24) & 0xFFu) / 255.0f;
            hi.tint[1] = float((s.colorRgba >> 16) & 0xFFu) / 255.0f;
            hi.tint[2] = float((s.colorRgba >> 8) & 0xFFu) / 255.0f;
            hi.tint[3] = float(s.colorRgba & 0xFFu) / 255.0f;
            heroInstances_.push_back(hi);
            continue;
        }
        for (const WorldBox& wb : structureBoxes(s)) {
            const int idx = std::clamp(int(wb.shape), 0, kArchShapeCount - 1);
            buckets[size_t(idx)].push_back(wb);
            ++staticTotal_;
        }
    }
    packBuckets(buckets, 0.0f, staticData_, staticOffsets_, staticCounts_);
    if (models_) models_->setInstances(dressed);
}

void BuildRenderer::draw(const BuildView& view, const PlacementPreview* ghost) {
    std::array<std::vector<WorldBox>, kArchShapeCount> gBuckets;
    std::vector<float> ghostData;
    std::array<GLsizei, kArchShapeCount> gOffsets{};
    std::array<GLsizei, kArchShapeCount> gCounts{};
    GLsizei ghostTotal = 0;
    bool ghostDressed = false;
    if (model::ModelInstance instance; ghost && gpu_ && model::dressStructure(gpu_->catalog(), ghost->candidate, instance)) {
        ghostModel_->setInstances({&instance, 1});
        ghostDressed = true;
    } else if (ghost) {
        for (const WorldBox& wb : structureBoxes(ghost->candidate)) {
            const int idx = std::clamp(int(wb.shape), 0, kArchShapeCount - 1);
            gBuckets[size_t(idx)].push_back(wb);
            ++ghostTotal;
        }
        if (ghostTotal > 0) packBuckets(gBuckets, ghost->valid ? 1.0f : 2.0f, ghostData, gOffsets, gCounts);
    }
    const bool dressed = models_ && !models_->empty();
    const bool hasHeroes = !heroInstances_.empty();
    if (staticTotal_ == 0 && ghostTotal == 0 && !dressed && !ghostDressed && !hasHeroes) return;

    SiteView sv;
    sv.originKm = view.originKm;
    sv.east = view.east;
    sv.up = view.up;
    sv.north = view.north;
    sv.viewProj = view.viewProj;
    sv.sunDir = view.sunDir;
    std::memcpy(sv.sunColor, view.sunColor, sizeof(sv.sunColor));
    std::memcpy(sv.skyColor, view.skyColor, sizeof(sv.skyColor));
    sv.time = view.time;
    sv.cityHeightTex = view.cityHeightTex;

    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z), float(view.up.x), float(view.up.y),
                           float(view.up.z), float(view.north.x), float(view.north.y), float(view.north.z)};

    if (dressed) models_->draw(sv);

    if (hasHeroes) {
        setSiteCommon(glbProgram_, sv, noise_);
        glUniformMatrix3fv(glGetUniformLocation(glbProgram_, "uAxesF"), 1, GL_FALSE, axes);
        setInt(glbProgram_, "uBaseTex", 1);
        setInt(glbProgram_, "uMrTex", 2);
        setInt(glbProgram_, "uNormalTex", 3);
        const GLint locPos = glGetUniformLocation(glbProgram_, "uInstPos");
        const GLint locRot = glGetUniformLocation(glbProgram_, "uInstRot");
        const GLint locTint = glGetUniformLocation(glbProgram_, "uInstTint");
        const GLint locBaseCol = glGetUniformLocation(glbProgram_, "uBaseColor");
        const GLint locEmis = glGetUniformLocation(glbProgram_, "uEmissive");

        auto drawHeroPass = [&](bool translucentPass) {
            if (translucentPass) {
                glEnable(GL_BLEND);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                glDepthMask(GL_FALSE);
                glDisable(GL_CULL_FACE);
            } else {
                glDisable(GL_BLEND);
                glDepthMask(GL_TRUE);
            }
            for (const HeroInstance& hi : heroInstances_) {
                const std::vector<HeroGlbBatch>* batches = findHeroBatches(hi.prefabId);
                if (!batches) continue;
                bool hasMatch = false;
                for (const HeroGlbBatch& b : *batches) {
                    if ((b.role == 5) == translucentPass) { hasMatch = true; break; }
                }
                if (!hasMatch) continue;
                glUniform4f(locPos, hi.x, hi.y, hi.z, hi.scale);
                glUniform2f(locRot, hi.cosYaw, hi.sinYaw);
                glUniform4fv(locTint, 1, hi.tint);
                for (const HeroGlbBatch& b : *batches) {
                    if ((b.role == 5) != translucentPass) continue;
                    if (!translucentPass && b.role == 6) glDisable(GL_CULL_FACE);
                    glUniform4fv(locBaseCol, 1, b.baseColor);
                    setFloat(glbProgram_, "uMetallic", b.metallic);
                    setFloat(glbProgram_, "uRoughness", b.roughness);
                    setFloat(glbProgram_, "uNormalScale", b.normalScale);
                    glUniform3fv(locEmis, 1, b.emissive);
                    setFloat(glbProgram_, "uEmissiveStrength", b.emissiveStrength);
                    setInt(glbProgram_, "uRole", b.role);
                    glActiveTexture(GL_TEXTURE1);
                    glBindTexture(GL_TEXTURE_2D, b.baseTex);
                    glActiveTexture(GL_TEXTURE2);
                    glBindTexture(GL_TEXTURE_2D, b.mrTex);
                    glActiveTexture(GL_TEXTURE3);
                    glBindTexture(GL_TEXTURE_2D, b.normalTex);
                    glBindVertexArray(b.vao);
                    glDrawElements(GL_TRIANGLES, b.indexCount, GL_UNSIGNED_INT, nullptr);
                    if (!translucentPass && b.role == 6) glEnable(GL_CULL_FACE);
                }
            }
            if (translucentPass) {
                glEnable(GL_CULL_FACE);
                glDepthMask(GL_TRUE);
                glDisable(GL_BLEND);
            }
        };

        drawHeroPass(false);
        drawHeroPass(true);
        glActiveTexture(GL_TEXTURE0);
    }

    setSiteCommon(program_, sv, noise_);
    glUniformMatrix3fv(glGetUniformLocation(program_, "uAxesF"), 1, GL_FALSE, axes);
    glUniform1fv(glGetUniformLocation(program_, "uTiles"), 9, kBuiltTileM);

    const GroundTextures& tex = builtTextures();
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex.albedo);
    setInt(program_, "uAlbedo", 1);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex.normal);
    setInt(program_, "uNormalMap", 2);
    setBuiltMaterialUniforms(program_);

    auto drawBuckets = [&](const std::vector<float>& data,
                           const std::array<GLsizei, kArchShapeCount>& offsets,
                           const std::array<GLsizei, kArchShapeCount>& counts) {
        glBindBuffer(GL_ARRAY_BUFFER, instanceVbo_);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_DYNAMIC_DRAW);
        for (int s = 0; s < kArchShapeCount; ++s) {
            if (counts[size_t(s)] == 0) continue;
            glBindVertexArray(vaos_[size_t(s)]);
            bindInstanceAttribsAtOffset(instanceVbo_, offsets[size_t(s)]);
            glDrawArraysInstanced(GL_TRIANGLES, 0, meshes_.vertexCount(static_cast<ArchShape>(s)), counts[size_t(s)]);
        }
    };

    if (staticTotal_ > 0) {
        glDisable(GL_BLEND);
        drawBuckets(staticData_, staticOffsets_, staticCounts_);
    }
    // The ghost's boxes right after the placed ones, with the program and the textures set above: the
    // passes of the models bind their own.
    if (ghostTotal > 0) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        drawBuckets(ghostData, gOffsets, gCounts);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    if (dressed) models_->drawBlended(sv);
    if (ghostDressed) ghostModel_->drawGhost(sv, ghost->valid);
    glBindVertexArray(0);
}

}  // namespace wx::build
