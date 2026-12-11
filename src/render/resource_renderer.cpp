#include "render/resource_renderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <utility>

#include "core/hash.h"
#include "render/pbr_glsl.h"

namespace wx {

namespace {

// ---- Shapes ------------------------------------------------------------------------------------
// In metres, standing on y = 0, with some of them under it for uneven ground. The rocks of the
// deposits have a radius of 1 and are scaled to their size.

enum Part { kStone, kCrystal, kOre, kMetal };

struct Vertex {
    float pos[3], normal[3];
    float part;
    float along;       // up a crystal, 0 to 1; which piece of metal, 0 to 1
};

using Triangles = std::vector<Vertex>;

void addTriangle(Triangles& out, const dvec3 (&p)[3], const dvec3 (&n)[3], Part part, const double (&along)[3]) {
    for (int i = 0; i < 3; ++i)
        out.push_back({{float(p[i].x), float(p[i].y), float(p[i].z)}, {float(n[i].x), float(n[i].y), float(n[i].z)}, float(part), float(along[i])});
}

void addFlat(Triangles& out, const dvec3& a, const dvec3& b, const dvec3& c, const dvec3& outwards, Part part, double u, double v, double w) {
    dvec3 n = cross(b - a, c - a);
    if (length(n) < 1e-12) return;
    n = normalize(n);
    if (dot(n, outwards) < 0) n = -n;
    addTriangle(out, {a, b, c}, {n, n, n}, part, {u, v, w});
}

// A ball of triangles of radius 1.
struct Ball {
    std::vector<dvec3> points;
    std::vector<std::array<int, 3>> faces;
};

Ball ball(int subdivisions) {
    const double t = (1.0 + std::sqrt(5.0)) / 2.0;
    Ball b;
    b.points = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    for (dvec3& p : b.points) p = normalize(p);
    b.faces = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
               {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
    for (int s = 0; s < subdivisions; ++s) {
        std::map<std::pair<int, int>, int> middles;
        auto middle = [&](int i, int j) {
            const std::pair<int, int> edge = std::minmax(i, j);
            const auto it = middles.find(edge);
            if (it != middles.end()) return it->second;
            b.points.push_back(normalize(b.points[size_t(i)] + b.points[size_t(j)]));
            return middles[edge] = int(b.points.size()) - 1;
        };
        std::vector<std::array<int, 3>> finer;
        for (const auto& f : b.faces) {
            const int m01 = middle(f[0], f[1]), m12 = middle(f[1], f[2]), m20 = middle(f[2], f[0]);
            finer.insert(finer.end(), {{f[0], m01, m20}, {f[1], m12, m01}, {f[2], m20, m12}, {m01, m12, m20}});
        }
        b.faces = std::move(finer);
    }
    return b;
}

// A boulder: a ball broken along random planes, and knocked about a little in between.
void addRock(Triangles& out, Rng& rng, const Ball& from, const dvec3& centre, const dvec3& radii, int cuts, Part part) {
    std::vector<dvec3> points = from.points;
    auto direction = [&] {
        const double y = rng.range(-1.0, 1.0), a = rng.range(0.0, 2.0 * kPi), r = std::sqrt(1.0 - y * y);
        return dvec3(r * std::cos(a), y, r * std::sin(a));
    };
    const dvec3 bump[3] = {direction() * 2.3, direction() * 3.7, direction() * 5.9};
    for (dvec3& p : points) {
        double swell = 1.0;
        for (int i = 0; i < 3; ++i) swell += (0.09 / (i + 1)) * std::sin(dot(p, bump[i]) * 2.0 + i * 1.7);
        p = p * swell;
    }
    for (int i = 0; i < cuts; ++i) {
        const dvec3 d = direction();
        const double off = rng.range(0.66, 0.92);
        for (dvec3& p : points) {
            const double over = dot(p, d) - off;
            if (over > 0) p -= d * (over * 0.94);
        }
    }
    const double yaw = rng.range(0.0, 2.0 * kPi), c = std::cos(yaw), s = std::sin(yaw);
    for (dvec3& p : points) {
        p = {p.x * radii.x, p.y * radii.y, p.z * radii.z};
        p = centre + dvec3(p.x * c - p.z * s, p.y, p.x * s + p.z * c);
    }
    std::vector<dvec3> normals(points.size());
    for (const auto& f : from.faces) {
        const dvec3 n = cross(points[size_t(f[1])] - points[size_t(f[0])], points[size_t(f[2])] - points[size_t(f[0])]);
        for (int i : f) normals[size_t(i)] += n;
    }
    for (const auto& f : from.faces) {
        const dvec3 a = points[size_t(f[0])], b = points[size_t(f[1])], d = points[size_t(f[2])];
        const dvec3 out3 = (a + b + d) / 3.0 - centre;
        dvec3 flat = cross(b - a, d - a);
        if (length(flat) < 1e-14) continue;
        flat = normalize(flat);
        if (dot(flat, out3) < 0) flat = -flat;
        // Between the facets and a worn surface.
        dvec3 n[3];
        for (int i = 0; i < 3; ++i) {
            dvec3 smooth = normalize(normals[size_t(f[size_t(i)])]);
            if (dot(smooth, out3) < 0) smooth = -smooth;
            n[i] = normalize(smooth * 0.55 + flat * 0.45);
        }
        addTriangle(out, {a, b, d}, n, part, {0.0, 0.0, 0.0});
    }
}

// A six-sided crystal from `foot` along `axis`, with a pointed end.
void addCrystal(Triangles& out, Rng& rng, const dvec3& foot, const dvec3& axis, double height, double radius) {
    const dvec3 side = normalize(cross(std::fabs(axis.y) < 0.95 ? dvec3(0, 1, 0) : dvec3(1, 0, 0), axis)), other = cross(axis, side);
    const double turn = rng.range(0.0, kPi / 3.0);
    const dvec3 tip = foot + axis * height + (side * rng.range(-0.25, 0.25) + other * rng.range(-0.25, 0.25)) * radius;
    dvec3 low[6], high[6], away[6];
    double shoulder[6];
    for (int i = 0; i < 6; ++i) {
        const double a = turn + i * kPi / 3.0, r = radius * rng.range(0.88, 1.12);
        away[i] = side * std::cos(a) + other * std::sin(a);
        shoulder[i] = rng.range(0.66, 0.82);
        low[i] = foot + away[i] * (r * 0.82);
        high[i] = foot + away[i] * r + axis * (height * shoulder[i]);
    }
    for (int i = 0; i < 6; ++i) {
        const int j = (i + 1) % 6;
        const dvec3 outwards = away[i] + away[j];
        addFlat(out, low[i], low[j], high[j], outwards, kCrystal, 0.0, 0.0, shoulder[j]);
        addFlat(out, low[i], high[j], high[i], outwards, kCrystal, 0.0, shoulder[j], shoulder[i]);
        addFlat(out, high[i], high[j], tip, outwards + axis, kCrystal, shoulder[i], shoulder[j], 1.0);
    }
}

// A box of metal: its middle, its three half sides.
void addBox(Triangles& out, const dvec3& centre, const dvec3& u, const dvec3& v, const dvec3& w, double piece) {
    const dvec3 axes[3] = {u, v, w};
    for (int a = 0; a < 3; ++a)
        for (double sign : {-1.0, 1.0}) {
            const dvec3 n = axes[a] * sign, p = axes[(a + 1) % 3], q = axes[(a + 2) % 3], m = centre + n;
            addFlat(out, m - p - q, m + p - q, m + p + q, n, kMetal, piece, piece, piece);
            addFlat(out, m - p - q, m + p + q, m - p + q, n, kMetal, piece, piece, piece);
        }
}

Triangles coreShape(Rng& rng) {
    Triangles out;
    const Ball pebble = ball(2);
    // The main crystal, and the smaller ones that lean away from it.
    const dvec3 lean = normalize(dvec3(rng.range(-0.12, 0.12), 1.0, rng.range(-0.12, 0.12)));
    addCrystal(out, rng, {0, -0.05, 0}, lean, 0.66, 0.085);
    const int small = rng.rangeInt(5, 6);
    const double turn = rng.range(0.0, 2.0 * kPi);
    for (int i = 0; i < small; ++i) {
        const double a = turn + (i + rng.range(-0.25, 0.25)) * 2.0 * kPi / small, tilt = rng.range(0.28, 0.75);
        const dvec3 flat(std::cos(a), 0, std::sin(a));
        addCrystal(out, rng, flat * rng.range(0.06, 0.11) + dvec3(0, -0.03, 0), normalize(flat * std::sin(tilt) + dvec3(0, std::cos(tilt), 0)),
                   rng.range(0.24, 0.46), rng.range(0.034, 0.058));
    }
    const int stones = rng.rangeInt(6, 8);
    for (int i = 0; i < stones; ++i) {
        const double a = turn + (i + rng.range(-0.3, 0.3)) * 2.0 * kPi / stones, r = rng.range(0.22, 0.36), size = rng.range(0.09, 0.17);
        addRock(out, rng, pebble, {r * std::cos(a), size * 0.22, r * std::sin(a)}, {size * 1.15, size * 0.72, size}, 7, kStone);
    }
    return out;
}

Triangles oreShape(Rng& rng) {
    Triangles out;
    const double tall = rng.range(0.72, 0.95);
    addRock(out, rng, ball(5), {0, 0.30 * tall, 0}, {0.92, tall, 0.78}, 16, kOre);
    // A slab against it and a few broken pieces at its foot.
    const double turn = rng.range(0.0, 2.0 * kPi);
    const Ball slab = ball(4), bit = ball(2);
    addRock(out, rng, slab, {0.62 * std::cos(turn), 0.10, 0.62 * std::sin(turn)}, {0.46, 0.40, 0.36}, 12, kOre);
    for (int i = 0; i < 5; ++i) {
        const double a = turn + 1.1 + i * rng.range(0.8, 1.1), r = rng.range(0.92, 1.18), size = rng.range(0.07, 0.17);
        addRock(out, rng, bit, {r * std::cos(a), size * 0.2, r * std::sin(a)}, {size * 1.2, size * 0.8, size}, 7, kOre);
    }
    return out;
}

// Pieces from the ground up, so that the first ones alone make a smaller heap.
Triangles debrisShape(Rng& rng, std::vector<GLsizei>& pieces) {
    Triangles out;
    const int count = 15;
    for (int i = 0; i < count; ++i) {
        const double up = double(i) / (count - 1), a = rng.range(0.0, 2.0 * kPi), r = (1.0 - 0.75 * up) * rng.range(0.15, 0.62);
        const double yaw = rng.range(0.0, 2.0 * kPi), tilt = rng.range(0.04, 0.22) + 0.30 * up * rng.uniform(), roll = rng.range(-0.20, 0.20);
        const dvec3 u0(std::cos(yaw), 0, std::sin(yaw)), w0(-std::sin(yaw), 0, std::cos(yaw)), y(0, 1, 0);
        const dvec3 u = normalize(u0 * std::cos(tilt) + y * std::sin(tilt));
        const dvec3 v0 = cross(w0, u), v = normalize(v0 * std::cos(roll) + w0 * std::sin(roll)), w = cross(u, v);
        const dvec3 c(r * std::cos(a), 0.06 + 0.42 * up, r * std::sin(a));
        const double piece = rng.uniform();
        if (i % 5 == 1 || i % 5 == 3) {
            // A beam: two flanges and the web between them.
            const double half = rng.range(0.55, 0.95);
            for (double s : {-1.0, 1.0}) addBox(out, c + v * (0.075 * s), u * half, v * 0.010, w * 0.07, piece);
            addBox(out, c, u * half, v * 0.066, w * 0.009, piece);
        } else if (i % 5 == 4) {
            // A pipe, cut square.
            const double half = rng.range(0.35, 0.65), radius = rng.range(0.04, 0.07);
            for (int k = 0; k < 10; ++k) {
                const double a0 = k * 2.0 * kPi / 10, a1 = (k + 1) * 2.0 * kPi / 10;
                const dvec3 p = (v * std::cos(a0) + w * std::sin(a0)) * radius, q = (v * std::cos(a1) + w * std::sin(a1)) * radius;
                addFlat(out, c - u * half + p, c - u * half + q, c + u * half + q, p + q, kMetal, piece, piece, piece);
                addFlat(out, c - u * half + p, c + u * half + q, c + u * half + p, p + q, kMetal, piece, piece, piece);
                for (double s : {-1.0, 1.0}) addFlat(out, c + u * (half * s), c + u * (half * s) + p, c + u * (half * s) + q, u * s, kMetal, piece, piece, piece);
            }
        } else {
            // A plate torn off a hull, bent along a line.
            const double half = rng.range(0.28, 0.50), wide = rng.range(0.25, 0.42), bend = rng.range(0.15, 0.55);
            const dvec3 bent = normalize(u * std::cos(bend) - v * std::sin(bend));
            addBox(out, c - u * half, u * half, v * 0.012, w * wide, piece);
            addBox(out, c + bent * (half * 0.7), bent * (half * 0.7), normalize(cross(w, bent)) * 0.012, w * wide, piece);
        }
        pieces.push_back(GLsizei(out.size()));
    }
    return out;
}

// ---- Programs ----------------------------------------------------------------------------------

const char* kVs = R"(
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aPart;
uniform vec3 uAt;          // the site's metres
uniform vec2 uTurn;        // cosine and sine
uniform float uScale;
out vec3 vRel;
out vec3 vSite;
out vec3 vOwn;             // in the thing's own metres, so that its veins and its rust stay on it
out vec3 vN;
flat out float vPart;
out float vAlong;
vec3 turned(vec3 p) { return vec3(p.x * uTurn.x - p.z * uTurn.y, p.y, p.x * uTurn.y + p.z * uTurn.x); }
void main() {
    vOwn = aPos * uScale;
    vSite = uAt + turned(vOwn);
    vRel = placed(vSite);
    vN = turned(aNormal);
    vPart = aPart.x;
    vAlong = aPart.y;
    gl_Position = uViewProj * vec4(vRel, 1.0);
}
)";

const char* kFs = R"(
in vec3 vRel;
in vec3 vSite;
in vec3 vOwn;
in vec3 vN;
flat in float vPart;
in float vAlong;
uniform mat3 uAxesF;
uniform vec3 uAt, uSeed;
uniform float uPulse;
out vec4 oCol;

vec3 skyAbove() { return mix(vec3(dot(uSky, vec3(0.3, 0.5, 0.2))), uSky, 0.5) * 0.48 + 0.006; }
vec3 skyBelow() { return vec3(0.24, 0.22, 0.19) * (dot(uSky, vec3(0.3, 0.5, 0.2)) * 0.85 + 0.012); }

// The normal roughened by the slope of the noise.
vec3 roughened(vec3 n, vec3 p, float amount) {
    const float e = 0.012;
    float h = rich(p);
    vec3 slope = vec3(rich(p + vec3(e, 0.0, 0.0)), rich(p + vec3(0.0, e, 0.0)), rich(p + vec3(0.0, 0.0, e))) - h;
    slope -= n * dot(slope, n);
    return normalize(n - slope * amount);
}

void main() {
    vec3 N = normalize(vN), V = normalize(vRel * uAxesF), toEye = -V;
    float dist = length(vRel) * 1000.0, close = 1.0 - smoothstep(20.0, 120.0, dist);
    vec3 p = vOwn + uSeed;
    float sun = cityShadow(vSite + N * 0.03), ao = cityOcclusion(vSite + N * 0.1);
    ao *= mix(0.45, 1.0, smoothstep(-0.05, 0.35, vOwn.y));      // darker against the ground

    if (vPart > 0.5 && vPart < 1.5) {
        // A crystal: its light comes from within, more towards the point and where one looks along a face.
        float nv = max(dot(N, toEye), 0.0), rim = pow(1.0 - nv, 2.5);
        float cloud = rich(p * 1.7 + vec3(0.0, uTime * 0.004, 0.0)), fine = rich(p * 5.3);
        float core = 0.30 + 0.70 * smoothstep(0.0, 0.9, vAlong);
        vec3 deep = vec3(0.004, 0.16, 0.27), light = vec3(0.10, 0.82, 1.0), white = vec3(0.62, 1.0, 1.0);
        float strength = core * (0.55 + 0.75 * cloud) * (0.8 + 0.4 * fine);
        vec3 glow = mix(deep, light, clamp(strength, 0.0, 1.0)) + white * (0.30 * rim + 0.22 * smoothstep(0.80, 1.0, vAlong));
        vec3 col = glow * uPulse * mix(1.45, 1.6, uNight);
        vec3 tint = vec3(0.10, 0.55, 0.70);
        col += tint * (uSunColor * sun * (0.18 + 0.32 * max(dot(N, uSunSite), 0.0)));
        col += pbrLight(vec3(0.0), 0.0, 0.10, N, toEye, uSunSite, uSunColor * sun);
        col += pbrSky(reflect(V, N), vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow(), 0.08) * (0.04 + 0.70 * rim);
        oCol = vec4(haze(col, length(vRel)), 1.0);
        return;
    }

    vec3 albedo, n = N;
    float metal = 0.0, rough = 0.85;
    if (vPart > 2.5) {
        // Metal of an old hull: a worn coat of paint, bare steel, rust.
        n = roughened(N, p * 2.1, 0.35 * close);
        float worn = rich(p * 0.9) * 0.6 + rich(p * 3.1) * 0.4;
        float rust = smoothstep(0.42, 0.66, worn), bare = smoothstep(0.30, 0.36, worn) * (1.0 - rust);
        vec3 paint = vAlong < 0.35 ? vec3(0.42, 0.44, 0.45) : (vAlong < 0.65 ? vec3(0.22, 0.27, 0.31) : (vAlong < 0.85 ? vec3(0.50, 0.47, 0.40) : vec3(0.55, 0.26, 0.08)));
        albedo = paint * (0.75 + 0.4 * rich(p * 6.0));
        albedo = mix(albedo, vec3(0.50, 0.50, 0.50), bare);
        albedo = mix(albedo, mix(vec3(0.16, 0.070, 0.035), vec3(0.36, 0.17, 0.07), rich(p * 4.3)), rust);
        metal = mix(mix(0.15, 0.85, bare), 0.10, rust);
        rough = mix(mix(0.55, 0.38, bare), 0.88, rust);
    } else {
        // Stone; the rocks of a deposit carry veins of ore that shine.
        n = roughened(N, p * 1.3, 0.55 * close);
        n = normalize(mix(n, roughened(n, p * 4.5, 0.40), close));
        float grain = rich(p * 0.7) * 0.5 + rich(p * 2.9) * 0.3 + rich(p * 9.0) * 0.2;
        albedo = mix(vec3(0.20, 0.175, 0.15), vec3(0.54, 0.48, 0.41), grain);
        if (vPart > 1.5) {
            albedo = mix(albedo, vec3(0.31, 0.175, 0.105), 0.6 * smoothstep(0.35, 0.8, rich(p * 0.45 + 7.3)));
            vec3 bent = p + 0.16 * (vec3(rich(p * 0.9), rich(p * 0.9 + 3.1), rich(p * 0.9 + 5.7)) - 0.5);
            float a = abs(texture(uNoise, bent * 0.55).r - 0.5), b = abs(texture(uNoise, bent * 0.80 + 0.37).r - 0.5);
            float wide = 0.014 + 0.022 * rich(p * 0.8 + 2.0);
            float soft = fwidth(a) + 0.002, softB = fwidth(b) + 0.002;
            float vein = max(1.0 - smoothstep(wide, wide + soft + 0.006, a), 0.8 * (1.0 - smoothstep(wide * 0.6, wide * 0.6 + softB + 0.005, b)));
            vein *= smoothstep(0.25, 0.55, rich(p * 0.6 + 1.7));
            float fleck = smoothstep(0.80, 0.92, rich(p * 6.5)) * smoothstep(0.45, 0.7, rich(p * 0.8 + 4.4));
            float ore = clamp(max(vein, 0.8 * fleck), 0.0, 1.0);
            vec3 tone = mix(vec3(0.98, 0.58, 0.22), vec3(1.0, 0.80, 0.42), rich(p * 3.3));
            albedo = mix(albedo, tone * (0.75 + 0.35 * rich(p * 8.0)), ore);
            metal = 0.45 * ore;      // not a mirror: it must shine under a dull sky too
            rough = mix(rough, 0.36, ore);
        }
    }
    vec3 col = pbrLight(albedo, metal, rough, n, toEye, uSunSite, uSunColor * sun)
             + pbrAmbient(albedo, metal, rough, n, toEye, ao, vec3(0.0, 1.0, 0.0), skyAbove(), skyBelow());
    if (vPart < 0.5) {
        // The stones round the crystals take their light.
        vec3 toCore = uAt + vec3(0.0, 0.30, 0.0) - vSite;
        float d2 = dot(toCore, toCore);
        float facing = 0.35 + 0.65 * max(dot(N, toCore) / sqrt(d2), 0.0);
        col += albedo * vec3(0.12, 0.85, 1.0) * (facing * uPulse * mix(0.35, 1.3, uNight) / (0.35 + 9.0 * d2));
    }
    oCol = vec4(haze(col, length(vRel)), 1.0);
}
)";

// Soft shapes laid over the picture: the shadow and the light a thing throws on the ground round it,
// and the glow of the air round a crystal. They are brought nearer to the camera, along the line of
// sight, so that the unevenness of the ground does not cut them; what stands on it is drawn after them.
const char* kOverlayVs = R"(#version 450 core
uniform mat4 uViewProj;
uniform vec3 uCentre, uU, uV;     // km from the camera; half sides
uniform float uNearer;
out vec2 vUv;
void main() {
    vUv = vec2((gl_VertexID & 1) * 2 - 1, (gl_VertexID >> 1) * 2 - 1);
    gl_Position = uViewProj * vec4((uCentre + uU * vUv.x + uV * vUv.y) * uNearer, 1.0);
}
)";
const char* kOverlayFs = R"(#version 450 core
in vec2 vUv;
uniform vec4 uColour;
uniform vec3 uShadow;      // half length and half width of the quad over the radius of what casts it; 0: a round glow
out vec4 oCol;
void main() {
    float a;
    if (uShadow.x > 0.0) {
        // Round the foot of the thing and away from the sun, softer with the distance.
        vec2 p = vUv * uShadow.xy;
        float from = -uShadow.x + uShadow.y, to = uShadow.x - uShadow.y;
        float along = clamp(p.x, from, max(from, to));
        float u = (along - from) / max(to - from, 1e-3);
        float d = length(p - vec2(along, 0.0));
        a = (1.0 - smoothstep(mix(0.55, 0.0, u), mix(1.15, 0.95, u), d)) * (1.0 - 0.55 * u);
    } else {
        float r = length(vUv);
        a = pow(max(1.0 - r, 0.0), 2.2);
    }
    oCol = vec4(uColour.rgb, uColour.a * a);
}
)";

double pulse(const SiteView& view, uint32_t look) { return 0.86 + 0.14 * std::sin(std::fmod(view.time, 3600.0) * 1.8 + double(look % 628u) * 0.01); }

// How near, as a share of its distance, for a thing to come forward by that many metres.
double nearer(double metres, double distanceM) { return 1.0 - std::min(metres / std::max(distanceM, 1e-3), 0.3); }

double nightOf(const SiteView& view) { return 1.0 - smoothstep(-0.10, 0.18, dot(view.up, view.sunDir)); }

// How large a mined deposit still is.
double shrunk(const ResourceItem& i) { return i.kind == ResourceKind::Deposit ? 0.35 + 0.65 * std::cbrt(clampd(i.left, 0.0, 1.0)) : 1.0; }

}  // namespace

ResourceRenderer::ResourceRenderer() {
    const std::string fs = std::string(kPbrGlsl) + kFs;
    program_ = siteProgram("resources", kVs, fs.c_str());
    overlay_ = makeProgram("resource_overlays", kOverlayVs, kOverlayFs);
    noise_ = makeNoiseTexture3D();
    glGenVertexArrays(1, &emptyVao_);
    for (int kind = 0; kind < 3; ++kind)
        for (int shape = 0; shape < kShapes; ++shape) {
            Rng rng(hashCombine(uint64_t(0x9E50), uint64_t(kind), uint64_t(shape)));
            Mesh& m = meshes_[kind][shape];
            Triangles t;
            switch (ResourceKind(kind)) {
                case ResourceKind::Core: t = coreShape(rng); break;
                case ResourceKind::Deposit: t = oreShape(rng); break;
                case ResourceKind::Debris: t = debrisShape(rng, m.pieces); break;
            }
            if (m.pieces.empty()) m.pieces.push_back(GLsizei(t.size()));
            glGenVertexArrays(1, &m.vao);
            glGenBuffers(1, &m.vbo);
            glBindVertexArray(m.vao);
            glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(t.size() * sizeof(Vertex)), t.data(), GL_STATIC_DRAW);
            const int sizes[3] = {3, 3, 2};
            size_t offset = 0;
            for (GLuint a = 0; a < 3; ++a) {
                glEnableVertexAttribArray(a);
                glVertexAttribPointer(a, sizes[a], GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void*>(offset));
                offset += size_t(sizes[a]) * sizeof(float);
            }
        }
    glBindVertexArray(0);
}

ResourceRenderer::~ResourceRenderer() {
    for (auto& kind : meshes_)
        for (Mesh& m : kind) {
            glDeleteVertexArrays(1, &m.vao);
            glDeleteBuffers(1, &m.vbo);
        }
    glDeleteVertexArrays(1, &emptyVao_);
    glDeleteProgram(program_);
    glDeleteProgram(overlay_);
    glDeleteTextures(1, &noise_);
}

void ResourceRenderer::draw(const SiteView& view, const std::vector<ResourceItem>& items, bool paintShadows) {
    if (items.empty()) return;
    const bool shadowPass = sunShadowState().drawing;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_CULL_FACE);
    if (!shadowPass) drawOverlays(view, items, paintShadows, true);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    setSiteCommon(program_, view, noise_);
    const float axes[9] = {float(view.east.x), float(view.east.y), float(view.east.z), float(view.up.x), float(view.up.y),
                           float(view.up.z), float(view.north.x), float(view.north.y), float(view.north.z)};
    glUniformMatrix3fv(glGetUniformLocation(program_, "uAxesF"), 1, GL_FALSE, axes);
    const GLint at = glGetUniformLocation(program_, "uAt"), turn = glGetUniformLocation(program_, "uTurn");
    for (const ResourceItem& i : items) {
        const double yaw = double((i.look >> 8) % 6283u) * 0.001;
        glUniform3f(at, float(i.atM.x), float(i.atM.y), float(i.atM.z));
        glUniform2f(turn, float(std::cos(yaw)), float(std::sin(yaw)));
        setFloat(program_, "uScale", (i.kind == ResourceKind::Deposit ? i.sizeM : 1.0) * shrunk(i));
        setFloat(program_, "uPulse", pulse(view, i.look));
        setVec3(program_, "uSeed", dvec3(i.look % 17u, (i.look >> 5) % 13u, (i.look >> 9) % 11u) * 1.37);
        const Mesh& m = meshOf(i);
        // A heap of debris goes down piece by piece; the last ones stay until nothing is left.
        const size_t pieces = i.kind == ResourceKind::Debris ? size_t(std::ceil((0.2 + 0.8 * clampd(i.left, 0.0, 1.0)) * double(m.pieces.size()))) : m.pieces.size();
        glBindVertexArray(m.vao);
        glDrawArrays(GL_TRIANGLES, 0, m.pieces[std::clamp<size_t>(pieces, 1, m.pieces.size()) - 1]);
    }
    if (!shadowPass) drawOverlays(view, items, paintShadows, false);
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
}

void ResourceRenderer::drawOverlays(const SiteView& view, const std::vector<ResourceItem>& items, bool paintShadows, bool onGround) {
    glUseProgram(overlay_);
    setMat4(overlay_, "uViewProj", view.viewProj);
    glBindVertexArray(emptyVao_);
    glEnable(GL_BLEND);
    glDepthMask(GL_FALSE);
    const dvec3 sun(dot(view.sunDir, view.east), dot(view.sunDir, view.up), dot(view.sunDir, view.north));
    const double night = nightOf(view);
    // Centre and half sides in the site's metres.
    auto quad = [&](const dvec3& centreM, const dvec3& u, const dvec3& v, double forwardM, const dvec3& colour, double alpha, const dvec3& shadow) {
        auto world = [&](const dvec3& m) { return (view.east * m.x + view.up * m.y + view.north * m.z) / 1000.0; };
        const dvec3 centre = view.originKm + world(centreM);
        setVec3(overlay_, "uCentre", centre);
        setVec3(overlay_, "uU", world(u));
        setVec3(overlay_, "uV", world(v));
        setFloat(overlay_, "uNearer", nearer(forwardM, length(centre) * 1000.0));
        glUniform4f(glGetUniformLocation(overlay_, "uColour"), float(colour.x), float(colour.y), float(colour.z), float(alpha));
        setVec3(overlay_, "uShadow", shadow);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    };
    for (const ResourceItem& i : items) {
        const double size = i.sizeM * shrunk(i);
        if (onGround) {
            if (paintShadows && sun.y > 0.02) {
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                const double radius = i.kind == ResourceKind::Core ? 0.46 : size * 1.22;
                const double tall = i.kind == ResourceKind::Core ? 0.45 : (i.kind == ResourceKind::Debris ? 0.4 : size * 0.9);
                const double flat = std::hypot(sun.x, sun.z), reach = std::min(tall * flat / sun.y, 5.0 * radius);
                dvec3 away = flat > 1e-6 ? dvec3(-sun.x / flat, 0, -sun.z / flat) : dvec3(1, 0, 0);
                away = normalize(away - i.normal * dot(away, i.normal));
                const dvec3 side = cross(i.normal, away);
                const double wide = 1.2, half = 0.5 * reach / radius + wide;
                quad(i.atM + away * (0.5 * reach), away * (half * radius), side * (wide * radius), 1.5, {}, 0.72 * smoothstep(0.02, 0.15, sun.y), {half, wide, 0});
            }
            if (i.kind == ResourceKind::Core) {
                // The light of the crystals on the ground.
                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                const dvec3 u = normalize(cross(i.normal, dvec3(0, 0, 1))), v = cross(i.normal, u);
                const double r = 2.6;
                quad(i.atM, u * r, v * r, 1.5, dvec3(0.02, 0.16, 0.20) * pulse(view, i.look), 0.25 + 0.75 * night, {});
            }
        } else if (i.kind == ResourceKind::Core) {
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            const dvec3 centre = i.atM + dvec3(0, 0.30, 0);
            const dvec3 eye(-dot(view.originKm, view.east) * 1000.0, -dot(view.originKm, view.up) * 1000.0, -dot(view.originKm, view.north) * 1000.0);
            const dvec3 look = normalize(centre - eye);
            const dvec3 u = normalize(cross(look, std::fabs(look.y) < 0.99 ? dvec3(0, 1, 0) : dvec3(1, 0, 0))), v = cross(u, look);
            const double r = 0.95;
            quad(centre, u * r, v * r, 0.6, dvec3(0.10, 0.75, 1.0) * pulse(view, i.look), 0.10 + 0.22 * night, {});
        }
    }
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
}

}  // namespace wx
