#include "render/wild_life_meshes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

#include "core/hash.h"
#include "core/math.h"

namespace wx {

namespace {

using Mesh = std::vector<WildVertex>;
using Path = std::function<dvec3(double)>;
// The part and the three numbers of a vertex, from where it is on its piece (t along, s across).
using Data = std::function<std::array<float, 4>(double t, double s)>;

const dvec3 kUp(0, 1, 0);

Data fixed(float part, float a = 0, float b = 0, float c = 0) {
    return [=](double, double) { return std::array<float, 4>{part, a, b, c}; };
}

WildVertex vertex(const dvec3& p, const dvec3& n, const std::array<float, 4>& d) {
    const dvec3 u = length(n) > 1e-12 ? normalize(n) : kUp;
    return {float(p.x), float(p.y), float(p.z), float(u.x), float(u.y), float(u.z), d[0], d[1], d[2], d[3]};
}

void quad(Mesh& out, const WildVertex& a, const WildVertex& b, const WildVertex& c, const WildVertex& d) { out.insert(out.end(), {a, b, c, a, c, d}); }

// Two axes across a line that runs along `along`.
void across(const dvec3& along, dvec3& n, dvec3& b) {
    const dvec3 t = normalize(along);
    n = normalize(cross(t, std::fabs(t.y) < 0.95 ? kUp : dvec3(1, 0, 0)));
    b = cross(n, t);
}

// A tube round a path, `radius(t, angle)` from it; its ends close where the radius is 0. With `flat`
// each face has one normal, as on a crystal.
void tube(Mesh& out, int nt, int na, const Path& path, const std::function<double(double, double)>& radius, const Data& data, double squash = 1.0,
          bool flat = false) {
    auto at = [&](int i, int j, dvec3& p, dvec3& n) {
        const double t = double(i) / nt, a = double(j) / na * 2.0 * kPi;
        const double e = 1e-3;
        const dvec3 dir = path(std::min(t + e, 1.0)) - path(std::max(t - e, 0.0));
        dvec3 u, v;
        across(dir, u, v);
        const dvec3 radial = u * std::cos(a) * squash + v * std::sin(a);
        p = path(t) + radial * radius(t, a);
        n = u * std::cos(a) / std::max(squash, 0.1) + v * std::sin(a);
    };
    for (int i = 0; i < nt; ++i)
        for (int j = 0; j < na; ++j) {
            dvec3 p[4], n[4];
            at(i, j, p[0], n[0]);
            at(i, j + 1, p[1], n[1]);
            at(i + 1, j + 1, p[2], n[2]);
            at(i + 1, j, p[3], n[3]);
            if (flat) {
                dvec3 f = cross(p[1] - p[0], p[3] - p[0]);
                if (length(f) < 1e-12) f = cross(p[2] - p[1], p[3] - p[1]);
                const dvec3 mid = (n[0] + n[1]) * 0.5;
                if (dot(f, mid) < 0) f = -f;
                for (dvec3& k : n) k = f;
            }
            const double t0 = double(i) / nt, t1 = double(i + 1) / nt, s0 = double(j) / na, s1 = double(j + 1) / na;
            quad(out, vertex(p[0], n[0], data(t0, s0)), vertex(p[3], n[3], data(t1, s0)), vertex(p[2], n[2], data(t1, s1)), vertex(p[1], n[1], data(t0, s1)));
        }
}

// A sphere, or an ellipsoid with radii r.
void ellipsoid(Mesh& out, const dvec3& centre, const dvec3& r, int nt, int na, const Data& data) {
    for (int i = 0; i < nt; ++i)
        for (int j = 0; j < na; ++j) {
            auto at = [&](int ii, int jj) {
                const double th = double(ii) / nt * kPi, ph = double(jj) / na * 2.0 * kPi;
                const dvec3 unit(std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph));
                const dvec3 p = centre + dvec3(unit.x * r.x, unit.y * r.y, unit.z * r.z);
                const dvec3 n(unit.x / r.x, unit.y / r.y, unit.z / r.z);
                return vertex(p, n, data(double(ii) / nt, double(jj) / na));
            };
            quad(out, at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1));
        }
}

// A strip along a centre line, `side(t)` its half width (a vector); u along it, v across (0..1). The
// normal is that of the strip, tilted towards `lift` (a soft look for grass).
void ribbon(Mesh& out, int nt, const Path& centre, const Path& side, const Data& data, double lift = 0.0) {
    auto at = [&](int i, double s) {
        const double t = double(i) / nt, e = 1e-3;
        const dvec3 dir = centre(std::min(t + e, 1.0)) - centre(std::max(t - e, 0.0));
        const dvec3 w = side(t);
        dvec3 n = cross(dir, w);
        if (length(n) < 1e-12) n = kUp;
        n = normalize(n);
        if (n.y < 0) n = -n;
        n = normalize(n + kUp * lift);
        return vertex(centre(t) + w * (2.0 * s - 1.0), n, data(t, s));
    };
    for (int i = 0; i < nt; ++i) quad(out, at(i, 0), at(i, 1), at(i + 1, 1), at(i + 1, 0));
}
// A strip folded along its middle into a V, its edges `drop` lower than its rib: a leaf, a frond.
void folded(Mesh& out, int nt, const Path& centre, const Path& side, double drop, const Data& data) {
    auto edge = [&](double sign) {
        return [=, &centre, &side](double t) { return centre(t) + side(t) * sign - kUp * (drop * length(side(t))); };
    };
    const Path left = edge(-1), right = edge(1);
    for (int i = 0; i < nt; ++i) {
        const double t0 = double(i) / nt, t1 = double(i + 1) / nt;
        for (int h = 0; h < 2; ++h) {
            const Path& e = h == 0 ? left : right;
            const double s = h == 0 ? 0.0 : 1.0;
            dvec3 n = cross(centre(t1) - centre(t0), e(t0) - centre(t0));
            if (n.y < 0) n = -n;
            n = normalize(n + kUp * 0.3);
            quad(out, vertex(centre(t0), n, data(t0, 0.5)), vertex(e(t0), n, data(t0, s)), vertex(e(t1), n, data(t1, s)), vertex(centre(t1), n, data(t1, 0.5)));
        }
    }
}

dvec3 heading(double a) { return dvec3(std::sin(a), 0, std::cos(a)); }

// Of three numbers, the one for a level of detail: 0 the finest, 2 the far one.
int byLod(int lod, int fine, int coarse, int far) { return lod <= 0 ? fine : (lod == 1 ? coarse : far); }

// The sway a point of a plant takes in the wind: nothing at its foot, most at its top.
float swayOf(const dvec3& p, double k) { return float(k * std::max(p.y, 0.0) * std::max(p.y, 0.0)); }

// Blades of grass round a clump: `count` of them over a disc of `spread`, `lo`..`hi` high.
void blades(Mesh& out, Rng& rng, int count, double spread, double lo, double hi, double width, double lean, float part, int segments, double curl = 0.0) {
    for (int k = 0; k < count; ++k) {
        const double a = rng.uniform() * 2.0 * kPi, r = spread * std::sqrt(rng.uniform());
        const dvec3 base(r * std::cos(a), 0, r * std::sin(a));
        const double h = rng.range(lo, hi), turn = rng.uniform() * 2.0 * kPi, bend = lean * rng.range(0.3, 1.0);
        const dvec3 dir = heading(turn), perp = cross(kUp, dir);
        const float shade = float(rng.uniform());
        const double twist = curl * rng.range(0.5, 1.0);
        const Path centre = [=](double t) {
            const dvec3 out_ = curl > 0 ? (dir * std::cos(twist * t) + perp * std::sin(twist * t)) : dir;
            return base + kUp * (h * t * (1.0 - 0.25 * bend * t)) + out_ * (h * bend * t * t);
        };
        const Path side = [=](double t) { return perp * (width * (1.0 - 0.85 * t)); };
        ribbon(out, segments, centre, side, [=](double t, double) { return std::array<float, 4>{part, float(t), shade, float(0.35 * h * t * t)}; }, 1.2);
    }
}

// --- The plants ---

Mesh conifer(int lod) {
    Mesh m;
    Rng rng(0xC0F1);
    const Path trunk = [](double t) { return dvec3(0.008 * std::sin(t * kPi), t, 0.005 * std::sin(t * 2.0 * kPi)); };
    auto trunkR = [lod](double t, double a) {
        const double taper = 0.032 * std::pow(1.0 - t, 0.85) + 0.003;
        const double flare = 0.024 * std::pow(std::max(0.0, 1.0 - t * 8.0), 2.0) * (1.0 + (lod == 0 ? 0.22 * std::cos(4.0 * a + 0.7) : 0.0));
        return taper + flare;
    };
    tube(m, byLod(lod, 7, 3, 1), byLod(lod, 8, 5, 3), trunk, trunkR,
         [&](double t, double) { return std::array<float, 4>{kPlantBark, float(t), 0, swayOf(trunk(t), 0.02)}; });
    // Sculpted natural conifer boughs: vertically staggered, asymmetrically varied lengths, heavy
    // drooping lower boughs with gently upturned tips, upward-sweeping upper crown, and tilted
    // cross-ribbons so every pine/spruce breaks up any rigid stacked-cone silhouette.
    const int whorls = byLod(lod, 14, 10, 5), branches = byLod(lod, 7, 6, 3), segs = byLod(lod, 3, 2, 2);
    for (int w = 0; w < whorls; ++w) {
        const double f = double(w) / (whorls - 1);
        const double yBase = 0.11 + 0.84 * std::pow(f, 0.88);
        for (int b = 0; b < branches; ++b) {
            const double y = std::clamp(yBase + rng.range(-0.038, 0.038) * (1.0 - 0.5 * f), 0.07, 0.96);
            const double a = w * 2.39996 + b * 2.0 * kPi / branches + rng.range(-0.32, 0.32);
            const dvec3 dir = heading(a), perp = cross(kUp, dir);
            const double env = std::pow(1.0 - std::max(0.0, (y - 0.08) / 0.92), 0.78) * (0.85 + 0.25 * std::sin(std::clamp((y - 0.08) * 3.4, 0.0, kPi)));
            const double asym = 1.0 + 0.14 * std::cos(a - 0.9) + 0.08 * std::sin(2.0 * a + 1.3);
            const double length = (0.38 * env + 0.055) * rng.range(0.72, 1.24) * asym * (lod == 0 ? 1.0 : lod == 1 ? 1.18 : 1.32);
            const double lower = 1.0 - f;
            const double rise = (-0.04 + 0.32 * f * f) + rng.range(-0.05, 0.06);
            const double droop = (0.14 + 0.22 * lower) * rng.range(0.75, 1.25);
            const double tipLift = 0.11 * lower * rng.range(0.6, 1.3);
            const double curveSide = rng.range(-0.12, 0.12);
            const dvec3 root = trunk(y);
            const Path centre = [=](double t) {
                return root + dir * (0.012 + length * t) + perp * (length * curveSide * t * t) +
                       kUp * (length * (rise * t - droop * t * t + tipLift * t * t * t));
            };
            const double width = length * (lod == 0 ? 0.27 : lod == 1 ? 0.42 : 0.56);
            const double roll = rng.range(-0.35, 0.35);
            const double tiltUp = (lod == 2 ? 0.36 : 0.18) + 0.16 * std::fabs(roll);
            auto data = [=](double t, double s) {
                const dvec3 p = centre(t);
                return std::array<float, 4>{kPlantNeedles, float(t), float(s), float(swayOf(p, 0.02) + 0.012 * t)};
            };
            ribbon(m, segs, centre, [=](double t) { return (perp * (1.0 - 0.28 * t) + kUp * (tiltUp + roll * 0.45)) * width; }, data, 0.45);
            if (lod == 0) {
                const double crossRoll = rng.range(0.55, 0.95) * (b % 2 == 0 ? 1.0 : -1.0);
                ribbon(m, segs, centre, [=](double t) { return (kUp * 0.82 + perp * (0.35 * crossRoll)) * (width * 0.62 * (1.0 - 0.35 * t)); }, data, 0.35);
            }
        }
    }
    // Crossed leader tuft at the top so the crown tip has full volume from every angle.
    for (int k = 0; k < 2; ++k) {
        const dvec3 svec = k == 0 ? dvec3(0.055, 0, 0) : dvec3(0, 0, 0.055);
        ribbon(m, lod == 2 ? 1 : 2, [=](double t) { return trunk(0.90) + kUp * (0.14 * t); }, [=](double t) { return svec * (1.0 - 0.85 * t); },
               [](double t, double s) { return std::array<float, 4>{kPlantNeedles, float(1.0 - 0.5 * t), float(s), 0.02f}; });
    }
    return m;
}

Mesh palm(int lod) {
    Mesh m;
    Rng rng(0xBA1E);
    const Path trunk = [](double t) { return dvec3(0.13 * t * t, 0.88 * t, 0.02 * std::sin(t * 3.0)); };
    tube(m, byLod(lod, 10, 4, 2), byLod(lod, 9, 5, 3), trunk, [](double t, double) { return 0.026 * (1.0 - 0.25 * t) + 0.02 * std::max(0.0, 1.0 - t * 12.0); },
         [&](double t, double) { return std::array<float, 4>{kPlantBark, float(t), 1.0f, swayOf(trunk(t), 0.03)}; });
    const dvec3 top = trunk(1.0);
    const int fronds = byLod(lod, 12, 7, 5);
    for (int k = 0; k < fronds; ++k) {
        const double a = k * 2.0 * kPi / fronds + rng.range(-0.2, 0.2), rise = rng.range(-0.05, 0.35) + (k % 3 == 0 ? 0.3 : 0.0);
        const double len = rng.range(0.42, 0.55);
        const dvec3 dir = heading(a), perp = cross(kUp, dir);
        const Path centre = [=](double t) { return top + dir * (len * t) + kUp * (len * (rise * t - 0.75 * t * t)); };
        const Path side = [=](double t) { return perp * (0.095 * std::sin(kPi * std::min(0.15 + t, 1.0))); };
        folded(m, byLod(lod, 6, 3, 2), centre, [=](double t) { return side(t) * (lod == 2 ? 1.55 : 1.0); }, 0.45, [=](double t, double s) {
            return std::array<float, 4>{kPlantFrond, float(t), float(s), float(0.03 + 0.06 * t)};
        });
    }
    if (lod == 0)
        for (int k = 0; k < 4; ++k) ellipsoid(m, top + heading(k * 1.6) * 0.03 - kUp * 0.03, dvec3(0.022, 0.025, 0.022), 4, 6, fixed(kPlantBark, 0, 2, 0.02f));
    return m;
}

Mesh cactus(int lod) {
    Mesh m;
    const int nt = byLod(lod, 10, 5, 3), na = byLod(lod, 20, 8, 6);
    auto ribbed = [=](double r) {
        return [=](double t, double a) {
            const double cap = t > 0.88 ? std::sqrt(std::max(0.0, 1.0 - std::pow((t - 0.88) / 0.12, 2.0))) : 1.0;
            return r * cap * (1.0 + (lod == 0 ? 0.07 : 0.0) * std::cos(12.0 * a));
        };
    };
    tube(m, nt, na, [](double t) { return kUp * t; }, ribbed(0.085), [](double t, double s) { return std::array<float, 4>{kPlantFlesh, float(t), float(s), 0.0f}; });
    // Two arms, out and up.
    for (int k = 0; k < 2; ++k) {
        const double y0 = k == 0 ? 0.38 : 0.5, side = k == 0 ? 1.0 : -1.0, up = k == 0 ? 0.36 : 0.28;
        const Path arm = [=](double t) {
            const double out = 0.17 * std::sin(std::min(t * 1.6, 1.0) * kPi / 2), rise = up * smoothstep(0.25, 1.0, t) + 0.04 * t;
            return dvec3(side * (0.04 + out), y0 + rise, 0.0);
        };
        tube(m, lod == 2 ? 2 : nt, lod == 2 ? 4 : na, arm, ribbed(0.058), [](double t, double s) { return std::array<float, 4>{kPlantFlesh, float(t), float(s), 0.0f}; });
    }
    return m;
}

Mesh succulent(int lod) {
    Mesh m;
    const int leaves = lod == 0 ? 20 : 10;
    for (int k = 0; k < leaves; ++k) {
        const double f = double(k) / leaves, a = k * 2.39996, e = 0.35 + 0.85 * f, len = 0.95 - 0.45 * f;
        const dvec3 dir = heading(a), perp = cross(kUp, dir);
        const Path centre = [=](double t) { return dir * (len * std::cos(e) * t + 0.03) + kUp * (len * std::sin(e) * t - 0.12 * len * t * t * (1.0 - f)); };
        const Path side = [=](double t) { return perp * (0.085 * len * std::pow(1.0 - t, 0.8)); };
        folded(m, lod == 0 ? 4 : 2, centre, side, 0.6, [=](double t, double s) { return std::array<float, 4>{kPlantFlesh, float(t), float(s), 1.0f}; });
    }
    return m;
}

Mesh grass(int lod, bool flowers, bool alien) {
    Mesh m;
    Rng rng(flowers ? 0xF10A : alien ? 0xA11E : 0x6A55);
    if (alien) {
        blades(m, rng, lod == 0 ? 44 : 16, 0.95, 0.3, 0.75, lod == 0 ? 0.016 : 0.034, 0.4, kPlantAlienBlade, lod == 0 ? 4 : 2, 2.5);
    } else if (flowers) {
        blades(m, rng, lod == 0 ? 48 : 18, 1.05, 0.18, 0.42, lod == 0 ? 0.013 : 0.034, 0.48, kPlantBlade, lod == 0 ? 3 : 1);
    } else {
        // Organic layered meadow tussock: taller arching inner blades ringed by shorter spreading tufts.
        blades(m, rng, lod == 0 ? 36 : 14, 0.42, 0.30, 0.62, lod == 0 ? 0.015 : 0.038, 0.65, kPlantBlade, lod == 0 ? 3 : 1);
        blades(m, rng, lod == 0 ? 36 : 12, 0.95, 0.16, 0.42, lod == 0 ? 0.014 : 0.036, 0.55, kPlantBlade, lod == 0 ? 3 : 1);
    }
    if (!flowers) return m;
    const int heads = lod == 0 ? 15 : 9;
    for (int k = 0; k < heads; ++k) {
        const double a = rng.uniform() * 2.0 * kPi, r = 0.88 * std::sqrt(rng.uniform()), h = rng.range(0.32, 0.60);
        const dvec3 base(r * std::cos(a), 0, r * std::sin(a));
        const dvec3 lean = heading(rng.uniform() * 2.0 * kPi) * rng.range(0.02, 0.09);
        const Path stem = [=](double t) { return base + kUp * (h * t) + lean * (t * t); };
        if (lod == 0)
            ribbon(m, 2, stem, [=](double t) { return cross(kUp, normalize(lean + dvec3(1e-4, 0, 0))) * (0.006 * (1.0 - 0.5 * t)); },
                   [=](double t, double) { return std::array<float, 4>{kPlantBlade, float(t * 0.8), 0.3f, float(0.3 * h * t * t)}; }, 1.0);
        // The flower: a disc of petals that faces up and a little to one side.
        const dvec3 centre = stem(1.0), tilt = normalize(kUp + lean * 4.0);
        dvec3 u, v;
        across(tilt, u, v);
        const double size = rng.range(0.04, 0.068) * (lod == 0 ? 1.0 : 1.35);
        const float colour = float(rng.uniform() < 0.6 ? 0 : rng.uniform() < 0.6 ? 1 : 2);
        const float sway = float(0.3 * h);
        auto corner = [&](double x, double y) {
            return vertex(centre + (u * (2.0 * x - 1.0) + v * (2.0 * y - 1.0)) * size, tilt, {kPlantPetals, float(x), float(y), sway + colour * 10.0f});
        };
        quad(m, corner(0, 0), corner(1, 0), corner(1, 1), corner(0, 1));
    }
    return m;
}

Mesh dryGrass(int lod) {
    Mesh m;
    Rng rng(0xD12F);
    blades(m, rng, lod == 0 ? 36 : 14, 0.08, 0.3, 0.65, lod == 0 ? 0.012 : 0.028, 0.85, kPlantDryBlade, lod == 0 ? 3 : 2);
    return m;
}

Mesh reeds(int lod) {
    Mesh m;
    Rng rng(0x2EED);
    blades(m, rng, lod == 0 ? 30 : 12, 0.35, 0.5, 0.95, lod == 0 ? 0.01 : 0.022, 0.2, kPlantBlade, lod == 0 ? 4 : 2);
    const int heads = lod == 0 ? 7 : 4;
    for (int k = 0; k < heads; ++k) {
        const double a = rng.uniform() * 2.0 * kPi, r = 0.3 * std::sqrt(rng.uniform()), h = rng.range(0.75, 1.0);
        const dvec3 base(r * std::cos(a), 0, r * std::sin(a)), lean = heading(rng.uniform() * 6.3) * 0.04;
        const Path stem = [=](double t) { return base + kUp * (h * t) + lean * t * t; };
        tube(m, 2, 3, stem, [](double, double) { return 0.004; }, [=](double t, double) { return std::array<float, 4>{kPlantBlade, float(t * 0.7), 0.5f, float(0.3 * h * t * t)}; });
        const dvec3 top = stem(0.9);
        tube(m, 2, lod == 0 ? 6 : 4, [=](double t) { return top + (stem(1.0) - top) * t; }, [](double t, double) { return 0.012 * std::sqrt(std::sin(kPi * std::clamp(t, 0.02, 0.98))); },
             [=](double, double) { return std::array<float, 4>{kPlantCattail, 0, 0, float(0.3 * h)}; });
    }
    return m;
}

Mesh fern(int lod) {
    Mesh m;
    Rng rng(0xFE2);
    // Two-tier woodland fern rosette: broad outer arching fronds + shorter upright inner crown fronds.
    const int outer = lod == 0 ? 9 : 6;
    for (int k = 0; k < outer; ++k) {
        const double a = k * 2.0 * kPi / outer + rng.range(-0.28, 0.28), len = rng.range(0.84, 1.12), rise = rng.range(1.45, 1.95);
        const dvec3 dir = heading(a), perp = cross(kUp, dir);
        const Path centre = [=](double t) { return dir * (len * t * 0.84) + kUp * (len * (rise * t - 1.15 * t * t) * 0.68); };
        const double w = lod == 0 ? 0.15 : 0.19;
        const Path side = [=](double t) { return perp * (w * std::sin(kPi * std::pow(t, 0.72))); };
        folded(m, lod == 0 ? 6 : 3, centre, side, 0.28, [=](double t, double s) {
            const dvec3 p = centre(t);
            return std::array<float, 4>{kPlantFrond, float(t), float(s), float(0.08 * t + swayOf(p, 0.05))};
        });
    }
    const int inner = lod == 0 ? 5 : 2;
    for (int k = 0; k < inner; ++k) {
        const double a = (k + 0.5) * 2.0 * kPi / inner + rng.range(-0.35, 0.35), len = rng.range(0.52, 0.78), rise = rng.range(1.85, 2.35);
        const dvec3 dir = heading(a), perp = cross(kUp, dir);
        const Path centre = [=](double t) { return dir * (len * t * 0.60) + kUp * (len * (rise * t - 0.92 * t * t) * 0.70); };
        const double w = lod == 0 ? 0.12 : 0.15;
        const Path side = [=](double t) { return perp * (w * std::sin(kPi * std::pow(t, 0.75))); };
        folded(m, lod == 0 ? 4 : 2, centre, side, 0.24, [=](double t, double s) {
            const dvec3 p = centre(t);
            return std::array<float, 4>{kPlantFrond, float(t), float(s), float(0.06 * t + swayOf(p, 0.04))};
        });
    }
    return m;
}

Mesh lantern(int lod) {
    Mesh m;
    Rng rng(0x1A27);
    const Path stem = [](double t) { return dvec3(0.08 * std::sin(t * 4.0), 0.82 * t, 0.05 * std::sin(t * 2.5 + 1.0)); };
    tube(m, byLod(lod, 10, 4, 2), byLod(lod, 7, 4, 3), stem, [](double t, double) { return 0.032 * (1.0 - 0.6 * t) + 0.015 * std::max(0.0, 1.0 - 8.0 * t); },
         [&](double t, double) { return std::array<float, 4>{kPlantAlien, float(t), 0, swayOf(stem(t), 0.03)}; });
    const dvec3 top = stem(1.0);
    const int stalks = byLod(lod, 6, 4, 3);
    for (int k = 0; k < stalks; ++k) {
        const double a = k * 2.0 * kPi / stalks + rng.range(-0.3, 0.3), out = rng.range(0.22, 0.34), fall = rng.range(0.3, 0.5);
        const dvec3 dir = heading(a);
        const Path stalk = [=](double t) { return top + dir * (out * std::sin(t * kPi * 0.6)) + kUp * (0.14 * t - fall * t * t); };
        tube(m, byLod(lod, 5, 3, 1), lod == 2 ? 3 : 4, stalk, [](double t, double) { return 0.009 * (1.0 - 0.4 * t); },
             [=](double t, double) { return std::array<float, 4>{kPlantAlien, float(0.8 + 0.2 * t), 0, float(0.03 + 0.06 * t)}; });
        const double r = rng.range(0.035, 0.055);
        ellipsoid(m, stalk(1.0) - kUp * r * 0.9, dvec3(r, r * 1.3, r) * (lod == 2 ? 1.15 : 1.0), byLod(lod, 6, 3, 2), byLod(lod, 8, 5, 3),
                  [=](double, double) { return std::array<float, 4>{kPlantGlow, float(k), 0, 0.09f}; });
    }
    // A crown of broad strange leaves.
    for (int k = 0; k < byLod(lod, 7, 4, 3); ++k) {
        const double a = k * 2.0 * kPi / 7 + 0.3, len = rng.range(0.25, 0.36);
        const dvec3 dir = heading(a), perp = cross(kUp, dir);
        const Path centre = [=](double t) { return top + dir * (len * t) + kUp * (len * (0.9 * t - 0.8 * t * t)); };
        folded(m, byLod(lod, 4, 2, 1), centre, [=](double t) { return perp * (0.07 * std::sin(kPi * std::min(t + 0.1, 1.0))); }, 0.3,
               [=](double t, double s) { return std::array<float, 4>{kPlantAlienFrond, float(t), float(s), float(0.03 + 0.05 * t)}; });
    }
    return m;
}

Mesh spire(int lod) {
    Mesh m;
    Rng rng(0x5B12);
    const int count = byLod(lod, 8, 4, 3);
    for (int k = 0; k < count; ++k) {
        const double a = rng.uniform() * 2.0 * kPi, r = k == 0 ? 0.0 : rng.range(0.05, 0.16);
        const double tilt = k == 0 ? 0.04 : rng.range(0.15, 0.5), len = k == 0 ? 1.0 : rng.range(0.35, 0.8), radius = k == 0 ? 0.085 : rng.range(0.035, 0.07);
        const dvec3 base = heading(a) * r - kUp * 0.05, dir = normalize(kUp * std::cos(tilt) + heading(a) * std::sin(tilt));
        tube(m, lod == 2 ? 2 : 3, lod == 2 ? 4 : 6, [=](double t) { return base + dir * (len * t); }, [=](double t, double) { return radius * (t < 0.78 ? 1.0 - 0.15 * t : std::max(0.0, (1.0 - t) / 0.22) * 0.88); },
             [=](double t, double s) { return std::array<float, 4>{kPlantCrystal, float(t), float(s), float(k)}; }, 1.0, true);
    }
    return m;
}

Mesh parasol(int lod) {
    Mesh m;
    Rng rng(0x9A2A);
    tube(m, byLod(lod, 5, 3, 1), byLod(lod, 10, 6, 4), [](double t) { return kUp * (0.46 * t); }, [](double t, double) { return 0.075 - 0.02 * t + 0.03 * std::max(0.0, 1.0 - 6.0 * t); },
         [](double t, double) { return std::array<float, 4>{kPlantAlien, float(t * 0.5), 1, 0.0f}; });
    const int arms = byLod(lod, 6, 4, 3);
    for (int k = 0; k < arms; ++k) {
        const double a = k * 2.0 * kPi / arms + rng.range(-0.25, 0.25), out = rng.range(0.22, 0.4), high = rng.range(0.64, 0.86);
        const dvec3 from = kUp * 0.44, to = heading(a) * out + kUp * high;
        const Path branch = [=](double t) { return from + (to - from) * t + kUp * (-0.06 * std::sin(t * kPi)); };
        tube(m, byLod(lod, 4, 2, 1), byLod(lod, 6, 4, 3), branch, [](double t, double) { return 0.036 - 0.016 * t; },
             [=](double t, double) { return std::array<float, 4>{kPlantAlien, float(0.5 + 0.4 * t), 1, swayOf(branch(t), 0.015)}; });
        // The disc of foliage: a shallow dome, its underside darker.
        const double r = rng.range(0.2, 0.28) * (lod == 2 ? 1.08 : 1.0), thick = 0.05;
        const int na = byLod(lod, 16, 8, 5), rings = lod == 2 ? 1 : 2;
        for (int j = 0; j < na; ++j) {
            auto rim = [&](int jj, double rr, double y) {
                const double ang = double(jj) / na * 2.0 * kPi;
                return to + dvec3(rr * std::cos(ang), y, rr * std::sin(ang));
            };
            const std::array<float, 4> top{kPlantAlien, 1.0f, 2.0f, swayOf(to, 0.015)}, under{kPlantAlien, 0.9f, 3.0f, swayOf(to, 0.015)};
            for (int ring = 0; ring < rings; ++ring) {
                const double r0 = r * ring / rings, r1 = r * (ring + 1) / rings;
                const double y0 = thick * (1.0 - std::pow(r0 / r, 2.0)), y1 = thick * (1.0 - std::pow(r1 / r, 2.0));
                const dvec3 n0 = normalize(dvec3(0, 1, 0) + (rim(j, r1, 0) - to) * 0.8), n1 = normalize(dvec3(0, 1, 0) + (rim(j + 1, r1, 0) - to) * 0.8);
                quad(m, vertex(rim(j, r0, y0), n0, top), vertex(rim(j, r1, y1), n0, top), vertex(rim(j + 1, r1, y1), n1, top), vertex(rim(j + 1, r0, y0), n1, top));
            }
            quad(m, vertex(to - kUp * 0.01, -kUp, under), vertex(rim(j + 1, r, 0), -kUp, under), vertex(rim(j, r, 0), -kUp, under), vertex(to - kUp * 0.01, -kUp, under));
        }
    }
    return m;
}

Mesh tendril(int lod) {
    Mesh m;
    Rng rng(0x7E2D);
    const int count = lod == 0 ? 10 : 5;
    for (int k = 0; k < count; ++k) {
        const double a = rng.uniform() * 2.0 * kPi, r = rng.range(0.0, 0.15), h = rng.range(0.45, 1.0), curl = rng.range(1.5, 3.0);
        const dvec3 base = heading(a) * r, dir = heading(a), perp = cross(kUp, dir);
        const Path path = [=](double t) { return base + kUp * (h * t) + (dir * (0.25 * t) + perp * (0.12 * std::sin(curl * t))) * h; };
        tube(m, lod == 0 ? 8 : 3, lod == 0 ? 6 : 4, path, [](double t, double) { return 0.03 * (1.0 - 0.55 * t); },
             [=](double t, double) { return std::array<float, 4>{kPlantAlien, float(t), 0, float(0.06 * t * t * h)}; });
        ellipsoid(m, path(1.0), dvec3(0.032, 0.04, 0.032), lod == 0 ? 5 : 3, lod == 0 ? 7 : 4, [=](double, double) { return std::array<float, 4>{kPlantGlow, float(k), 0, float(0.06 * h)}; });
    }
    return m;
}

Mesh glowcap(int lod) {
    Mesh m;
    Rng rng(0x6C4F);
    const int count = lod == 0 ? 8 : 4;
    for (int k = 0; k < count; ++k) {
        const double a = rng.uniform() * 2.0 * kPi, r = k == 0 ? 0.0 : rng.range(0.1, 0.4), h = k == 0 ? 0.75 : rng.range(0.25, 0.6);
        const double cap = k == 0 ? 0.2 : rng.range(0.08, 0.15);
        const dvec3 base = heading(a) * r, lean = heading(a) * rng.range(0.0, 0.08);
        const Path stem = [=](double t) { return base + kUp * (h * t) + lean * t * t; };
        tube(m, 2, lod == 0 ? 6 : 4, stem, [=](double t, double) { return cap * 0.18 * (1.2 - 0.4 * t); }, fixed(kPlantAlien, 0.3f, 4, 0.0f));
        const dvec3 top = stem(1.0);
        // The cap: a dome, and its gills under it.
        ellipsoid(m, top, dvec3(cap, cap * 0.55, cap), lod == 0 ? 5 : 3, lod == 0 ? 10 : 6, [=](double t, double) {
            return std::array<float, 4>{t < 0.5 ? float(kPlantGlow) : float(kPlantAlien), float(k), t < 0.5 ? 0.0f : 5.0f, 0.0f};
        });
    }
    return m;
}

// --- The animals ---

// Four legs from the hips to the ground, a knee in each, swinging about the hip in a trot.
void legs4(Mesh& m, int lod, double hipY, double frontZ, double backZ, double halfWidth, double thick) {
    const double phase[4] = {0.0, kPi, kPi, 0.0};
    for (int k = 0; k < 4; ++k) {
        const double x = (k % 2 == 0 ? -1 : 1) * halfWidth, z = k < 2 ? frontZ : backZ, knee = k < 2 ? 0.04 : -0.05;
        const Path leg = [=](double t) { return dvec3(x, hipY * (1.0 - t) + 0.015, z + knee * std::sin(t * kPi)); };
        tube(m, lod == 0 ? 4 : 2, lod == 0 ? 6 : 4, leg, [=](double t, double) { return thick * (1.0 - 0.5 * t); },
             fixed(kAnimalLeg, float(phase[k]), float(hipY), float(z)));
    }
}

Mesh grazer(int lod) {
    Mesh m;
    const int nt = lod == 0 ? 8 : 4, na = lod == 0 ? 10 : 6;
    tube(m, nt, na, [](double t) { return dvec3(0, 0.62 + 0.03 * std::sin(t * kPi), -0.46 + 0.96 * t); }, [](double t, double) { return 0.18 * std::sqrt(std::sin(kPi * std::clamp(t, 0.0, 1.0))) + 0.001; },
         fixed(kAnimalBody), 0.8);
    legs4(m, lod, 0.6, 0.32, -0.32, 0.085, 0.045);
    const std::array<float, 4> head{kAnimalHead, 1.0f, 0.72f, 0.38f};
    tube(m, lod == 0 ? 4 : 2, na, [](double t) { return dvec3(0, 0.72 + 0.28 * t, 0.38 + 0.24 * t); }, [](double t, double) { return 0.075 - 0.025 * t; },
         [=](double, double) { return head; });
    tube(m, lod == 0 ? 6 : 3, na, [](double t) { return dvec3(0, 1.04 - 0.1 * t, 0.58 + 0.26 * t); }, [](double t, double) { return 0.065 * std::sqrt(std::sin(kPi * std::clamp(t, 0.0, 1.0))) + 0.001; },
         [=](double, double) { return head; });
    if (lod == 0) {
        for (int s = -1; s <= 1; s += 2) {
            // Ears, and small horns.
            tube(m, 2, 4, [=](double t) { return dvec3(s * (0.04 + 0.07 * t), 1.08 + 0.04 * t, 0.62 - 0.02 * t); }, [](double t, double) { return 0.022 * (1.0 - t); },
                 [=](double, double) { return head; });
            tube(m, 3, 4, [=](double t) { return dvec3(s * (0.025 + 0.03 * t), 1.1 + 0.12 * t, 0.66 - 0.06 * t * t); }, [](double t, double) { return 0.012 * (1.0 - 0.7 * t); },
                 [=](double, double) { return std::array<float, 4>{kAnimalHead, 1.0f, 0.72f, 0.38f + 100.0f}; });
        }
    }
    tube(m, 3, 4, [](double t) { return dvec3(0, 0.7 - 0.2 * t, -0.47 - 0.06 * t); }, [](double t, double) { return 0.025 * (1.0 - 0.6 * t); },
         [](double t, double) { return std::array<float, 4>{kAnimalTail, float(t), 0, 0}; });
    return m;
}

Mesh strider(int lod) {
    Mesh m;
    const int nt = lod == 0 ? 8 : 4, na = lod == 0 ? 10 : 6;
    tube(m, nt, na, [](double t) { return dvec3(0, 1.02 + 0.04 * std::sin(t * kPi), -0.34 + 0.7 * t); }, [](double t, double) { return 0.17 * std::sqrt(std::sin(kPi * std::clamp(t, 0.0, 1.0))) + 0.001; },
         fixed(kAnimalBody), 0.85);
    legs4(m, lod, 1.0, 0.22, -0.24, 0.08, 0.04);
    const std::array<float, 4> head{kAnimalHead, 1.0f, 1.08f, 0.28f};
    tube(m, lod == 0 ? 6 : 3, na, [](double t) { return dvec3(0, 1.08 + 0.58 * t, 0.28 + 0.12 * t - 0.04 * t * t); }, [](double t, double) { return 0.07 - 0.03 * t; },
         [=](double, double) { return head; });
    tube(m, lod == 0 ? 5 : 3, na, [](double t) { return dvec3(0, 1.7 - 0.05 * t, 0.36 + 0.24 * t); }, [](double t, double) { return 0.055 * std::sqrt(std::sin(kPi * std::clamp(t, 0.0, 1.0))) + 0.001; },
         [=](double, double) { return head; });
    if (lod == 0)
        for (int s = -1; s <= 1; s += 2)
            tube(m, 2, 4, [=](double t) { return dvec3(s * (0.03 + 0.04 * t), 1.74 + 0.06 * t, 0.4); }, [](double t, double) { return 0.018 * (1.0 - t); },
                 [=](double, double) { return head; });
    tube(m, 3, 4, [](double t) { return dvec3(0, 1.06 - 0.25 * t, -0.35 - 0.04 * t); }, [](double t, double) { return 0.02 * (1.0 - 0.5 * t); },
         [](double t, double) { return std::array<float, 4>{kAnimalTail, float(t), 0, 0}; });
    return m;
}

Mesh crawler(int lod) {
    Mesh m;
    const int nt = lod == 0 ? 6 : 3, na = lod == 0 ? 10 : 6;
    const double z[3] = {0.34, 0.0, -0.34}, r[3] = {0.13, 0.17, 0.15};
    for (int k = 0; k < 3; ++k)
        ellipsoid(m, dvec3(0, 0.36, z[k]), dvec3(r[k] * 1.1, r[k] * 0.8, r[k] * 1.25), nt, na, fixed(kAnimalBody));
    // Six legs, splayed, in two tripods.
    for (int k = 0; k < 6; ++k) {
        const double s = k % 2 == 0 ? -1.0 : 1.0, zz = z[k / 2], phase = ((k / 2) % 2 == 0) == (k % 2 == 0) ? 0.0 : kPi;
        const Path leg = [=](double t) {
            const double out = 0.1 + 0.4 * std::min(t * 1.6, 1.0), y = t < 0.6 ? 0.36 + 0.12 * std::sin(t / 0.6 * kPi * 0.5) : 0.48 * (1.0 - (t - 0.6) / 0.4);
            return dvec3(s * out, y + 0.01, zz + 0.05 * s * t);
        };
        tube(m, lod == 0 ? 6 : 3, 4, leg, [](double t, double) { return 0.03 * (1.0 - 0.6 * t); }, fixed(kAnimalLeg, float(phase), 0.36f, float(zz)));
    }
    const std::array<float, 4> head{kAnimalHead, 0.4f, 0.36f, 0.4f};
    ellipsoid(m, dvec3(0, 0.38, 0.52), dvec3(0.09, 0.07, 0.1), nt, na, [=](double, double) { return head; });
    if (lod == 0) {
        for (int s = -1; s <= 1; s += 2)
            tube(m, 4, 3, [=](double t) { return dvec3(s * 0.04 * (1 + 2 * t), 0.42 + 0.25 * t, 0.58 + 0.25 * t - 0.1 * t * t); }, [](double, double) { return 0.008; },
                 [=](double, double) { return head; });
        for (int k = 0; k < 5; ++k) ellipsoid(m, dvec3((k % 2 ? -1 : 1) * 0.06, 0.48 - 0.02 * (k % 2), 0.3 - k * 0.15), dvec3(0.03, 0.02, 0.03), 3, 5, fixed(kAnimalGlow));
    }
    return m;
}

Mesh bird(int lod) {
    Mesh m;
    const int na = lod == 0 ? 8 : 4;
    tube(m, lod == 0 ? 6 : 3, na, [](double t) { return dvec3(0, 0, -0.5 + t); }, [](double t, double) { return 0.13 * std::pow(std::sin(kPi * std::clamp(t * 0.9 + 0.05, 0.0, 1.0)), 0.7) + 0.001; },
         fixed(kAnimalBody), 0.9);
    ellipsoid(m, dvec3(0, 0.04, 0.48), dvec3(0.08, 0.08, 0.1), lod == 0 ? 4 : 2, na, fixed(kAnimalHead));
    if (lod == 0)
        tube(m, 1, 4, [](double t) { return dvec3(0, 0.03, 0.56 + 0.12 * t); }, [](double t, double) { return 0.025 * (1.0 - t); }, fixed(kAnimalHead, 0, 0, 1));
    // Wings: swept back, narrowing to the tip; they beat about the body's axis (the shader).
    for (int s = -1; s <= 1; s += 2) {
        const Path centre = [=](double t) { return dvec3(s * (0.06 + 1.05 * t), 0.02, 0.1 - 0.25 * t * t); };
        const Path side = [=](double t) { return dvec3(0, 0, 0.19 * (1.0 - 0.65 * t)); };
        ribbon(m, lod == 0 ? 5 : 2, centre, side, [=](double t, double) { return std::array<float, 4>{kAnimalWing, float(t), float(s), 0}; });
    }
    ribbon(m, 1, [](double t) { return dvec3(0, 0.0, -0.45 - 0.35 * t); }, [](double t) { return dvec3(0.06 + 0.12 * t, 0, 0); },
           [](double t, double) { return std::array<float, 4>{kAnimalTail, float(t), 0, 0}; });
    return m;
}

Mesh floater(int lod) {
    Mesh m;
    const int na = lod == 0 ? 10 : 5;
    tube(m, lod == 0 ? 6 : 3, na, [](double t) { return dvec3(0, 0, -0.5 + t); }, [](double t, double) { return 0.22 * std::sqrt(std::sin(kPi * std::clamp(t, 0.0, 1.0))) + 0.001; },
         fixed(kAnimalBody), 2.2);
    for (int s = -1; s <= 1; s += 2) {
        const Path centre = [=](double t) { return dvec3(s * (0.15 + 1.1 * t), 0.0, 0.05 - 0.35 * t * t); };
        const Path side = [=](double t) { return dvec3(0, 0, 0.42 * (1.0 - 0.8 * t)); };
        ribbon(m, lod == 0 ? 8 : 3, centre, side, [=](double t, double) { return std::array<float, 4>{kAnimalWing, float(t), float(s), 0}; });
        tube(m, lod == 0 ? 10 : 4, 3, [=](double t) { return dvec3(s * 0.08, -0.02, -0.45 - 1.6 * t); }, [](double t, double) { return 0.02 * (1.0 - 0.8 * t); },
             [](double t, double) { return std::array<float, 4>{kAnimalTail, float(t), 0, 0}; });
    }
    if (lod == 0)
        for (int k = 0; k < 8; ++k)
            ellipsoid(m, dvec3((k % 2 ? -1 : 1) * (0.25 + 0.1 * k), -0.03, 0.1 - 0.05 * k), dvec3(0.035, 0.02, 0.035), 3, 5, fixed(kAnimalGlow));
    return m;
}

Mesh fish(int lod) {
    Mesh m;
    const int na = lod == 0 ? 8 : 4;
    tube(m, lod == 0 ? 8 : 4, na, [](double t) { return dvec3(0, 0, 0.5 - t); },
         [](double t, double) { return 0.15 * std::pow(std::sin(kPi * std::clamp(t * 0.85 + 0.02, 0.0, 1.0)), 0.8) * (1.0 - 0.3 * t) + 0.001; },
         [](double t, double) { return std::array<float, 4>{kAnimalFish, float(t), 0, 0}; }, 0.5);
    ribbon(m, 1, [](double t) { return dvec3(0, 0, -0.42 - 0.3 * t); }, [](double t) { return dvec3(0, 0.05 + 0.14 * t, 0); },
           [](double t, double) { return std::array<float, 4>{kAnimalFish, float(1.0 + 0.3 * t), 1, 0}; });
    if (lod == 0)
        ribbon(m, 1, [](double t) { return dvec3(0, 0.12 + 0.06 * t, 0.1 - 0.25 * t); }, [](double t) { return dvec3(0, 0, 0.08 * (1.0 - t)); },
               [](double t, double) { return std::array<float, 4>{kAnimalFish, float(0.4 + 0.25 * t), 1, 0}; });
    return m;
}

float reach(const Mesh& m) {
    double r = 0;
    for (const WildVertex& v : m) r = std::max(r, std::sqrt(double(v.px) * v.px + double(v.py) * v.py + double(v.pz) * v.pz));
    return float(r);
}

}  // namespace

bool plantHasFarMesh(Species species) {
    switch (species) {
        case Species::Conifer:
        case Species::Palm:
        case Species::Cactus:
        case Species::Lantern:
        case Species::Spire:
        case Species::Parasol: return true;
        default: return false;
    }
}

std::vector<WildVertex> plantMesh(Species species, int lod, float& radius) {
    Mesh m;
    if (lod >= 2 && !plantHasFarMesh(species)) lod = 1;
    switch (species) {
        case Species::Conifer: m = conifer(lod); break;
        case Species::Palm: m = palm(lod); break;
        case Species::Cactus: m = cactus(lod); break;
        case Species::Succulent: m = succulent(lod); break;
        case Species::Grass: m = grass(lod, false, false); break;
        case Species::DryGrass: m = dryGrass(lod); break;
        case Species::Flowers: m = grass(lod, true, false); break;
        case Species::Reeds: m = reeds(lod); break;
        case Species::Fern: m = fern(lod); break;
        case Species::Lantern: m = lantern(lod); break;
        case Species::Spire: m = spire(lod); break;
        case Species::Parasol: m = parasol(lod); break;
        case Species::Tendril: m = tendril(lod); break;
        case Species::Glowcap: m = glowcap(lod); break;
        case Species::AlienGrass: m = grass(lod, false, true); break;
        default: break;   // read from files
    }
    radius = reach(m);
    return m;
}

std::vector<WildVertex> swardMesh(int lod) {
    Mesh m;
    Rng rng(0x5A4D);
    static const int kCount[kSwardLods] = {44, 18, 7};
    static const double kWidth[kSwardLods] = {0.010, 0.024, 0.058};   // each level about as dense to the eye
    static const int kSegments[kSwardLods] = {3, 2, 1};
    const int l = std::clamp(lod, 0, kSwardLods - 1);
    blades(m, rng, kCount[l], 0.6, 0.45, 1.0, kWidth[l], 0.45, kPlantBlade, kSegments[l]);
    return m;
}

std::vector<WildVertex> animalMesh(Creature kind, int lod, float& radius) {
    Mesh m;
    switch (kind) {
        case Creature::Grazer: m = grazer(lod); break;
        case Creature::Strider: m = strider(lod); break;
        case Creature::Bird: m = bird(lod); break;
        case Creature::Fish: m = fish(lod); break;
        case Creature::Crawler: m = crawler(lod); break;
        case Creature::Floater: m = floater(lod); break;
        default: break;
    }
    radius = reach(m);
    return m;
}

}  // namespace wx
