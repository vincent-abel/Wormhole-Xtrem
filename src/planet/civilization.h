// Deterministic civilization era, settlement tier, probe signal profile, and night-sky light pollution.
#pragma once
#include <cstdint>

#include "galaxy/system.h"
#include "planet/peoples.h"

namespace wx {

enum class CivilizationEra : uint8_t {
    None = 0,
    Prehistoric,
    Medieval,
    Industrial,
    SciFi,
};

enum class SettlementState : uint8_t {
    Wild = 0,
    Ruins,
    Outpost,
    Metropolis,
};

struct SignalProfile {
    float biosphere = 0.0f;
    float thermal = 0.0f;
    float em = 0.0f;
    float gravitic = 0.0f;
    float signatureRadius = 1.0f;
};

struct CivilizationProfile {
    CivilizationEra era = CivilizationEra::None;
    SettlementState state = SettlementState::Wild;
    SignalProfile signal;
    float lightPollution = 0.0f;
    float skyGlowRgb[3] = {0.0f, 0.0f, 0.0f};
    People people = People::Human;   // who builds its settlements (peoples.h)
};

CivilizationProfile classifyPlanet(const Planet& planet, bool isOfficialHub = false);
// The profile of a planet given its era, its state and its people (signals and night glow follow from them).
CivilizationProfile civilizationProfile(const Planet& planet, CivilizationEra era, SettlementState state, People people = People::Human);
const char* civilizationEraName(CivilizationEra era);
const char* settlementStateName(SettlementState state);
// Parses the lower-case names used on the command line ("prehistoric", "medieval", "industrial", "scifi";
// "wild", "ruins", "outpost", "metropolis"). False when the name is unknown.
bool parseCivilizationEra(const char* name, CivilizationEra& era);
bool parseSettlementState(const char* name, SettlementState& state);

// Computes effective urban sky-glow factor in [0, 1] given ground distance from the city centre,
// ship/camera altitude, and night factor (0 day .. 1 night).
double localUrbanGlow(const CivilizationProfile& profile, double distFromCityM, double altitudeKm, double nightFactor);

}  // namespace wx
