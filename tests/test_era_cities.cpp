// Tests for era-differentiated settlement generation, state variants, and collision integration.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "planet/collision.h"
#include "planet/site.h"
#include "planet/terrain.h"
#include "world/arch_mesh.h"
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
    // The later the era, the larger by far; the largest still on the levelled ground of a city world.
    CHECK(sMed.cityRadius > 1.5f * sPre.cityRadius && sInd.cityRadius > 1.5f * sMed.cityRadius && sSci.cityRadius > 1.3f * sInd.cityRadius);
    CHECK(sInd.buildings.size() > 3 * sMed.buildings.size() && sSci.buildings.size() > sInd.buildings.size());
    for (CivilizationEra era : {CivilizationEra::Prehistoric, CivilizationEra::Medieval, CivilizationEra::Industrial, CivilizationEra::SciFi})
        for (SettlementState state : {SettlementState::Outpost, SettlementState::Ruins, SettlementState::Metropolis})
            CHECK(cityRadiusM(era, state) <= kCityRadiusM);
    {
        Planet world = p;
        world.city = true;
        world.gate = true;
        const Terrain t(world);
        CHECK(t.siteFlatKm() * 1000.0 >= kCityRadiusM + 200.0);
    }

    // 6. Sculpted parts stay inside the box the collisions know, at every level of detail.
    for (float e : {2.0f, 7.0f, 40.0f})
        for (LoftKind kind : {LoftKind::Body, LoftKind::Band})
            for (int lod = 0; lod < 2; ++lod) {
                LoftSpec spec;
                spec.kind = kind;
                spec.exponent = e;
                spec.taper = 0.8f;
                spec.bulge = -0.1f;
                spec.twist = 0.5f;
                spec.loftBottom = 2.0f;
                spec.loftTop = 60.0f;
                spec.out = kind == LoftKind::Band ? 0.3f : 0.0f;
                std::vector<LoftVertex> v;
                std::vector<uint32_t> idx;
                buildLoftMesh(spec, 12.0f, 7.0f, 2.0f, 60.0f, lod, v, idx);
                CHECK(!v.empty() && idx.size() % 3 == 0);
                // A turned outline stays inside the circle round its box, grown by the band.
                const float reach = std::hypot(12.0f, 7.0f) + spec.out + 1e-3f;
                bool inside = true, valid = true;
                for (const LoftVertex& p : v) {
                    inside = inside && std::hypot(p.px, p.pz) <= reach && p.py >= 2.0f - 1e-3f && p.py <= 60.0f + 1e-3f;
                    valid = valid && std::fabs(std::sqrt(p.nx * p.nx + p.ny * p.ny + p.nz * p.nz) - 1.0f) < 1e-3f;
                }
                for (uint32_t i : idx) valid = valid && i < v.size();
                CHECK(inside);
                CHECK(valid);
            }
    {
        // Without a twist the outline keeps to the box itself.
        LoftSpec spec;
        spec.kind = LoftKind::Body;
        spec.exponent = 9.0f;
        std::vector<LoftVertex> v;
        std::vector<uint32_t> idx;
        buildLoftMesh(spec, 10.0f, 5.0f, 0.0f, 30.0f, 0, v, idx);
        bool boxed = true;
        for (const LoftVertex& p : v) boxed = boxed && std::fabs(p.px) <= 10.0f + 1e-3f && std::fabs(p.pz) <= 5.0f + 1e-3f;
        CHECK(boxed);
    }

    {
        // The renderer builds every mesh of a city into one list of indices, each mesh with its own
        // vertices: building a second mesh must leave the first one's triangles as they were.
        LoftSpec a, b;
        a.kind = LoftKind::Body;
        a.exponent = 2.0f;
        a.twist = 0.4f;
        b.kind = LoftKind::Band;
        b.exponent = 9.0f;
        b.out = 0.5f;
        std::vector<LoftVertex> va, vb;
        std::vector<uint32_t> shared;
        buildLoftMesh(a, 12.0f, 8.0f, 0.0f, 80.0f, 0, va, shared);
        const std::vector<uint32_t> first = shared;
        buildLoftMesh(b, 3.0f, 3.0f, 0.0f, 1.0f, 0, vb, shared);
        CHECK(std::equal(first.begin(), first.end(), shared.begin()));
        bool inRange = true;
        for (size_t i = first.size(); i < shared.size(); ++i) inRange = inRange && shared[i] < vb.size();
        CHECK(inRange);
    }

    std::printf("era_cities checks finished (%d failures)\n", failures);
    return failures == 0 ? 0 : 1;
}
