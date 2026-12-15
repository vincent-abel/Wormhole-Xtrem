#include "render/plaza_life_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <string>

#include "core/hash.h"
#include "render/crowd_common.h"
#include "render/figure_assets.h"
#include "render/prop_models.h"
#include "render/tree_impostors.h"
#include "render/view_frustum.h"

namespace wx {

namespace {

constexpr int kBirds = 46;
constexpr int kSprayPerFountain = 4200;
constexpr double kWindHeading = 1.1;        // the wind blows towards this heading (radians from north towards east)
// A tree of the open ground turns into its far card between these distances, in its own sizes.
constexpr double kCardFrom = 11.0, kCardTo = 13.0;
constexpr double kWildFarM = 3000.0;         // no tree of the open ground is drawn further off (the far forest's reach)

// What a vertex belongs to.
enum Part { kStone, kMetal, kCloth, kBark, kLeaf, kBirdBody, kWing, kWater };

const char* kLifeVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aData;    // part, then what the part needs (see below)
layout(location=3) in vec4 aWhere;   // x, height, z, heading
layout(location=4) in vec4 aLook;    // size, seed, and two numbers of the thing's own
uniform float uTime;
out vec3 vRel; out vec3 vNormal; out vec3 vModel; out vec4 vData; out vec4 vLook; out float vGround;
void main() {
    int part = int(aData.x + 0.5);
    vec3 p = aPos * aLook.x, n = aNormal;
    float seed = aLook.y, t = uTime;
    // The wind: a steady push with gusts that pass over the plaza.
    float gust = 0.6 + 0.4 * sin(t * 0.31 + aWhere.x * 0.02 + seed * 3.0) * sin(t * 0.17 + aWhere.z * 0.03);
    if (part == 2) {
        // Cloth: waves run from the pole to the free edge, larger towards it; in a lull it hangs lower.
        float u = aData.y, v = aData.z;
        float phase = 8.0 * u - t * (5.0 + 2.0 * gust) + seed * 6.3;
        float wave = (0.07 + 0.20 * u) * u * sin(phase) + 0.05 * u * sin(15.0 * u - t * 9.0 + v * 5.0 + seed);
        float slope = (0.07 + 0.40 * u) * sin(phase) + (0.07 + 0.20 * u) * u * 8.0 * cos(phase);
        p.x += wave * gust * aLook.x;
        p.y -= (0.55 - 0.40 * gust) * u * u * aLook.x * 1.4;
        n = normalize(vec3(1.0, 0.0, -slope * gust / 2.4));
    }
    if (part == 3 || part == 4) {
        // A tree leans with the wind, more at the top, and its leaves flutter.
        float h = max(aPos.y, 0.0);
        float lean = (0.006 + 0.004 * sin(t * 1.1 + seed * 9.0)) * h * h * gust;
        p.z += lean * aLook.x;
        if (part == 4) p += vec3(sin(t * 4.3 + aPos.y * 5.0 + seed * 20.0), sin(t * 3.7 + aPos.x * 6.0), cos(t * 4.9 + aPos.z * 5.0)) * 0.022 * gust * aLook.x;
    }
    if (part == 6) {
        // Wings: they beat about the body's axis, bending more towards the tip; in a glide they are held out.
        float span = aData.y, side = aData.z;
        float beat = sin(t * aLook.z + seed * 40.0) * (0.25 + 0.75 * aLook.w);
        float angle = side * (0.15 + 0.85 * beat * (0.4 + 0.9 * span));
        float c = cos(angle), s = sin(angle);
        p.xy = vec2(p.x * c - p.y * s, p.x * s + p.y * c);
        n.xy = vec2(n.x * c - n.y * s, n.x * s + n.y * c);
    }
    // Banking (birds), then heading.
    float c = cos(aWhere.w), s = sin(aWhere.w);
    vec3 local = vec3(aWhere.x + p.x * c + p.z * s, aWhere.y + p.y, aWhere.z - p.x * s + p.z * c);
    vGround = local.y - aWhere.y;
    vRel = placed(castShadow(local));
    vNormal = uAxes * vec3(n.x * c + n.z * s, n.y, -n.x * s + n.z * c);
    vModel = aPos;
    vData = aData;
    vLook = aLook;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kLifeFs = R"(
in vec3 vRel; in vec3 vNormal; in vec3 vModel; in vec4 vData; in vec4 vLook; in float vGround;
uniform float uCast, uShadowLight;
out vec4 oCol;
float hash1(float x) { return fract(sin(x * 91.3458) * 47453.5453); }
// A spray of leaves on a card: 1 inside a leaf, and which leaf.
float leaves(vec2 uv, float seed, out float which) {
    float inside = 0.0;
    which = 0.0;
    for (int i = 0; i < 9; ++i) {
        float k = float(i) + seed * 17.0;
        vec2 centre = vec2(hash1(k * 1.3), hash1(k * 2.1 + 0.7)) * 0.74 + 0.13;
        float turn = hash1(k * 3.7) * 6.2832;
        vec2 d = uv - centre;
        d = vec2(d.x * cos(turn) + d.y * sin(turn), -d.x * sin(turn) + d.y * cos(turn));
        float leaf = 1.0 - smoothstep(0.85, 1.0, length(d / vec2(0.15, 0.062)) + 0.35 * abs(d.x) / 0.15);
        if (leaf > inside) { inside = leaf; which = hash1(k * 5.3); }
    }
    return inside;
}
void main() {
    int part = int(vData.x + 0.5);
    float which = 0.0;
    if (part == 4 && leaves(vData.yz, vData.w, which) < 0.5) discard;
    if (uCast > 0.5) { oCol = vec4(0.0, 0.0, 0.0, uShadowLight); return; }
    vec3 n = normalize(vNormal);
    vec3 view = normalize(-vRel);
    if (dot(n, view) < 0.0) n = -n;          // both sides of a sheet are lit as seen
    vec3 half_ = normalize(uSunDir + view);
    float grain = rich(vModel * 2.3) * 0.6 + rich(vModel * 17.0) * 0.4;
    vec3 col;
    if (part == 0) {
        // Stone: grain, the darker line the water leaves, moss low down.
        vec3 stone = vec3(0.40, 0.39, 0.37) * (0.65 + 0.7 * grain);
        col = lit(stone, n);
    } else if (part == 1) {
        col = lit(vec3(0.30, 0.31, 0.33) * (0.8 + 0.4 * grain), n) + uSunColor * pow(max(dot(n, half_), 0.0), 60.0) * 0.6;
    } else if (part == 2) {
        // A flag: two colours of its own in bands or round a disc; thin cloth lets some light through.
        float seed = vLook.y;
        vec3 a = 0.15 + 0.7 * vec3(hash1(seed * 3.1), hash1(seed * 5.7), hash1(seed * 7.9));
        vec3 b = vec3(0.85, 0.83, 0.78);
        float design = hash1(seed * 11.3);
        float band = design < 0.35 ? step(0.5, fract(vData.z * 3.0 * 0.999)) : (design < 0.7 ? step(vData.y, 0.34) : step(length(vec2(vData.y * 1.6 - 0.8, vData.z - 0.5)), 0.27));
        vec3 cloth = pow(mix(a, b, band), vec3(1.6)) * (0.94 + 0.12 * rich(vec3(vData.yz * 9.0, seed)));
        float through_ = max(dot(-n, uSunDir), 0.0) * 0.55;
        col = lit(cloth, n) + cloth * uSunColor * through_;
    } else if (part == 3) {
        // Bark: ridges that run up the trunk.
        float ridge = rich(vec3(atan(vModel.x, vModel.z) * 2.2, vModel.y * 0.35, vLook.y * 5.0));
        col = lit(vec3(0.16, 0.12, 0.09) * (0.45 + 1.1 * ridge), n);
    } else if (part == 4) {
        // Leaves: each its own green, lighter where the sun shines through, darker deep in the crown.
        vec3 leaf = mix(vec3(0.05, 0.17, 0.03), vec3(0.20, 0.38, 0.07), which) * (0.75 + 0.5 * vData.w);
        float depth = clamp(length(vModel - vec3(0.0, 5.4, 0.0)) / 3.2, 0.0, 1.0);
        float sun = dot(n, uSunDir);
        col = lit(leaf, n) * (0.35 + 0.65 * depth) + leaf * uSunColor * max(-sun, 0.0) * 0.8 * depth;
    } else if (part == 5 || part == 6) {
        col = lit(vec3(0.10, 0.10, 0.11) + 0.25 * vec3(hash1(vLook.y * 9.0)) * step(0.5, hash1(vLook.y * 3.0)), n);
    } else {
        // Water in a basin: ripples from the falling jets, the sky mirrored, the sun glinting.
        vec2 w = vModel.xz;
        float r = length(w);
        float ripple = sin(r * 9.0 - uTime * 5.0) * 0.35 + rich(vec3(w * 0.9, uTime * 0.25)) + rich(vec3(w * 2.7 + 1.0, uTime * 0.4)) * 0.5;
        // The slope of the ripples turns the normal.
        vec3 pm = vRel * 1000.0, dp1 = dFdx(pm), dp2 = dFdy(pm);
        float height = ripple * 0.012, dh1 = dFdx(height), dh2 = dFdy(height);
        vec3 r1 = cross(dp2, n), r2 = cross(n, dp1);
        float det = dot(dp1, r1);
        vec3 nw = normalize(abs(det) * n - sign(det) * (dh1 * r1 + dh2 * r2));
        float fresnel = 0.04 + 0.96 * pow(1.0 - max(dot(nw, view), 0.0), 5.0);
        vec3 mirror = reflect(-view, nw);
        vec3 sky = uSky * mix(0.5, 1.1, smoothstep(-0.1, 0.5, dot(mirror, uAxesUp)));
        col = mix(vec3(0.02, 0.07, 0.08) * (0.4 + uSky.b), sky, fresnel) + uSunColor * pow(max(dot(mirror, uSunDir), 0.0), 300.0) * 4.0;
        col += vec3(0.5) * smoothstep(0.55, 0.9, rich(vec3(w * 1.9, uTime * 0.7))) * (1.0 - uNight) * 0.25 * smoothstep(1.0, 0.2, abs(r - vData.y));   // foam where the jets land
    }
    // Things stand in their own shade near the ground.
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

// Drops of the fountains: each jet is a stream of drops that rise and fall; every drop is drawn as a
// soft round patch. Nothing is stored: a drop's place follows from its number and the time.
const char* kSprayVs = R"(
uniform vec4 uFountain;      // x, height, z of the basin's middle, and its seed
uniform vec3 uRight, uUpV;   // the camera's axes, for patches that face it
uniform float uPlanetR, uTime;
out vec2 vCorner; out float vFade; out vec3 vRel;
float hash1(float x) { return fract(sin(x * 91.3458) * 47453.5453); }
void main() {
    int drop = gl_VertexID / 6, corner = gl_VertexID % 6;
    vec2 q = vec2(corner == 1 || corner == 2 || corner == 4 ? 1.0 : -1.0, corner == 2 || corner == 4 || corner == 5 ? 1.0 : -1.0);
    float id = float(drop);
    float kind = hash1(id * 0.37);
    vec3 from, speed;
    float life;
    if (kind < 0.30) {
        // The tall jet in the middle.
        from = vec3(0.0, 2.05, 0.0);
        speed = vec3((hash1(id * 1.1) - 0.5) * 0.55, 8.4 + hash1(id * 2.3) * 0.9, (hash1(id * 3.1) - 0.5) * 0.55);
        life = 1.75;
    } else if (kind < 0.62) {
        // The water that spills from the rim of the upper bowl.
        float a = hash1(id * 4.7) * 6.2832;
        from = vec3(cos(a) * 1.22, 1.72, sin(a) * 1.22);
        speed = vec3(cos(a) * 0.7, 0.2, sin(a) * 0.7);
        life = 0.56;
    } else {
        // Sixteen jets from the edge of the basin, arching towards the middle.
        float a = floor(hash1(id * 5.9) * 16.0) / 16.0 * 6.2832;
        from = vec3(cos(a) * 3.7, 0.50, sin(a) * 3.7);
        speed = vec3(-cos(a) * 2.6, 5.3 + hash1(id * 7.3) * 0.25, -sin(a) * 2.6) + (vec3(hash1(id * 8.1), 0.0, hash1(id * 9.7)) - 0.5) * 0.25;
        life = 1.08;
    }
    float age = fract(uTime / life + hash1(id * 12.9)) * life;
    vec3 p = from + speed * age + vec3(0.0, -4.9 * age * age, 0.0);
    // A drop spreads as it flies and bursts into spray where it lands.
    float size = 0.030 + 0.050 * age / life + 0.035 * hash1(id * 6.1);
    vFade = smoothstep(0.0, 0.08, age / life) * (1.0 - smoothstep(0.93, 1.0, age / life)) * 0.50;
    vec3 local = uFountain.xyz + p;
    vRel = placed(local) + (uRight * q.x + uUpV * q.y) * size * 0.001;
    vCorner = q;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kSprayFs = R"(
in vec2 vCorner; in float vFade; in vec3 vRel;
out vec4 oCol;
void main() {
    float r2 = dot(vCorner, vCorner);
    if (r2 > 1.0) discard;
    float soft = exp(-r2 * 2.6) * (1.0 - r2);
    float grey = dot(uSky, vec3(0.3, 0.5, 0.2));
    vec3 col = vec3(0.82, 0.88, 0.92) * (uSunColor * (0.55 + 0.25 * (1.0 - uNight)) + mix(vec3(grey), uSky, 0.5) * 0.6) * (1.0 - 0.9 * uNight) + 0.01;
    oCol = vec4(haze(col, length(vRel)), soft * vFade);
})";


// The trees, shrubs and rocks read from files. Trees and shrubs bend with the wind, more towards their
// top, and their leaves flutter; leaves are cut out of their cards by the picture's alpha.
const char* kPropVs = R"(
layout(location=0) in vec3 aPos; layout(location=1) in vec4 aNormal; layout(location=2) in vec2 aUv;
layout(location=3) in vec4 aWhere;   // x, height, z, heading
layout(location=4) in vec4 aLook;    // scale, seed, how much it sways, 0
uniform float uTime, uHeight, uLeaf;
uniform vec2 uWind;                  // where the wind blows, in the site's (x, z)
out vec3 vLocal; out vec3 vRel; out vec3 vNormal; out vec2 vUv; out float vUp; out float vSeed;
flat out float vTurned;
void main() {
    float s = aLook.x, seed = aLook.y, t = uTime;
    vTurned = aLook.w;
    vec3 p = aPos * s, n = aNormal.xyz;
    float c = cos(aWhere.w), sn = sin(aWhere.w);
    vec3 local = vec3(aWhere.x + p.x * c + p.z * sn, aWhere.y + p.y, aWhere.z - p.x * sn + p.z * c);
    // The wind: a steady push with gusts that pass over the plaza, and a slow swaying.
    float gust = 0.6 + 0.4 * sin(t * 0.31 + aWhere.x * 0.02 + seed * 3.0) * sin(t * 0.17 + aWhere.z * 0.03);
    float h = clamp(aPos.y / uHeight, 0.0, 1.0);
    float sway = aLook.z * uHeight * s * 0.014 * h * h * gust * (0.75 + 0.25 * sin(t * 1.3 + seed * 9.0));
    local.xz += uWind * sway + vec2(-uWind.y, uWind.x) * sway * 0.3 * sin(t * 0.9 + seed * 5.0);
    if (uLeaf > 0.5)
        local += vec3(sin(t * 4.3 + aPos.y * 3.0 + seed * 20.0), sin(t * 3.7 + aPos.x * 4.0), cos(t * 4.9 + aPos.z * 3.0)) * 0.018 * gust * aLook.z * h;
    vUp = h;
    vSeed = seed;
    vLocal = local;
    vRel = placed(castShadow(local));
    vNormal = uAxes * vec3(n.x * c + n.z * sn, n.y, -n.x * sn + n.z * c);
    vUv = aUv;
    gl_Position = uViewProj * vec4(vRel, 1.0);
})";
const char* kPropFs = R"(
in vec3 vLocal; in vec3 vRel; in vec3 vNormal; in vec2 vUv; in float vUp; in float vSeed;
flat in float vTurned;
uniform float uCast, uShadowLight, uLeaf, uKind;
uniform vec3 uFoliage = vec3(1.0);   // the world's shade of the leaves
uniform vec2 uDitherShift;           // moves the dither below from one frame to the next, when the frames are blended
uniform sampler2D uPicture;
out vec4 oCol;
void main() {
    // A far tree turning into its card (TreeImpostors) leaves the pixels the card takes, by a dither.
    if (vTurned > 0.0 && fract(52.9829189 * fract(dot(gl_FragCoord.xy + uDitherShift + 17.0, vec2(0.06711056, 0.00583715)))) < vTurned) discard;
    vec4 tex = texture(uPicture, vUv);
    if (uLeaf > 0.5) {
        // Alpha cut: the alpha of the smaller pictures is raised so that the leaves do not thin out with
        // the distance, sharpened to a pixel, and the threshold dithered so that the edge does not crawl.
        float a = tex.a * (1.0 + 0.28 * max(textureQueryLod(uPicture, vUv).x, 0.0));
        a = (a - 0.5) / max(fwidth(a), 1e-4) + 0.5;
        float dither = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
        if (a < 0.30 + 0.40 * dither) discard;
    }
    if (uCast > 0.5) { oCol = vec4(0.0, 0.0, 0.0, uShadowLight); return; }
    // The models read from files hold their windings the wrong way round for the glass: a face seen
    // from outside is a back face there, and flipping on that would light its inside. The stored normal
    // is the one that faces out, so a trunk or a rock keeps it; a leaf is lit on the side that is seen.
    vec3 n = normalize(vNormal);
    vec3 view = normalize(-vRel);
    if (uLeaf > 0.5) {
        if (!gl_FrontFacing) n = -n;
        if (dot(n, view) < 0.0) n = -n;
    }
    float sun = cityShadow(vLocal);
    vec3 albedo = tex.rgb;
    if (uLeaf > 0.5) albedo *= uFoliage;
    // The inside of a crown and the foot of a trunk see less of the sky.
    float open = uKind < 0.5 ? mix(0.70, 1.0, vUp) : (uKind < 1.5 ? mix(0.55, 1.0, vUp) : 1.0);
    vec3 ambient = skyAmbient(n, open);
    float facing = dot(n, uSunDir);
    vec3 direct = uSunColor * sun * (uLeaf > 0.5 ? max(facing * 0.75 + 0.25, 0.0) : max(facing, 0.0));
    vec3 col = albedo * (direct + ambient + 0.02);
    if (uLeaf > 0.5) {
        // Light through the leaves, and a little gloss on their faces.
        col += albedo * vec3(0.9, 1.0, 0.6) * uSunColor * sun * max(-facing, 0.0) * 0.55 * pow(max(dot(-view, uSunDir), 0.0), 2.0);
        col *= 0.92 + 0.16 * fract(vSeed * 13.7);
    }
    col += uSunColor * sun * pow(max(dot(n, normalize(uSunDir + view)), 0.0), 40.0) * (uLeaf > 0.5 ? 0.06 : 0.03);
    oCol = vec4(haze(col, length(vRel)), 1.0);
})";

struct LifeVertex {
    float px, py, pz, nx, ny, nz, part, a, b, c;
};

// Triangles of a sheet of points P(t, a), with normals measured on the surface. `closed` joins a = 1 to a = 0.
void sheet(std::vector<LifeVertex>& out, int nt, int na, bool closed, float part, const std::function<dvec3(double, double)>& at,
           const std::function<dvec3(double)>& inside, const std::function<void(double, double, LifeVertex&)>& data = nullptr) {
    auto vertex = [&](int i, int j) {
        const double t = double(i) / nt, a = double(j) / na, e = 1e-3;
        const dvec3 p = at(t, a);
        const dvec3 da = closed ? at(t, a + e) - at(t, a - e) : at(t, std::min(a + e, 1.0)) - at(t, std::max(a - e, 0.0));
        dvec3 n = cross(at(std::min(t + e, 1.0), a) - at(std::max(t - e, 0.0), a), da);
        const dvec3 away = p - inside(t);
        if (length(n) < 1e-12) n = away;
        n = normalize(n);
        if (dot(n, away) < 0) n = -n;
        LifeVertex v{float(p.x), float(p.y), float(p.z), float(n.x), float(n.y), float(n.z), part, 0, 0, 0};
        if (data) data(t, a, v);
        return v;
    };
    for (int i = 0; i < nt; ++i)
        for (int j = 0; j < na; ++j) {
            const LifeVertex a = vertex(i, j), b = vertex(i, j + 1), c = vertex(i + 1, j + 1), d = vertex(i + 1, j);
            out.insert(out.end(), {a, b, c, a, c, d});
        }
}
// A shape turned on a lathe about the y axis, from a profile of {radius, height} points.
void lathe(std::vector<LifeVertex>& out, const std::vector<std::pair<double, double>>& profile, int around, float part, const dvec3& centre = {}) {
    const int rows = int(profile.size()) - 1;
    sheet(out, rows * 3, around, true, part,
          [&](double t, double a) {
              const double f = t * rows;
              const int i = std::min(int(f), rows - 1);
              const double u = f - i, r = lerp(profile[size_t(i)].first, profile[size_t(i) + 1].first, u), y = lerp(profile[size_t(i)].second, profile[size_t(i) + 1].second, u);
              return centre + dvec3(r * std::cos(a * 2 * kPi), y, r * std::sin(a * 2 * kPi));
          },
          [&](double) { return centre + dvec3(0, -50.0, 0); });
}

// A flag pole 9 m high with its flag, which the shader makes fly. The cloth leaves the pole towards +z.
std::vector<LifeVertex> buildFlag() {
    std::vector<LifeVertex> v;
    lathe(v, {{0.0, 0.0}, {0.34, 0.0}, {0.34, 0.10}, {0.22, 0.16}, {0.12, 0.40}, {0.075, 0.46}}, 28, kStone);
    lathe(v, {{0.075, 0.46}, {0.062, 4.0}, {0.045, 9.0}, {0.07, 9.03}, {0.09, 9.12}, {0.07, 9.21}, {0.0, 9.25}}, 20, kMetal);
    sheet(v, 30, 14, false, kCloth, [](double t, double a) { return dvec3(0, 8.85 - 1.55 * a, 0.05 + 2.4 * t); }, [](double) { return dvec3(-10, 8, 1.2); },
          [](double t, double a, LifeVertex& x) { x.a = float(t); x.b = float(a); });
    return v;
}

// A fountain: a round basin 9 m across with a rounded rim, a pedestal, an upper bowl, and the water in both.
std::vector<LifeVertex> buildFountain() {
    std::vector<LifeVertex> v;
    lathe(v, {{4.85, 0.0}, {4.85, 0.42}, {4.78, 0.52}, {4.62, 0.58}, {4.42, 0.58}, {4.28, 0.52}, {4.22, 0.40}, {4.20, 0.10}, {0.0, 0.10}}, 96, kStone);
    lathe(v, {{0.75, 0.10}, {0.62, 0.22}, {0.34, 0.50}, {0.28, 1.10}, {0.40, 1.34}, {0.95, 1.52}, {1.24, 1.70}, {1.26, 1.76}, {1.16, 1.78}, {0.90, 1.66},
              {0.30, 1.58}, {0.20, 1.72}, {0.16, 2.02}, {0.0, 2.06}},
          64, kStone);
    // Water: the basin, and the upper bowl. The second number is where the outer jets land.
    for (const auto& [radius, height] : {std::pair<double, double>{4.22, 0.44}, {1.15, 1.70}})
        sheet(v, 14, 96, true, kWater, [&, radius = radius, height = height](double t, double a) { return dvec3(radius * t * std::cos(a * 2 * kPi), height, radius * t * std::sin(a * 2 * kPi)); },
              [&, height = height](double) { return dvec3(0, height - 5.0, 0); }, [](double, double, LifeVertex& x) { x.a = 0.9f; });
    return v;
}

// A tree about 8 m high: a trunk that divides into boughs, and a crown of leaf sprays, each a small
// card on which the shader cuts the leaves.
std::vector<LifeVertex> buildTree() {
    std::vector<LifeVertex> v;
    // Planter: a low stone ring.
    lathe(v, {{1.05, 0.0}, {1.05, 0.30}, {0.98, 0.36}, {0.86, 0.36}, {0.82, 0.28}, {0.0, 0.26}}, 40, kStone);
    Rng rng(0x54524545ull);
    // A bough: a bent tube that tapers from one point to another.
    auto bough = [&](const dvec3& from, const dvec3& to, double r0, double r1, const dvec3& bend) {
        const dvec3 axis = normalize(to - from);
        dvec3 side = normalize(cross(axis, dvec3(0.3, 0.1, 1.0))), fore = cross(axis, side);
        sheet(v, 9, 12, true, kBark,
              [&](double t, double a) {
                  const dvec3 centre = from + (to - from) * t + bend * (4.0 * t * (1.0 - t));
                  const double r = lerp(r0, r1, t) * (1.0 + 0.10 * std::sin(a * 2 * kPi * 3.0 + t * 7.0)) * (t < 0.08 && r0 > 0.2 ? 1.0 + 0.5 * (1.0 - t / 0.08) : 1.0);
                  return centre + side * (r * std::cos(a * 2 * kPi)) + fore * (r * std::sin(a * 2 * kPi));
              },
              [&](double t) { return from + (to - from) * t + bend * (4.0 * t * (1.0 - t)); });
    };
    const dvec3 fork(0.08, 3.1, -0.05);
    bough({0, 0.26, 0}, fork, 0.27, 0.19, {0.06, 0, 0.04});
    std::vector<dvec3> tips;
    for (int i = 0; i < 5; ++i) {
        const double a = 2 * kPi * i / 5 + rng.range(-0.3, 0.3), reach = rng.range(1.5, 2.3), rise = rng.range(1.7, 2.8);
        const dvec3 end = fork + dvec3(reach * std::cos(a), rise, reach * std::sin(a));
        bough(fork - dvec3(0, 0.15, 0), end, 0.13, 0.05, {0, rng.range(0.1, 0.35), 0});
        tips.push_back(end);
        for (int k = 0; k < 2; ++k) {
            const double b = a + rng.range(-1.1, 1.1);
            const dvec3 twig = end + dvec3(rng.range(0.7, 1.3) * std::cos(b), rng.range(0.4, 1.2), rng.range(0.7, 1.3) * std::sin(b));
            bough(fork + (end - fork) * rng.range(0.45, 0.8), twig, 0.06, 0.02, {0, 0.1, 0});
            tips.push_back(twig);
        }
    }
    bough(fork - dvec3(0, 0.1, 0), fork + dvec3(0.1, 3.3, 0.1), 0.14, 0.04, {0.1, 0, -0.1});
    // Leaf sprays: cards scattered through an egg-shaped crown, denser towards its skin, each turned its own way.
    const dvec3 crown(0, 5.4, 0);
    for (int i = 0; i < 640; ++i) {
        const double u = rng.uniform(), w = rng.uniform(), radial = std::pow(rng.uniform(), 0.45);
        const double lat = std::asin(2 * u - 1), lon = 2 * kPi * w;
        const dvec3 d(std::cos(lat) * std::cos(lon), std::sin(lat), std::cos(lat) * std::sin(lon));
        const dvec3 at = crown + dvec3(d.x * 3.0, d.y * 2.7, d.z * 3.0) * radial;
        // The card mostly faces outwards and a little up, so the crown looks full from every side.
        const dvec3 facing = normalize(d + dvec3(rng.range(-0.6, 0.6), rng.range(0.0, 0.8), rng.range(-0.6, 0.6)));
        dvec3 right = normalize(cross(facing, dvec3(0.1, 1.0, 0.2))), up = cross(right, facing);
        const double turn = rng.range(0, 2 * kPi), size = rng.range(0.55, 0.85);
        const dvec3 r2 = right * std::cos(turn) + up * std::sin(turn), u2 = up * std::cos(turn) - right * std::sin(turn);
        const float seed = float(rng.uniform());
        const double corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        LifeVertex q[4];
        for (int k = 0; k < 4; ++k) {
            const dvec3 p = at + (r2 * corners[k][0] + u2 * corners[k][1]) * size;
            q[k] = {float(p.x), float(p.y), float(p.z), float(facing.x), float(facing.y), float(facing.z), kLeaf, float(corners[k][0] * 0.5 + 0.5),
                    float(corners[k][1] * 0.5 + 0.5), seed};
        }
        v.insert(v.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
    }
    return v;
}

// The low stone ring a tree read from a file stands in.
std::vector<LifeVertex> buildPlanter() {
    std::vector<LifeVertex> v;
    lathe(v, {{1.05, 0.0}, {1.05, 0.30}, {0.98, 0.36}, {0.86, 0.36}, {0.82, 0.28}, {0.0, 0.26}}, 40, kStone);
    return v;
}

// A bird, beak towards +z, half a metre across the wings: a body, a tail, and two wings in strips
// that the shader beats.
std::vector<LifeVertex> buildBird() {
    std::vector<LifeVertex> v;
    sheet(v, 12, 12, true, kBirdBody,
          [](double t, double a) {
              const double z = -0.11 + 0.24 * t, r = 0.034 * std::sqrt(std::max(0.0, 1.0 - std::pow(2.0 * t - 1.0, 2))) * (1.0 + 0.3 * t);
              return dvec3(r * std::cos(a * 2 * kPi), r * 0.85 * std::sin(a * 2 * kPi), z);
          },
          [](double t) { return dvec3(0, 0, -0.11 + 0.24 * t); });
    // Tail: a flat fan.
    sheet(v, 3, 6, false, kBirdBody, [](double t, double a) { return dvec3((a - 0.5) * (0.03 + 0.07 * t), 0.004, -0.10 - 0.10 * t); }, [](double) { return dvec3(0, -1, -0.15); });
    for (double side : {-1.0, 1.0})
        sheet(v, 10, 6, false, kWing,
              [side](double t, double a) {
                  // Span t from the shoulder to the tip; chord a from the leading edge back; the tip swept back and pointed.
                  const double chord = 0.085 * (1.0 - 0.75 * t * t), sweep = 0.05 * t * t;
                  return dvec3(side * (0.02 + 0.27 * t), 0.012 * std::sin(kPi * a) * (1.0 - t), 0.045 - sweep - chord * a);
              },
              [](double) { return dvec3(0, -1, 0); }, [side](double t, double, LifeVertex& x) { x.a = float(t); x.b = float(side); });
    return v;
}

void upload(const std::vector<LifeVertex>& mesh, GLuint& vao, GLuint& vbo, GLuint& instanceVbo, GLsizei& count) {
    count = GLsizei(mesh.size());
    glGenVertexArrays(1, &vao);
    glGenBuffers(1, &vbo);
    glGenBuffers(1, &instanceVbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.size() * sizeof(LifeVertex)), mesh.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LifeVertex), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(LifeVertex), reinterpret_cast<void*>(offsetof(LifeVertex, nx)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(LifeVertex), reinterpret_cast<void*>(offsetof(LifeVertex, part)));
    glBindBuffer(GL_ARRAY_BUFFER, instanceVbo);
    for (GLuint i = 0; i < 2; ++i) {
        glEnableVertexAttribArray(3 + i);
        glVertexAttribPointer(3 + i, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(size_t(i) * 4 * sizeof(float)));
        glVertexAttribDivisor(3 + i, 1);
    }
}

// The leaf cards of a coarser level of a model, each grown about its middle so that the crown looks
// as full as at the finest level. The files keep only a share of the cards at the coarser levels and
// grow each kept one less than would keep the crown as covered (their share to the power -0.42 in
// size, where -0.5 would keep the area); what is missing is made up here, with some to spare for the
// cards that overlap less once fewer.
PropMesh fullerLeaves(const PropMesh& coarse, const PropMesh& finest) {
    PropMesh out = coarse;
    if (coarse.indices.empty() || finest.indices.empty()) return out;
    const double share = double(coarse.indices.size()) / double(finest.indices.size());
    if (share > 0.9) return out;
    const float grow = float(std::clamp(std::pow(share, -0.13), 1.0, 1.6));
    // The cards: the vertices joined by triangles.
    std::vector<uint32_t> parent(coarse.vertices.size());
    for (uint32_t i = 0; i < parent.size(); ++i) parent[i] = i;
    auto root = [&](uint32_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    for (size_t t = 0; t + 2 < coarse.indices.size(); t += 3) {
        const uint32_t a = root(coarse.indices[t]);
        for (int k = 1; k < 3; ++k) {
            const uint32_t b = root(coarse.indices[t + size_t(k)]);
            if (a != b) parent[b] = a;
        }
    }
    std::vector<double> sum(coarse.vertices.size() * 4, 0.0);
    for (uint32_t i = 0; i < parent.size(); ++i) {
        const uint32_t r = root(i);
        sum[r * 4] += coarse.vertices[i].x;
        sum[r * 4 + 1] += coarse.vertices[i].y;
        sum[r * 4 + 2] += coarse.vertices[i].z;
        sum[r * 4 + 3] += 1.0;
    }
    for (uint32_t i = 0; i < parent.size(); ++i) {
        const uint32_t r = root(i);
        const double n = sum[r * 4 + 3];
        PropVertex& v = out.vertices[i];
        v.x = float(sum[r * 4] / n + (v.x - sum[r * 4] / n) * grow);
        v.y = float(sum[r * 4 + 1] / n + (v.y - sum[r * 4 + 1] / n) * grow);
        v.z = float(sum[r * 4 + 2] / n + (v.z - sum[r * 4 + 2] / n) * grow);
    }
    return out;
}

}  // namespace

PlazaLifeRenderer::PlazaLifeRenderer(const std::string& assets) {
    const std::string vs = std::string("#version 450 core\n") + kSitePlacementGlsl + kCastGlsl + kLifeVs;
    const std::string fs = std::string("#version 450 core\n") + kSiteLightingGlsl + kLifeFs;
    program_ = makeProgram("plaza life", vs.c_str(), fs.c_str());
    sprayProgram_ = siteProgram("fountain spray", kSprayVs, kSprayFs);
    noise_ = makeNoiseTexture3D();
    glGenVertexArrays(1, &sprayVao_);
    upload(buildFlag(), models_[kFlag].vao, models_[kFlag].vbo, models_[kFlag].instanceVbo, models_[kFlag].count);
    upload(buildFountain(), models_[kFountain].vao, models_[kFountain].vbo, models_[kFountain].instanceVbo, models_[kFountain].count);
    upload(buildTree(), models_[kTree].vao, models_[kTree].vbo, models_[kTree].instanceVbo, models_[kTree].count);
    upload(buildBird(), models_[kBird].vao, models_[kBird].vbo, models_[kBird].instanceVbo, models_[kBird].count);
    upload(buildPlanter(), planter_.vao, planter_.vbo, planter_.instanceVbo, planter_.count);
    glBindVertexArray(0);
    loadProps(assets);
}

void PlazaLifeRenderer::loadProps(const std::string& assets) {
    if (assets.empty()) return;
    std::vector<PropModel> models;
    std::string error;
    const std::string directory = assets + "/props";
    if (!loadPropSet(directory, models, error)) {
        std::fprintf(stderr, "props: %s; the trees are built from code (python3 tools/fetch_props.py fetches them)\n", error.c_str());
        return;
    }
    const std::string vs = std::string("#version 450 core\n") + kSitePlacementGlsl + kCastGlsl + kPropVs;
    const std::string fs = std::string("#version 450 core\n") + kSiteLightingGlsl + kSunShadowGlsl + kCityShadowGlsl + kPropFs;
    propProgram_ = makeProgram("props", vs.c_str(), fs.c_str());
    // The pictures are read and unpacked side by side, then handed to the graphics card one by one.
    std::map<std::string, std::future<std::optional<FigureImage>>> reading;
    for (const PropModel& model : models)
        for (const PropPart& part : model.parts)
            if (!reading.count(part.picture))
                reading[part.picture] = std::async(std::launch::async, [path = directory + "/" + part.picture]() -> std::optional<FigureImage> {
                    FigureImage image;
                    std::vector<uint8_t> bytes;
                    if (readWholeFile(path, bytes) && decodeQoi(bytes, image)) return image;
                    return std::nullopt;
                });
    std::map<std::string, GLuint> pictures;
    auto picture = [&](const std::string& file) {
        if (auto it = pictures.find(file); it != pictures.end()) return it->second;
        GLuint tex = 0;
        if (std::optional<FigureImage> read = reading[file].get()) {
            const FigureImage& image = *read;
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            const int levels = 1 + int(std::log2(double(std::max(image.width, image.height))));
            glTexStorage2D(GL_TEXTURE_2D, levels, GL_SRGB8_ALPHA8, image.width, image.height);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, image.width, image.height, GL_RGBA, GL_UNSIGNED_BYTE, image.rgba.data());
            glGenerateMipmap(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY, 8.0f);
            propPictures_.push_back(tex);
        }
        pictures[file] = tex;
        return tex;
    };
    size_t bytes = 0;
    for (const PropModel& model : models) {
        Prop prop;
        prop.kind = int(model.kind);
        prop.arid = model.file.find("quiver") != std::string::npos || model.file.find("rooibos") != std::string::npos;
        prop.height = model.hi[1] - std::min(model.lo[1], 0.0f);
        prop.radius = std::max({model.hi[0], -model.lo[0], model.hi[2], -model.lo[2]});
        prop.lods = int(model.lods.size());
        for (int i = 0; i < 3; ++i) prop.lo[i] = model.lo[i], prop.hi[i] = model.hi[i];
        for (const PropPart& part : model.parts) {
            prop.pictures.push_back(picture(part.picture));
            prop.leaf.push_back(part.leaf);
        }
        std::vector<PropVertex> vertices;
        std::vector<uint32_t> indices;
        for (size_t lod = 0; lod < model.lods.size(); ++lod)
            for (size_t part = 0; part < model.parts.size(); ++part) {
                PropMesh grown;
                if (lod > 0 && model.parts[part].leaf) grown = fullerLeaves(model.lods[lod][part], model.lods[0][part]);
                const PropMesh& mesh = lod > 0 && model.parts[part].leaf ? grown : model.lods[lod][part];
                prop.draws.push_back({int(lod), int(part), GLsizei(mesh.indices.size()), indices.size(), GLint(vertices.size())});
                vertices.insert(vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
                indices.insert(indices.end(), mesh.indices.begin(), mesh.indices.end());
            }
        bytes += vertices.size() * sizeof(PropVertex) + indices.size() * 4;
        glGenVertexArrays(1, &prop.vao);
        glGenBuffers(1, &prop.vbo);
        glGenBuffers(1, &prop.ebo);
        glGenBuffers(1, &prop.instanceVbo);
        glBindVertexArray(prop.vao);
        glBindBuffer(GL_ARRAY_BUFFER, prop.vbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(vertices.size() * sizeof(PropVertex)), vertices.data(), GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(PropVertex), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_BYTE, GL_TRUE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, n)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_HALF_FLOAT, GL_FALSE, sizeof(PropVertex), reinterpret_cast<void*>(offsetof(PropVertex, u)));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, prop.ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(indices.size() * 4), indices.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, prop.instanceVbo);
        for (GLuint i = 0; i < 2; ++i) {
            glEnableVertexAttribArray(3 + i);
            glVertexAttribPointer(3 + i, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(size_t(i) * 4 * sizeof(float)));
            glVertexAttribDivisor(3 + i, 1);
        }
        props_.push_back(std::move(prop));
    }
    glBindVertexArray(0);
    // The programs that draw the trees' far views are made here, as the scene loads; the views
    // themselves once trees of the open ground are drawn (bakeNextImpostor).
    impostors_ = std::make_unique<TreeImpostors>();
    std::fprintf(stderr, "props: %zu models from %s (%.1f MB of meshes)\n", props_.size(), directory.c_str(), double(bytes) / 1e6);
}

PlazaLifeRenderer::~PlazaLifeRenderer() {
    for (Model* m : {&models_[0], &models_[1], &models_[2], &models_[3], &planter_}) {
        glDeleteBuffers(1, &m->vbo);
        glDeleteBuffers(1, &m->instanceVbo);
        glDeleteVertexArrays(1, &m->vao);
    }
    for (Prop& prop : props_) {
        glDeleteBuffers(1, &prop.vbo);
        glDeleteBuffers(1, &prop.ebo);
        glDeleteBuffers(1, &prop.instanceVbo);
        glDeleteVertexArrays(1, &prop.vao);
    }
    if (!propPictures_.empty()) glDeleteTextures(GLsizei(propPictures_.size()), propPictures_.data());
    glDeleteProgram(propProgram_);
    glDeleteVertexArrays(1, &sprayVao_);
    glDeleteTextures(1, &noise_);
    glDeleteProgram(program_);
    glDeleteProgram(sprayProgram_);
}

void PlazaLifeRenderer::setSite(const Site& site) {
    site_ = site;
    city_ = site.city && site.gate && site.state != SettlementState::Ruins && site.era != CivilizationEra::Prehistoric;
    flags_.clear();
    fountains_.clear();
    trees_.clear();
    placeProps(site);
    if (!city_) return;
    Rng rng(hashCombine(site.seed, 0x4C494645ull));
    for (const PlazaThing& thing : plazaThings()) {
        const float seed = float(rng.uniform());
        if (thing.kind == PlazaThingKind::FlagPole) flags_.insert(flags_.end(), {thing.x, 0.0f, thing.z, float(kWindHeading), 1.0f, seed, 0.0f, 0.0f});
        if (thing.kind == PlazaThingKind::Fountain) fountains_.insert(fountains_.end(), {thing.x, 0.0f, thing.z, 0.0f, 1.0f, seed, 0.0f, 0.0f});
        if (thing.kind == PlazaThingKind::Tree)
            trees_.insert(trees_.end(), {thing.x, 0.0f, thing.z, float(rng.range(0, 2 * kPi)), float(rng.range(1.25, 1.75)), seed, 0.0f, 0.0f});
    }
}

void PlazaLifeRenderer::placeProps(const Site& site) {
    std::vector<size_t> byKind[3];
    for (size_t i = 0; i < props_.size(); ++i) {
        props_[i].instances.clear();
        byKind[props_[i].kind].push_back(i);
    }
    if (!site.gate) return;   // a settlement's lots are planted by its buildings' own parts
    Rng rng(hashCombine(site.seed, 0x50524F50ull));
    auto place = [&](int kind, double x, double base, double z, double height, double sway) {
        const std::vector<size_t>& list = byKind[kind];
        if (list.empty()) return;
        Prop& prop = props_[list[std::min(list.size() - 1, size_t(rng.uniform() * double(list.size())))]];
        const double scale = height / prop.height;
        prop.instances.insert(prop.instances.end(), {float(x), float(base), float(z), float(rng.range(0, 2 * kPi)), float(scale), float(rng.uniform()), float(sway), 0.0f});
    };
    if (city_) {
        for (const PlazaThing& thing : plazaThings()) {
            if (thing.kind == PlazaThingKind::Tree) place(int(PropKind::Tree), thing.x, 0.25, thing.z, rng.range(7.5, 10.5), 1.0);
            if (thing.kind == PlazaThingKind::Planter && thing.halfW > 0) {
                // Shrubs along the planter, on its soil.
                const double ax = std::cos(thing.yaw), az = std::sin(thing.yaw);
                const double length = std::max(thing.halfW, thing.halfD), across = std::min(thing.halfW, thing.halfD);
                const bool alongX = thing.halfW >= thing.halfD;
                const int count = std::max(1, int(length / 1.0));
                for (int k = 0; k < count; ++k) {
                    const double t = (k + 0.5) / count * 2.0 - 1.0, d = t * (length - 0.6), side = rng.range(-0.25, 0.25) * across;
                    const double lx = alongX ? d : side, lz = alongX ? side : d;
                    // Tall enough to stand over the soil and the clipped bushes the city's own mesh puts there.
                    place(int(PropKind::Shrub), thing.x + lx * ax - lz * az, thing.height + 0.05, thing.z + lx * az + lz * ax, rng.range(1.5, 2.1), 0.6);
                }
            }
        }
    } else {
        // Boulders and stones scattered over the open ground round the gate, and a few wild trees
        // further out; both keep off the paths that leave the gate along the four axes.
        auto open = [&](double r0, double r1, double clear, double& x, double& z) {
            for (int tries = 0; tries < 20; ++tries) {
                const double a = rng.range(0, 2 * kPi), r = r0 + (r1 - r0) * std::pow(rng.uniform(), 0.8);
                x = r * std::sin(a);
                z = r * std::cos(a);
                if (std::abs(x) > clear && std::abs(z) > clear) return true;
            }
            return false;
        };
        double x = 0, z = 0;
        for (int i = 0; i < 40; ++i) {
            const double size = rng.uniform() < 0.25 ? rng.range(1.3, 2.4) : rng.range(0.35, 1.0);
            if (open(26.0, 170.0, 9.0 + size, x, z)) place(int(PropKind::Rock), x, -0.12 * size, z, size, 0.0);
        }
        for (int i = 0; i < 14; ++i)
            if (open(60.0, 200.0, 14.0, x, z)) place(int(PropKind::Tree), x, 0.0, z, rng.range(8.0, 12.0), 1.0);
    }
}

void PlazaLifeRenderer::drawProps(const SiteView& view, bool shadows, bool wild) {
    if (props_.empty()) return;
    const bool green = view.lawn[1] > view.lawn[0] * 1.2f;
    const bool coarse = shadows || sunShadowState().drawing;
    setSiteCommon(propProgram_, view, noise_);
    setCast(propProgram_, view, shadows);
    setFloat(propProgram_, "uShadowLight", shadowLight(view));
    glUniform2f(glGetUniformLocation(propProgram_, "uWind"), float(std::sin(kWindHeading)), float(std::cos(kWindHeading)));
    setInt(propProgram_, "uPicture", 1);
    if (wild) glUniform3f(glGetUniformLocation(propProgram_, "uFoliage"), view.foliage[0], view.foliage[1], view.foliage[2]);
    else glUniform3f(glGetUniformLocation(propProgram_, "uFoliage"), 1.0f, 1.0f, 1.0f);
    // Blended over the frames, the dither of the trees turning into their cards moves from one frame to
    // the next, so that the mesh and the card mix rather than show a fixed screen of dots.
    float shift[2] = {0, 0};
    if (wild && !coarse && view.steady > 0.5) {
        const unsigned n = ++wildFrames_;
        shift[0] = std::floor(float(std::fmod(n * 0.7548776662, 1.0)) * 64.0f);
        shift[1] = std::floor(float(std::fmod(n * 0.5698402910, 1.0)) * 64.0f);
    }
    glUniform2f(glGetUniformLocation(propProgram_, "uDitherShift"), shift[0], shift[1]);
    if (wild && !coarse) std::copy_n(shift, 2, ditherShift_);
    glActiveTexture(GL_TEXTURE1);
    const ViewFrustum frustum(view.viewProj);
    std::vector<float> sorted;
    for (Prop& prop : props_) {
        const std::vector<float>& instances = wild ? prop.wild : prop.instances;
        if (instances.empty() || (!wild && prop.kind != int(PropKind::Rock) && !green)) continue;
        // Each instance at the level of detail its distance asks for, measured in its own size. The
        // models of the open ground are dense (hundreds of thousands of triangles for a tree): their
        // finest levels are kept for the nearest, out of view they are not drawn at all, and their
        // shadows take the coarsest level.
        // A far tree of the open ground is its card (TreeImpostors) instead, the mesh and the card
        // dithered into each other over a short way.
        const bool cards = wild && !coarse && prop.impostor >= 0;
        int first[9] = {}, count[8] = {};
        std::vector<int> lodOf(instances.size() / 8);
        std::vector<float> turned(cards ? lodOf.size() : 0, 0.0f);
        far_.clear();
        for (size_t i = 0; i < lodOf.size(); ++i) {
            const float* q = &instances[i * 8];
            const double size = std::max(prop.height, prop.radius) * q[4];
            const double d = std::hypot(q[0] - view.cameraM.x, q[2] - view.cameraM.z, q[1] - view.cameraM.y) / size;
            int lod = d < 5.0 ? 0 : (d < 14.0 ? 1 : 2);
            if (coarse) ++lod;
            if (wild) {
                lod = coarse ? (d < 1.0 ? 1 : 2) : (d < 2.5 ? 0 : d < 14.0 ? 1 : 2);
                const double h = prop.height * q[4];
                const dvec3 middle(q[0], q[1] + 0.5 * h, q[2]);
                if (!frustum.sees(siteRelativeKm(view, middle), std::max(0.5 * h, prop.radius * double(q[4])) * 1.15 / 1000.0)) lod = -1;
            }
            if (d * size > kWildFarM) lod = -1;
            if (wild && q[7] <= 0.0f) lod = -1;
            if (cards && lod >= 0) {
                const float t = float(smoothstep(kCardFrom, kCardTo, d));
                if (t > 0.0f) {
                    far_.insert(far_.end(), q, q + 8);
                    far_.back() = t * q[7];
                }
                turned[i] = t;
                if (t >= 1.0f) lod = -1;
            }
            lodOf[i] = lod < 0 ? -1 : std::min(lod, prop.lods - 1);
            if (lodOf[i] >= 0) ++count[lodOf[i]];
        }
        if (!far_.empty()) {
            TreeImpostors::Look look;
            std::copy_n(view.foliage, 3, look.foliage);
            look.heightM = prop.height;
            look.sizeM = std::max(prop.height, prop.radius);
            look.shadeFrom = float(kCardTo);
            look.shadowedM = float(kWildShadowM);
            look.wind[0] = float(std::sin(kWindHeading));
            look.wind[1] = float(std::cos(kWindHeading));
            std::copy_n(shift, 2, look.ditherShift);
            impostors_->draw(prop.impostor, view, far_, look);
            setSiteCommon(propProgram_, view, noise_);   // the props' program again, with what it was given above
            setCast(propProgram_, view, shadows);
            setFloat(propProgram_, "uShadowLight", shadowLight(view));
            glUniform2f(glGetUniformLocation(propProgram_, "uDitherShift"), shift[0], shift[1]);
            glUniform2f(glGetUniformLocation(propProgram_, "uWind"), float(std::sin(kWindHeading)), float(std::cos(kWindHeading)));
            setInt(propProgram_, "uPicture", 1);
            glUniform3f(glGetUniformLocation(propProgram_, "uFoliage"), view.foliage[0], view.foliage[1], view.foliage[2]);
            glActiveTexture(GL_TEXTURE1);
        }
        for (int l = 0; l < 8; ++l) first[l + 1] = first[l] + count[l];
        sorted.assign(size_t(first[8]) * 8, 0.0f);
        int at[8];
        std::copy(first, first + 8, at);
        for (size_t i = 0; i < lodOf.size(); ++i) {
            if (lodOf[i] < 0) continue;
            float* to = &sorted[size_t(at[lodOf[i]]++) * 8];
            std::copy_n(&instances[i * 8], 8, to);
            if (wild) to[7] = cards ? turned[i] : 0.0f;
            if (!wild) to[1] += float(-(double(to[0]) * to[0] + double(to[2]) * to[2]) / (2.0 * view.planetRadiusM));
        }
        if (sorted.empty()) continue;
        glBindBuffer(GL_ARRAY_BUFFER, prop.instanceVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(sorted.size() * sizeof(float)), sorted.data(), GL_STREAM_DRAW);
        glBindVertexArray(prop.vao);
        setFloat(propProgram_, "uHeight", prop.height);
        setFloat(propProgram_, "uKind", float(prop.kind));
        for (const PropDraw& d : prop.draws) {
            if (count[d.lod] == 0 || d.count == 0) continue;
            setFloat(propProgram_, "uLeaf", prop.leaf[size_t(d.part)] ? 1.0 : 0.0);
            glBindTexture(GL_TEXTURE_2D, prop.pictures[size_t(d.part)]);
            glDrawElementsInstancedBaseVertexBaseInstance(GL_TRIANGLES, d.count, GL_UNSIGNED_INT, reinterpret_cast<void*>(d.firstIndex * 4), count[d.lod], d.baseVertex,
                                                          GLuint(first[d.lod]));
        }
    }
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(0);
}

void PlazaLifeRenderer::bakeNextImpostor() {
    for (; impostorsBaked_ < props_.size(); ++impostorsBaked_) {
        Prop& prop = props_[impostorsBaked_];
        if (prop.kind != int(PropKind::Tree)) continue;
        std::vector<TreeImpostors::Part> parts;
        // From the level of detail the trees turn from (their card takes over from it, kCardFrom and
        // kCardTo in sizes, where the mesh is drawn at its level 1), so that both have the same leaves.
        const int from = std::min(1, prop.lods - 1);
        for (const PropDraw& d : prop.draws)
            if (d.lod == from) parts.push_back({d.count, d.firstIndex, d.baseVertex, prop.pictures[size_t(d.part)], bool(prop.leaf[size_t(d.part)])});
        prop.impostor = impostors_->bake(prop.vao, prop.instanceVbo, parts, prop.lo, prop.hi, prop.kind);
        ++impostorsBaked_;
        return;
    }
}

int PlazaLifeRenderer::wildModel(const std::vector<WildFarModel>& models, const WildProp& t) {
    // Each thing takes one of the models of its kind (and of its ground, for a plant), by its seed.
    const int kind = std::clamp(t.kind, 0, 2);
    auto count = [&](bool arid) {
        int n = 0;
        for (const WildFarModel& m : models) n += m.kind == kind && m.arid == arid;
        return n;
    };
    bool arid = kind != int(PropKind::Rock) && t.arid;
    int n = count(arid);
    if (n == 0) n = count(arid = !t.arid);
    if (n == 0) return -1;
    int pick = std::min(n - 1, int(t.seed * float(n)));
    for (size_t i = 0; i < models.size(); ++i)
        if (models[i].kind == kind && models[i].arid == arid && pick-- == 0) return int(i);
    return -1;
}

std::vector<WildFarModel> PlazaLifeRenderer::wildFarModels() const {
    std::vector<WildFarModel> models;
    for (const Prop& p : props_) models.push_back({p.kind, p.arid, p.height, p.radius});
    return models;
}

void PlazaLifeRenderer::drawWild(const SiteView& view, const std::vector<WildProp>& things) {
    if (props_.empty()) return;
    if (impostors_ && impostorsBaked_ < props_.size() && !sunShadowState().drawing) bakeNextImpostor();
    for (Prop& prop : props_) prop.wild.clear();
    const std::vector<WildFarModel> models = wildFarModels();
    for (const WildProp& t : things) {
        const int model = wildModel(models, t);
        if (model < 0) continue;
        Prop& prop = props_[size_t(model)];
        prop.wild.insert(prop.wild.end(), {float(t.atM.x), float(t.atM.y), float(t.atM.z), t.heading, float(t.sizeM / prop.height), t.seed,
                                           t.kind == int(PropKind::Rock) ? 0.0f : 1.0f, t.shown});
    }
    drawProps(view, false, true);
}

FarForestBuffer PlazaLifeRenderer::prepareWildFar(const std::vector<WildFarModel>& models, const std::vector<WildFarProp>& trees) {
    FarForestBuffer out;
    out.groups.resize(models.size());
    std::vector<std::vector<float>> each(models.size());
    double tallM = 0;
    for (const WildFarProp& t : trees) {
        const int model = wildModel(models, t.prop);
        if (model < 0 || models[size_t(model)].kind != int(PropKind::Tree)) continue;
        const WildFarModel& m = models[size_t(model)];
        std::vector<float>& list = each[size_t(model)];
        list.insert(list.end(), {float(t.prop.atM.x), float(t.prop.atM.y), float(t.prop.atM.z), t.prop.heading, float(t.prop.sizeM / m.height), t.prop.seed, 1.0f,
                                 t.prop.shown});
        list.insert(list.end(), std::begin(t.drawnM), std::end(t.drawnM));
        tallM = std::max(tallM, double(t.prop.sizeM) * std::max(1.0f, m.radius / m.height) * 1.2);
    }
    // Only the cards are drawn: none of the trees needs to be told apart by its distance.
    for (size_t i = 0; i < each.size(); ++i) out.groups[i] = binFarTrees(each[i], out.all, 0.0, tallM + 60.0);
    return out;
}

void PlazaLifeRenderer::setWildFar(FarForestBuffer&& trees) {
    farPatches_.clear();
    if (!impostors_ || trees.groups.size() != props_.size()) return;
    farPatches_ = std::move(trees.groups);
    impostors_->setFar(trees.all);
}

void PlazaLifeRenderer::drawWildFar(const SiteView& view, const WildFarReach& reach) {
    if (!impostors_ || props_.empty() || farPatches_.size() != props_.size()) return;
    if (impostorsBaked_ < props_.size() && !sunShadowState().drawing) bakeNextImpostor();
    const ViewFrustum frustum(view.viewProj);
    std::vector<std::pair<int, int>> runs;
    for (size_t i = 0; i < props_.size(); ++i) {
        const Prop& prop = props_[i];
        // Until its views are drawn, a model's far trees wait (one model's views are drawn a frame).
        if (farPatches_[i].empty() || prop.impostor < 0) continue;
        farRuns(farPatches_[i], view, frustum, false, runs);
        if (runs.empty()) continue;
        TreeImpostors::Look look;
        std::copy_n(view.foliage, 3, look.foliage);
        look.heightM = prop.height;
        look.sizeM = std::max(prop.height, prop.radius);
        look.shadeFrom = float(kCardTo);
        look.shadowedM = float(kWildShadowM);
        look.wind[0] = float(std::sin(kWindHeading));
        look.wind[1] = float(std::cos(kWindHeading));
        std::copy_n(ditherShift_, 2, look.ditherShift);
        impostors_->drawFar(prop.impostor, view, runs, look, reach);
    }
}

void PlazaLifeRenderer::drawModel(const Model& model, const std::vector<float>& instances) {
    if (instances.empty()) return;
    glBindBuffer(GL_ARRAY_BUFFER, model.instanceVbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(instances.size() * sizeof(float)), instances.data(), GL_STREAM_DRAW);
    glBindVertexArray(model.vao);
    glDrawArraysInstanced(GL_TRIANGLES, 0, model.count, GLsizei(instances.size() / 8));
}

void PlazaLifeRenderer::draw(const SiteView& view, bool shadows) {
    drawProps(view, shadows);
    if (!city_) return;
    // The ground curves away from the gate: everything stands on it, not on the flat of the site's axes.
    auto grounded = [&](std::vector<float> list) {
        for (size_t i = 0; i < list.size(); i += 8) list[i + 1] = float(-(double(list[i]) * list[i] + double(list[i + 2]) * list[i + 2]) / (2.0 * view.planetRadiusM));
        return list;
    };
    setSiteCommon(program_, view, noise_);
    setCast(program_, view, shadows);
    setFloat(program_, "uShadowLight", shadowLight(view));
    drawModel(models_[kFlag], grounded(flags_));
    drawModel(models_[kFountain], grounded(fountains_));
    // Trees only where the lots are green.
    // Trees only where the lots are green: read from files when they are there, else built from code.
    bool treesRead = false;
    for (const Prop& prop : props_) treesRead = treesRead || (prop.kind == int(PropKind::Tree) && !prop.instances.empty());
    if (view.lawn[1] > view.lawn[0] * 1.2f) drawModel(treesRead ? planter_ : models_[kTree], grounded(trees_));

    // Birds: a flight that wheels over the plaza, each bird keeping its own place in it, beating its
    // wings or gliding by turns.
    if (!shadows) {
        std::vector<float> birds;
        auto placeOf = [&](int i, double t) {
            Rng rng(hashCombine(site_.seed, uint64_t(i), 0x42495244ull));
            const double a = rng.range(0, 2 * kPi), b = rng.range(0, 2 * kPi), spread = rng.range(3.0, 14.0), rate = rng.range(0.25, 0.5);
            const dvec3 flock(70.0 * std::cos(0.055 * t) + 25.0 * std::sin(0.031 * t + 1.0), 62.0 + 14.0 * std::sin(0.047 * t), 70.0 * std::sin(0.055 * t * 1.17 + 0.6));
            return flock + dvec3(spread * std::cos(rate * t + a), 0.35 * spread * std::sin(rate * 1.3 * t + b), spread * std::sin(rate * 0.9 * t + a * 2.0));
        };
        for (int i = 0; i < kBirds; ++i) {
            const dvec3 p = placeOf(i, view.time), q = placeOf(i, view.time + 0.1);
            const double heading = std::atan2(q.x - p.x, q.z - p.z);
            const float seed = float(i) / kBirds;
            // Each bird beats for a few seconds, then glides for one or two.
            const double cycle = std::fmod(view.time * 0.23 + seed * 7.0, 1.0);
            const float beating = float(smoothstep(0.0, 0.08, cycle) * (1.0 - smoothstep(0.62, 0.72, cycle)));
            const double ground = -(p.x * p.x + p.z * p.z) / (2.0 * view.planetRadiusM);
            birds.insert(birds.end(), {float(p.x), float(p.y + ground), float(p.z), float(heading), 1.6f, seed, float(15.0 + 5.0 * seed), beating});
        }
        drawModel(models_[kBird], birds);
    }
    glBindVertexArray(0);
}

void PlazaLifeRenderer::drawBlended(const SiteView& view) {
    if (!city_ || fountains_.empty()) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    setSiteCommon(sprayProgram_, view, noise_);
    // The camera's axes: across the view and up it, from the view-projection's rows would need its
    // inverse; the patches are round, so any two axes across the line of sight do.
    for (size_t i = 0; i < fountains_.size(); i += 8) {
        const double x = fountains_[i], z = fountains_[i + 2], y = -(x * x + z * z) / (2.0 * view.planetRadiusM);
        const dvec3 toFountain = normalize(view.originKm + (view.east * x + view.up * y + view.north * z) / 1000.0);
        const dvec3 right = normalize(cross(toFountain, view.up)), up = cross(right, toFountain);
        glUniform4f(glGetUniformLocation(sprayProgram_, "uFountain"), float(x), float(y), float(z), fountains_[i + 5]);
        setVec3(sprayProgram_, "uRight", right);
        setVec3(sprayProgram_, "uUpV", up);
        glBindVertexArray(sprayVao_);
        glDrawArrays(GL_TRIANGLES, 0, kSprayPerFountain * 6);
    }
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

}  // namespace wx
