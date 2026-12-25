#include "galaxy/system.h"

#include <algorithm>
#include <cmath>

#include "core/hash.h"
#include "galaxy/real_stars.h"
#include "galaxy/spin.h"

namespace wx {

namespace {

constexpr double kSolarRadiusAu = 0.00465047;

int maxPlanets(StarClass c) {
    switch (c) {
        case StarClass::M: return 7;
        case StarClass::K:
        case StarClass::G:
        case StarClass::F: return 10;
        case StarClass::A: return 7;
        case StarClass::KGiant:
        case StarClass::MGiant: return 5;
        case StarClass::WhiteDwarf:
        case StarClass::BlackHole: return 3;
        default: return 4;
    }
}

PlanetType pickType(Rng& rng, double orbitAu, double frostLine, double tempK) {
    double u = rng.uniform();
    if (orbitAu > frostLine) {
        if (u < 0.45) return PlanetType::GasGiant;
        if (u < 0.75) return PlanetType::IceGiant;
        return PlanetType::Ice;
    }
    if (u < 0.05) return PlanetType::GasGiant;   // migrated "hot Jupiter"
    u = rng.uniform();
    if (tempK > 700) return u < 0.7 ? PlanetType::Lava : PlanetType::Barren;
    if (tempK > 330) return u < 0.5 ? PlanetType::Desert : PlanetType::Barren;
    if (tempK > 230) {
        if (u < 0.35) return PlanetType::Terran;
        if (u < 0.55) return PlanetType::Ocean;
        if (u < 0.80) return PlanetType::Desert;
        return PlanetType::Barren;
    }
    if (u < 0.5) return PlanetType::Barren;
    return u < 0.8 ? PlanetType::Ice : PlanetType::Desert;
}

}  // namespace

const char* planetTypeName(PlanetType t) {
    switch (t) {
        case PlanetType::Lava: return "Lava world";
        case PlanetType::Barren: return "Barren rock";
        case PlanetType::Desert: return "Desert world";
        case PlanetType::Terran: return "Terran world";
        case PlanetType::Ocean: return "Ocean world";
        case PlanetType::Ice: return "Ice world";
        case PlanetType::GasGiant: return "Gas giant";
        case PlanetType::IceGiant: return "Ice giant";
    }
    return "Unknown";
}

StarSystem generateSystem(const Galaxy& galaxy, const StarId& id, const Star& star, bool withWormhole) {
    StarSystem sys;
    if (galaxy.params().isMilkyWay && buildRealSystem(galaxy, id, star, sys)) {
        if (withWormhole) {
            sys.wormhole = orbitalWormholeOf(galaxy, id, star);
            if (!sys.wormhole) sys.wormhole = cityOrbitalWormholeOf(galaxy, id, sys.planets);
        }
        return sys;
    }
    sys.id = id;
    sys.name = galaxy.starName(id);
    sys.star = galaxy.describe(id, star);
    sys.starPos = Galaxy::starPosition(id.cell, star);

    Rng rng(hashCombine(galaxy.seed(), CellKeyHash{}(id.cell), uint64_t(id.index), 0x504C414Eull));
    const double lum = sys.star.lum;
    double u = rng.uniform();
    int count = int((maxPlanets(sys.star.cls) + 1) * u * std::sqrt(u));
    count = std::min(count, maxPlanets(sys.star.cls));
    if (galaxy.isCentralBlackHole(id)) count = 0;   // nothing survives next to the supermassive hole

    const double frostLine = 2.7 * std::sqrt(lum);
    // The innermost planet can be close enough to its star to be molten.
    double orbit = std::max((0.05 + 0.4 * rng.uniform()) * std::pow(lum, 0.4), sys.star.radius * kSolarRadiusAu * 4.0);
    orbit = std::max(orbit, 0.02);
    // Around a black hole, planets only exist far outside the accretion disk.
    if (sys.star.cls == StarClass::BlackHole) orbit = std::max(orbit, rng.range(0.3, 2.0));
    for (int i = 0; i < count; ++i) {
        if (i > 0) orbit *= 1.4 + 0.7 * rng.uniform();
        Planet p;
        p.index = i;
        p.seed = hashCombine(galaxy.seed(), CellKeyHash{}(id.cell), uint64_t(id.index), uint64_t(i) + 1);
        p.name = sys.name + " " + char('b' + i);
        p.orbitAu = orbit;
        p.tempK = 278.0 * std::pow(lum, 0.25) / std::sqrt(orbit);
        p.type = pickType(rng, orbit, frostLine, p.tempK);
        switch (p.type) {
            case PlanetType::GasGiant:
                p.radiusKm = rng.range(35000, 80000);
                p.massEarth = 318.0 * std::pow(p.radiusKm / 69911.0, 1.3) * rng.range(0.6, 2.5);
                p.moons = rng.rangeInt(4, 80);
                break;
            case PlanetType::IceGiant:
                p.radiusKm = rng.range(18000, 30000);
                p.massEarth = rng.range(8, 25);
                p.moons = rng.rangeInt(2, 30);
                break;
            case PlanetType::Terran:
            case PlanetType::Ocean:
                p.radiusKm = rng.range(4500, 8500);
                p.massEarth = std::pow(p.radiusKm / 6371.0, 3.7);
                p.moons = int(4 * rng.uniform() * rng.uniform());
                break;
            case PlanetType::Ice:
                p.radiusKm = rng.range(1500, 6000);
                p.massEarth = 0.6 * std::pow(p.radiusKm / 6371.0, 3.5);
                p.moons = int(3 * rng.uniform() * rng.uniform());
                break;
            default:
                p.radiusKm = rng.range(2000, 9000);
                p.massEarth = std::pow(p.radiusKm / 6371.0, 3.7);
                p.moons = int(3 * rng.uniform() * rng.uniform());
                break;
        }
        double rEarth = p.radiusKm / 6371.0;
        p.gravity = p.massEarth / (rEarth * rEarth);
        p.periodDays = 365.25 * std::sqrt(orbit * orbit * orbit / sys.star.mass);
        p.dayHours = rng.range(6, 60);
        switch (p.type) {
            case PlanetType::Barren: p.atmosphere = false; break;
            case PlanetType::Desert: p.atmosphere = rng.uniform() < 0.7; break;
            case PlanetType::Lava: p.atmosphere = rng.uniform() < 0.5; break;
            case PlanetType::Ice: p.atmosphere = rng.uniform() < 0.4; break;
            default: p.atmosphere = true; break;
        }
        double phase = rng.range(0, 2 * kPi);
        double inclination = rng.range(-0.05, 0.05);
        double a = orbit * kAuKm;
        p.posKm = {a * std::cos(phase), a * std::sin(inclination) * std::sin(phase), a * std::sin(phase)};
        assignAxisAndRings(p);
        assignSpin(p);
        sys.planets.push_back(p);
    }
    // The gate network: one gate per 64-light-year cell, on a world of the cell's first star. Its
    // builders chose the most hospitable ground they could land on: a terran world before an ocean
    // one, then any world with air, then bare rock; the inner one of two equals.
    if (id.cell.level == 1 && id.index == 0) {
        Planet* best = nullptr;
        int bestScore = 0;
        for (Planet& p : sys.planets) {
            if (!isLandable(p.type)) continue;
            const bool harsh = p.type == PlanetType::Lava || p.type == PlanetType::Barren;
            const int score = p.type == PlanetType::Terran ? 5 : p.type == PlanetType::Ocean ? 4 : (p.atmosphere && !harsh) ? 3 : p.atmosphere ? 2 : 1;
            if (score > bestScore) { bestScore = score; best = &p; }
        }
        if (best) {
            best->gate = true;
            best->city = best->atmosphere && best->type != PlanetType::Lava && best->type != PlanetType::Barren;
            // The builders also wanted days and nights at their gate: no world that lies on its side.
            capObliquity(*best, kGateWorldMaxTiltRad);
        }
    }
    if (withWormhole) {
        sys.wormhole = orbitalWormholeOf(galaxy, id, star);
        if (!sys.wormhole) sys.wormhole = cityOrbitalWormholeOf(galaxy, id, sys.planets);
    }
    return sys;
}

}  // namespace wx
