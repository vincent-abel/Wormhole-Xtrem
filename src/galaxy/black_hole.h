// The sizes of a black hole that does not turn (Schwarzschild), of the light round it and of the disc of
// gas that falls into it, and the distances the ship keeps from it. A hole that turns (Kerr) is drawn
// with its own shadow and the inner edge of its disc (see kerr.h); the distances the ship keeps are
// those of a hole that does not turn, which are the larger. Lengths are in Schwarzschild radii
// (r_s = 2GM/c^2, the radius of the horizon) unless the name says km.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/hash.h"
#include "galaxy/kerr.h"

namespace wx {

constexpr double kSchwarzschildKmPerSolarMass = 2.95325;   // 2 G M_sun / c^2
// Sagittarius A*, at the centre of the Milky Way: 4.3 million suns (orbits of the stars round it).
constexpr double kSgrAStarMass = 4.3e6;
// Stellar black holes weigh from five to thirty suns.
constexpr double kStellarHoleMinMass = 5.0, kStellarHoleMaxMass = 30.0;

// Light can circle the hole on the photon sphere, at one and a half radii. The rays that come closer
// than 3 sqrt(3) / 2 radii to its centre (their impact parameter) fall in: from far away, the hole's
// shadow is that wide, two and a half times its horizon. Gas orbits no closer than three radii, the
// innermost stable circular orbit, where the accretion disc ends.
constexpr double kPhotonSphereRs = 1.5;
constexpr double kShadowRs = 2.598076211353316;
constexpr double kIscoRs = 3.0;
// How much stretching the ship's hull and crew take: the difference of the pull over two metres.
constexpr double kTidalLimitMs2 = 1000.0, kTidalLengthM = 2.0;
constexpr double kSunGM = 1.32712440018e20;                 // m^3 / s^2

inline double schwarzschildRadiusKm(double solarMasses) { return kSchwarzschildKmPerSolarMass * solarMasses; }

// Angular radius of the shadow for an observer at rest `distRs` from the centre (outside the photon
// sphere): sin(angle) = b_c sqrt(1 - 1/d) / d. Far away it is just b_c / d.
inline double shadowAngle(double distRs) {
    if (distRs <= kPhotonSphereRs) return 3.14159265358979;   // inside, the shadow covers more than half the sky
    return std::asin(std::min(1.0, kShadowRs * std::sqrt(1.0 - 1.0 / distRs) / distRs));
}

// Angular radius of the Einstein ring of a star far behind the hole, seen from `distRs`: sqrt(2 r_s / d).
inline double einsteinAngle(double distRs) { return std::sqrt(2.0 / std::max(distRs, 1.0)); }

// Distance from the centre, in km, where the difference of the pull over kTidalLengthM reaches
// kTidalLimitMs2: 2 G M L / r^3 = a. Huge holes are gentle: for Sagittarius A* it lies deep inside the
// horizon; a stellar hole tears a ship apart far outside its disc.
inline double tidalRadiusKm(double solarMasses) {
    return std::cbrt(2.0 * kSunGM * solarMasses * kTidalLengthM / kTidalLimitMs2) / 1000.0;
}

// What is drawn and how close the ship may come, for one hole.
struct BlackHoleModel {
    double mass = 10.0;       // solar masses
    double rsKm = 0.0;        // Schwarzschild radius
    double discInner = kIscoRs, discOuter = 60.0;   // edges of the accretion disc, in r_s
    double discTemp = 9000.0; // temperature of its hottest ring, in kelvin, as it is drawn
    double spin = 0.0;        // a = J / (M c), 0 to 1; the disc turns the same way, in the plane of its equator
    bool jets = false;        // an active hole blows two jets along the axis of its disc
    double tidalRs = 0.0;     // where the stretching becomes too much (see tidalRadiusKm)
    double dangerRs = 6.0;    // inside: the warning sounds and the hole pulls the ship in
    double arrivalRs = 20.0;  // a jump to the hole ends here
    double closestRs = 7.5;   // further jumps come closer, but no closer than this
};

// The light from the inner edge of the disc to the outer one: the thin disc of Shakura, Sunyaev,
// Novikov and Thorne radiates F(r) ~ (1 - sqrt(r_in / r)) / r^3, hottest at 49/36 of its inner edge.
inline double discFlux(double r, double inner = kIscoRs) {
    if (r <= inner) return 0.0;
    return (1.0 - std::sqrt(inner / r)) / (r * r * r);
}
constexpr double kDiscHottestRs = kIscoRs * 49.0 / 36.0;

// Every hole of the same mass and seed is drawn the same. `supermassive`: at the centre of a galaxy.
// `quiet`: never active (Sagittarius A* starves).
inline BlackHoleModel blackHoleModel(double solarMasses, uint64_t seed, bool supermassive, bool quiet = false) {
    Rng rng(hashCombine(seed, 0x424C4B48ull));
    BlackHoleModel m;
    m.mass = solarMasses;
    m.rsKm = schwarzschildRadiusKm(solarMasses);
    m.discInner = kIscoRs;
    // The discs are cut where they would only be a faint red mist: a few tens to a hundred and more radii.
    m.discOuter = supermassive ? rng.range(70.0, 140.0) : rng.range(35.0, 80.0);
    // Supermassive discs are cooler than the small ones of X-ray binaries; both are drawn in the light
    // the eye sees, from orange to blue-white.
    m.discTemp = supermassive ? rng.range(5500.0, 8000.0) : rng.range(7500.0, 12000.0);
    m.jets = !quiet && rng.uniform() < (supermassive ? 0.35 : 0.25);
    // Holes turn: Sagittarius A* moderately (its spin is not well measured, a half to nine tenths), the
    // others anything up to nearly the fastest a hole can turn. Drawn apart, so the rest stays the same.
    Rng spinRng(hashCombine(seed, 0x5350494Eull));
    m.spin = quiet ? spinRng.range(0.5, 0.9) : spinRng.range(supermassive ? 0.3 : 0.0, 0.95);
    // The disc ends at the innermost stable orbit, closer in round a hole that turns.
    m.discInner = kerrIsco(m.spin) * 0.5;
    m.tidalRs = tidalRadiusKm(solarMasses) / m.rsKm;
    m.dangerRs = std::max(2.0 * kIscoRs, m.tidalRs);
    m.arrivalRs = std::max(20.0, 1.5 * m.dangerRs);
    m.closestRs = 1.25 * m.dangerRs;
    return m;
}

}  // namespace wx
