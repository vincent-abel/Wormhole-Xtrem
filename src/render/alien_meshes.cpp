#include "render/alien_meshes.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include "core/hash.h"
#include "core/math.h"
#include "planet/site_obstacles.h"

namespace wx {

namespace {

constexpr double kTwoPi = 2.0 * kPi;

using Surface = std::function<dvec3(double, double)>;
using Axis = std::function<dvec3(double)>;
using Weight = std::function<double(double)>;

// The triangles of a sheet of points P(t, a), a going round the part, with normals measured on the
// surface and turned away from `inside`; `flat`: one normal per triangle, for facets.
void surface(std::vector<AlienVertex>& out, int nt, int na, int part, AlienMat mat, const Surface& at, const Axis& inside, bool flat = false,
             const Weight& weight = {}) {
    auto make = [&](const dvec3& p, dvec3 n, double t) {
        AlienVertex v;
        v.px = float(p.x), v.py = float(p.y), v.pz = float(p.z);
        v.nx = float(n.x), v.ny = float(n.y), v.nz = float(n.z);
        v.part = float(part);
        v.weight = float(weight ? weight(t) : 0.0);
        v.mat = float(int(mat));
        return v;
    };
    auto normalAt = [&](double t, double a) {
        const double e = 1e-3;
        const dvec3 p = at(t, a);
        dvec3 n = cross(at(std::min(t + e, 1.0), a) - at(std::max(t - e, 0.0), a), at(t, a + e) - at(t, a - e));
        const dvec3 away = p - inside(t);
        if (length(n) < 1e-12) n = away;
        if (length(n) < 1e-12) n = dvec3(0, 1, 0);
        n = normalize(n);
        if (dot(n, away) < 0) n = -n;
        return n;
    };
    for (int i = 0; i < nt; ++i)
        for (int j = 0; j < na; ++j) {
            const double t0 = double(i) / nt, t1 = double(i + 1) / nt, a0 = double(j) / na, a1 = double(j + 1) / na;
            const dvec3 p00 = at(t0, a0), p01 = at(t0, a1), p11 = at(t1, a1), p10 = at(t1, a0);
            if (flat) {
                for (int k = 0; k < 2; ++k) {
                    const dvec3 a = p00, b = k == 0 ? p01 : p11, c = k == 0 ? p11 : p10;
                    dvec3 n = cross(b - a, c - a);
                    if (length(n) < 1e-12) continue;
                    n = normalize(n);
                    if (dot(n, (a + b + c) / 3.0 - inside(0.5 * (t0 + t1))) < 0) n = -n;
                    const double tm = 0.5 * (t0 + t1);
                    out.push_back(make(a, n, tm));
                    out.push_back(make(b, n, tm));
                    out.push_back(make(c, n, tm));
                }
                continue;
            }
            const AlienVertex v00 = make(p00, normalAt(t0, a0), t0), v01 = make(p01, normalAt(t0, a1), t0), v11 = make(p11, normalAt(t1, a1), t1),
                              v10 = make(p10, normalAt(t1, a0), t1);
            out.insert(out.end(), {v00, v01, v11, v00, v11, v10});
        }
}

dvec3 bezier(const dvec3& a, const dvec3& b, const dvec3& c, double t) { return a * ((1 - t) * (1 - t)) + b * (2 * t * (1 - t)) + c * (t * t); }

// A tube of radius r(t) round a curve C(t); its weight runs from 0 at its root to 1 at its tip.
void tube(std::vector<AlienVertex>& out, int nt, int na, int part, AlienMat mat, const Axis& curve, const std::function<double(double)>& r) {
    auto frame = [&](double t, dvec3& n, dvec3& b) {
        const double e = 1e-3;
        const dvec3 tangent = normalize(curve(std::min(t + e, 1.0)) - curve(std::max(t - e, 0.0)));
        const dvec3 ref = std::fabs(tangent.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0);
        n = normalize(cross(tangent, ref));
        b = cross(tangent, n);
    };
    surface(
        out, nt, na, part, mat,
        [&](double t, double a) {
            dvec3 n, b;
            frame(t, n, b);
            return curve(t) + (n * std::cos(a * kTwoPi) + b * std::sin(a * kTwoPi)) * r(t);
        },
        curve, false, [](double t) { return t; });
}

// An ellipsoid with semi-axes `ax` round `c`; `shape` may bend each point (given the unit direction).
void blob(std::vector<AlienVertex>& out, int nt, int na, int part, AlienMat mat, const dvec3& c, const dvec3& ax, bool flat = false,
          const std::function<dvec3(const dvec3&, const dvec3&)>& shape = {}) {
    surface(
        out, nt, na, part, mat,
        [&](double t, double a) {
            const double lat = kPi * (t - 0.5), lon = a * kTwoPi;
            const dvec3 d(std::cos(lat) * std::cos(lon), std::sin(lat), std::cos(lat) * std::sin(lon));
            const dvec3 p = c + dvec3(d.x * ax.x, d.y * ax.y, d.z * ax.z);
            return shape ? shape(p, d) : p;
        },
        [&](double) { return c; }, flat);
}

// A surface of revolution round the z axis: radius and height of its axis along z, both from t.
void lathe(std::vector<AlienVertex>& out, int nt, int na, int part, AlienMat mat, double z0, double z1, const std::function<double(double, double)>& radius,
           double axisY, bool flat = false) {
    surface(
        out, nt, na, part, mat,
        [&](double t, double a) {
            const double r = radius(t, a), ang = a * kTwoPi;
            return dvec3(r * std::cos(ang), axisY + r * std::sin(ang), z0 + (z1 - z0) * t);
        },
        [&](double t) { return dvec3(0, axisY, z0 + (z1 - z0) * t); }, flat);
}

// A torus round the axis `axis` through `c`, of radius R and tube radius r.
void ring(std::vector<AlienVertex>& out, int nt, int na, int part, AlienMat mat, const dvec3& c, const dvec3& axis, double R, double r) {
    const dvec3 u = normalize(cross(axis, std::fabs(axis.y) < 0.9 ? dvec3(0, 1, 0) : dvec3(1, 0, 0))), v = cross(axis, u);
    surface(
        out, nt, na, part, mat,
        [&](double t, double a) {
            const double big = t * kTwoPi, small = a * kTwoPi;
            const dvec3 out = u * std::cos(big) + v * std::sin(big);
            return c + out * (R + r * std::cos(small)) + axis * (r * std::sin(small));
        },
        [&](double t) { return c + (u * std::cos(t * kTwoPi) + v * std::sin(t * kTwoPi)) * R; });
}

void setPivot(AlienBody& body, int part, const dvec3& p) {
    body.pivots[size_t(part * 3)] = float(p.x);
    body.pivots[size_t(part * 3 + 1)] = float(p.y);
    body.pivots[size_t(part * 3 + 2)] = float(p.z);
}

// ---------------------------------------------------------------------------------------------

AlienBody oomriBody(double d) {
    auto n = [&](int full) { return std::max(3, int(std::lround(full * d))); };
    AlienBody body;
    auto& v = body.vertices;
    // The body: long, a little arched, banded in segments, its belly paler.
    surface(
        v, n(40), n(28), 0, AlienMat::Skin,
        [&](double t, double a) {
            const double u = 2.0 * t - 1.0, z = 0.82 * u;
            const double r = std::pow(std::max(0.0, 1.0 - u * u), 0.5) * (1.0 + 0.05 * std::max(0.0, std::sin(u * 15.0)));
            const double c = std::cos(a * kTwoPi), s = std::sin(a * kTwoPi);
            return dvec3(0.36 * r * c, 1.0 + 0.07 * (1.0 - u * u) + (s > 0 ? 0.30 : 0.24) * r * s, z + 0.04 * u * u);
        },
        [](double t) { return dvec3(0, 1.0, 0.82 * (2.0 * t - 1.0)); });
    blob(v, n(10), n(16), 0, AlienMat::Second, {0, 0.86, 0.05}, {0.26, 0.12, 0.62});
    // Six legs: up from the hip to a high knee, down to a small foot.
    const double zs[3] = {0.46, 0.0, -0.46};
    for (int k = 0; k < 3; ++k)
        for (int side = 0; side < 2; ++side) {
            const double sx = side == 0 ? -1.0 : 1.0, z = zs[k];
            const dvec3 hip(sx * 0.28, 0.98, z), knee(sx * 0.95, 1.55, z + 0.05 * (1 - k)), foot(sx * 0.92, 0.04, z + 0.10 * (1 - k));
            const int part = 1 + k * 2 + side;
            tube(v, n(18), n(8), part, AlienMat::Skin, [&](double t) { return bezier(hip, knee, foot, t); },
                 [](double t) { return 0.075 - 0.045 * t; });
            blob(v, n(6), n(8), part, AlienMat::Dark, foot + dvec3(0, -0.01, 0), {0.07, 0.04, 0.09});
            setPivot(body, part, hip);
        }
    // The neck, raised in front, and the head: broad and flat, two eyes, a crest behind them.
    const dvec3 neck0(0, 1.12, 0.66), neckC(0, 1.62, 0.78), neck1(0, 1.80, 1.02);
    tube(v, n(16), n(12), 7, AlienMat::Skin, [&](double t) { return bezier(neck0, neckC, neck1, t); }, [](double t) { return 0.16 - 0.07 * t; });
    blob(v, n(16), n(20), 7, AlienMat::Skin, {0, 1.84, 1.12}, {0.30, 0.10, 0.21});
    blob(v, n(8), n(14), 7, AlienMat::Second, {0, 1.80, 1.14}, {0.24, 0.07, 0.17});
    for (double sx : {-1.0, 1.0}) blob(v, n(8), n(10), 7, AlienMat::Glow, {sx * 0.17, 1.87, 1.25}, {0.05, 0.045, 0.05});
    blob(v, n(10), n(14), 7, AlienMat::Second, {0, 2.00, 1.00}, {0.018, 0.17, 0.15});
    setPivot(body, 7, neck0);
    // The tail.
    const dvec3 tail0(0, 1.02, -0.74), tailC(0, 1.0, -1.08), tail1(0, 0.74, -1.34);
    tube(v, n(12), n(10), 8, AlienMat::Skin, [&](double t) { return bezier(tail0, tailC, tail1, t); }, [](double t) { return 0.13 - 0.11 * t; });
    setPivot(body, 8, tail0);
    body.height = 2.17f;
    return body;
}

AlienBody vessikBody(double d) {
    auto n = [&](int full) { return std::max(3, int(std::lround(full * d))); };
    AlienBody body;
    auto& v = body.vertices;
    // The body: a faceted egg, a dark band round its waist.
    blob(v, 6, 8, 0, AlienMat::Skin, {0, 1.78, 0}, {0.30, 0.42, 0.30}, true);
    ring(v, n(24), n(6), 0, AlienMat::Dark, {0, 1.62, 0}, {0, 1, 0}, 0.29, 0.035);
    // Three stilt legs round it: one behind, two in front.
    for (int k = 0; k < 3; ++k) {
        const double a = -kPi * 0.5 + kTwoPi * k / 3.0;    // the first behind (-z)
        const dvec3 dir(std::cos(a), 0, std::sin(a));
        const dvec3 hip = dir * 0.22 + dvec3(0, 1.62, 0), knee = dir * 0.78 + dvec3(0, 2.08, 0), foot = dir * 1.02 + dvec3(0, 0.02, 0);
        const int part = 1 + k;
        tube(v, n(6), n(6), part, AlienMat::Skin, [&](double t) { return hip + (knee - hip) * t; }, [](double t) { return 0.055 - 0.01 * t; });
        tube(v, n(10), n(6), part, AlienMat::Skin, [&](double t) { return knee + (foot - knee) * t; }, [](double t) { return 0.045 - 0.025 * t; });
        blob(v, n(6), n(8), part, AlienMat::Dark, knee, {0.07, 0.07, 0.07});
        blob(v, 4, 6, part, AlienMat::Dark, foot, {0.05, 0.03, 0.05}, true);
        setPivot(body, part, hip);
    }
    // The stalk and its lens: a crystal of six facets, two thin fins beside it.
    const dvec3 stalk0(0, 2.12, 0), stalk1(0, 2.46, 0.05);
    tube(v, n(6), n(8), 7, AlienMat::Dark, [&](double t) { return stalk0 + (stalk1 - stalk0) * t; }, [](double) { return 0.05; });
    surface(
        v, 2, 6, 7, AlienMat::Glow,
        [&](double t, double a) {
            const double r = t < 0.5 ? 0.17 * (t * 2.0) : 0.17 * (2.0 - t * 2.0);
            const double y = 2.40 + 0.46 * t;
            return dvec3(r * std::cos(a * kTwoPi), y, 0.07 + r * std::sin(a * kTwoPi));
        },
        [](double t) { return dvec3(0, 2.40 + 0.46 * t, 0.07); }, true);
    for (double sx : {-1.0, 1.0}) blob(v, 4, 6, 7, AlienMat::Second, {sx * 0.22, 2.60, 0.02}, {0.10, 0.16, 0.015}, true);
    setPivot(body, 7, stalk0);
    body.height = 2.86f;
    return body;
}

AlienBody taluunBody(double d) {
    auto n = [&](int full) { return std::max(3, int(std::lround(full * d))); };
    AlienBody body;
    auto& v = body.vertices;
    // The bell, its rim scalloped, and its hollow under it.
    auto bellR = [](double s, double a) {
        return 0.60 * std::pow(std::sin(std::min(s, 1.0) * kPi * 0.56), 0.75) * (1.0 + 0.075 * std::pow(s, 4.0) * std::cos(8.0 * a * kTwoPi));
    };
    auto bellY = [](double s) { return 2.18 - 0.72 * s; };
    surface(
        v, n(22), n(40), 0, AlienMat::Skin,
        [&](double t, double a) { const double r = bellR(t, a); return dvec3(r * std::cos(a * kTwoPi), bellY(t), r * std::sin(a * kTwoPi)); },
        [&](double t) { return dvec3(0, bellY(t) - 0.15, 0); });
    surface(
        v, n(14), n(40), 0, AlienMat::Second,
        [&](double t, double a) { const double s = 0.25 + 0.75 * t, r = bellR(s, a) * 0.92; return dvec3(r * std::cos(a * kTwoPi), bellY(s) - 0.06, r * std::sin(a * kTwoPi)); },
        [&](double t) { return dvec3(0, bellY(0.25 + 0.75 * t) + 0.5, 0); });
    // The glowing core it carries, and a row of eyes round its front.
    blob(v, n(12), n(16), 0, AlienMat::Glow, {0, 1.42, 0}, {0.13, 0.24, 0.13});
    for (int k = 0; k < 4; ++k) {
        const double a = kPi * 0.5 + (k - 1.5) * 0.32;
        blob(v, n(6), n(8), 0, AlienMat::Glow, {0.56 * std::cos(a), 1.70, 0.56 * std::sin(a)}, {0.035, 0.035, 0.035});
    }
    // Eight tendrils from under the rim, and two arms in front.
    for (int k = 0; k < 8; ++k) {
        const double a = kTwoPi * (k + 0.5) / 8.0;
        const dvec3 dir(std::cos(a), 0, std::sin(a));
        const dvec3 root = dir * 0.44 + dvec3(0, 1.48, 0), mid = dir * 0.58 + dvec3(0, 0.95, 0), tip = dir * 0.50 + dvec3(0, 0.34, 0);
        tube(v, n(16), n(6), 1 + k, AlienMat::Second, [&](double t) { return bezier(root, mid, tip, t); }, [](double t) { return 0.034 - 0.026 * t; });
        setPivot(body, 1 + k, root);
    }
    for (int side = 0; side < 2; ++side) {
        const double sx = side == 0 ? -1.0 : 1.0;
        const dvec3 root(sx * 0.18, 1.40, 0.24), mid(sx * 0.26, 1.02, 0.46), tip(sx * 0.20, 0.70, 0.52);
        tube(v, n(14), n(8), 9 + side, AlienMat::Skin, [&](double t) { return bezier(root, mid, tip, t); }, [](double t) { return 0.06 - 0.035 * t; });
        blob(v, n(6), n(8), 9 + side, AlienMat::Dark, tip, {0.04, 0.05, 0.04});
        setPivot(body, 9 + side, root);
    }
    body.height = 2.18f;
    body.hover = 0.3f;
    return body;
}

// ---------------------------------------------------------------------------------------------
// Ships.

AlienShip oomriShip(int design, double d) {
    auto n = [&](int full) { return std::max(3, int(std::lround(full * d))); };
    AlienShip ship;
    auto& v = ship.vertices;
    const double L = design == 0 ? 24.0 : 12.0, R = design == 0 ? 3.4 : 1.9, cy = R + (design == 0 ? 1.6 : 0.9);
    // The pod: an egg along z, ribbed like a seed, rings of growth round it.
    lathe(v, n(48), n(40), 0, AlienMat::Skin, -L * 0.5, L * 0.5,
          [&](double t, double a) {
              const double u = 2.0 * t - 1.0;
              const double r = R * std::pow(std::max(0.0, 1.0 - u * u), 0.55) * (1.0 + 0.16 * u);
              return r * (1.0 + 0.035 * std::cos(12.0 * a * kTwoPi)) * (1.0 + 0.02 * std::sin(t * 30.0));
          },
          cy);
    // A blister of glass on its back, towards the nose.
    blob(v, n(12), n(18), 0, AlienMat::Crystal, {0, cy + R * 0.78, L * 0.18}, {R * 0.42, R * 0.32, L * 0.16});
    // Three petals at the tail: one up, two down to the sides.
    for (int k = 0; k < 3; ++k) {
        const double phi = kPi * 0.5 + kTwoPi * k / 3.0;
        const dvec3 out(std::cos(phi), std::sin(phi), 0), side(-std::sin(phi), std::cos(phi), 0);
        surface(
            v, n(14), n(10), 0, AlienMat::Second,
            [&](double t, double a) {
                const double z = -L * (0.22 + 0.36 * t), reach = R * (0.55 + 1.2 * t * t);
                const double chord = L * (0.20 - 0.13 * t), c = std::cos(a * kTwoPi), s = std::sin(a * kTwoPi);
                return dvec3(0, cy, 0) + out * (reach + 0.5 * chord * (0.5 + 0.5 * c) * 0.4) + side * (0.10 * s * (1.0 - t * 0.6)) + dvec3(0, 0, z + chord * 0.5 * c);
            },
            [&](double t) { return dvec3(0, cy, 0) + out * (R * (0.55 + 1.2 * t * t)) + dvec3(0, 0, -L * (0.22 + 0.36 * t)); });
    }
    // Lifters under the belly, glowing; three curved legs it stands on.
    for (int k = 0; k < 3; ++k) {
        const double z = (k - 1) * L * 0.24;
        blob(v, n(8), n(14), 0, AlienMat::Glow, {0, cy - R * 0.86, z}, {R * 0.30, R * 0.12, R * 0.30});
    }
    for (int k = 0; k < 3; ++k) {
        const double a = kPi * 0.5 + kTwoPi * k / 3.0 + kPi;   // two in front, one behind
        const dvec3 dir(std::cos(a), 0, std::sin(a));
        const dvec3 top = dvec3(0, cy - R * 0.5, 0) + dvec3(dir.x * R * 0.7, 0, dir.z * L * 0.25), foot = top + dvec3(dir.x * R * 0.5, -(cy - R * 0.5), dir.z * 1.5);
        tube(v, n(10), n(8), 0, AlienMat::Dark, [&](double t) { return bezier(top, top + dir * (R * 0.6), foot, t); }, [&](double t) { return R * (0.08 - 0.03 * t); });
        blob(v, n(6), n(8), 0, AlienMat::Dark, foot, {R * 0.14, R * 0.05, R * 0.14});
    }
    ship.length = float(L * 1.12);
    ship.halfWidth = float(R * 2.0);
    ship.height = float(cy + R * 1.4);
    ship.centreY = float(cy);
    return ship;
}

AlienShip vessikShip(int design, double d) {
    auto n = [&](int full) { return std::max(3, int(std::lround(full * d))); };
    AlienShip ship;
    auto& v = ship.vertices;
    const double L = design == 0 ? 30.0 : 16.0, R = design == 0 ? 3.6 : 2.0, cy = R * 1.7 + 2.5;
    // The shard: a crystal of six facets, long in front, shorter behind, slightly irregular.
    surface(
        v, 4, 6, 0, AlienMat::Crystal,
        [&](double t, double a) {
            const double z = -L * 0.42 + L * t;
            const double mid = 0.40, w = t < mid ? std::pow(t / mid, 0.8) : std::pow((1.0 - t) / (1.0 - mid), 0.9);
            const double k = std::round(a * 6.0), r = R * w * (1.0 + 0.12 * std::cos(k * 2.3));
            const double ang = a * kTwoPi + kPi / 6.0;
            return dvec3(r * std::cos(ang), cy + r * std::sin(ang) * 0.82, z);
        },
        [&](double t) { return dvec3(0, cy, -L * 0.42 + L * t); }, true);
    // Two blades behind, crystal too.
    for (double sx : {-1.0, 1.0}) {
        surface(
            v, 2, 4, 0, AlienMat::Crystal,
            [&](double t, double a) {
                const double c = std::cos(a * kTwoPi), s = std::sin(a * kTwoPi);
                return dvec3(sx * (R * 0.6 + R * 1.6 * t), cy - R * 0.1 * t + 0.12 * s, -L * (0.12 + 0.18 * t) + L * 0.10 * (1.0 - t) * c);
            },
            [&](double t) { return dvec3(sx * (R * 0.6 + R * 1.6 * t), cy, -L * (0.12 + 0.18 * t)); }, true);
    }
    // The ring that turns round it, of dark metal with a glowing inner edge.
    ring(v, n(64), n(10), 1, AlienMat::Dark, {0, cy, -L * 0.06}, {0, 0, 1}, R * 1.55, R * 0.10);
    ring(v, n(64), n(6), 1, AlienMat::Glow, {0, cy, -L * 0.06}, {0, 0, 1}, R * 1.42, R * 0.045);
    for (int k = 0; k < 3; ++k) {
        const double a = kTwoPi * k / 3.0 + kPi * 0.5;
        const dvec3 dir(std::cos(a), std::sin(a), 0);
        tube(v, n(4), n(6), 1, AlienMat::Dark, [&](double t) { return dvec3(0, cy, -L * 0.06) + dir * (R * (0.55 + 0.9 * t)); }, [&](double) { return R * 0.05; });
    }
    ship.length = float(L);
    ship.halfWidth = float(R * 2.2);
    ship.height = float(cy + R * 1.7);
    ship.centreY = float(cy);
    return ship;
}

AlienShip taluunShip(int design, double d) {
    auto n = [&](int full) { return std::max(3, int(std::lround(full * d))); };
    AlienShip ship;
    auto& v = ship.vertices;
    const double L = design == 0 ? 26.0 : 12.0, W = design == 0 ? 2.8 : 1.4, D = design == 0 ? 1.9 : 0.9;
    const double deck = (design == 0 ? 2.6 : 1.4) + D;
    // The hull: pointed at both ends, round underneath, a low gunwale round a flat deck.
    surface(
        v, n(44), n(28), 0, AlienMat::Skin,
        [&](double t, double a) {
            const double u = 2.0 * t - 1.0, c = std::cos(a * kTwoPi), s = std::sin(a * kTwoPi);
            const double w = W * std::pow(std::max(0.0, 1.0 - u * u), 0.6), down = D * std::pow(std::max(0.0, 1.0 - u * u), 0.45);
            return dvec3(w * c, deck + (s > 0 ? 0.35 * s * std::min(w, 1.0) : down * s), L * 0.5 * u);
        },
        [&](double t) { return dvec3(0, deck - D * 0.3, L * 0.5 * (2.0 * t - 1.0)); });
    // The deck: a darker floor.
    surface(
        v, n(30), 2, 0, AlienMat::Dark,
        [&](double t, double a) {
            const double u = 2.0 * t - 1.0, w = W * 0.92 * std::pow(std::max(0.0, 1.0 - u * u), 0.6);
            return dvec3(w * (2.0 * a - 1.0), deck + 0.02, L * 0.46 * u);
        },
        [&](double t) { return dvec3(0, deck - 1.0, L * 0.46 * (2.0 * t - 1.0)); });
    // The sail: a tall curved fin of cloth.
    const double sailH = design == 0 ? 11.0 : 5.0;
    surface(
        v, n(18), n(16), 0, AlienMat::Second,
        [&](double t, double a) {
            const double chord = L * 0.55 * (1.0 - 0.72 * t), c = std::cos(a * kTwoPi), s = std::sin(a * kTwoPi);
            const double along = 0.5 - 0.5 * c;   // 0 at its leading edge .. 1 at its trailing edge
            const double belly = 0.9 * std::sin(kPi * along) * (1.0 - 0.6 * t) * (design == 0 ? 1.0 : 0.5);
            return dvec3(belly + 0.06 * s, deck + 0.2 + sailH * t, L * 0.14 - chord * along - t * L * 0.08);
        },
        [&](double t) { return dvec3(0.3, deck + 0.2 + sailH * t, L * 0.14 - L * 0.27 * (1.0 - 0.72 * t)); });
    tube(v, n(8), n(8), 0, AlienMat::Dark, [&](double t) { return dvec3(0, deck + (sailH + 0.8) * t, L * 0.14 - t * L * 0.08); }, [&](double) { return W * 0.05; });
    // Outriggers on their beams.
    if (design == 0)
        for (double sx : {-1.0, 1.0}) {
            blob(v, n(16), n(12), 0, AlienMat::Skin, {sx * W * 2.1, deck - D * 0.5, -L * 0.04}, {W * 0.28, W * 0.24, L * 0.26});
            for (double z : {-L * 0.16, L * 0.08})
                tube(v, n(6), n(6), 0, AlienMat::Dark, [&](double t) { return dvec3(sx * W * (0.6 + 1.5 * t), deck - 0.2 - D * 0.2 * t, z); }, [&](double) { return W * 0.06; });
        }
    // A curled prow, and the glowing lifters under the hull.
    tube(v, n(14), n(8), 0, AlienMat::Dark,
         [&](double t) {
             const double a = t * kPi * 1.3;
             return dvec3(0, deck + 0.4 + W * 0.5 * (1.0 - std::cos(a)), L * 0.5 - W * 0.2 + W * 0.45 * std::sin(a));
         },
         [&](double t) { return W * (0.10 - 0.06 * t); });
    for (int k = 0; k < (design == 0 ? 4 : 2); ++k) {
        const double z = design == 0 ? (k - 1.5) * L * 0.18 : (k - 0.5) * L * 0.3;
        blob(v, n(8), n(14), 0, AlienMat::Glow, {0, deck - D * 0.92, z}, {W * 0.32, W * 0.08, W * 0.32});
    }
    ship.length = float(L);
    ship.halfWidth = float(design == 0 ? W * 2.5 : W * 1.2);
    ship.height = float(deck + sailH + 0.8);
    ship.centreY = float(deck);
    return ship;
}

}  // namespace

AlienBody buildAlienBody(People people, int lod) {
    const double d = lod == 0 ? 1.0 : 0.45;
    switch (people) {
    case People::Oomri: return oomriBody(d);
    case People::Vessik: return vessikBody(d);
    case People::Taluun: return taluunBody(d);
    case People::Human: break;
    }
    return {};
}

AlienShip buildAlienShip(People people, int design, int lod) {
    const double d = lod == 0 ? 1.0 : 0.45;
    design = std::clamp(design, 0, kAlienShipDesigns - 1);
    switch (people) {
    case People::Oomri: return oomriShip(design, d);
    case People::Vessik: return vessikShip(design, d);
    case People::Taluun: return taluunShip(design, d);
    case People::Human: break;
    }
    return {};
}

}  // namespace wx

namespace wx {

float alienShipLength(People people, int design) {
    switch (people) {
    case People::Oomri: return design == 0 ? 26.9f : 13.4f;
    case People::Vessik: return design == 0 ? 30.0f : 16.0f;
    case People::Taluun: return design == 0 ? 26.0f : 12.0f;
    case People::Human: break;
    }
    return 0.0f;
}

float alienShipHalfWidth(People people, int design) {
    if (!alienPeople(people)) return 0.0f;
    return buildAlienShip(people, design, 1).halfWidth;
}

std::vector<AlienShipPlan> planAlienShips(const Site& site) {
    std::vector<AlienShipPlan> out;
    if (!alienPeople(site.people) || !site.city || site.state == SettlementState::Ruins || site.buildings.empty()) return out;
    static const int kByKind[5] = {1, 2, 4, 6, 8};
    const int count = site.gate ? 10 : kByKind[std::clamp(int(site.kind), 0, 4)];
    Rng rng(hashCombine(site.seed, 0x5348495053ull));
    float tallest = 0;
    for (const Building& b : site.buildings) tallest = std::max(tallest, b.height);
    const double R = std::max(double(site.cityRadius), 60.0);
    // What a parked ship must keep off: the buildings, the gate, the things of the plaza and its
    // avenue, the ships already parked; and with a margin, so that a walker still passes between.
    constexpr double kMarginM = 3.0;
    SiteObstacles ground(site, 16.0);
    const bool formal = hasFormalPlaza(site);
    if (formal) ground.addRect(0.0, -0.5 * std::min(420.0, R * 0.55), 40.0, 0.5 * std::min(420.0, R * 0.55), 0.0);
    // Round a gate without a formal plaza lie boulders and wild trees, off the four paths that leave it
    // (plaza_life_renderer.cpp): there a ship is parked along one of those paths.
    const bool alongPaths = site.gate && !formal;
    float halfWidth[kAlienShipDesigns];
    for (int d = 0; d < kAlienShipDesigns; ++d) halfWidth[d] = alienShipHalfWidth(site.people, d);
    auto fits = [&](double x, double z, double heading, int design) {
        const double dx = std::sin(heading), dz = std::cos(heading);
        const double hl = alienShipLength(site.people, design) * 0.5, hw = std::max(double(halfWidth[design]), 1.0);
        const double span = std::max(hl - hw, 0.0);
        for (double t = -span; t <= span + 1e-6; t += std::clamp(hw * 0.35, 0.5, 1.5)) {
            const double px = x + dx * t, pz = z + dz * t;
            if (ground.distance(px, pz) < hw + kMarginM) return false;
            for (const Lane& l : site.lanes)
                if (laneDistance(l, px, pz) < hw + 1.0) return false;
        }
        return true;
    };
    for (int i = 0; i < count; ++i) {
        AlienShipPlan plan;
        plan.design = i % 3 == 0 ? 0 : 1;
        plan.seed = float(rng.uniform());
        plan.parked = i % 2 == 0;
        if (plan.parked) {
            bool found = false;
            for (int attempt = 0; attempt < 80 && !found; ++attempt) {
                double x, z, heading;
                if (alongPaths) {
                    // In the middle of a path, along it: the boulders keep 9 m off its axis.
                    if (halfWidth[plan.design] > 7.5f) break;
                    const int axis = rng.rangeInt(0, 3);
                    const double r = rng.range(36.0, 160.0);
                    heading = axis * kPi * 0.5 + (rng.uniform() < 0.5 ? 0.0 : kPi);
                    x = axis == 1 ? r : axis == 3 ? -r : 0.0;
                    z = axis == 0 ? r : axis == 2 ? -r : 0.0;
                } else {
                    const double r = rng.range(site.gate ? kPlazaRadiusM + 20.0 : R * 0.12, R * 0.92), a = rng.range(0.0, 2.0 * kPi);
                    x = r * std::cos(a);
                    z = r * std::sin(a);
                    heading = rng.range(0.0, 2.0 * kPi);
                }
                if (!fits(x, z, heading, plan.design)) continue;
                plan.x = float(x);
                plan.z = float(z);
                plan.heading = float(heading);
                ground.addHull(x, z, std::sin(heading), std::cos(heading), alienShipLength(site.people, plan.design) * 0.5, halfWidth[plan.design]);
                found = true;
            }
            if (found) {
                out.push_back(plan);
                continue;
            }
            plan.parked = false;
        }
        plan.radius = float(rng.range(70.0, std::max(110.0, R * 0.75)));
        plan.x = float(rng.range(-0.3, 0.3) * R);
        plan.z = float(rng.range(-0.3, 0.3) * R);
        plan.height = float(std::max(45.0, double(tallest) + rng.range(18.0, 60.0)));
        const double pace = site.people == People::Vessik ? rng.range(7.0, 13.0) : site.people == People::Taluun ? rng.range(8.0, 15.0) : rng.range(12.0, 21.0);
        plan.speed = float(rng.uniform() < 0.5 ? -pace : pace);
        plan.phase = float(rng.range(0.0, 2.0 * kPi));
        out.push_back(plan);
    }
    return out;
}

void alienShipAt(const AlienShipPlan& plan, People people, double time, float out[5]) {
    const double t = time + double(plan.seed) * 100.0;
    if (plan.parked) {
        // The Vessik's ships float where they rest, turning slowly; the others stand still.
        const bool floats = people == People::Vessik;
        out[0] = plan.x;
        out[1] = floats ? float(0.5 * std::sin(t * 0.7)) : 0.0f;
        out[2] = plan.z;
        out[3] = plan.heading + (floats ? float(0.08 * std::sin(t * 0.11)) : 0.0f);
        out[4] = floats ? float(0.03 * std::sin(t * 0.5)) : 0.0f;
        return;
    }
    const double w = double(plan.speed) / std::max(double(plan.radius), 1.0);
    const double a = double(plan.phase) + w * time;
    const double x = plan.x + plan.radius * std::cos(a), z = plan.z + plan.radius * std::sin(a);
    // Along the circle, the way it turns.
    const double dx = -std::sin(a) * (w < 0 ? -1.0 : 1.0), dz = std::cos(a) * (w < 0 ? -1.0 : 1.0);
    const double heading = std::atan2(dx, dz);
    // It leans into the turn, towards the centre.
    const double rightX = std::cos(heading), rightZ = -std::sin(heading);
    const double inward = (double(plan.x) - x) * rightX + (double(plan.z) - z) * rightZ;
    const double bank = std::atan(double(plan.speed) * double(plan.speed) / (std::max(double(plan.radius), 1.0) * 9.8));
    out[0] = float(x);
    out[1] = float(plan.height + 4.0 * std::sin(t * 0.3));
    out[2] = float(z);
    out[3] = float(heading);
    out[4] = float(inward > 0 ? bank : -bank);
}

}  // namespace wx
