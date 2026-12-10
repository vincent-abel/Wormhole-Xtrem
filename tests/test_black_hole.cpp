// Tests for the sizes of black holes: Schwarzschild radius, Sagittarius A*, shadow, photon sphere,
// innermost stable orbit, the disc's light and the distances the ship keeps.
#include <cmath>
#include <cstdio>

#include "galaxy/black_hole.h"
#include "galaxy/galaxy.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

static bool near(double a, double b, double relative) { return std::abs(a - b) <= relative * std::abs(b); }

int main() {
    // r_s = 2GM/c^2: 2.95 km for the Sun, from G M_sun and c.
    const double c = 299792458.0;
    CHECK(near(schwarzschildRadiusKm(1.0), 2.0 * kSunGM / (c * c) / 1000.0, 1e-4));
    CHECK(near(schwarzschildRadiusKm(10.0), 29.53, 1e-3));
    CHECK(near(schwarzschildRadiusKm(kSgrAStarMass), 1.27e7, 0.01));

    // Photon sphere, shadow and innermost stable orbit, in Schwarzschild radii.
    CHECK(kPhotonSphereRs == 1.5);
    CHECK(near(kShadowRs, 1.5 * std::sqrt(3.0), 1e-12));
    CHECK(kIscoRs == 3.0);
    // From far away the shadow's angular radius is b_c / d; at the photon sphere it covers half the sky.
    CHECK(near(shadowAngle(1.0e6), kShadowRs / 1.0e6, 1e-5));
    CHECK(near(shadowAngle(kPhotonSphereRs + 1e-9), 0.5 * 3.14159265358979, 1e-4));
    CHECK(shadowAngle(20.0) > shadowAngle(100.0));
    CHECK(near(einsteinAngle(1000.0), std::sqrt(2.0 / 1000.0), 1e-12));

    // The thin disc is dark at its inner edge and hottest at 49/36 of it.
    CHECK(discFlux(kIscoRs) == 0.0);
    CHECK(discFlux(kDiscHottestRs) > discFlux(kDiscHottestRs * 0.97));
    CHECK(discFlux(kDiscHottestRs) > discFlux(kDiscHottestRs * 1.03));

    // The Milky Way's central hole is Sagittarius A*.
    {
        Galaxy milkyWay(42);
        CHECK(milkyWay.params().isMilkyWay);
        const StarId id{{kLevels - 1, 0, 0, 0}, 0};
        CHECK(milkyWay.isCentralBlackHole(id));
        const StarInfo hole = milkyWay.describe(id, Star{});
        CHECK(hole.cls == StarClass::BlackHole);
        CHECK(hole.mass == kSgrAStarMass);
        CHECK(near(hole.radius * kSolarRadiusKm, 1.27e7, 0.01));
    }

    // Stellar black holes weigh five to thirty suns, and their radius is their Schwarzschild radius.
    {
        int found = 0;
        for (uint32_t seed = 0; seed < 100000; ++seed) {
            const StarInfo s = describeStar(2, seed);
            if (s.cls != StarClass::BlackHole) continue;
            ++found;
            CHECK(s.mass >= kStellarHoleMinMass - 1e-9 && s.mass <= kStellarHoleMaxMass + 1e-9);
            CHECK(near(s.radius * kSolarRadiusKm, schwarzschildRadiusKm(s.mass), 1e-9));
        }
        CHECK(found > 100);
    }

    // Tides: harmless outside the horizon of Sagittarius A*, deadly far outside a stellar hole's disc.
    CHECK(tidalRadiusKm(kSgrAStarMass) < schwarzschildRadiusKm(kSgrAStarMass));
    CHECK(tidalRadiusKm(10.0) > 20.0 * kIscoRs * schwarzschildRadiusKm(10.0) / 3.0);
    // 2 G M L / r^3 equals the limit at the tidal radius.
    {
        const double r = tidalRadiusKm(10.0) * 1000.0;
        CHECK(near(2.0 * kSunGM * 10.0 * kTidalLengthM / (r * r * r), kTidalLimitMs2, 1e-9));
    }

    // Where the ship stops and is warned: outside the danger zone, which holds the innermost stable orbit.
    for (double mass : {5.0, 10.0, 30.0, 1.0e5, kSgrAStarMass, 1.0e9}) {
        for (uint64_t seed = 0; seed < 20; ++seed) {
            const BlackHoleModel m = blackHoleModel(mass, seed, mass > 1e4);
            CHECK(near(m.rsKm, schwarzschildRadiusKm(mass), 1e-12));
            CHECK(m.spin >= 0.0 && m.spin < 1.0);
            CHECK(near(m.discInner, 0.5 * kerrIsco(m.spin), 1e-12) && m.discInner <= kIscoRs);
            CHECK(m.discOuter > 30.0 && m.discOuter < 200.0);
            CHECK(m.dangerRs >= 2.0 * kIscoRs && m.dangerRs >= m.tidalRs);
            CHECK(m.closestRs > m.dangerRs);
            CHECK(m.arrivalRs >= m.closestRs && m.arrivalRs >= 20.0);
            // The same hole is always drawn the same.
            const BlackHoleModel again = blackHoleModel(mass, seed, mass > 1e4);
            CHECK(again.discOuter == m.discOuter && again.discTemp == m.discTemp && again.jets == m.jets && again.spin == m.spin);
        }
    }
    // Sagittarius A* is quiet, and the ship may come to 20 radii of it.
    {
        const BlackHoleModel sgr = blackHoleModel(kSgrAStarMass, 7, true, true);
        CHECK(!sgr.jets);
        CHECK(sgr.arrivalRs == 20.0);
        CHECK(sgr.dangerRs == 2.0 * kIscoRs);
        CHECK(sgr.spin >= 0.5 && sgr.spin <= 0.9);
        CHECK(blackHoleModel(kSgrAStarMass, 7, true, true).spin == sgr.spin);
    }

    // Kerr: horizon, circular orbits of light and innermost stable orbit against the spin (in M).
    CHECK(kerrHorizon(0.0) == 2.0 && near(kerrHorizon(1.0), 1.0, 1e-12));
    CHECK(near(kerrPhotonOrbit(0.0, true), 3.0, 1e-12) && near(kerrPhotonOrbit(0.0, false), 3.0, 1e-12));
    CHECK(near(kerrPhotonOrbit(1.0, true), 1.0, 1e-9) && near(kerrPhotonOrbit(1.0, false), 4.0, 1e-12));
    CHECK(near(kerrIsco(0.0), 6.0, 1e-12) && near(kerrIsco(1.0), 1.0, 1e-9) && near(kerrIsco(1.0, false), 9.0, 1e-12));
    CHECK(near(kerrIsco(0.5), 4.233, 1e-3) && near(kerrIsco(0.9), 2.321, 1e-3));
    for (double a = 0.05; a < 1.0; a += 0.1) {
        CHECK(kerrIsco(a) < kerrIsco(a - 0.05) && kerrIsco(a, false) > kerrIsco(a - 0.05, false));
        CHECK(kerrPhotonOrbit(a, true) < kerrPhotonOrbit(a - 0.05, true));
        CHECK(kerrHorizon(a) < kerrPhotonOrbit(a, true) && kerrPhotonOrbit(a, true) < kerrIsco(a));
        // The light circles at the photon orbit with Carter's constant 0: it stays in the equator.
        for (bool pro : {true, false}) {
            const double r = kerrPhotonOrbit(a, pro), L = kerrCriticalL(a, r);
            CHECK(std::abs(r * r * r * (4.0 * a * a - r * (r - 3.0) * (r - 3.0)) / (a * a * (r - 1.0) * (r - 1.0))) < 1e-6);
            CHECK(pro ? L > 0.0 : L < 0.0);
        }
    }

    // The shadow, by following rays at the step the lensing uses: from 100 M along the equator, the
    // edges are at the angular momenta of the two equatorial photon orbits (3 sqrt(3) M both ways
    // without spin), narrower on the side that turns towards the light; from the axis, a circle.
    {
        auto edge = [](double a, double side, const dvec3& from, const dvec3& across) {
            double lo = 0.0, hi = 0.2;
            const dvec3 in = normalize(-from);
            for (int i = 0; i < 40; ++i) {
                const double t = 0.5 * (lo + hi);
                const KerrRay k = kerrStart(a, 1.0, from, in * std::cos(t) + across * (side * std::sin(t)));
                (kerrCaptured(k, 0.05) ? lo : hi) = t;
            }
            return kerrStart(a, 1.0, from, in * std::cos(lo) + across * (side * std::sin(lo)));
        };
        const dvec3 equator{100.0, 0.0, 0.0}, along{0.0, 1.0, 0.0};
        CHECK(near(edge(0.0, 1.0, equator, along).L, kShadowRs * 2.0, 2e-4));
        CHECK(near(edge(0.0, -1.0, equator, along).L, -kShadowRs * 2.0, 2e-4));
        for (double a : {0.5, 0.9, 0.99}) {
            const double pro = edge(a, 1.0, equator, along).L, retro = edge(a, -1.0, equator, along).L;
            CHECK(near(pro, kerrCriticalL(a, kerrPhotonOrbit(a, true)), 2e-3));
            CHECK(near(retro, kerrCriticalL(a, kerrPhotonOrbit(a, false)), 2e-3));
            CHECK(pro < -retro);
            // From the axis the shadow is round, of radius sqrt(Q + a^2) at the photon orbit of L = 0.
            const KerrRay polar = edge(a, 1.0, {0.0, 1e-3, 100.0}, {1.0, 0.0, 0.0});
            double r = 3.0;
            for (int i = 0; i < 60; ++i) r -= (r * r * (3.0 - r) - a * a * (r + 1.0)) / (6.0 * r - 3.0 * r * r - a * a);
            const double q = r * r * r * (4.0 * a * a - r * (r - 3.0) * (r - 3.0)) / (a * a * (r - 1.0) * (r - 1.0));
            CHECK(near(std::sqrt(polar.Q + a * a), std::sqrt(q + a * a), 2e-3));
        }
    }

    // Without spin every plane is the same: a ray that goes over a pole (exactly, or nearly) leaves in
    // the direction of the same ray in the plane of the equator, turned the same way.
    for (double t : {0.06, 0.1, 0.3}) {
        for (double off : {0.0, 1e-6, 1e-3, 1e-2, 3e-2}) {
            const double side = std::hypot(off, std::sin(t));
            dvec3 flat, over;
            const bool flatIn = kerrCaptured(kerrStart(0.0, 1.0, {100.0, 0.0, 0.0}, normalize(dvec3{-std::cos(t), side, 0.0})), 0.05, &flat);
            const bool overIn = kerrCaptured(kerrStart(0.0, 1.0, {100.0, 0.0, 0.0}, normalize(dvec3{-std::cos(t), off, std::sin(t)})), 0.05, &over);
            CHECK(!flatIn && !overIn);
            CHECK(length(over - dvec3{flat.x, flat.y * off / side, flat.y * std::sin(t) / side}) < 2e-3);
        }
    }

    // A ray that goes close over a pole passes it at a distance from the axis that grows with its
    // angular momentum round it, smoothly from naught, with or without spin: where it crosses the plane
    // x = 0 beyond the hole, its y is in proportion to how far its start was turned off the plane x z.
    for (double a : {0.0, 0.9}) {
        double ratio = 0.0;
        for (double off : {1e-5, 1e-4, 1e-3, 3e-3, 1e-2, 3e-2}) {
            KerrRay k = kerrStart(a, 1.0, {100.0, 0.0, 0.0}, normalize(dvec3{-std::cos(0.3), off, std::sin(0.3)}));
            dvec3 p = kerrCartesian(k);
            double y = 0.0;
            for (int i = 0; i < 20000 && k.r < 400.0; ++i) {
                kerrStep(k, kerrStepSize(k, 0.05));
                const dvec3 q = kerrCartesian(k);
                if (p.x > 0.0 && q.x <= 0.0) {
                    y = p.y + (q.y - p.y) * p.x / (p.x - q.x);
                    break;
                }
                p = q;
            }
            if (ratio == 0.0) ratio = y / off;
            CHECK(y > 0.0 && near(y / off, ratio, 0.02));
        }
    }

    if (failures == 0) std::printf("black_hole: all tests passed\n");
    return failures == 0 ? 0 : 1;
}
