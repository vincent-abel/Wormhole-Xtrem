#include "render/site_renderer.h"

#include <cmath>
#include <cstddef>

namespace wx {

namespace {

constexpr double kGatePavingM = 34.0;      // radius of the paved circle round a gate that has no city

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

}  // namespace

SiteRenderer::SiteRenderer() {
    groundProgram_ = siteProgram("site ground", kGroundVs, kGroundFs);
    buildingProgram_ = siteProgram("buildings", kBuildingVs, kBuildingFs);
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
    glBindVertexArray(0);
}

SiteRenderer::~SiteRenderer() {
    for (GLuint b : {groundVbo_, cubeVbo_, buildingVbo_}) glDeleteBuffers(1, &b);
    for (GLuint v : {groundVao_, cubeVao_}) glDeleteVertexArrays(1, &v);
    for (GLuint p : {groundProgram_, buildingProgram_}) glDeleteProgram(p);
    glDeleteTextures(1, &noise_);
}

void SiteRenderer::setSite(const Site& site) {
    site_ = site;
    crowd_.setSite(site);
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

void SiteRenderer::draw(const SiteView& view) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);

    // The ground first, blended into the terrain at its edge and without writing depth: everything
    // else stands on it.
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    setSiteCommon(groundProgram_, view, noise_);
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
        setSiteCommon(buildingProgram_, view, noise_);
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
