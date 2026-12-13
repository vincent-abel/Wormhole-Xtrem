// Tests for the peoples other than humans: which one lives on a world, the settlements they build,
// their bodies and their ships.
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/hash.h"
#include "planet/alien_parts.h"
#include "planet/city_parts.h"
#include "planet/civilization.h"
#include "planet/collision.h"
#include "planet/peoples.h"
#include "planet/site.h"
#include "render/alien_meshes.h"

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

Planet world(uint64_t seed) {
    Planet p{};
    p.type = PlanetType::Terran;
    p.seed = seed;
    p.radiusKm = 6371.0;
    p.gravity = 1.0;
    p.atmosphere = true;
    p.gate = true;
    p.city = true;
    return p;
}

}  // namespace

int main() {
    // Names round-trip; unknown names are refused.
    for (int i = 0; i < kPeopleCount; ++i) {
        People p = People::Human;
        CHECK(parsePeople(peopleLook(People(i)).id, p) && p == People(i));
    }
    {
        People p = People::Oomri;
        CHECK(!parsePeople("martian", p) && p == People::Oomri);
    }

    // The people of a world follows from its seed alone, the hub is human, and every people is found.
    int counts[kPeopleCount] = {};
    for (uint64_t i = 0; i < 4000; ++i) {
        const Planet p = world(mix64(i + 1));
        const People a = choosePeople(p), b = choosePeople(p);
        CHECK(a == b);
        CHECK(choosePeople(p, true) == People::Human);
        ++counts[int(a)];
    }
    for (int i = 0; i < kPeopleCount; ++i) CHECK(counts[i] > 4000 / 8);
    CHECK(counts[0] > 1400 && counts[0] < 2300);
    {
        // classifyPlanet carries it, without changing the era or the state drawn for the world.
        int aliens = 0;
        for (uint64_t i = 0; i < 300; ++i) {
            const Planet p = world(mix64(i * 31 + 7));
            const CivilizationProfile a = classifyPlanet(p), b = classifyPlanet(p);
            CHECK(a.people == b.people && a.era == b.era && a.state == b.state);
            if (a.era != CivilizationEra::None) CHECK(a.people == choosePeople(p));
            else CHECK(a.people == People::Human);
            aliens += alienPeople(a.people);
        }
        CHECK(aliens > 50);
        const CivilizationProfile hub = classifyPlanet(world(99), true);
        CHECK(hub.people == People::Human);
        // An alien night glows in its own colours.
        const CivilizationProfile glow = civilizationProfile(world(5), CivilizationEra::Medieval, SettlementState::Outpost, People::Vessik);
        CHECK(glow.people == People::Vessik && std::fabs(glow.skyGlowRgb[2] - peopleLook(People::Vessik).glow[2]) < 1e-6f);
    }

    // Every people builds settlements of every kind in every era: buildings with parts, folk, a landmark,
    // the same every time, every part inside its building's lot and under its height.
    for (int pi = 1; pi < kPeopleCount; ++pi) {
        const People people = People(pi);
        for (CivilizationEra era : {CivilizationEra::Prehistoric, CivilizationEra::Medieval, CivilizationEra::SciFi})
            for (SettlementKind kind : {SettlementKind::Hamlet, SettlementKind::Village, SettlementKind::Town, SettlementKind::City}) {
                const Planet p = world(0xA11E0ull + uint64_t(pi) * 17 + uint64_t(kind));
                const CivilizationProfile civ = civilizationProfile(p, era, SettlementState::Outpost, people);
                const SiteShape shape{kind, float(settlementRadiusM(kind, era)), mix64(uint64_t(pi) * 1000 + uint64_t(kind) * 10 + uint64_t(era)), true, {}};
                const Site site = generateSite(p, &civ, &shape);
                const Site again = generateSite(p, &civ, &shape);
                CHECK(site.people == people);
                CHECK(!site.buildings.empty());
                CHECK(site.buildings.size() == again.buildings.size());
                CHECK(!site.walkers.empty());
                int landmarks = 0;
                for (const Building& b : site.buildings) landmarks += b.style == kAlienLandmark;
                CHECK(landmarks == 1);
                const std::vector<ArchPart> parts = cityParts(site);
                CHECK(parts.size() == cityParts(again).size());
                CHECK(parts.size() >= site.buildings.size() * 3);
                bool inside = true;
                for (const ArchPart& part : parts) {
                    if (part.building < 0) continue;
                    const Building& b = site.buildings[size_t(part.building)];
                    // Its centre within the lot, and the whole of it when it is not turned.
                    double u, v;
                    b.local(part.x, part.z, u, v);
                    const bool turned = part.round || std::fabs(std::remainder(double(part.yaw - b.yaw), kPi * 0.5)) > 1e-3;
                    if (std::fabs(u) > b.halfW + 0.01 || std::fabs(v) > b.halfD + 0.01) inside = false;
                    if (!turned && (std::fabs(u) + part.halfW > b.halfW + 0.8 && std::fabs(u) + part.halfD > b.halfW + 0.8)) inside = false;
                    if (part.top > b.height + 0.05f) inside = false;
                }
                CHECK(inside);
                // The collisions know each of its buildings as a block up to its height.
                const SiteCollision solid(site, false);
                const Building& first = site.buildings.front();
                CHECK(std::fabs(solid.highestWithin(first.x, first.z, 0.5) - first.height) < 0.01);
                // Its ships: parked ones clear of every building.
                const std::vector<AlienShipPlan> ships = planAlienShips(site);
                CHECK(!ships.empty());
                for (const AlienShipPlan& s : ships) {
                    if (!s.parked) continue;
                    for (const Building& b : site.buildings) CHECK(!b.contains(s.x, s.z, alienShipLength(people, s.design) * 0.5));
                }
            }
        // In ruins: no folk, no ships, buildings still.
        const Planet p = world(77);
        const CivilizationProfile ruins = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Ruins, people);
        const SiteShape shape{SettlementKind::Town, float(settlementRadiusM(SettlementKind::Town, CivilizationEra::Medieval)), 4242, true, {}};
        const Site site = generateSite(p, &ruins, &shape);
        CHECK(!site.buildings.empty() && site.walkers.empty() && planAlienShips(site).empty());
    }
    // A human site keeps its own buildings and has no alien ships.
    {
        const Planet p = world(12);
        const CivilizationProfile civ = civilizationProfile(p, CivilizationEra::Medieval, SettlementState::Outpost);
        const Site site = generateSite(p, &civ);
        CHECK(site.people == People::Human && planAlienShips(site).empty());
    }

    // Bodies and ships: valid triangles, parts within range, unit normals, the coarse mesh lighter.
    for (int pi = 1; pi < kPeopleCount; ++pi) {
        const People people = People(pi);
        const AlienBody fine = buildAlienBody(people, 0), coarse = buildAlienBody(people, 1);
        CHECK(!fine.vertices.empty() && fine.vertices.size() % 3 == 0);
        CHECK(coarse.vertices.size() < fine.vertices.size());
        bool ok = true;
        float top = 0, bottom = 1e9f;
        for (const AlienVertex& v : fine.vertices) {
            ok = ok && v.part >= 0 && v.part < kAlienParts && v.mat >= 0 && v.mat <= 4;
            ok = ok && std::fabs(std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz) - 1.0f) < 1e-3f;
            top = std::max(top, v.py);
            bottom = std::min(bottom, v.py);
        }
        CHECK(ok);
        CHECK(top > 1.6f && top < 3.2f && bottom > -0.1f);
        for (int design = 0; design < kAlienShipDesigns; ++design) {
            const AlienShip ship = buildAlienShip(people, design, 0);
            CHECK(!ship.vertices.empty() && ship.vertices.size() % 3 == 0);
            CHECK(buildAlienShip(people, design, 1).vertices.size() < ship.vertices.size());
            float zMin = 1e9f, zMax = -1e9f, yMin = 1e9f;
            for (const AlienVertex& v : ship.vertices) {
                zMin = std::min(zMin, v.pz);
                zMax = std::max(zMax, v.pz);
                yMin = std::min(yMin, v.py);
            }
            CHECK(yMin > -0.2f);                         // it stands on the ground, not in it
            CHECK(zMax - zMin < alienShipLength(people, design) * 1.15f && zMax - zMin > alienShipLength(people, design) * 0.7f);
        }
    }
    // A flying ship stays on its circle, at its height.
    {
        AlienShipPlan plan;
        plan.parked = false;
        plan.radius = 100;
        plan.height = 80;
        plan.speed = 15;
        for (double t : {0.0, 7.0, 31.0}) {
            float at[5];
            alienShipAt(plan, People::Oomri, t, at);
            CHECK(std::fabs(std::hypot(at[0], at[2]) - 100.0) < 0.01);
            CHECK(std::fabs(at[1] - 80.0f) < 4.01f);
            CHECK(std::fabs(at[4]) > 0.1f);
        }
    }

    if (failures) std::printf("%d failure(s)\n", failures);
    else std::printf("peoples: all passed\n");
    return failures ? 1 : 0;
}
