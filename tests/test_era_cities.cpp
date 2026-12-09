// Tests for era-differentiated settlement generation, state variants, and collision integration.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "planet/collision.h"
#include "planet/site.h"
#include "world/arch_shape.h"

using namespace wx;

static int failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++failures;                                                          \
        }                                                                        \
    } while (0)

namespace {

Planet sampleGatePlanet() {
    Planet p{};
    p.type = PlanetType::Terran;
    p.seed = 0x5EEDBEEFull;
    p.radiusKm = 6371.0;
    p.gravity = 1.0;
    p.atmosphere = true;
    p.gate = true;
    p.city = true;
    return p;
}

float maxHeight(const Site& s) {
    float m = 0.0f;
    for (const Building& b : s.buildings) m = std::max(m, b.height);
    return m;
}

}  // namespace

int main() {
    CHECK(kArchShapeCount == 17);

    const Planet p = sampleGatePlanet();

    // 1. Null civ backwards compatibility
    const Site compat = generateSite(p, nullptr);
    CHECK(compat.city);
    CHECK(compat.era == CivilizationEra::SciFi);
    CHECK(compat.state == SettlementState::Metropolis);
    CHECK(compat.buildings.size() > 100);
    CHECK(!compat.walkers.empty());
    CHECK(compat.population > 0);

    // 2. Wild and None yield empty settlement
    {
        CivilizationProfile wild;
        wild.era = CivilizationEra::Medieval;
        wild.state = SettlementState::Wild;
        const Site sWild = generateSite(p, &wild);
        CHECK(!sWild.city);
        CHECK(sWild.buildings.empty());
        CHECK(sWild.walkers.empty());
        CHECK(sWild.population == 0);

        CivilizationProfile none;
        none.era = CivilizationEra::None;
        none.state = SettlementState::Outpost;
        const Site sNone = generateSite(p, &none);
        CHECK(!sNone.city);
        CHECK(sNone.buildings.empty());
        CHECK(sNone.walkers.empty());
        CHECK(sNone.population == 0);
    }

    // 3. Ruins keep weathered buildings but zero population & walkers
    for (CivilizationEra era : {CivilizationEra::Prehistoric, CivilizationEra::Medieval,
                                CivilizationEra::Industrial, CivilizationEra::SciFi}) {
        CivilizationProfile ruins;
        ruins.era = era;
        ruins.state = SettlementState::Ruins;
        const Site s = generateSite(p, &ruins);
        CHECK(s.city);
        CHECK(s.era == era);
        CHECK(s.state == SettlementState::Ruins);
        CHECK(!s.buildings.empty());
        CHECK(s.walkers.empty());
        CHECK(s.population == 0);

        const SiteCollision solid(s, false);
        CHECK(std::fabs(solid.floorUnder(0.0, 0.0, 0.0) - kGatePlatformM) < 1e-6);
    }

    // 4. Active Outpost & Metropolis across all 4 eras
    for (CivilizationEra era : {CivilizationEra::Prehistoric, CivilizationEra::Medieval,
                                CivilizationEra::Industrial, CivilizationEra::SciFi}) {
        for (SettlementState st : {SettlementState::Outpost, SettlementState::Metropolis}) {
            CivilizationProfile prof;
            prof.era = era;
            prof.state = st;
            const Site s = generateSite(p, &prof);
            CHECK(s.city);
            CHECK(s.era == era);
            CHECK(s.state == st);
            CHECK(!s.buildings.empty());
            CHECK(!s.walkers.empty());
            CHECK(s.population > 0);

            const SiteCollision solid(s, era != CivilizationEra::Prehistoric);
            CHECK(std::fabs(solid.floorUnder(0.0, 0.0, 0.0) - kGatePlatformM) < 1e-6);
            const Building& first = s.buildings.front();
            const dvec3 pushed = solid.pushWalkerOut({first.x, 0.0, first.z}, 0.35);
            CHECK(std::fabs(pushed.x - first.x) >= 0.35 || std::fabs(pushed.z - first.z) >= 0.35);
        }
    }

    // 5. Distinct scale hierarchy across eras
    CivilizationProfile pre{CivilizationEra::Prehistoric, SettlementState::Outpost, {}, 0.0f, {0, 0, 0}};
    CivilizationProfile med{CivilizationEra::Medieval, SettlementState::Metropolis, {}, 0.0f, {0, 0, 0}};
    CivilizationProfile ind{CivilizationEra::Industrial, SettlementState::Metropolis, {}, 0.0f, {0, 0, 0}};
    CivilizationProfile sci{CivilizationEra::SciFi, SettlementState::Metropolis, {}, 0.0f, {0, 0, 0}};

    const Site sPre = generateSite(p, &pre);
    const Site sMed = generateSite(p, &med);
    const Site sInd = generateSite(p, &ind);
    const Site sSci = generateSite(p, &sci);

    CHECK(sPre.cityRadius < sMed.cityRadius);
    CHECK(sMed.cityRadius < sSci.cityRadius);
    CHECK(maxHeight(sPre) < maxHeight(sMed));
    CHECK(maxHeight(sMed) < maxHeight(sSci));
    CHECK(sInd.population > sPre.population);

    std::printf("era_cities checks finished (%d failures)\n", failures);
    return failures == 0 ? 0 : 1;
}
