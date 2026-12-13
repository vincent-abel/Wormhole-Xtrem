#include "planet/civilization.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/hash.h"
#include "core/math.h"

namespace wx {

namespace {

void fillSignalsAndGlow(const Planet& planet, CivilizationProfile& prof) {
    const bool bioWorld = planet.type == PlanetType::Terran || planet.type == PlanetType::Ocean;
    prof.signal.biosphere = bioWorld ? 0.75f : (planet.atmosphere ? 0.15f : 0.0f);
    prof.signal.gravitic = planet.gate ? 0.70f : 0.0f;
    prof.lightPollution = 0.0f;
    prof.skyGlowRgb[0] = prof.skyGlowRgb[1] = prof.skyGlowRgb[2] = 0.0f;

    if (prof.state == SettlementState::Wild || prof.state == SettlementState::Ruins) {
        prof.signal.em = 0.0f;
        prof.signal.thermal = (planet.type == PlanetType::Lava) ? 0.55f : 0.0f;
        prof.signal.signatureRadius = (prof.state == SettlementState::Ruins) ? 0.6f : 1.0f;
        return;
    }

    const bool metro = (prof.state == SettlementState::Metropolis);
    switch (prof.era) {
        case CivilizationEra::None:
            break;
        case CivilizationEra::Prehistoric:
            prof.signal.biosphere = std::max(prof.signal.biosphere, 0.85f);
            prof.signal.thermal = 0.06f;
            prof.signal.em = 0.0f;
            prof.signal.signatureRadius = 0.75f;
            break;
        case CivilizationEra::Medieval:
            prof.signal.biosphere = std::max(prof.signal.biosphere, 0.70f);
            prof.signal.thermal = metro ? 0.30f : 0.16f;
            prof.signal.em = 0.0f;
            prof.signal.signatureRadius = metro ? 0.90f : 0.65f;
            prof.lightPollution = metro ? 0.14f : 0.06f;
            prof.skyGlowRgb[0] = 0.95f;
            prof.skyGlowRgb[1] = 0.58f;
            prof.skyGlowRgb[2] = 0.22f;
            break;
        case CivilizationEra::Industrial:
            prof.signal.thermal = metro ? 0.95f : 0.65f;
            prof.signal.em = metro ? 0.42f : 0.20f;
            prof.signal.signatureRadius = metro ? 1.15f : 0.85f;
            prof.lightPollution = metro ? 0.78f : 0.48f;
            prof.skyGlowRgb[0] = 0.98f;
            prof.skyGlowRgb[1] = 0.52f;
            prof.skyGlowRgb[2] = 0.16f;
            break;
        case CivilizationEra::SciFi:
            prof.signal.em = metro ? 0.96f : 0.80f;
            prof.signal.thermal = metro ? 0.55f : 0.35f;
            prof.signal.gravitic = std::max(prof.signal.gravitic, metro ? 0.85f : 0.65f);
            prof.signal.signatureRadius = metro ? 1.30f : 1.00f;
            prof.lightPollution = metro ? 0.92f : 0.54f;
            prof.skyGlowRgb[0] = 0.42f;
            prof.skyGlowRgb[1] = 0.60f;
            prof.skyGlowRgb[2] = 0.90f;
            break;
    }
    // Another people lights its nights in its own colours.
    if (alienPeople(prof.people) && prof.era != CivilizationEra::None) {
        const PeopleLook& look = peopleLook(prof.people);
        for (int c = 0; c < 3; ++c) prof.skyGlowRgb[c] = look.glow[c];
    }
}

}  // namespace

namespace {
CivilizationProfile classifyEra(const Planet& planet, bool isOfficialHub) {
    CivilizationProfile prof;
    if (isOfficialHub) {
        prof.era = CivilizationEra::SciFi;
        prof.state = SettlementState::Metropolis;
        fillSignalsAndGlow(planet, prof);
        return prof;
    }

    if (!isLandable(planet.type)) {
        prof.era = CivilizationEra::None;
        prof.state = SettlementState::Wild;
        prof.signal.gravitic = 0.05f;
        return prof;
    }

    Rng rng(hashCombine(planet.seed, 0x434956494C495A45ull));
    const bool mild = planet.atmosphere && planet.type != PlanetType::Lava && planet.type != PlanetType::Barren;

    if (planet.gate) {
        // The ground round a gate is levelled for a city only on a world marked as having one
        // (generateSystem); elsewhere the gate stands alone in the wild.
        if (!planet.city) {
            fillSignalsAndGlow(planet, prof);
            return prof;
        }

        const double uState = rng.uniform();
        if (uState < 0.35) prof.state = SettlementState::Ruins;
        else if (uState < 0.75) prof.state = SettlementState::Outpost;
        else prof.state = SettlementState::Metropolis;

        const double uEra = rng.uniform();
        if (uEra < 0.35) prof.era = CivilizationEra::Prehistoric;
        else if (uEra < 0.65) prof.era = CivilizationEra::Medieval;
        else if (uEra < 0.85) prof.era = CivilizationEra::Industrial;
        else prof.era = CivilizationEra::SciFi;

        if (prof.era == CivilizationEra::Prehistoric && prof.state == SettlementState::Ruins) {
            prof.state = SettlementState::Outpost;
        }
        fillSignalsAndGlow(planet, prof);
        return prof;
    }

    if (mild && rng.uniform() < 0.045) {
        const double uEra = rng.uniform();
        if (uEra < 0.48) prof.era = CivilizationEra::Prehistoric;
        else if (uEra < 0.78) prof.era = CivilizationEra::Medieval;
        else if (uEra < 0.92) prof.era = CivilizationEra::Industrial;
        else prof.era = CivilizationEra::SciFi;

        const double uState = rng.uniform();
        if (prof.era == CivilizationEra::Prehistoric) {
            prof.state = (uState < 0.6) ? SettlementState::Wild : SettlementState::Outpost;
        } else {
            prof.state = (uState < 0.25) ? SettlementState::Ruins : (uState < 0.80) ? SettlementState::Outpost : SettlementState::Metropolis;
        }
        fillSignalsAndGlow(planet, prof);
        return prof;
    }

    prof.era = CivilizationEra::None;
    prof.state = SettlementState::Wild;
    fillSignalsAndGlow(planet, prof);
    return prof;
}
}  // namespace

CivilizationProfile classifyPlanet(const Planet& planet, bool isOfficialHub) {
    CivilizationProfile prof = classifyEra(planet, isOfficialHub);
    if (prof.era != CivilizationEra::None) {
        prof.people = choosePeople(planet, isOfficialHub);
        if (alienPeople(prof.people)) fillSignalsAndGlow(planet, prof);
    }
    return prof;
}

CivilizationProfile civilizationProfile(const Planet& planet, CivilizationEra era, SettlementState state, People people) {
    CivilizationProfile prof;
    prof.era = era;
    prof.state = state;
    prof.people = era == CivilizationEra::None ? People::Human : people;
    fillSignalsAndGlow(planet, prof);
    return prof;
}

bool parseCivilizationEra(const char* name, CivilizationEra& era) {
    static const struct { const char* name; CivilizationEra era; } kEras[] = {
        {"prehistoric", CivilizationEra::Prehistoric}, {"medieval", CivilizationEra::Medieval},
        {"industrial", CivilizationEra::Industrial}, {"scifi", CivilizationEra::SciFi}};
    for (const auto& e : kEras)
        if (std::strcmp(name, e.name) == 0) { era = e.era; return true; }
    return false;
}

bool parseSettlementState(const char* name, SettlementState& state) {
    static const struct { const char* name; SettlementState state; } kStates[] = {
        {"wild", SettlementState::Wild}, {"ruins", SettlementState::Ruins},
        {"outpost", SettlementState::Outpost}, {"metropolis", SettlementState::Metropolis}};
    for (const auto& s : kStates)
        if (std::strcmp(name, s.name) == 0) { state = s.state; return true; }
    return false;
}

const char* civilizationEraName(CivilizationEra era) {
    switch (era) {
        case CivilizationEra::None: return "Uninhabited";
        case CivilizationEra::Prehistoric: return "Prehistoric";
        case CivilizationEra::Medieval: return "Medieval";
        case CivilizationEra::Industrial: return "Industrial";
        case CivilizationEra::SciFi: return "Sci-Fi";
    }
    return "Unknown";
}

const char* settlementStateName(SettlementState state) {
    switch (state) {
        case SettlementState::Wild: return "Wild";
        case SettlementState::Ruins: return "Ruins";
        case SettlementState::Outpost: return "Outpost";
        case SettlementState::Metropolis: return "Metropolis";
    }
    return "Unknown";
}

double localUrbanGlow(const CivilizationProfile& profile, double distFromCityM, double altitudeKm, double nightFactor) {
    if (profile.lightPollution <= 0.0f || nightFactor <= 0.0) return 0.0;
    const double radial = std::exp(-std::pow(std::max(0.0, distFromCityM) / 2200.0, 2.0));
    const double alt = std::exp(-std::max(0.0, altitudeKm) / 18.0);
    return clampd(double(profile.lightPollution) * radial * alt * clampd(nightFactor, 0.0, 1.0), 0.0, 1.0);
}

}  // namespace wx
