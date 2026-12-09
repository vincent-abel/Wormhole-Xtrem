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
            CHECK(m.discInner == kIscoRs);
            CHECK(m.discOuter > 30.0 && m.discOuter < 200.0);
            CHECK(m.dangerRs >= 2.0 * kIscoRs && m.dangerRs >= m.tidalRs);
            CHECK(m.closestRs > m.dangerRs);
            CHECK(m.arrivalRs >= m.closestRs && m.arrivalRs >= 20.0);
            // The same hole is always drawn the same.
            const BlackHoleModel again = blackHoleModel(mass, seed, mass > 1e4);
            CHECK(again.discOuter == m.discOuter && again.discTemp == m.discTemp && again.jets == m.jets);
        }
    }
    // Sagittarius A* is quiet, and the ship may come to 20 radii of it.
    {
        const BlackHoleModel sgr = blackHoleModel(kSgrAStarMass, 7, true, true);
        CHECK(!sgr.jets);
        CHECK(sgr.arrivalRs == 20.0);
        CHECK(sgr.dangerRs == 2.0 * kIscoRs);
    }

    if (failures == 0) std::printf("black_hole: all tests passed\n");
    return failures == 0 ? 0 : 1;
}
