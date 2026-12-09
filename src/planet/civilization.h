// Deterministic civilization era, settlement tier, probe signal profile, and night-sky light pollution.
#pragma once
#include <cstdint>

#include "galaxy/system.h"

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
};

CivilizationProfile classifyPlanet(const Planet& planet, bool isOfficialHub = false);
const char* civilizationEraName(CivilizationEra era);
const char* settlementStateName(SettlementState state);

// Computes effective urban sky-glow factor in [0, 1] given ground distance from the city centre,
// ship/camera altitude, and night factor (0 day .. 1 night).
double localUrbanGlow(const CivilizationProfile& profile, double distFromCityM, double altitudeKm, double nightFactor);

}  // namespace wx
