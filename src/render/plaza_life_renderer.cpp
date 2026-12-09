#include "render/plaza_life_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <string>

#include "core/hash.h"
#include "render/crowd_common.h"

namespace wx {

namespace {

constexpr int kBirds = 46;
constexpr int kSprayPerFountain = 4200;
constexpr double kWindHeading = 1.1;        // the wind blows towards this heading (radians from north towards east)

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

}  // namespace

PlazaLifeRenderer::PlazaLifeRenderer() {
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
    glBindVertexArray(0);
}

PlazaLifeRenderer::~PlazaLifeRenderer() {
    for (Model& m : models_) {
        glDeleteBuffers(1, &m.vbo);
        glDeleteBuffers(1, &m.instanceVbo);
        glDeleteVertexArrays(1, &m.vao);
    }
    glDeleteVertexArrays(1, &sprayVao_);
    glDeleteTextures(1, &noise_);
    glDeleteProgram(program_);
    glDeleteProgram(sprayProgram_);
}

void PlazaLifeRenderer::setSite(const Site& site) {
    site_ = site;
    city_ = site.city && site.state != SettlementState::Ruins && site.era != CivilizationEra::Prehistoric;
    flags_.clear();
    fountains_.clear();
    trees_.clear();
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

void PlazaLifeRenderer::drawModel(const Model& model, const std::vector<float>& instances) {
    if (instances.empty()) return;
    glBindBuffer(GL_ARRAY_BUFFER, model.instanceVbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(instances.size() * sizeof(float)), instances.data(), GL_STREAM_DRAW);
    glBindVertexArray(model.vao);
    glDrawArraysInstanced(GL_TRIANGLES, 0, model.count, GLsizei(instances.size() / 8));
}

void PlazaLifeRenderer::draw(const SiteView& view, bool shadows) {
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
    if (view.lawn[1] > view.lawn[0] * 1.2f) drawModel(models_[kTree], grounded(trees_));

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
