// Planetary rings: the tilt of giants, which of them have rings, and the radial profile of the rings.
#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "galaxy/system.h"

namespace wx {

namespace {

// A band of material between two distances (planet radii), with soft edges.
struct Band {
    double a, b, tau, soft;
    float color[3];
};
// A gap cleared by a small moon: the optical depth is multiplied by (1 - depth) inside it.
struct Gap {
    double center, width, depth;
};
struct Profile {
    std::vector<Band> bands;
    std::vector<Gap> gaps;
    double noiseAmp = 0, noiseScale = 0.01;   // relative variation of the depth, and its typical size in radii
    uint64_t seed = 0;
};

double smoothstep(double e0, double e1, double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
double box(double x, double a, double b, double soft) {
    return smoothstep(a - soft, a + soft, x) * (1.0 - smoothstep(b - soft, b + soft, x));
}
// Smooth 1D value noise in [-1, 1].
double noise1(uint64_t seed, double x) {
    const double f = std::floor(x);
    const double t = x - f;
    const auto lattice = [&](double i) { return double(mix64(seed ^ uint64_t(int64_t(i)) * 0x9E3779B97F4A7C15ull) >> 11) * (2.0 / 9007199254740992.0) - 1.0; };
    const double s = t * t * (3.0 - 2.0 * t);
    return lattice(f) * (1.0 - s) + lattice(f + 1.0) * s;
}
double fbm1(uint64_t seed, double x) {
    double sum = 0.0, amp = 0.5;
    for (int i = 0; i < 4; ++i) {
        sum += amp * noise1(seed + uint64_t(i), x);
        x *= 2.17;
        amp *= 0.5;
    }
    return sum;
}

Band band(double a, double b, double tau, double soft, float r, float g, float bl) { return {a, b, tau, soft, {r, g, bl}}; }

Profile saturnProfile() {
    Profile p;
    const float c[3] = {0.52f, 0.47f, 0.42f}, bRing[3] = {0.84f, 0.74f, 0.60f}, cas[3] = {0.50f, 0.47f, 0.44f}, aRing[3] = {0.78f, 0.72f, 0.64f};
    p.bands = {
        band(1.239, 1.527, 0.09, 0.002, c[0], c[1], c[2]),               // C ring
        band(1.527, 1.640, 1.2, 0.002, bRing[0], bRing[1], bRing[2]),    // B ring, inner part
        band(1.640, 1.905, 2.6, 0.004, bRing[0], bRing[1], bRing[2]),    // B ring core
        band(1.905, 1.951, 1.7, 0.002, bRing[0], bRing[1], bRing[2]),
        band(1.960, 2.027, 0.12, 0.002, cas[0], cas[1], cas[2]),         // Cassini division
        band(2.027, 2.214, 0.65, 0.002, aRing[0], aRing[1], aRing[2]),   // A ring
        band(2.214, 2.269, 0.45, 0.002, aRing[0], aRing[1], aRing[2]),
    };
    p.gaps = {{1.290, 0.0017, 0.9}, {1.452, 0.0045, 0.95}, {2.214, 0.0054, 1.0}, {2.265, 0.0012, 1.0}};
    p.noiseAmp = 0.35;
    p.noiseScale = 0.006;
    p.seed = 0x53415455524E00ull;
    return p;
}

Profile uranusProfile() {
    Profile p;
    const float k = 0.27f;
    // The narrow rings, from 6 outwards to epsilon: distance, width, optical depth.
    const double rings[][3] = {{1.637, 0.0004, 0.3}, {1.652, 0.0005, 0.5}, {1.666, 0.0005, 0.4}, {1.750, 0.0012, 0.4}, {1.786, 0.0015, 0.3},
                               {1.852, 0.0008, 0.2}, {1.864, 0.0006, 1.0}, {1.900, 0.0008, 0.5}, {1.960, 0.0003, 0.1}, {2.000, 0.0030, 1.0}};
    p.bands.push_back(band(1.62, 2.01, 0.001, 0.01, k, k, k * 1.04f));
    for (const auto& r : rings) p.bands.push_back(band(r[0] - r[1] * 0.5, r[0] + r[1] * 0.5, r[2], r[1] * 0.25, k, k, k * 1.04f));
    p.noiseAmp = 0.1;
    p.seed = 0x5552414E5553ull;
    return p;
}

Profile jupiterProfile() {
    Profile p;
    p.bands = {band(1.40, 1.71, 0.3, 0.05, 0.62f, 0.52f, 0.44f), band(1.72, 1.806, 1.0, 0.006, 0.62f, 0.52f, 0.44f)};
    p.noiseAmp = 0.1;
    p.seed = 0x4A5550495445ull;
    return p;
}

Profile neptuneProfile() {
    Profile p;
    const float c[3] = {0.38f, 0.34f, 0.32f};
    p.bands = {band(1.69, 1.74, 0.3, 0.01, c[0], c[1], c[2]), band(2.146, 2.150, 1.0, 0.001, c[0], c[1], c[2]),
               band(2.15, 2.38, 0.15, 0.02, c[0], c[1], c[2]), band(2.308, 2.312, 0.5, 0.001, c[0], c[1], c[2]),
               band(2.538, 2.542, 1.0, 0.001, c[0], c[1], c[2])};
    p.noiseAmp = 0.1;
    p.seed = 0x4E455054554Eull;
    return p;
}

Profile generatedProfile(const PlanetRings& r) {
    Profile p;
    Rng rng(r.seed);
    p.seed = rng.next();
    const double in = r.innerRadii, out = r.outerRadii, span = out - in;
    auto tint = [&](float out3[3], double amount) {
        for (int i = 0; i < 3; ++i) out3[i] = std::clamp(float(r.color[i] * (1.0 + rng.range(-amount, amount))), 0.0f, 1.0f);
    };
    switch (r.style) {
        case RingStyle::Icy: {
            // A few broad bands side by side, the innermost often thin, cut by a gap or three.
            const int count = rng.rangeInt(2, 4);
            std::vector<double> cuts = {in, out};
            for (int i = 1; i < count; ++i) cuts.push_back(in + span * rng.range(0.15, 0.85));
            std::sort(cuts.begin(), cuts.end());
            for (int i = 0; i < count; ++i) {
                Band b{cuts[size_t(i)], cuts[size_t(i) + 1], rng.range(0.15, 1.0), span * 0.003, {}};
                if (i == 0 && rng.uniform() < 0.6) b.tau *= 0.15;
                tint(b.color, i == 0 ? 0.25 : 0.10);
                p.bands.push_back(b);
            }
            const int gaps = rng.rangeInt(1, 3);
            for (int i = 0; i < gaps; ++i) p.gaps.push_back({in + span * rng.range(0.25, 0.95), span * rng.range(0.004, 0.05), rng.range(0.7, 1.0)});
            p.noiseAmp = rng.range(0.2, 0.45);
            p.noiseScale = span * rng.range(0.004, 0.012);
            break;
        }
        case RingStyle::Dusty: {
            const int count = rng.rangeInt(1, 3);
            for (int i = 0; i < count; ++i) {
                const double w = span * rng.range(0.2, 0.7), c = in + w * 0.5 + (span - w) * rng.uniform();
                Band b{c - w * 0.5, c + w * 0.5, rng.range(0.4, 1.0), w * 0.3, {}};
                tint(b.color, 0.1);
                p.bands.push_back(b);
            }
            p.noiseAmp = 0.15;
            p.noiseScale = span * 0.03;
            break;
        }
        case RingStyle::Narrow:
        default: {
            Band dust{in, out, 0.01, span * 0.05, {}};
            tint(dust.color, 0.0);
            p.bands.push_back(dust);
            const int count = rng.rangeInt(4, 10);
            for (int i = 0; i < count; ++i) {
                const double w = span * rng.range(0.002, 0.012), c = in + w + (span - 2.0 * w) * rng.uniform();
                Band b{c - w * 0.5, c + w * 0.5, rng.range(0.3, 1.0), w * 0.25, {}};
                tint(b.color, 0.1);
                p.bands.push_back(b);
            }
            p.noiseAmp = 0.1;
            p.noiseScale = span * 0.01;
            break;
        }
    }
    return p;
}

Profile profileOf(const PlanetRings& r) {
    switch (r.style) {
        case RingStyle::Saturn: return saturnProfile();
        case RingStyle::Uranus: return uranusProfile();
        case RingStyle::Jupiter: return jupiterProfile();
        case RingStyle::Neptune: return neptuneProfile();
        default: return generatedProfile(r);
    }
}

}  // namespace

dvec3 tiltedAxis(double obliquity, double azimuth) {
    const double s = std::sin(obliquity);
    return {s * std::cos(azimuth), std::cos(obliquity), s * std::sin(azimuth)};
}

double planetObliquity(const Planet& p) { return std::acos(std::clamp(p.axis.y, -1.0, 1.0)); }

std::vector<float> ringProfile(const PlanetRings& rings, int samples) {
    std::vector<float> out(size_t(std::max(samples, 0)) * 4, 0.0f);
    if (!rings.present() || samples <= 0) return out;
    const Profile prof = profileOf(rings);
    const double in = rings.innerRadii, span = rings.outerRadii - rings.innerRadii;
    for (int i = 0; i < samples; ++i) {
        const double x = in + span * (i + 0.5) / samples;
        double tau = 0.0, col[3] = {0, 0, 0};
        for (const Band& b : prof.bands) {
            const double t = b.tau * box(x, b.a, b.b, b.soft);
            tau += t;
            for (int k = 0; k < 3; ++k) col[k] += t * b.color[k];
        }
        if (tau > 0.0) {
            for (double& c : col) c /= tau;
        } else {
            for (int k = 0; k < 3; ++k) col[k] = rings.color[k];
        }
        for (const Gap& g : prof.gaps) tau *= 1.0 - g.depth * box(x, g.center - g.width * 0.5, g.center + g.width * 0.5, g.width * 0.15);
        if (prof.noiseAmp > 0.0) {
            const double n = fbm1(prof.seed, x / prof.noiseScale);
            tau *= std::max(1.0 + prof.noiseAmp * 2.0 * n, 0.05);
            const double shade = 1.0 + 0.12 * fbm1(prof.seed + 17, x / (prof.noiseScale * 4.0));
            for (double& c : col) c *= shade;
        }
        float* o = &out[size_t(i) * 4];
        for (int k = 0; k < 3; ++k) o[k] = float(std::clamp(col[k], 0.0, 1.0));
        o[3] = float(tau * rings.opacity);
    }
    return out;
}

void assignAxisAndRings(Planet& p) {
    if (isLandable(p.type)) return;
    Rng rng(hashCombine(p.seed, 0x52494E4753ull));
    // Most giants stand nearly upright; a few were knocked over long ago.
    const double obliquity = rng.uniform() < 0.85 ? rng.range(0.0, 0.55) : rng.range(0.55, 1.75);
    p.axis = tiltedAxis(obliquity, rng.range(0.0, 2.0 * kPi));
    // Ice rings only last in the cold; a warm giant can still keep a thin ring of dust.
    const bool cold = p.tempK < 200.0;
    const bool gas = p.type == PlanetType::GasGiant;
    if (rng.uniform() >= (cold ? (gas ? 0.40 : 0.36) : 0.15)) return;
    PlanetRings& r = p.rings;
    r.seed = rng.next();
    const double s = rng.uniform();
    r.style = !cold ? RingStyle::Dusty : gas ? (s < 0.55 ? RingStyle::Icy : s < 0.8 ? RingStyle::Dusty : RingStyle::Narrow)
                                             : (s < 0.25 ? RingStyle::Icy : s < 0.55 ? RingStyle::Dusty : RingStyle::Narrow);
    auto setColor = [&](double cr, double cg, double cb, double vary) {
        const double v = rng.range(-vary, vary), warm = rng.range(-vary, vary);
        r.color[0] = float(std::clamp(cr * (1.0 + v + warm), 0.0, 1.0));
        r.color[1] = float(std::clamp(cg * (1.0 + v), 0.0, 1.0));
        r.color[2] = float(std::clamp(cb * (1.0 + v - warm), 0.0, 1.0));
    };
    switch (r.style) {
        case RingStyle::Icy:
            r.innerRadii = rng.range(1.15, 1.5);
            r.outerRadii = r.innerRadii + rng.range(0.6, 1.3);
            r.opacity = rng.range(0.6, 2.5);
            r.forward = rng.range(0.05, 0.25);
            setColor(0.84, 0.78, 0.68, 0.12);
            break;
        case RingStyle::Dusty:
            r.innerRadii = rng.range(1.3, 2.0);
            r.outerRadii = r.innerRadii + rng.range(0.3, 1.2);
            r.opacity = rng.range(0.03, 0.15);
            r.forward = rng.range(0.7, 0.95);
            setColor(0.64, 0.52, 0.42, 0.15);
            break;
        default:
            r.innerRadii = rng.range(1.5, 1.9);
            r.outerRadii = r.innerRadii + rng.range(0.25, 0.6);
            r.opacity = rng.range(0.3, 1.5);
            r.forward = rng.range(0.2, 0.4);
            setColor(0.30, 0.29, 0.28, 0.15);
            break;
    }
}

RingPlace ringPlace(const Planet& planet, const dvec3& relKm) {
    const dvec3 axis = planetAxis(planet);
    const double height = dot(relKm, axis);
    return {length(relKm - axis * height) / planet.radiusKm, height};
}

const RingRockTier& ringRockTier(int tier) {
    // Pebbles and gravel near the ship, boulders further out, house-sized blocks to a couple of km.
    static const RingRockTier tiers[kRingRockTiers] = {
        {1.5, 0.01, 0.25, 30.0, 48, 3},
        {12.0, 0.25, 3.0, 260.0, 48, 3},
        {100.0, 3.0, 40.0, 2200.0, 48, 2},
    };
    return tiers[std::clamp(tier, 0, kRingRockTiers - 1)];
}

double ringSlabHalfM(const PlanetRings& rings) {
    // Saturn's main rings are some ten metres thick; the narrow and dusty ones are puffier.
    return rings.style == RingStyle::Saturn ? 20.0 : rings.style == RingStyle::Dusty ? 60.0 : 35.0;
}

double ringRockFill(const PlanetRings& rings, double tau) {
    if (!(tau > 0.0)) return 0.0;
    return (1.0 - std::exp(-1.5 * tau)) * (1.0 - 0.85 * std::clamp(rings.forward, 0.0, 1.0));
}

bool nearRingRocks(const Planet& planet, const RingPlace& place) {
    if (!planet.rings.present()) return false;
    const RingRockTier& widest = ringRockTier(kRingRockTiers - 1);
    const double reachKm = (widest.rangeM + ringSlabHalfM(planet.rings) + widest.maxSizeM) / 1000.0;
    const double reachRadii = reachKm / planet.radiusKm;
    return std::fabs(place.heightKm) < reachKm && place.radiusRadii > planet.rings.innerRadii - reachRadii &&
           place.radiusRadii < planet.rings.outerRadii + reachRadii;
}

}  // namespace wx
